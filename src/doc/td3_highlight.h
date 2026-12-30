#ifndef TD3_HIGHLIGHT_H
#define TD3_HIGHLIGHT_H

#include <stddef.h>
#include <stdint.h>

typedef enum td3_hl_lang {
    TD3_HL_NONE = 0,
    TD3_HL_C,
    TD3_HL_PYTHON,
    TD3_HL_RUST,
    TD3_HL_BASH,
    TD3_HL_TOML,
    TD3_HL_YAML,
    TD3_HL_JSON,
    TD3_HL_SQL,
    TD3_HL_MAXIMA,
    TD3_HL_JS,
    TD3_HL_MARKDOWN
} td3_hl_lang;

typedef enum td3_hl_tok {
    TD3_TOK_PLAIN = 0,
    TD3_TOK_COMMENT,
    TD3_TOK_STRING,
    TD3_TOK_NUMBER,
    TD3_TOK_KEYWORD,
    TD3_TOK_TYPE,
    TD3_TOK_PUNCT
} td3_hl_tok;

typedef struct td3_hl_state {
    int in_block_comment;
    int in_triple_quote; /* 0=none, 1=''', 2=""" */
} td3_hl_state;

typedef struct td3_hl_span {
    uint32_t start;
    uint32_t end;
    td3_hl_tok kind;
} td3_hl_span;

td3_hl_lang td3_hl_detect_lang(const char *info, size_t info_len);

size_t td3_hl_scan_line(
    td3_hl_lang lang,
    const char *line,
    size_t len,
    td3_hl_state *state,
    td3_hl_span *out_spans,
    size_t max_spans
);

#endif /* TD3_HIGHLIGHT_H */
