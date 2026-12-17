#include "windows_update.h"
#include "bongo_cat/file.h"
#include "bongo_cat/path.h"
#include "bongo_cat/sha256.h"

#ifdef _WIN32
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool parse_expected_hash(const char *sums, const char *file,
    char expected[65]) {
    const char *line = sums;
    while (*line) {
        const char *end = strchr(line, '\n');
        size_t length = end ? (size_t)(end - line) : strlen(line);
        if (length >= 66) {
            bool hex = true;
            for (size_t i = 0; i < 64; ++i)
                if (!isxdigit((unsigned char)line[i])) hex = false;
            if (hex) {
                size_t position = 64;
                while (position < length &&
                    (line[position] == ' ' || line[position] == '\t')) position++;
                size_t name_length = length - position;
                while (name_length && (line[position + name_length - 1] == '\r' ||
                    isspace((unsigned char)line[position + name_length - 1])))
                    name_length--;
                if (name_length == strlen(file) &&
                    memcmp(line + position, file, name_length) == 0) {
                    for (size_t i = 0; i < 64; ++i)
                        expected[i] = (char)tolower((unsigned char)line[i]);
                    expected[64] = '\0';
                    return true;
                }
            }
        }
        if (!end) break;
        line = end + 1;
    }
    return false;
}

static bool equal_nocase(const char *left, const char *right) {
    while (*left && *right) {
        if (tolower((unsigned char)*left++) != tolower((unsigned char)*right++))
            return false;
    }
    return *left == *right;
}

bool bongo_cat_windows_prepare_update(const char *data_root, const char *version,
    char *helper, size_t helper_capacity) {
    char updates[BONGO_CAT_PATH_CAP], staging[BONGO_CAT_PATH_CAP];
    char zip_name[96], zip_path[BONGO_CAT_PATH_CAP];
    char tag[64], base_url[512], sums_url[600], download_url[700];
    if (!bongo_cat_path_join(updates, sizeof(updates), data_root, "updates") ||
        !bongo_cat_path_join(staging, sizeof(staging), updates, "staging") ||
        !bongo_cat_path_create_directory(updates) ||
        !bongo_cat_path_create_directory(staging)) return false;
    snprintf(tag, sizeof(tag), "bongocat-c-v%s", version);
    snprintf(zip_name, sizeof(zip_name), "%s-windows-x64.zip", tag);
    snprintf(base_url, sizeof(base_url),
        "https://github.com/iceblyte/portable-releases/releases/download/%s", tag);
    snprintf(sums_url, sizeof(sums_url), "%s/SHA256SUMS.txt", base_url);
    snprintf(download_url, sizeof(download_url), "%s/%s", base_url, zip_name);
    size_t sums_length = 0;
    BongoCatError error = {0};
    char *sums = bongo_cat_windows_http_get(sums_url, 1024 * 1024,
        &sums_length, &error);
    if (!sums) return false;
    char expected[65];
    bool parsed = parse_expected_hash(sums, zip_name, expected);
    free(sums);
    if (!parsed || !bongo_cat_path_join(zip_path, sizeof(zip_path),
            updates, zip_name)) return false;
    error = (BongoCatError){0};
    if (!bongo_cat_windows_http_download(download_url, zip_path,
            512ull * 1024 * 1024, &error)) return false;
    char actual[65];
    error = (BongoCatError){0};
    if (bongo_cat_sha256_file(zip_path, actual, &error) != BONGO_CAT_OK ||
        !equal_nocase(actual, expected)) return false;
    if (!bongo_cat_windows_extract_zip(zip_path, staging, &error)) return false;
    char folder_name[96], extracted[BONGO_CAT_PATH_CAP];
    snprintf(folder_name, sizeof(folder_name), "%s-windows-x64", tag);
    if (!bongo_cat_path_join(extracted, sizeof(extracted), staging, folder_name) ||
        !bongo_cat_path_join(helper, helper_capacity, extracted, "BongoCat.exe") ||
        !bongo_cat_path_is_file(helper)) return false;
    bongo_cat_file_remove(zip_path);
    return true;
}
#endif
