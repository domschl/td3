#ifndef TD3_CMD_H
#define TD3_CMD_H

#include "core/td3_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TD3_CMD_MAX_ENTRIES 128u

typedef enum td3_cmd_when {
    TD3_WHEN_ALWAYS          = 0u,
    TD3_WHEN_CLOUD_MODE      = 1u << 0,
    TD3_WHEN_HAS_FOCUSED_DOC = 1u << 1,
    TD3_WHEN_EDIT_MODE       = 1u << 2,
    TD3_WHEN_SIDEBAR_OPEN    = 1u << 3
} td3_cmd_when;

typedef enum td3_cmd_action {
    TD3_ACT_NONE = 0,
    TD3_ACT_NEW_NOTE,
    TD3_ACT_NEW_FOLDER,
    TD3_ACT_RENAME_NOTE,
    TD3_ACT_MOVE_NOTE,
    TD3_ACT_DELETE_NOTE,
    TD3_ACT_RELOAD_NOTE,
    TD3_ACT_FONT_INC,
    TD3_ACT_FONT_DEC,
    TD3_ACT_FONT_RESET,
    TD3_ACT_TOGGLE_SIDEBAR,
    TD3_ACT_TOGGLE_CAPTIONS,
    TD3_ACT_GLOBAL_RELAYOUT,
    TD3_ACT_RELOAD_CONFIG,
    TD3_ACT_OPEN_CONFIG,
    TD3_ACT_EDIT_CONFIG,
    TD3_ACT_SHOW_HELP,
    TD3_ACT_SHOW_SETTINGS,
    TD3_ACT_CYCLE_CODE_VIS,
    TD3_ACT_RUN_CODE_BLOCK,
    TD3_ACT_CORPUS_ADD,
    TD3_ACT_CORPUS_TOGGLE,
    TD3_ACT_CORPUS_REMOVE,
    TD3_ACT_SHOW_HISTORY,
    TD3_ACT_HIST_BACK,
    TD3_ACT_HIST_FORWARD,
    TD3_ACT_HIST_CLEAR,
    TD3_ACT_EXTERNAL
} td3_cmd_action;

typedef struct td3_cmd_entry {
    char id[64];
    char category[32];
    char title[128];
    char shortcut[32];
    uint32_t when_mask;
    td3_cmd_action action;
    int ext_index;
} td3_cmd_entry;

typedef struct td3_cmd_registry {
    td3_cmd_entry entries[TD3_CMD_MAX_ENTRIES];
    size_t count;
} td3_cmd_registry;

/* Shared case-insensitive fuzzy/substring scorer.
   Returns > 0 on match (higher = better), 0 on no match.
   Empty query matches everything with score 1. */
int td3_fuzzy_match(const char *query, const char *candidate);

void td3_cmd_registry_init(td3_cmd_registry *reg);
bool td3_cmd_registry_add(td3_cmd_registry *reg, const td3_cmd_entry *entry);
void td3_cmd_registry_register_builtins(td3_cmd_registry *reg);
size_t td3_cmd_registry_filter(
    const td3_cmd_registry *reg,
    const char *query,
    uint32_t active_when,
    size_t *out_indices,
    size_t max_out
);

/* Detect an open [[wikilink prefix before cursor on the current line. */
bool td3_wikilink_ac_extract(
    const char *text,
    size_t len,
    size_t cursor,
    size_t *out_open_pos,
    const char **out_prefix,
    size_t *out_prefix_len,
    bool *out_has_closing
);

/* Dynamically generated Markdown documentation overlays (caller frees with td3_free()). */
char *td3_generate_help_markdown(
    const td3_cmd_registry *reg,
    const td3_config *cfg,
    size_t *out_len
);
char *td3_generate_settings_markdown(
    const td3_config *cfg,
    size_t *out_len
);

#endif /* TD3_CMD_H */
