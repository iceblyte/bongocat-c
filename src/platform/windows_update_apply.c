#include "windows_update.h"
#include "../core/windows_utf8.h"

#ifdef _WIN32
#include <SDL3/SDL.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

static void parent_directory(wchar_t *path) {
    wchar_t *separator = wcsrchr(path, L'\\');
    if (separator) *separator = L'\0';
}

static bool copy_file_retry(const wchar_t *source, const wchar_t *target) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        if (CopyFileW(source, target, FALSE)) return true;
        Sleep(250);
    }
    return false;
}

static bool copy_tree(const wchar_t *source, const wchar_t *target, bool top) {
    CreateDirectoryW(target, NULL);
    wchar_t pattern[BONGO_CAT_PATH_CAP];
    int length = swprintf(pattern, BONGO_CAT_PATH_CAP, L"%ls\\*", source);
    if (length <= 0) return false;
    WIN32_FIND_DATAW data;
    HANDLE find = FindFirstFileW(pattern, &data);
    if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    bool ok = true;
    do {
        if (wcscmp(data.cFileName, L".") == 0 ||
            wcscmp(data.cFileName, L"..") == 0) continue;
        if (top && _wcsicmp(data.cFileName, L"data") == 0) continue;
        wchar_t child_source[BONGO_CAT_PATH_CAP], child_target[BONGO_CAT_PATH_CAP];
        if (swprintf(child_source, BONGO_CAT_PATH_CAP, L"%ls\\%ls",
                source, data.cFileName) <= 0 ||
            swprintf(child_target, BONGO_CAT_PATH_CAP, L"%ls\\%ls",
                target, data.cFileName) <= 0) {
            ok = false; break;
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (!copy_tree(child_source, child_target, false)) { ok = false; break; }
        } else if (!copy_file_retry(child_source, child_target)) {
            ok = false; break;
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return ok;
}

bool bongo_cat_windows_apply_mode(int argc, char **argv, int *exit_code) {
    if (argc < 4 || strcmp(argv[1], "--apply-portable-update") != 0)
        return false;
    if (exit_code) *exit_code = 1;
    wchar_t helper[BONGO_CAT_PATH_CAP];
    DWORD helper_length = GetModuleFileNameW(NULL, helper, BONGO_CAT_PATH_CAP);
    if (!helper_length || helper_length >= BONGO_CAT_PATH_CAP) return true;
    wchar_t *target = bongo_cat_windows_wide(argv[2]);
    if (!target) return true;
    unsigned long pid = strtoul(argv[3], NULL, 10);
    HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, (DWORD)pid);
    if (process) {
        WaitForSingleObject(process, 60000);
        CloseHandle(process);
    }
    wchar_t target_path[BONGO_CAT_PATH_CAP];
    swprintf(target_path, BONGO_CAT_PATH_CAP, L"%ls", target);
    parent_directory(helper);
    parent_directory(target_path);
    bool copied = copy_tree(helper, target_path, true);
    free(target);
    if (!copied) return true;
    STARTUPINFOW startup = {0};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION launched = {0};
    wchar_t command[BONGO_CAT_PATH_CAP + 4];
    swprintf(command, BONGO_CAT_PATH_CAP + 4, L"\"%ls\"", target_path);
    if (CreateProcessW(NULL, command, NULL, NULL, FALSE, 0, NULL,
            target_path, &startup, &launched)) {
        CloseHandle(launched.hThread);
        CloseHandle(launched.hProcess);
        if (exit_code) *exit_code = 0;
    }
    return true;
}
#endif
