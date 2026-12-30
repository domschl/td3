#ifndef TD3_PARSE_H
#define TD3_PARSE_H

#include "core/td3_mem.h"
#include "doc/td3_math_parse.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum td3_inline_kind {
    TD3_INL_TEXT = 0,
    TD3_INL_STRONG,
    TD3_INL_EM,
    TD3_INL_STRIKE,
    TD3_INL_CODE,
    TD3_INL_MATH,
    TD3_INL_LINK,
    TD3_INL_WIKILINK,
    TD3_INL_IMAGE
} td3_inline_kind;

typedef struct td3_inline td3_inline;

struct td3_inline {
    td3_inline_kind kind;
    td3_inline *next;
    td3_inline *first_child; /* STRONG, EM, STRIKE, LINK */

    uint32_t byte_start;
    uint32_t byte_end;
    uint32_t content_start;
    uint32_t content_end;

    const char *text;        /* TEXT, CODE, WIKILINK label */
    size_t text_len;
    const char *target;      /* LINK url, WIKILINK target */
    size_t target_len;
    td3_math_node *math;     /* MATH */
};

typedef enum td3_block_kind {
    TD3_BLK_HEADING = 0,
    TD3_BLK_PARAGRAPH,
    TD3_BLK_CODE_FENCE,
    TD3_BLK_MATH_DISPLAY,
    TD3_BLK_BLOCKQUOTE,
    TD3_BLK_LIST,
    TD3_BLK_LIST_ITEM,
    TD3_BLK_TABLE,
    TD3_BLK_HR
} td3_block_kind;

typedef enum td3_align {
    TD3_ALIGN_LEFT = 0,
    TD3_ALIGN_CENTER,
    TD3_ALIGN_RIGHT
} td3_align;

typedef struct td3_table_cell {
    td3_inline *inlines;
    uint32_t byte_start;
    uint32_t byte_end;
} td3_table_cell;

typedef struct td3_block td3_block;

struct td3_block {
    td3_block_kind kind;
    td3_block *next;
    td3_block *first_child;  /* BLOCKQUOTE, LIST, LIST_ITEM */

    uint32_t byte_start;
    uint32_t byte_end;
    uint32_t content_start;
    uint32_t content_end;

    int heading_level;       /* 1..6 */
    bool list_ordered;
    int list_start;
    bool is_task;
    bool task_checked;
    bool is_exec_result;

    const char *info;        /* CODE_FENCE language */
    size_t info_len;
    const char *text;        /* CODE_FENCE body, raw math */
    size_t text_len;

    td3_inline *inlines;     /* HEADING, PARAGRAPH, LIST_ITEM */
    td3_math_node *math;     /* MATH_DISPLAY */

    /* TABLE */
    size_t table_rows;
    size_t table_cols;
    td3_align *table_aligns;
    td3_table_cell *table_cells; /* row 0 = header */
};

typedef struct td3_frontmatter {
    bool present;
    uint32_t byte_start;
    uint32_t byte_end;
    const char *uuid;
    const char *creation_date;
    const char *context;
    const char *title;
    const char **tags;
    size_t tag_count;
} td3_frontmatter;

typedef struct td3_doc {
    const char *src;
    size_t src_len;
    td3_frontmatter frontmatter;
    td3_block *first_block;
} td3_doc;

td3_doc *td3_parse_document(const char *src, size_t len, td3_arena *arena);

#endif /* TD3_PARSE_H */
