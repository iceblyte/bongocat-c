#ifndef BONGO_CAT_WINDOWS_UPDATE_H
#define BONGO_CAT_WINDOWS_UPDATE_H

#include "bongo_cat/common.h"

#ifdef _WIN32
char *bongo_cat_windows_http_get(const char *url, size_t limit,
    size_t *length, BongoCatError *error);
bool bongo_cat_windows_http_download(const char *url, const char *path,
    uint64_t limit, BongoCatError *error);
bool bongo_cat_windows_extract_zip(const char *archive,
    const char *destination, BongoCatError *error);
bool bongo_cat_windows_spawn_helper(const char *helper, const char *target,
    unsigned long pid, BongoCatError *error);
bool bongo_cat_windows_prepare_update(const char *data_root, const char *version,
    char *helper, size_t helper_capacity);
bool bongo_cat_windows_apply_mode(int argc, char **argv, int *exit_code);
#endif

#endif
