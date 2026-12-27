#ifndef TD3_MATH_PARSE_H
#define TD3_MATH_PARSE_H

#include "core/td3_mem.h"

#include <stddef.h>
#include <stdint.h>

typedef enum td3_math_kind {
    TD3_MATH_ROW = 0,
    TD3_MATH_SYMBOL,
    TD3_MATH_FRAC,
    TD3_MATH_SQRT,
    TD3_MATH_SCRIPT,
    TD3_MATH_BIGOP,
    TD3_MATH_DELIM,
    TD3_MATH_ACCENT,
    TD3_MATH_MATRIX
} td3_math_kind;

typedef struct td3_math_node td3_math_node;

struct td3_math_node {
    td3_math_kind kind;
    td3_math_node *next; /* sibling pointer inside ROW */

    /* UTF-8 text for SYMBOL, BIGOP, ACCENT, or delimiter */
    const char *text;
    size_t text_len;

    /* For DELIM / MATRIX */
    const char *open_delim;
    const char *close_delim;

    /* Structural children */
    td3_math_node *first_child; /* ROW */
    td3_math_node *base;        /* SCRIPT, FRAC(num), SQRT(body), DELIM(body), ACCENT(body) */
    td3_math_node *arg2;        /* FRAC(den), SQRT(optional degree index) */
    td3_math_node *sub;         /* SCRIPT, BIGOP */
    td3_math_node *sup;         /* SCRIPT, BIGOP */

    /* MATRIX cells (row-major: rows * cols) */
    size_t rows;
    size_t cols;
    td3_math_node **cells;
};

td3_math_node *td3_math_parse(const char *src, size_t len, td3_arena *arena);

#endif /* TD3_MATH_PARSE_H */
