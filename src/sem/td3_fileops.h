#ifndef TD3_FILEOPS_H
#define TD3_FILEOPS_H

#include "sem/td3_corpus.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TD3_FILEOPS_MAX_UPDATED 256u

typedef struct td3_rename_result {
    bool ok;
    size_t docs_updated;
    size_t links_updated;
    int64_t updated_docs[TD3_FILEOPS_MAX_UPDATED];
    size_t updated_doc_count;
    char error[128];
} td3_rename_result;

bool td3_write_file_atomic(const char *path, const char *data, size_t len);

/* Rewrite explicit TD3_INL_WIKILINK nodes in raw Markdown `src` whose target resolves to
   `target_doc_idx` via `corpus` (or matches `old_title` CI when `corpus == NULL`).
   Preserves #section fragments, |alias labels, and [[<uuid>]] links verbatim.
   Never touches code fences, inline code, math, frontmatter, or plain prose.
   Returns newly td3_alloc()'d buffer if `*out_rewrites > 0`, else NULL. */
char *td3_rewrite_explicit_wikilinks(
    const td3_corpus *corpus,
    int64_t target_doc_idx,
    const char *old_title,
    const char *new_title,
    const char *src,
    size_t src_len,
    size_t *out_len,
    size_t *out_rewrites
);

/* Updates `context:` in YAML frontmatter to `new_rel_dir` while preserving all other
   frontmatter lines and document body verbatim.
   Returns newly td3_alloc()'d buffer if changed, else NULL. */
char *td3_frontmatter_update_context(
    const char *src,
    size_t src_len,
    const char *new_rel_dir,
    size_t *out_len
);

/* Moves `abs_path` into XDG Trash ($XDG_DATA_HOME/Trash or ~/.local/share/Trash, or
   `trash_root_override` if non-NULL) with a matching .trashinfo metadata file. */
bool td3_trash_file(const char *abs_path, const char *trash_root_override);

bool td3_fileops_rename(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *new_name,
    bool rewrite_wikilinks,
    td3_rename_result *out_res
);

bool td3_fileops_move(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *new_rel_dir,
    char *err_buf,
    size_t err_cap
);

bool td3_fileops_delete(
    td3_corpus *corpus,
    int64_t doc_idx,
    const char *trash_root_override,
    char *err_buf,
    size_t err_cap
);

#endif /* TD3_FILEOPS_H */
