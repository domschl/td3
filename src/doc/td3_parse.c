#include "doc/td3_parse.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static char *arena_strndup(td3_arena *arena, const char *s, size_t len) {
    char *out = (char *)td3_arena_alloc(arena, len + 1u, 1u);
    if (len > 0) memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

static const char *trim_range(const char *s, size_t *io_len) {
    size_t len = *io_len;
    size_t start = 0;
    while (start < len && isspace((unsigned char)s[start])) start++;
    while (len > start && isspace((unsigned char)s[len - 1u])) len--;
    *io_len = len - start;
    return s + start;
}

static const char *strip_quotes(td3_arena *arena, const char *s, size_t len) {
    s = trim_range(s, &len);
    if (len >= 2u && ((s[0] == '"' && s[len - 1u] == '"') || (s[0] == '\'' && s[len - 1u] == '\''))) {
        s++;
        len -= 2u;
    }
    return arena_strndup(arena, s, len);
}

static size_t find_line_end(const char *src, size_t len, size_t pos) {
    while (pos < len && src[pos] != '\n') pos++;
    return pos;
}

static size_t next_line(const char *src, size_t len, size_t line_end) {
    if (line_end < len && src[line_end] == '\n') return line_end + 1u;
    return line_end;
}

static size_t strip_cr(const char *src, size_t start, size_t end) {
    if (end > start && src[end - 1u] == '\r') return end - 1u;
    return end;
}

static bool is_blank_line(const char *s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (!isspace((unsigned char)s[i])) return false;
    }
    return true;
}

static bool is_hr_line(const char *s, size_t len) {
    size_t i = 0;
    while (i < len && s[i] == ' ') i++;
    if (i >= len) return false;
    char ch = s[i];
    if (ch != '-' && ch != '*' && ch != '_') return false;
    size_t count = 0;
    for (; i < len; ++i) {
        if (s[i] == ch) count++;
        else if (s[i] != ' ' && s[i] != '\t') return false;
    }
    return count >= 3u;
}

static bool is_fence_open(const char *s, size_t len, char *out_ch, size_t *out_count, size_t *out_info_off) {
    size_t i = 0;
    while (i < len && i < 3u && s[i] == ' ') i++;
    if (i >= len || (s[i] != '`' && s[i] != '~')) return false;
    char ch = s[i];
    size_t cnt = 0;
    while (i < len && s[i] == ch) {
        cnt++;
        i++;
    }
    if (cnt < 3u) return false;
    if (out_ch) *out_ch = ch;
    if (out_count) *out_count = cnt;
    if (out_info_off) *out_info_off = i;
    return true;
}

static bool is_fence_close(const char *s, size_t len, char ch, size_t min_count) {
    size_t i = 0;
    while (i < len && i < 3u && s[i] == ' ') i++;
    size_t cnt = 0;
    while (i < len && s[i] == ch) {
        cnt++;
        i++;
    }
    if (cnt < min_count) return false;
    for (; i < len; ++i) {
        if (s[i] != ' ' && s[i] != '\t') return false;
    }
    return true;
}

static bool is_heading_line(const char *s, size_t len, int *out_level, size_t *out_content_off) {
    size_t i = 0;
    while (i < len && i < 3u && s[i] == ' ') i++;
    int lvl = 0;
    while (i < len && s[i] == '#' && lvl < 6) {
        lvl++;
        i++;
    }
    if (lvl == 0) return false;
    if (i < len && s[i] != ' ' && s[i] != '\t') return false;
    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
    *out_level = lvl;
    *out_content_off = i;
    return true;
}

static bool is_list_item_line(
    const char *s,
    size_t len,
    bool *out_ordered,
    int *out_start,
    size_t *out_content_off,
    bool *out_is_task,
    bool *out_task_checked
) {
    size_t i = 0;
    while (i < len && i < 3u && s[i] == ' ') i++;
    if (i >= len) return false;

    bool ordered = false;
    int start_num = 1;
    if (s[i] == '-' || s[i] == '*' || s[i] == '+') {
        if (i + 1u >= len || (s[i + 1u] != ' ' && s[i + 1u] != '\t')) return false;
        i += 2u;
    } else if (isdigit((unsigned char)s[i])) {
        ordered = true;
        start_num = 0;
        size_t digits = 0;
        while (i < len && isdigit((unsigned char)s[i]) && digits < 9u) {
            start_num = start_num * 10 + (s[i] - '0');
            i++;
            digits++;
        }
        if (i >= len || (s[i] != '.' && s[i] != ')')) return false;
        i++;
        if (i >= len || (s[i] != ' ' && s[i] != '\t')) return false;
        i++;
    } else {
        return false;
    }

    while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;

    bool is_task = false;
    bool checked = false;
    if (i + 3u <= len && s[i] == '[' &&
        (s[i + 1u] == ' ' || s[i + 1u] == 'x' || s[i + 1u] == 'X') &&
        s[i + 2u] == ']') {
        if (i + 3u == len || s[i + 3u] == ' ' || s[i + 3u] == '\t') {
            is_task = true;
            checked = (s[i + 1u] == 'x' || s[i + 1u] == 'X');
            i += 3u;
            while (i < len && (s[i] == ' ' || s[i] == '\t')) i++;
        }
    }

    *out_ordered = ordered;
    *out_start = start_num;
    *out_content_off = i;
    *out_is_task = is_task;
    *out_task_checked = checked;
    return true;
}

static bool is_table_delim_line(const char *s, size_t len, td3_align **out_aligns, size_t *out_cols, td3_arena *arena) {
    if (memchr(s, '|', len) == NULL && memchr(s, '-', len) == NULL) return false;
    size_t i = 0;
    while (i < len && isspace((unsigned char)s[i])) i++;
    if (i < len && s[i] == '|') i++;

    size_t cap = 16u;
    size_t cols = 0;
    td3_align *aligns = (td3_align *)td3_arena_alloc(arena, cap * sizeof(*aligns), _Alignof(td3_align));

    while (i < len) {
        size_t seg_start = i;
        while (i < len && s[i] != '|') i++;
        size_t seg_len = i - seg_start;
        const char *seg = trim_range(s + seg_start, &seg_len);
        if (seg_len == 0 && i >= len) break;
        if (seg_len == 0) return false;

        bool left_col = false;
        bool right_col = false;
        size_t j = 0;
        if (seg[j] == ':') {
            left_col = true;
            j++;
        }
        size_t dashes = 0;
        while (j < seg_len && seg[j] == '-') {
            dashes++;
            j++;
        }
        if (dashes < 1u) return false;
        if (j < seg_len && seg[j] == ':') {
            right_col = true;
            j++;
        }
        if (j != seg_len) return false;

        td3_align al = TD3_ALIGN_LEFT;
        if (left_col && right_col) al = TD3_ALIGN_CENTER;
        else if (right_col) al = TD3_ALIGN_RIGHT;

        if (cols == cap) {
            size_t ncap = cap * 2u;
            td3_align *na = (td3_align *)td3_arena_alloc(arena, ncap * sizeof(*na), _Alignof(td3_align));
            memcpy(na, aligns, cols * sizeof(*na));
            aligns = na;
            cap = ncap;
        }
        aligns[cols++] = al;
        if (i < len && s[i] == '|') i++;
    }

    if (cols == 0) return false;
    *out_aligns = aligns;
    *out_cols = cols;
    return true;
}

static size_t split_table_row(const char *s, size_t len, size_t base_off, td3_inline **out_cells, uint32_t *out_starts, uint32_t *out_ends, size_t expected_cols, td3_arena *arena);

static bool is_word_char(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

/* Inline parser */
static td3_inline *new_inline(td3_arena *arena, td3_inline_kind kind, uint32_t bs, uint32_t be, uint32_t cs, uint32_t ce) {
    td3_inline *n = (td3_inline *)td3_arena_alloc(arena, sizeof(*n), _Alignof(td3_inline));
    memset(n, 0, sizeof(*n));
    n->kind = kind;
    n->byte_start = bs;
    n->byte_end = be;
    n->content_start = cs;
    n->content_end = ce;
    return n;
}

static void append_inline(td3_inline **head, td3_inline **tail, td3_inline *node) {
    if (!*head) {
        *head = node;
    } else {
        (*tail)->next = node;
    }
    *tail = node;
}

#define TD3_PARSE_MAX_DEPTH 64u
static _Thread_local uint32_t g_parse_inline_depth = 0u;
static _Thread_local uint32_t g_parse_block_depth = 0u;

static td3_inline *parse_inlines(const char *src, size_t len, uint32_t base_off, td3_arena *arena) {
    if (g_parse_inline_depth >= TD3_PARSE_MAX_DEPTH) {
        if (len == 0) return NULL;
        td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off, base_off + (uint32_t)len, base_off, base_off + (uint32_t)len);
        t->text = arena_strndup(arena, src, len);
        t->text_len = len;
        return t;
    }
    g_parse_inline_depth++;
    td3_inline *head = NULL;
    td3_inline *tail = NULL;
    size_t i = 0;
    size_t plain_start = 0;

    while (i < len) {
        char c = src[i];

        /* Escaped char */
        if (c == '\\' && i + 1u < len) {
            if (i > plain_start) {
                td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                t->text_len = i - plain_start;
                append_inline(&head, &tail, t);
            }
            td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)i, base_off + (uint32_t)(i + 2u), base_off + (uint32_t)(i + 1u), base_off + (uint32_t)(i + 2u));
            t->text = arena_strndup(arena, src + i + 1u, 1u);
            t->text_len = 1u;
            append_inline(&head, &tail, t);
            i += 2u;
            plain_start = i;
            continue;
        }

        /* Inline code: `...` (highest precedence over $) */
        if (c == '`') {
            size_t end = i + 1u;
            while (end < len && src[end] != '`') end++;
            if (end < len && end > i + 1u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                td3_inline *code = new_inline(arena, TD3_INL_CODE, base_off + (uint32_t)i, base_off + (uint32_t)(end + 1u), base_off + (uint32_t)(i + 1u), base_off + (uint32_t)end);
                code->text = arena_strndup(arena, src + i + 1u, end - (i + 1u));
                code->text_len = end - (i + 1u);
                append_inline(&head, &tail, code);
                i = end + 1u;
                plain_start = i;
                continue;
            }
        }

        /* Inline math: $...$ (single $, not $$) */
        if (c == '$' && (i + 1u < len && src[i + 1u] != '$')) {
            size_t end = i + 1u;
            while (end < len) {
                if (src[end] == '\\' && end + 1u < len) {
                    end += 2u;
                    continue;
                }
                if (src[end] == '$') break;
                end++;
            }
            if (end < len && end > i + 1u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                td3_inline *m = new_inline(arena, TD3_INL_MATH, base_off + (uint32_t)i, base_off + (uint32_t)(end + 1u), base_off + (uint32_t)(i + 1u), base_off + (uint32_t)end);
                m->text = arena_strndup(arena, src + i + 1u, end - (i + 1u));
                m->text_len = end - (i + 1u);
                m->math = td3_math_parse(m->text, m->text_len, arena);
                append_inline(&head, &tail, m);
                i = end + 1u;
                plain_start = i;
                continue;
            }
        }

        /* Wikilink: [[target]] or [[target|label]] */
        if (c == '[' && i + 1u < len && src[i + 1u] == '[') {
            size_t end = i + 2u;
            while (end + 1u < len && !(src[end] == ']' && src[end + 1u] == ']')) end++;
            if (end + 1u < len && end > i + 2u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                const char *inner = src + i + 2u;
                size_t inner_len = end - (i + 2u);
                const char *pipe = (const char *)memchr(inner, '|', inner_len);
                td3_inline *wl = new_inline(arena, TD3_INL_WIKILINK, base_off + (uint32_t)i, base_off + (uint32_t)(end + 2u), base_off + (uint32_t)(i + 2u), base_off + (uint32_t)end);
                if (pipe) {
                    size_t tlen = (size_t)(pipe - inner);
                    size_t llen = inner_len - tlen - 1u;
                    wl->target = arena_strndup(arena, inner, tlen);
                    wl->target_len = tlen;
                    wl->text = arena_strndup(arena, pipe + 1u, llen);
                    wl->text_len = llen;
                } else {
                    wl->target = arena_strndup(arena, inner, inner_len);
                    wl->target_len = inner_len;
                    wl->text = wl->target;
                    wl->text_len = wl->target_len;
                }
                append_inline(&head, &tail, wl);
                i = end + 2u;
                plain_start = i;
                continue;
            }
        }

        /* Image: ![alt](path) */
        if (c == '!' && i + 1u < len && src[i + 1u] == '[') {
            size_t rb = i + 2u;
            while (rb < len && src[rb] != ']') rb++;
            if (rb + 1u < len && src[rb + 1u] == '(') {
                size_t rp = rb + 2u;
                while (rp < len && src[rp] != ')') rp++;
                if (rp < len) {
                    if (i > plain_start) {
                        td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                        t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                        t->text_len = i - plain_start;
                        append_inline(&head, &tail, t);
                    }
                    const char *ps = src + rb + 2u;
                    size_t plen = rp - (rb + 2u);
                    while (plen > 0 && isspace((unsigned char)ps[0])) { ps++; plen--; }
                    while (plen > 0 && isspace((unsigned char)ps[plen - 1u])) plen--;
                    if (plen >= 2u && ps[0] == '<') {
                        const char *gt = (const char *)memchr(ps + 1u, '>', plen - 1u);
                        if (gt) {
                            ps++;
                            plen = (size_t)(gt - ps);
                        }
                    } else {
                        for (size_t k = 0; k < plen; ++k) {
                            if (isspace((unsigned char)ps[k])) {
                                plen = k;
                                break;
                            }
                        }
                    }
                    td3_inline *img = new_inline(arena, TD3_INL_IMAGE, base_off + (uint32_t)i, base_off + (uint32_t)(rp + 1u), base_off + (uint32_t)(i + 2u), base_off + (uint32_t)rb);
                    img->text = arena_strndup(arena, src + i + 2u, rb - (i + 2u));
                    img->text_len = rb - (i + 2u);
                    img->target = arena_strndup(arena, ps, plen);
                    img->target_len = plen;
                    append_inline(&head, &tail, img);
                    i = rp + 1u;
                    plain_start = i;
                    continue;
                }
            }
        }

        /* Inline link: [label](url) */
        if (c == '[') {
            size_t rb = i + 1u;
            while (rb < len && src[rb] != ']') rb++;
            if (rb + 1u < len && src[rb + 1u] == '(') {
                size_t rp = rb + 2u;
                while (rp < len && src[rp] != ')') rp++;
                if (rp < len) {
                    if (i > plain_start) {
                        td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                        t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                        t->text_len = i - plain_start;
                        append_inline(&head, &tail, t);
                    }
                    td3_inline *lnk = new_inline(arena, TD3_INL_LINK, base_off + (uint32_t)i, base_off + (uint32_t)(rp + 1u), base_off + (uint32_t)(i + 1u), base_off + (uint32_t)rb);
                    lnk->first_child = parse_inlines(src + i + 1u, rb - (i + 1u), base_off + (uint32_t)(i + 1u), arena);
                    lnk->target = arena_strndup(arena, src + rb + 2u, rp - (rb + 2u));
                    lnk->target_len = rp - (rb + 2u);
                    append_inline(&head, &tail, lnk);
                    i = rp + 1u;
                    plain_start = i;
                    continue;
                }
            }
        }

        /* Strong: **...** */
        if (c == '*' && i + 1u < len && src[i + 1u] == '*') {
            size_t end = i + 2u;
            while (end + 1u < len && !(src[end] == '*' && src[end + 1u] == '*')) end++;
            if (end + 1u < len && end > i + 2u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                td3_inline *st = new_inline(arena, TD3_INL_STRONG, base_off + (uint32_t)i, base_off + (uint32_t)(end + 2u), base_off + (uint32_t)(i + 2u), base_off + (uint32_t)end);
                st->first_child = parse_inlines(src + i + 2u, end - (i + 2u), base_off + (uint32_t)(i + 2u), arena);
                append_inline(&head, &tail, st);
                i = end + 2u;
                plain_start = i;
                continue;
            }
        }

        /* Strikethrough: ~~...~~ */
        if (c == '~' && i + 1u < len && src[i + 1u] == '~') {
            size_t end = i + 2u;
            while (end + 1u < len && !(src[end] == '~' && src[end + 1u] == '~')) end++;
            if (end + 1u < len && end > i + 2u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                td3_inline *st = new_inline(arena, TD3_INL_STRIKE, base_off + (uint32_t)i, base_off + (uint32_t)(end + 2u), base_off + (uint32_t)(i + 2u), base_off + (uint32_t)end);
                st->first_child = parse_inlines(src + i + 2u, end - (i + 2u), base_off + (uint32_t)(i + 2u), arena);
                append_inline(&head, &tail, st);
                i = end + 2u;
                plain_start = i;
                continue;
            }
        }

        /* Strong: __...__ (word-boundary checked) */
        if (c == '_' && i + 1u < len && src[i + 1u] == '_' &&
            (i == 0 || !is_word_char(src[i - 1u]))) {
            size_t end = i + 2u;
            while (end + 1u < len) {
                if (src[end] == '_' && src[end + 1u] == '_' &&
                    (end + 2u == len || !is_word_char(src[end + 2u]))) {
                    break;
                }
                end++;
            }
            if (end + 1u < len && end > i + 2u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                td3_inline *st = new_inline(arena, TD3_INL_STRONG, base_off + (uint32_t)i, base_off + (uint32_t)(end + 2u), base_off + (uint32_t)(i + 2u), base_off + (uint32_t)end);
                st->first_child = parse_inlines(src + i + 2u, end - (i + 2u), base_off + (uint32_t)(i + 2u), arena);
                append_inline(&head, &tail, st);
                i = end + 2u;
                plain_start = i;
                continue;
            }
        }

        /* Emphasis: *...* */
        if (c == '*') {
            size_t end = i + 1u;
            while (end < len && src[end] != '*') end++;
            if (end < len && end > i + 1u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                td3_inline *em = new_inline(arena, TD3_INL_EM, base_off + (uint32_t)i, base_off + (uint32_t)(end + 1u), base_off + (uint32_t)(i + 1u), base_off + (uint32_t)end);
                em->first_child = parse_inlines(src + i + 1u, end - (i + 1u), base_off + (uint32_t)(i + 1u), arena);
                append_inline(&head, &tail, em);
                i = end + 1u;
                plain_start = i;
                continue;
            }
        }

        /* Emphasis: _..._ (word-boundary checked so foo_bar_baz stays literal) */
        if (c == '_' && (i == 0 || !is_word_char(src[i - 1u]))) {
            size_t end = i + 1u;
            while (end < len) {
                if (src[end] == '_' && (end + 1u == len || !is_word_char(src[end + 1u]))) {
                    break;
                }
                end++;
            }
            if (end < len && end > i + 1u) {
                if (i > plain_start) {
                    td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)i, base_off + (uint32_t)plain_start, base_off + (uint32_t)i);
                    t->text = arena_strndup(arena, src + plain_start, i - plain_start);
                    t->text_len = i - plain_start;
                    append_inline(&head, &tail, t);
                }
                td3_inline *em = new_inline(arena, TD3_INL_EM, base_off + (uint32_t)i, base_off + (uint32_t)(end + 1u), base_off + (uint32_t)(i + 1u), base_off + (uint32_t)end);
                em->first_child = parse_inlines(src + i + 1u, end - (i + 1u), base_off + (uint32_t)(i + 1u), arena);
                append_inline(&head, &tail, em);
                i = end + 1u;
                plain_start = i;
                continue;
            }
        }

        i++;
    }

    if (len > plain_start) {
        td3_inline *t = new_inline(arena, TD3_INL_TEXT, base_off + (uint32_t)plain_start, base_off + (uint32_t)len, base_off + (uint32_t)plain_start, base_off + (uint32_t)len);
        t->text = arena_strndup(arena, src + plain_start, len - plain_start);
        t->text_len = len - plain_start;
        append_inline(&head, &tail, t);
    }
    g_parse_inline_depth--;
    return head;
}

static size_t split_table_row(
    const char *s,
    size_t len,
    size_t base_off,
    td3_inline **out_cells,
    uint32_t *out_starts,
    uint32_t *out_ends,
    size_t expected_cols,
    td3_arena *arena
) {
    size_t i = 0;
    while (i < len && isspace((unsigned char)s[i])) i++;
    if (i < len && s[i] == '|') i++;

    size_t col = 0;
    while (col < expected_cols) {
        size_t seg_start = i;
        while (i < len && s[i] != '|') i++;
        size_t seg_end = i;
        if (seg_start > len) seg_start = len;
        size_t seg_len = seg_end - seg_start;
        const char *trimmed = trim_range(s + seg_start, &seg_len);
        size_t trim_off = (size_t)(trimmed - s);

        out_starts[col] = (uint32_t)(base_off + trim_off);
        out_ends[col] = (uint32_t)(base_off + trim_off + seg_len);
        out_cells[col] = parse_inlines(trimmed, seg_len, (uint32_t)(base_off + trim_off), arena);
        col++;
        if (i < len && s[i] == '|') i++;
    }
    return col;
}

static td3_block *new_block(td3_arena *arena, td3_block_kind kind, uint32_t bs, uint32_t be) {
    td3_block *b = (td3_block *)td3_arena_alloc(arena, sizeof(*b), _Alignof(td3_block));
    memset(b, 0, sizeof(*b));
    b->kind = kind;
    b->byte_start = bs;
    b->byte_end = be;
    return b;
}

static void append_block(td3_block **head, td3_block **tail, td3_block *blk) {
    if (!*head) {
        *head = blk;
    } else {
        (*tail)->next = blk;
    }
    *tail = blk;
}

static size_t parse_frontmatter(const char *src, size_t len, td3_frontmatter *fm, td3_arena *arena) {
    memset(fm, 0, sizeof(*fm));
    if (len < 4u) return 0;
    size_t first_end = find_line_end(src, len, 0);
    size_t first_cr = strip_cr(src, 0, first_end);
    if (!(first_cr == 3u && memcmp(src, "---", 3u) == 0)) {
        return 0;
    }

    size_t pos = next_line(src, len, first_end);
    size_t body_start = pos;
    size_t close_pos = 0;
    size_t after_fm = 0;
    bool found_close = false;

    while (pos < len) {
        size_t le = find_line_end(src, len, pos);
        size_t lc = strip_cr(src, pos, le);
        size_t llen = lc - pos;
        if (llen == 3u && (memcmp(src + pos, "---", 3u) == 0 || memcmp(src + pos, "...", 3u) == 0)) {
            close_pos = pos;
            after_fm = next_line(src, len, le);
            found_close = true;
            break;
        }
        pos = next_line(src, len, le);
    }
    if (!found_close) return 0;

    fm->present = true;
    fm->byte_start = 0;
    fm->byte_end = (uint32_t)after_fm;

    /* Collect tags */
    size_t tag_cap = 16u;
    const char **tags = (const char **)td3_arena_alloc(arena, tag_cap * sizeof(*tags), _Alignof(const char *));
    size_t tag_count = 0;
    bool in_tags = false;

    pos = body_start;
    while (pos < close_pos) {
        size_t le = find_line_end(src, close_pos, pos);
        size_t lc = strip_cr(src, pos, le);
        const char *line = src + pos;
        size_t llen = lc - pos;

        if (in_tags) {
            size_t i = 0;
            while (i < llen && isspace((unsigned char)line[i])) i++;
            if (i + 1u < llen && line[i] == '-' && isspace((unsigned char)line[i + 1u])) {
                const char *val = strip_quotes(arena, line + i + 2u, llen - (i + 2u));
                if (tag_count == tag_cap) {
                    size_t ncap = tag_cap * 2u;
                    const char **nt = (const char **)td3_arena_alloc(arena, ncap * sizeof(*nt), _Alignof(const char *));
                    memcpy(nt, tags, tag_count * sizeof(*nt));
                    tags = nt;
                    tag_cap = ncap;
                }
                tags[tag_count++] = val;
                pos = next_line(src, close_pos, le);
                continue;
            }
            in_tags = false;
        }

        const char *colon = (const char *)memchr(line, ':', llen);
        if (colon) {
            size_t klen = (size_t)(colon - line);
            const char *key = trim_range(line, &klen);
            size_t vlen = llen - (size_t)(colon - line) - 1u;
            const char *val = trim_range(colon + 1u, &vlen);

            if (klen == 4u && memcmp(key, "uuid", 4u) == 0) {
                fm->uuid = strip_quotes(arena, val, vlen);
            } else if (klen == 13u && memcmp(key, "creation_date", 13u) == 0) {
                fm->creation_date = strip_quotes(arena, val, vlen);
            } else if (klen == 7u && memcmp(key, "context", 7u) == 0) {
                fm->context = strip_quotes(arena, val, vlen);
            } else if (klen == 5u && memcmp(key, "title", 5u) == 0) {
                fm->title = strip_quotes(arena, val, vlen);
            } else if (klen == 4u && memcmp(key, "tags", 4u) == 0) {
                if (vlen >= 2u && val[0] == '[' && val[vlen - 1u] == ']') {
                    /* Inline flow list: [a, b, c] */
                    size_t j = 1u;
                    size_t end_v = vlen - 1u;
                    while (j < end_v) {
                        size_t item_s = j;
                        while (j < end_v && val[j] != ',') j++;
                        const char *t = strip_quotes(arena, val + item_s, j - item_s);
                        if (t[0] != '\0') {
                            if (tag_count == tag_cap) {
                                size_t ncap = tag_cap * 2u;
                                const char **nt = (const char **)td3_arena_alloc(arena, ncap * sizeof(*nt), _Alignof(const char *));
                                memcpy(nt, tags, tag_count * sizeof(*nt));
                                tags = nt;
                                tag_cap = ncap;
                            }
                            tags[tag_count++] = t;
                        }
                        if (j < end_v && val[j] == ',') j++;
                    }
                } else {
                    in_tags = true;
                }
            }
        }
        pos = next_line(src, close_pos, le);
    }

    fm->tags = tags;
    fm->tag_count = tag_count;
    return after_fm;
}

static td3_block *parse_blocks(const char *src, size_t len, uint32_t base_off, td3_arena *arena) {
    if (g_parse_block_depth >= TD3_PARSE_MAX_DEPTH) {
        return NULL;
    }
    g_parse_block_depth++;
    td3_block *head = NULL;
    td3_block *tail = NULL;
    size_t pos = 0;
    bool in_exec_result = false;

    while (pos < len) {
        size_t le = find_line_end(src, len, pos);
        size_t lc = strip_cr(src, pos, le);
        const char *line = src + pos;
        size_t llen = lc - pos;

        if (is_blank_line(line, llen)) {
            pos = next_line(src, len, le);
            continue;
        }

        /* Fenced code block */
        char fence_ch = 0;
        size_t fence_cnt = 0;
        size_t info_off = 0;
        if (is_fence_open(line, llen, &fence_ch, &fence_cnt, &info_off)) {
            size_t ilen = llen - info_off;
            const char *info = trim_range(line + info_off, &ilen);
            size_t body_start = next_line(src, len, le);
            size_t scan = body_start;
            size_t body_end = len;
            size_t block_end = len;

            while (scan < len) {
                size_t sle = find_line_end(src, len, scan);
                size_t slc = strip_cr(src, scan, sle);
                if (is_fence_close(src + scan, slc - scan, fence_ch, fence_cnt)) {
                    body_end = scan;
                    block_end = next_line(src, len, sle);
                    break;
                }
                scan = next_line(src, len, sle);
            }

            td3_block *b = new_block(arena, TD3_BLK_CODE_FENCE, base_off + (uint32_t)pos, base_off + (uint32_t)block_end);
            b->content_start = base_off + (uint32_t)body_start;
            b->content_end = base_off + (uint32_t)body_end;
            b->info = arena_strndup(arena, info, ilen);
            b->info_len = ilen;
            size_t blen = (body_end > body_start && src[body_end - 1u] == '\n') ? (body_end - body_start - 1u) : (body_end - body_start);
            if (blen > 0 && src[body_start + blen - 1u] == '\r') blen--;
            b->text = arena_strndup(arena, src + body_start, blen);
            b->text_len = blen;
            append_block(&head, &tail, b);
            pos = block_end;
            continue;
        }

        /* Display math block: $$...$$ */
        {
            size_t i = 0;
            while (i < llen && i < 3u && line[i] == ' ') i++;
            if (i + 2u <= llen && line[i] == '$' && line[i + 1u] == '$') {
                size_t mstart = pos + i + 2u;
                size_t mend = mstart;
                size_t block_end = len;

                /* Check single-line $$ ... $$ */
                const char *rest = line + i + 2u;
                size_t rest_len = llen - (i + 2u);
                const char *close_same = NULL;
                for (size_t k = 0; k + 1u < rest_len; ++k) {
                    if (rest[k] == '$' && rest[k + 1u] == '$') {
                        close_same = rest + k;
                        break;
                    }
                }
                if (close_same) {
                    mend = (size_t)(close_same - src);
                    block_end = next_line(src, len, le);
                } else {
                    size_t scan = next_line(src, len, le);
                    mstart = scan;
                    while (scan < len) {
                        size_t sle = find_line_end(src, len, scan);
                        size_t slc = strip_cr(src, scan, sle);
                        const char *sline = src + scan;
                        size_t sllen = slc - scan;
                        size_t j = 0;
                        while (j < sllen && isspace((unsigned char)sline[j])) j++;
                        if (j + 2u <= sllen && sline[j] == '$' && sline[j + 1u] == '$') {
                            mend = scan;
                            block_end = next_line(src, len, sle);
                            break;
                        }
                        scan = next_line(src, len, sle);
                    }
                }

                size_t raw_len = mend >= mstart ? (mend - mstart) : 0;
                const char *raw = trim_range(src + mstart, &raw_len);
                td3_block *b = new_block(arena, TD3_BLK_MATH_DISPLAY, base_off + (uint32_t)pos, base_off + (uint32_t)block_end);
                b->content_start = base_off + (uint32_t)mstart;
                b->content_end = base_off + (uint32_t)mend;
                b->text = arena_strndup(arena, raw, raw_len);
                b->text_len = raw_len;
                b->math = td3_math_parse(b->text, b->text_len, arena);
                append_block(&head, &tail, b);
                pos = block_end;
                continue;
            }
        }

        /* Heading */
        int hlevel = 0;
        size_t hcontent = 0;
        if (is_heading_line(line, llen, &hlevel, &hcontent)) {
            size_t b_end = next_line(src, len, le);
            td3_block *b = new_block(arena, TD3_BLK_HEADING, base_off + (uint32_t)pos, base_off + (uint32_t)b_end);
            b->heading_level = hlevel;
            b->content_start = base_off + (uint32_t)(pos + hcontent);
            b->content_end = base_off + (uint32_t)lc;
            b->inlines = parse_inlines(line + hcontent, llen - hcontent, b->content_start, arena);
            append_block(&head, &tail, b);
            pos = b_end;
            continue;
        }

        /* Hide td3:result HTML comment sentinels in rendered view (preserved in raw editor) */
        if (llen == 19u && memcmp(line, "<!-- td3:result -->", 19u) == 0) {
            in_exec_result = true;
            pos = next_line(src, len, le);
            continue;
        }
        if (llen == 20u && memcmp(line, "<!-- /td3:result -->", 20u) == 0) {
            in_exec_result = false;
            pos = next_line(src, len, le);
            continue;
        }

        /* Horizontal rule */
        if (is_hr_line(line, llen)) {
            size_t b_end = next_line(src, len, le);
            td3_block *b = new_block(arena, TD3_BLK_HR, base_off + (uint32_t)pos, base_off + (uint32_t)b_end);
            append_block(&head, &tail, b);
            pos = b_end;
            continue;
        }

        /* Blockquote */
        if (llen > 0 && line[0] == '>') {
            size_t bstart = pos;
            size_t cap = 256u;
            size_t qlen = 0;
            char *qbuf = (char *)td3_arena_alloc(arena, cap, 1u);

            while (pos < len) {
                size_t sle = find_line_end(src, len, pos);
                size_t slc = strip_cr(src, pos, sle);
                const char *sline = src + pos;
                size_t sllen = slc - pos;
                if (sllen == 0 || sline[0] != '>') break;
                size_t off = 1u;
                if (off < sllen && sline[off] == ' ') off++;
                size_t chunk = sllen - off;
                if (qlen + chunk + 2u > cap) {
                    size_t ncap = (qlen + chunk + 2u) * 2u;
                    char *nb = (char *)td3_arena_alloc(arena, ncap, 1u);
                    if (qlen > 0) memcpy(nb, qbuf, qlen);
                    qbuf = nb;
                    cap = ncap;
                }
                if (chunk > 0) memcpy(qbuf + qlen, sline + off, chunk);
                qlen += chunk;
                qbuf[qlen++] = '\n';
                pos = next_line(src, len, sle);
            }
            td3_block *b = new_block(arena, TD3_BLK_BLOCKQUOTE, base_off + (uint32_t)bstart, base_off + (uint32_t)pos);
            b->first_child = parse_blocks(qbuf, qlen, base_off + (uint32_t)bstart, arena);
            append_block(&head, &tail, b);
            continue;
        }

        /* List */
        bool ord = false, is_task = false, checked = false;
        int start_num = 1;
        size_t item_off = 0;
        if (is_list_item_line(line, llen, &ord, &start_num, &item_off, &is_task, &checked)) {
            td3_block *list = new_block(arena, TD3_BLK_LIST, base_off + (uint32_t)pos, base_off + (uint32_t)pos);
            list->list_ordered = ord;
            list->list_start = start_num;
            td3_block *item_tail = NULL;

            while (pos < len) {
                size_t sle = find_line_end(src, len, pos);
                size_t slc = strip_cr(src, pos, sle);
                const char *sline = src + pos;
                size_t sllen = slc - pos;
                bool l_ord = false, l_task = false, l_chk = false;
                int l_start = 1;
                size_t l_off = 0;
                if (!is_list_item_line(sline, sllen, &l_ord, &l_start, &l_off, &l_task, &l_chk) || l_ord != ord) {
                    break;
                }
                size_t next_p = next_line(src, len, sle);
                td3_block *it = new_block(arena, TD3_BLK_LIST_ITEM, base_off + (uint32_t)pos, base_off + (uint32_t)next_p);
                it->is_task = l_task;
                it->task_checked = l_chk;
                it->content_start = base_off + (uint32_t)(pos + l_off);
                it->content_end = base_off + (uint32_t)slc;
                it->inlines = parse_inlines(sline + l_off, sllen - l_off, it->content_start, arena);
                append_block(&list->first_child, &item_tail, it);
                list->byte_end = it->byte_end;
                pos = next_p;
            }
            append_block(&head, &tail, list);
            continue;
        }

        /* GFM Table (header row + delimiter row) */
        if (memchr(line, '|', llen) != NULL) {
            size_t row2_pos = next_line(src, len, le);
            if (row2_pos < len) {
                size_t r2e = find_line_end(src, len, row2_pos);
                size_t r2c = strip_cr(src, row2_pos, r2e);
                td3_align *aligns = NULL;
                size_t cols = 0;
                if (is_table_delim_line(src + row2_pos, r2c - row2_pos, &aligns, &cols, arena)) {
                    size_t tstart = pos;
                    size_t rcap = 16u;
                    size_t rcount = 0;
                    td3_table_cell *cells = (td3_table_cell *)td3_arena_alloc(
                        arena, rcap * cols * sizeof(*cells), _Alignof(td3_table_cell));

                    /* Header row */
                    td3_inline **h_inls = (td3_inline **)td3_arena_alloc(arena, cols * sizeof(*h_inls), _Alignof(td3_inline *));
                    uint32_t *h_s = (uint32_t *)td3_arena_alloc(arena, cols * sizeof(*h_s), _Alignof(uint32_t));
                    uint32_t *h_e = (uint32_t *)td3_arena_alloc(arena, cols * sizeof(*h_e), _Alignof(uint32_t));
                    split_table_row(line, llen, base_off + pos, h_inls, h_s, h_e, cols, arena);
                    for (size_t c = 0; c < cols; ++c) {
                        cells[c].inlines = h_inls[c];
                        cells[c].byte_start = h_s[c];
                        cells[c].byte_end = h_e[c];
                    }
                    rcount = 1;

                    pos = next_line(src, len, r2e);
                    while (pos < len) {
                        size_t sle = find_line_end(src, len, pos);
                        size_t slc = strip_cr(src, pos, sle);
                        const char *sline = src + pos;
                        size_t sllen = slc - pos;
                        if (is_blank_line(sline, sllen) || memchr(sline, '|', sllen) == NULL) break;

                        if (rcount == rcap) {
                            size_t ncap = rcap * 2u;
                            td3_table_cell *nc = (td3_table_cell *)td3_arena_alloc(
                                arena, ncap * cols * sizeof(*nc), _Alignof(td3_table_cell));
                            memcpy(nc, cells, rcount * cols * sizeof(*nc));
                            cells = nc;
                            rcap = ncap;
                        }
                        split_table_row(sline, sllen, base_off + pos, h_inls, h_s, h_e, cols, arena);
                        for (size_t c = 0; c < cols; ++c) {
                            cells[rcount * cols + c].inlines = h_inls[c];
                            cells[rcount * cols + c].byte_start = h_s[c];
                            cells[rcount * cols + c].byte_end = h_e[c];
                        }
                        rcount++;
                        pos = next_line(src, len, sle);
                    }

                    td3_block *tbl = new_block(arena, TD3_BLK_TABLE, base_off + (uint32_t)tstart, base_off + (uint32_t)pos);
                    tbl->table_rows = rcount;
                    tbl->table_cols = cols;
                    tbl->table_aligns = aligns;
                    tbl->table_cells = cells;
                    append_block(&head, &tail, tbl);
                    continue;
                }
            }
        }

        /* Paragraph (collect consecutive non-blank, non-block-start lines) */
        size_t pstart = pos;
        size_t pend = lc;
        size_t next_p = next_line(src, len, le);
        size_t p_cap = llen + 128u;
        size_t p_len = llen;
        char *pbuf = (char *)td3_arena_alloc(arena, p_cap, 1u);
        memcpy(pbuf, line, llen);
        pos = next_p;

        while (pos < len) {
            size_t sle = find_line_end(src, len, pos);
            size_t slc = strip_cr(src, pos, sle);
            const char *sline = src + pos;
            size_t sllen = slc - pos;

            int dummy_hl = 0, dummy_st = 0;
            size_t dummy_off = 0, dummy_fc = 0;
            char dummy_ch = 0;
            bool d1 = false, d2 = false, d3 = false;
            if (is_blank_line(sline, sllen) ||
                is_heading_line(sline, sllen, &dummy_hl, &dummy_off) ||
                is_hr_line(sline, sllen) ||
                is_fence_open(sline, sllen, &dummy_ch, &dummy_fc, &dummy_off) ||
                is_list_item_line(sline, sllen, &d1, &dummy_st, &dummy_off, &d2, &d3) ||
                (sllen > 0 && sline[0] == '>') ||
                (sllen >= 2u && sline[0] == '$' && sline[1] == '$')) {
                break;
            }
            if (memchr(sline, '|', sllen) != NULL) {
                size_t nr = next_line(src, len, sle);
                if (nr < len) {
                    size_t nre = find_line_end(src, len, nr);
                    size_t nrc = strip_cr(src, nr, nre);
                    td3_align *dummy_aligns = NULL;
                    size_t dummy_cols = 0;
                    if (is_table_delim_line(src + nr, nrc - nr, &dummy_aligns, &dummy_cols, arena)) {
                        break;
                    }
                }
            }
            if (p_len + 1u + sllen > p_cap) {
                size_t ncap = (p_len + 1u + sllen) * 2u;
                char *nb = (char *)td3_arena_alloc(arena, ncap, 1u);
                memcpy(nb, pbuf, p_len);
                pbuf = nb;
                p_cap = ncap;
            }
            pbuf[p_len++] = ' ';
            memcpy(pbuf + p_len, sline, sllen);
            p_len += sllen;
            pend = slc;
            pos = next_line(src, len, sle);
        }

        td3_block *pb = new_block(arena, TD3_BLK_PARAGRAPH, base_off + (uint32_t)pstart, base_off + (uint32_t)pos);
        pb->content_start = base_off + (uint32_t)pstart;
        pb->content_end = base_off + (uint32_t)pend;
        pb->inlines = parse_inlines(pbuf, p_len, pb->content_start, arena);
        append_block(&head, &tail, pb);
    }

    if (in_exec_result) {
        /* unused */
    }
    g_parse_block_depth--;
    return head;
}

static void tag_exec_result_blocks(const char *src, size_t len, td3_block *first_blk) {
    const char *s_tag = "<!-- td3:result -->";
    const char *e_tag = "<!-- /td3:result -->";
    const size_t s_len = 19u;
    const size_t e_len = 20u;

    size_t pos = 0;
    while (pos < len) {
        const char *hit = strstr(src + pos, s_tag);
        if (!hit) break;
        size_t r_start = (size_t)(hit - src) + s_len;
        const char *end_hit = strstr(src + r_start, e_tag);
        if (!end_hit) break;
        size_t r_end = (size_t)(end_hit - src);
        for (td3_block *b = first_blk; b; b = b->next) {
            if (b->byte_start >= r_start && b->byte_start < r_end) {
                b->is_exec_result = true;
            }
        }
        pos = r_end + e_len;
    }
}

td3_doc *td3_parse_document(const char *src, size_t len, td3_arena *arena) {
    if (!arena) return NULL;
    if (!src) {
        src = "";
        len = 0;
    }
    td3_doc *doc = (td3_doc *)td3_arena_alloc(arena, sizeof(*doc), _Alignof(td3_doc));
    memset(doc, 0, sizeof(*doc));
    doc->src = src;
    doc->src_len = len;

    size_t body_off = parse_frontmatter(src, len, &doc->frontmatter, arena);
    doc->first_block = parse_blocks(src + body_off, len - body_off, (uint32_t)body_off, arena);
    if (doc->first_block && len > body_off) {
        tag_exec_result_blocks(src, len, doc->first_block);
    }
    return doc;
}
