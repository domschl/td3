#ifndef TD3_EDITOR_H
#define TD3_EDITOR_H

#include "core/td3_mem.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TD3_EDIT_MAX_UNDO 128u

typedef struct td3_edit_op {
    size_t pos;
    char *removed;
    size_t removed_len;
    char *inserted;
    size_t inserted_len;
    size_t prev_cursor;
    size_t prev_anchor;
    size_t next_cursor;
    size_t next_anchor;
} td3_edit_op;

typedef struct td3_editor {
    char *text;
    size_t len;
    size_t cap;

    size_t cursor;
    size_t anchor;

    char path[1024];
    int64_t doc_idx;
    bool loaded;
    bool dirty;
    uint64_t revision;

    td3_edit_op undo_stack[TD3_EDIT_MAX_UNDO];
    size_t undo_count;
    td3_edit_op redo_stack[TD3_EDIT_MAX_UNDO];
    size_t redo_count;

    char *clip;
    size_t clip_len;
} td3_editor;

void td3_editor_init(td3_editor *ed);
void td3_editor_destroy(td3_editor *ed);

void td3_editor_load(
    td3_editor *ed,
    const char *path,
    int64_t doc_idx,
    const char *text,
    size_t len
);

size_t td3_editor_clamp_utf8(const td3_editor *ed, size_t pos);
void td3_editor_set_cursor(td3_editor *ed, size_t byte_pos, bool extend_sel);

bool td3_editor_has_selection(const td3_editor *ed);
void td3_editor_selection_range(const td3_editor *ed, size_t *out_start, size_t *out_end);
void td3_editor_select_all(td3_editor *ed);

bool td3_editor_insert(td3_editor *ed, const char *utf8, size_t len);
bool td3_editor_backspace(td3_editor *ed);
bool td3_editor_delete(td3_editor *ed);

void td3_editor_move_left(td3_editor *ed, bool extend_sel);
void td3_editor_move_right(td3_editor *ed, bool extend_sel);
void td3_editor_move_up(td3_editor *ed, bool extend_sel);
void td3_editor_move_down(td3_editor *ed, bool extend_sel);
void td3_editor_move_home(td3_editor *ed, bool extend_sel);
void td3_editor_move_end(td3_editor *ed, bool extend_sel);

bool td3_editor_undo(td3_editor *ed);
bool td3_editor_redo(td3_editor *ed);

bool td3_editor_copy(td3_editor *ed);
bool td3_editor_cut(td3_editor *ed);
bool td3_editor_paste(td3_editor *ed);

bool td3_editor_save_atomic(td3_editor *ed);

/* Apply wikilink autocomplete replacement as a single undoable edit */
size_t td3_wikilink_ac_apply(
    td3_editor *ed,
    size_t open_pos,
    bool has_closing,
    const char *target_title
);

/* New-document template helpers */
void td3_generate_uuid_v4(char out[37]);
void td3_format_timestamp_iso8601(char out[40]);
char *td3_render_doc_template_ex(
    const char *template_path,
    const char *rel_dir,
    const char *title,
    bool filename_is_h1,
    size_t *out_len
);
char *td3_render_doc_template(
    const char *template_path,
    const char *rel_dir,
    const char *title,
    size_t *out_len
);

#endif /* TD3_EDITOR_H */
