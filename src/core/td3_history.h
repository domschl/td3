#ifndef TD3_HISTORY_H
#define TD3_HISTORY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TD3_HISTORY_MAX_ENTRIES 200u
#define TD3_HISTORY_PATH_CAP    1024u

typedef struct td3_history_entry {
    int64_t timestamp;
    char path[TD3_HISTORY_PATH_CAP];
} td3_history_entry;

typedef struct td3_history {
    char file_path[TD3_HISTORY_PATH_CAP];
    td3_history_entry mru[TD3_HISTORY_MAX_ENTRIES];
    size_t mru_count;
    char trail[TD3_HISTORY_MAX_ENTRIES][TD3_HISTORY_PATH_CAP];
    size_t trail_count;
    size_t trail_pos; /* index of current entry; == trail_count when unpositioned */
    bool dirty;
} td3_history;

void td3_history_init(td3_history *h);
bool td3_history_default_path(char *out, size_t out_cap);

bool td3_history_load(td3_history *h, const char *path);
bool td3_history_save(td3_history *h, const char *path);

void td3_history_visit(td3_history *h, const char *abs_path, int64_t now_ts);
const char *td3_history_back(td3_history *h);
const char *td3_history_forward(td3_history *h);

void td3_history_rename(td3_history *h, const char *old_path, const char *new_path);
void td3_history_remove(td3_history *h, const char *path);
void td3_history_clear(td3_history *h);

void td3_history_format_age(int64_t entry_ts, int64_t now_ts, char *out, size_t out_cap);

#endif /* TD3_HISTORY_H */
