#include "windows_update.h"
#include "../core/windows_utf8.h"

#ifdef _WIN32
#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <winhttp.h>

typedef struct UpdateHttp {
    HINTERNET session;
    HINTERNET connection;
    HINTERNET request;
} UpdateHttp;

static void close_http(UpdateHttp *http) {
    if (http->request) WinHttpCloseHandle(http->request);
    if (http->connection) WinHttpCloseHandle(http->connection);
    if (http->session) WinHttpCloseHandle(http->session);
    memset(http, 0, sizeof(*http));
}

static bool open_http(const char *url, UpdateHttp *http,
    BongoCatError *error) {
    memset(http, 0, sizeof(*http));
    wchar_t *wide = bongo_cat_windows_wide(url);
    if (!wide) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_ARGUMENT,
            "Update URL is invalid");
        return false;
    }
    wchar_t host[256], path[2048];
    URL_COMPONENTS parts = {0};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = (DWORD)(sizeof(host) / sizeof(host[0]));
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = (DWORD)(sizeof(path) / sizeof(path[0]));
    bool cracked = WinHttpCrackUrl(wide, 0, 0, &parts) &&
        parts.nScheme == INTERNET_SCHEME_HTTPS;
    free(wide);
    if (!cracked) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_ARGUMENT,
            "Update URL must use HTTPS");
        return false;
    }
    http->session = WinHttpOpen(L"BongoCat",
        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS, 0);
    if (!http->session) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Cannot open update connection");
        return false;
    }
    WinHttpSetTimeouts(http->session, 10000, 10000, 20000, 30000);
    http->connection = WinHttpConnect(http->session, host, parts.nPort, 0);
    http->request = http->connection ? WinHttpOpenRequest(http->connection,
        L"GET", path, NULL, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : NULL;
    if (http->request) {
        DWORD redirect = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(http->request, WINHTTP_OPTION_REDIRECT_POLICY,
            &redirect, sizeof(redirect));
    }
    if (!http->request || !WinHttpSendRequest(http->request,
            WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(http->request, NULL)) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Cannot request update data");
        close_http(http);
        return false;
    }
    DWORD status = 0, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(http->request, WINHTTP_QUERY_STATUS_CODE |
            WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
            &status, &status_size, WINHTTP_NO_HEADER_INDEX) || status != 200) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Update request failed with HTTP status %lu", (unsigned long)status);
        close_http(http);
        return false;
    }
    return true;
}

char *bongo_cat_windows_http_get(const char *url, size_t limit,
    size_t *length, BongoCatError *error) {
    if (!url || !length) return NULL;
    *length = 0;
    UpdateHttp http;
    if (!open_http(url, &http, error)) return NULL;
    size_t capacity = 16384, used = 0;
    char *buffer = malloc(capacity + 1);
    bool ok = buffer != NULL;
    while (ok) {
        if (capacity - used < 4096 && capacity < limit) {
            size_t grown = capacity * 2;
            if (grown > limit) grown = limit;
            char *resized = realloc(buffer, grown + 1);
            if (!resized) { ok = false; break; }
            buffer = resized;
            capacity = grown;
        }
        DWORD read = 0, room = (DWORD)(capacity - used);
        if (!room) room = 1;
        if (!WinHttpReadData(http.request, buffer + used, room, &read)) {
            bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
                "Cannot read update data");
            ok = false;
            break;
        }
        if (!read) break;
        used += read;
        if (used > limit) {
            bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
                "Update response is too large");
            ok = false;
            break;
        }
    }
    close_http(&http);
    if (!ok) { free(buffer); return NULL; }
    buffer[used] = '\0';
    *length = used;
    return buffer;
}

bool bongo_cat_windows_http_download(const char *url, const char *path,
    uint64_t limit, BongoCatError *error) {
    if (!url || !path) return false;
    UpdateHttp http;
    if (!open_http(url, &http, error)) return false;
    wchar_t *wide = bongo_cat_windows_wide(path);
    HANDLE file = wide ? CreateFileW(wide, GENERIC_WRITE, 0, NULL,
        CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL) : INVALID_HANDLE_VALUE;
    free(wide);
    if (file == INVALID_HANDLE_VALUE) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Cannot create the update archive");
        close_http(&http);
        return false;
    }
    bool ok = true;
    uint64_t total = 0;
    char chunk[64 * 1024];
    while (ok) {
        DWORD read = 0;
        if (!WinHttpReadData(http.request, chunk, sizeof(chunk), &read)) {
            bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
                "Cannot read the update archive");
            ok = false;
            break;
        }
        if (!read) break;
        total += read;
        if (total > limit) {
            bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
                "The update archive is too large");
            ok = false;
            break;
        }
        DWORD written = 0;
        if (!WriteFile(file, chunk, read, &written, NULL) || written != read) {
            bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
                "Cannot write the update archive");
            ok = false;
            break;
        }
    }
    CloseHandle(file);
    close_http(&http);
    if (!ok) {
        wide = bongo_cat_windows_wide(path);
        if (wide) DeleteFileW(wide);
        free(wide);
    }
    return ok;
}

bool bongo_cat_windows_extract_zip(const char *archive,
    const char *destination, BongoCatError *error) {
    wchar_t system_root[MAX_PATH];
    if (!GetEnvironmentVariableW(L"SystemRoot", system_root, MAX_PATH)) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_PLATFORM,
            "Cannot locate the Windows directory");
        return false;
    }
    wchar_t tar[MAX_PATH + 64];
    swprintf(tar, MAX_PATH + 64, L"%ls\\System32\\tar.exe", system_root);
    wchar_t *wide_archive = bongo_cat_windows_wide(archive);
    wchar_t *wide_destination = bongo_cat_windows_wide(destination);
    if (!wide_archive || !wide_destination) {
        free(wide_archive); free(wide_destination);
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Update paths are invalid");
        return false;
    }
    wchar_t command[BONGO_CAT_PATH_CAP * 2 + 64];
    int length = swprintf(command, BONGO_CAT_PATH_CAP * 2 + 64,
        L"\"%ls\" -xf \"%ls\" -C \"%ls\"", tar, wide_archive, wide_destination);
    free(wide_archive); free(wide_destination);
    if (length <= 0) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Update archive path is too long");
        return false;
    }
    STARTUPINFOW startup = {0};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {0};
    if (!CreateProcessW(tar, command, NULL, NULL, FALSE, CREATE_NO_WINDOW,
            NULL, NULL, &startup, &process)) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_PLATFORM,
            "Cannot run tar.exe to unpack the update");
        return false;
    }
    WaitForSingleObject(process.hProcess, 60000);
    DWORD exit_code = 1;
    GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (exit_code != 0) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Cannot unpack the update archive");
        return false;
    }
    return true;
}

bool bongo_cat_windows_spawn_helper(const char *helper, const char *target,
    unsigned long pid, BongoCatError *error) {
    wchar_t *wide_helper = bongo_cat_windows_wide(helper);
    wchar_t *wide_target = bongo_cat_windows_wide(target);
    if (!wide_helper || !wide_target) {
        free(wide_helper); free(wide_target);
        bongo_cat_error_set(error, BONGO_CAT_ERROR_IO,
            "Update paths are invalid");
        return false;
    }
    wchar_t command[BONGO_CAT_PATH_CAP * 2 + 96];
    int length = swprintf(command, BONGO_CAT_PATH_CAP * 2 + 96,
        L"\"%ls\" --apply-portable-update \"%ls\" %lu",
        wide_helper, wide_target, pid);
    STARTUPINFOW startup = {0};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process = {0};
    bool started = length > 0 && CreateProcessW(wide_helper, command,
        NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process);
    free(wide_helper); free(wide_target);
    if (!started) {
        bongo_cat_error_set(error, BONGO_CAT_ERROR_PLATFORM,
            "Cannot start the update helper");
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}
#endif
