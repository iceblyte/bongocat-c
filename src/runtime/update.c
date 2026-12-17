#include "runtime.h"
#include "bongo_cat/i18n.h"
#include "../ui/preferences_notice.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "../platform/windows_update.h"
#include "../core/windows_utf8.h"
#include <windows.h>
#endif

enum {
    UPDATE_IDLE = 0,
    UPDATE_WORKING,
    UPDATE_UP_TO_DATE,
    UPDATE_SCOOP_AVAILABLE,
    UPDATE_READY,
    UPDATE_FAILED
};

struct BongoCatUpdate {
    SDL_Thread *thread;
    SDL_AtomicInt state;
    bool reported;
    char version[32];
    char data_root[BONGO_CAT_PATH_CAP];
    char executable[BONGO_CAT_PATH_CAP];
    char helper[BONGO_CAT_PATH_CAP];
};

#ifdef _WIN32
static bool parse_version(const char *text, unsigned parts[4]) {
    memset(parts, 0, 4 * sizeof(parts[0]));
    if (!text || !text[0]) return false;
    int count = 0;
    const char *cursor = text;
    while (*cursor) {
        if (!isdigit((unsigned char)*cursor)) return false;
        char *end = NULL;
        unsigned long value = strtoul(cursor, &end, 10);
        if (end == cursor || value > 0xfffffffful || count >= 4) return false;
        parts[count++] = (unsigned)value;
        cursor = end;
        if (!*cursor) break;
        if (*cursor != '.') return false;
        cursor++;
        if (!*cursor) return false;
    }
    return count > 0;
}

static int compare_versions(const char *left, const char *right) {
    unsigned a[4], b[4];
    if (!parse_version(left, a) || !parse_version(right, b)) return 0;
    for (size_t i = 0; i < 4; ++i)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

static bool latest_atom_version(const char *feed, char *out, size_t capacity) {
    bool found = false;
    char best[32] = {0};
    const char *cursor = feed;
    const char *prefix = "bongocat-c-v";
    size_t prefix_length = strlen(prefix);
    while ((cursor = strstr(cursor, "<title>")) != NULL) {
        cursor += 7;
        const char *end = strstr(cursor, "</title>");
        if (!end) break;
        while (cursor < end && isspace((unsigned char)*cursor)) cursor++;
        const char *trimmed = end;
        while (trimmed > cursor && isspace((unsigned char)trimmed[-1])) trimmed--;
        size_t length = (size_t)(trimmed - cursor);
        if (length > prefix_length &&
            strncmp(cursor, prefix, prefix_length) == 0) {
            size_t version_length = length - prefix_length;
            if (version_length < sizeof(best)) {
                char candidate[32];
                memcpy(candidate, cursor + prefix_length, version_length);
                candidate[version_length] = '\0';
                unsigned parts[4];
                if (parse_version(candidate, parts) &&
                    (!found || compare_versions(candidate, best) > 0)) {
                    memcpy(best, candidate, version_length + 1);
                    found = true;
                }
            }
        }
        cursor = end + 8;
    }
    if (found) snprintf(out, capacity, "%s", best);
    return found;
}

static bool is_scoop_path(const char *executable) {
    char normalized[BONGO_CAT_PATH_CAP];
    size_t length = strlen(executable);
    if (length >= sizeof(normalized)) return false;
    for (size_t i = 0; i <= length; ++i) {
        char value = executable[i];
        if (value == '/') value = '\\';
        normalized[i] = (char)tolower((unsigned char)value);
    }
    return strstr(normalized, "\\apps\\bongocat-c\\current") != NULL ||
        strstr(normalized, "\\persist\\bongocat-c\\data") != NULL;
}

static int SDLCALL update_worker(void *userdata) {
    BongoCatUpdate *job = userdata;
    int result = UPDATE_FAILED;
    size_t feed_length = 0;
    BongoCatError error = {0};
    char *feed = bongo_cat_windows_http_get(
        "https://github.com/iceblyte/portable-releases/releases.atom",
        2 * 1024 * 1024, &feed_length, &error);
    if (feed) {
        char latest[32];
        if (latest_atom_version(feed, latest, sizeof(latest))) {
            if (compare_versions(latest, BONGO_CAT_VERSION) <= 0) {
                snprintf(job->version, sizeof(job->version), "%s", BONGO_CAT_VERSION);
                result = UPDATE_UP_TO_DATE;
            } else {
                snprintf(job->version, sizeof(job->version), "%s", latest);
                if (is_scoop_path(job->executable)) result = UPDATE_SCOOP_AVAILABLE;
                else if (bongo_cat_windows_prepare_update(job->data_root, latest,
                        job->helper, sizeof(job->helper))) result = UPDATE_READY;
            }
        }
        free(feed);
    }
    SDL_SetAtomicInt(&job->state, result);
    return 0;
}
#endif

bool bongo_cat_update_check_async(BongoCatApp *app) {
    if (!app || !app->data_root[0]) return false;
    if (!app->update) {
        app->update = calloc(1, sizeof(*app->update));
        if (!app->update) return false;
        SDL_SetAtomicInt(&app->update->state, UPDATE_IDLE);
    }
    BongoCatUpdate *job = app->update;
    if (SDL_GetAtomicInt(&job->state) == UPDATE_WORKING) return false;
    if (job->thread) {
        SDL_WaitThread(job->thread, NULL);
        job->thread = NULL;
    }
    job->reported = false;
    job->version[0] = '\0';
    job->helper[0] = '\0';
    snprintf(job->data_root, sizeof(job->data_root), "%s", app->data_root);
    job->executable[0] = '\0';
#ifdef _WIN32
    wchar_t wide[BONGO_CAT_PATH_CAP];
    DWORD length = GetModuleFileNameW(NULL, wide, BONGO_CAT_PATH_CAP);
    if (length && length < BONGO_CAT_PATH_CAP)
        bongo_cat_windows_utf8(wide, job->executable, sizeof(job->executable));
    SDL_SetAtomicInt(&job->state, UPDATE_WORKING);
    job->thread = SDL_CreateThread(update_worker, "bongo-cat-update", job);
    if (!job->thread) {
        SDL_SetAtomicInt(&job->state, UPDATE_IDLE);
        return false;
    }
#else
    snprintf(job->version, sizeof(job->version), "%s", BONGO_CAT_VERSION);
    SDL_SetAtomicInt(&job->state, UPDATE_UP_TO_DATE);
#endif
    return true;
}

static void show_notice(BongoCatApp *app, const char *message, bool error) {
    if (app && app->preferences)
        bongo_cat_preferences_notice_show(app, message, error);
}

void bongo_cat_update_poll(BongoCatApp *app) {
    if (!app || !app->update || app->update->reported) return;
    BongoCatUpdate *job = app->update;
    int state = SDL_GetAtomicInt(&job->state);
    if (state == UPDATE_IDLE || state == UPDATE_WORKING) return;
    job->reported = true;
    char message[384];
    const char *tr = bongo_cat_i18n_get(app->i18n,
        "native.support.updateFailed", "Could not check for updates.");
    if (state == UPDATE_UP_TO_DATE) {
        const char *latest = bongo_cat_i18n_get(app->i18n,
            "native.support.latest", "Already up to date");
        snprintf(message, sizeof(message), "%s v%s", latest,
            job->version[0] ? job->version : BONGO_CAT_VERSION);
        show_notice(app, message, false);
    } else if (state == UPDATE_SCOOP_AVAILABLE) {
        const char *template = bongo_cat_i18n_get(app->i18n,
            "native.support.updateAvailableScoop",
            "New version v%s is available. Run: scoop update bongocat-c");
        snprintf(message, sizeof(message), template, job->version);
        show_notice(app, message, false);
    } else if (state == UPDATE_READY) {
        bool started = false;
#ifdef _WIN32
        BongoCatError error = {0};
        started = bongo_cat_windows_spawn_helper(job->helper, job->executable,
            (unsigned long)GetCurrentProcessId(), &error);
#endif
        if (started) {
            const char *template = bongo_cat_i18n_get(app->i18n,
                "native.support.updateReady",
                "Update v%s is ready. Restarting to finish installing…");
            snprintf(message, sizeof(message), template, job->version);
            show_notice(app, message, false);
            app->running = false;
        } else {
            show_notice(app, tr, true);
        }
    } else {
        show_notice(app, tr, true);
    }
}

void bongo_cat_update_shutdown(BongoCatApp *app) {
    if (!app || !app->update) return;
    if (app->update->thread) SDL_WaitThread(app->update->thread, NULL);
    free(app->update);
    app->update = NULL;
}

bool bongo_cat_update_apply_mode(int argc, char **argv, int *exit_code) {
#ifdef _WIN32
    return bongo_cat_windows_apply_mode(argc, argv, exit_code);
#else
    (void)argc; (void)argv; (void)exit_code;
    return false;
#endif
}
