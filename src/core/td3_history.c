#include "core/td3_history.h"

#include "core/td3_log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void copy_path(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void mkdir_p_hist(const char *path) {
    if (!path || !path[0]) return;
    char tmp[TD3_HISTORY_PATH_CAP];
    size_t len = strlen(path);
    if (len >= sizeof(tmp)) return;
    memcpy(tmp, path, len + 1u);
    for (char *p = tmp + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

void td3_history_init(td3_history *h) {
    if (!h) return;
    memset(h, 0, sizeof(*h));
}

bool td3_history_default_path(char *out, size_t out_cap) {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && xdg[0]) {
        int n = snprintf(out, out_cap, "%s/td3/history.tsv", xdg);
        return n > 0 && (size_t)n < out_cap;
    }
    const char *home = getenv("HOME");
    if (home && home[0]) {
        int n = snprintf(out, out_cap, "%s/.local/share/td3/history.tsv", home);
        return n > 0 && (size_t)n < out_cap;
    }
    return false;
}

bool td3_history_load(td3_history *h, const char *path) {
    if (!h || !path || !path[0]) return false;
    td3_history_init(h);
    copy_path(h->file_path, sizeof(h->file_path), path);

    FILE *f = fopen(path, "rb");
    if (!f) {
        if (errno != ENOENT) td3_log_errno("history", "open", path);
        return false;
    }

    char line[TD3_HISTORY_PATH_CAP + 64u];
    while (fgets(line, sizeof(line), f) && h->mru_count < TD3_HISTORY_MAX_ENTRIES) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1u] == '\n' || line[len - 1u] == '\r')) {
            line[--len] = '\0';
        }
        char *tab = strchr(line, '\t');
        if (!tab || !tab[1]) continue;
        *tab = '\0';
        char *endp = NULL;
        long long ts = strtoll(line, &endp, 10);
        if (endp == line || ts < 0) continue;
        const char *pstr = tab + 1;

        bool dup = false;
        for (size_t i = 0; i < h->mru_count; ++i) {
            if (strcmp(h->mru[i].path, pstr) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) continue;
        h->mru[h->mru_count].timestamp = (int64_t)ts;
        copy_path(h->mru[h->mru_count].path, sizeof(h->mru[h->mru_count].path), pstr);
        h->mru_count++;
    }
    fclose(f);

    /* Seed session back-trail chronologically with up to 32 most recent entries */
    size_t seed = h->mru_count < 32u ? h->mru_count : 32u;
    for (size_t i = 0; i < seed; ++i) {
        size_t src_idx = seed - 1u - i;
        copy_path(h->trail[h->trail_count], sizeof(h->trail[h->trail_count]), h->mru[src_idx].path);
        h->trail_count++;
    }
    h->trail_pos = h->trail_count;
    h->dirty = false;
    return true;
}

bool td3_history_save(td3_history *h, const char *path) {
    if (!h) return false;
    const char *target = (path && path[0]) ? path : h->file_path;
    if (!target || !target[0]) return false;
    if (path && path[0] && path != h->file_path) {
        copy_path(h->file_path, sizeof(h->file_path), path);
    }

    const char *sl = strrchr(target, '/');
    if (sl && sl > target) {
        char parent[TD3_HISTORY_PATH_CAP];
        size_t plen = (size_t)(sl - target);
        if (plen < sizeof(parent)) {
            memcpy(parent, target, plen);
            parent[plen] = '\0';
            mkdir_p_hist(parent);
        }
    }

    char tmp_path[TD3_HISTORY_PATH_CAP + 40u];
    int wn = snprintf(tmp_path, sizeof(tmp_path), "%s.td3tmp.%ld", target, (long)getpid());
    if (wn <= 0 || (size_t)wn >= sizeof(tmp_path)) return false;

    FILE *f = fopen(tmp_path, "wb");
    if (!f) {
        td3_log_errno("history", "open temp", tmp_path);
        return false;
    }

    for (size_t i = 0; i < h->mru_count; ++i) {
        if (!h->mru[i].path[0]) continue;
        fprintf(f, "%lld\t%s\n", (long long)h->mru[i].timestamp, h->mru[i].path);
    }

    bool ok = (ferror(f) == 0);
    if (ok && fflush(f) != 0) {
        td3_log_errno("history", "fflush", tmp_path);
        ok = false;
    }
    if (ok && fsync(fileno(f)) != 0) {
        td3_log_errno("history", "fsync", tmp_path);
        ok = false;
    }
    if (fclose(f) != 0) {
        td3_log_errno("history", "fclose", tmp_path);
        ok = false;
    }
    if (ok) {
        if (rename(tmp_path, target) != 0) {
            td3_log_errno("history", "rename", target);
            remove(tmp_path);
            ok = false;
        } else {
            h->dirty = false;
        }
    } else {
        remove(tmp_path);
    }
    return ok;
}

void td3_history_visit(td3_history *h, const char *abs_path, int64_t now_ts) {
    if (!h || !abs_path || !abs_path[0]) return;
    if (now_ts <= 0) now_ts = (int64_t)time(NULL);

    /* Update MRU (move existing to front or insert at front) */
    size_t existing = h->mru_count;
    for (size_t i = 0; i < h->mru_count; ++i) {
        if (strcmp(h->mru[i].path, abs_path) == 0) {
            existing = i;
            break;
        }
    }
    if (existing < h->mru_count) {
        if (existing > 0) {
            memmove(&h->mru[1], &h->mru[0], existing * sizeof(h->mru[0]));
        }
    } else {
        size_t shift_n = (h->mru_count < TD3_HISTORY_MAX_ENTRIES) ? h->mru_count : (TD3_HISTORY_MAX_ENTRIES - 1u);
        if (shift_n > 0) {
            memmove(&h->mru[1], &h->mru[0], shift_n * sizeof(h->mru[0]));
        }
        if (h->mru_count < TD3_HISTORY_MAX_ENTRIES) h->mru_count++;
    }
    h->mru[0].timestamp = now_ts;
    copy_path(h->mru[0].path, sizeof(h->mru[0].path), abs_path);

    /* Update session Back/Forward trail */
    if (h->trail_pos < h->trail_count) {
        if (strcmp(h->trail[h->trail_pos], abs_path) == 0) {
            h->dirty = true;
            return;
        }
        h->trail_count = h->trail_pos + 1u;
    } else if (h->trail_count > 0 && strcmp(h->trail[h->trail_count - 1u], abs_path) == 0) {
        h->trail_pos = h->trail_count - 1u;
        h->dirty = true;
        return;
    }

    if (h->trail_count >= TD3_HISTORY_MAX_ENTRIES) {
        memmove(&h->trail[0], &h->trail[1], (TD3_HISTORY_MAX_ENTRIES - 1u) * sizeof(h->trail[0]));
        h->trail_count = TD3_HISTORY_MAX_ENTRIES - 1u;
    }
    copy_path(h->trail[h->trail_count], sizeof(h->trail[h->trail_count]), abs_path);
    h->trail_pos = h->trail_count;
    h->trail_count++;
    h->dirty = true;
}

const char *td3_history_back(td3_history *h) {
    if (!h || h->trail_count == 0 || h->trail_pos == 0) return NULL;
    h->trail_pos--;
    return h->trail[h->trail_pos];
}

const char *td3_history_forward(td3_history *h) {
    if (!h || h->trail_count == 0 || h->trail_pos + 1u >= h->trail_count) return NULL;
    h->trail_pos++;
    return h->trail[h->trail_pos];
}

void td3_history_rename(td3_history *h, const char *old_path, const char *new_path) {
    if (!h || !old_path || !new_path || !old_path[0] || !new_path[0]) return;
    bool changed = false;
    for (size_t i = 0; i < h->mru_count; ++i) {
        if (strcmp(h->mru[i].path, old_path) == 0) {
            copy_path(h->mru[i].path, sizeof(h->mru[i].path), new_path);
            changed = true;
        }
    }
    for (size_t i = 0; i < h->trail_count; ++i) {
        if (strcmp(h->trail[i], old_path) == 0) {
            copy_path(h->trail[i], sizeof(h->trail[i]), new_path);
            changed = true;
        }
    }
    if (changed) h->dirty = true;
}

void td3_history_remove(td3_history *h, const char *path) {
    if (!h || !path || !path[0]) return;
    bool changed = false;
    size_t w = 0;
    for (size_t i = 0; i < h->mru_count; ++i) {
        if (strcmp(h->mru[i].path, path) == 0) {
            changed = true;
            continue;
        }
        if (w != i) h->mru[w] = h->mru[i];
        w++;
    }
    h->mru_count = w;

    size_t tw = 0;
    size_t new_pos = h->trail_pos;
    for (size_t i = 0; i < h->trail_count; ++i) {
        if (strcmp(h->trail[i], path) == 0) {
            if (i < h->trail_pos && new_pos > 0) new_pos--;
            changed = true;
            continue;
        }
        if (tw != i) copy_path(h->trail[tw], sizeof(h->trail[tw]), h->trail[i]);
        tw++;
    }
    h->trail_count = tw;
    if (new_pos > h->trail_count) new_pos = h->trail_count;
    h->trail_pos = new_pos;
    if (changed) h->dirty = true;
}

void td3_history_clear(td3_history *h) {
    if (!h) return;
    h->mru_count = 0;
    h->trail_count = 0;
    h->trail_pos = 0;
    h->dirty = true;
}

void td3_history_format_age(int64_t entry_ts, int64_t now_ts, char *out, size_t out_cap) {
    if (!out || out_cap == 0) return;
    if (entry_ts <= 0 || now_ts <= 0 || entry_ts > now_ts) {
        snprintf(out, out_cap, "just now");
        return;
    }
    int64_t diff = now_ts - entry_ts;
    if (diff < 60) {
        snprintf(out, out_cap, "just now");
    } else if (diff < 3600) {
        snprintf(out, out_cap, "%lldm ago", (long long)(diff / 60));
    } else if (diff < 86400) {
        snprintf(out, out_cap, "%lldh ago", (long long)(diff / 3600));
    } else if (diff < 7 * 86400) {
        snprintf(out, out_cap, "%lldd ago", (long long)(diff / 86400));
    } else {
        time_t t = (time_t)entry_ts;
        struct tm lt;
        localtime_r(&t, &lt);
        strftime(out, out_cap, "%Y-%m-%d", &lt);
    }
}
