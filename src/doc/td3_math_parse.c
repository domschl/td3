#include "doc/td3_math_parse.h"

#include <ctype.h>
#include <stdbool.h>
#include <string.h>

#define TD3_MATH_MAX_DEPTH 64u

typedef struct math_parser {
    const char *src;
    size_t len;
    size_t pos;
    uint32_t depth;
    td3_arena *arena;
} math_parser;

typedef struct cmd_map_entry {
    const char *name;
    const char *utf8;
} cmd_map_entry;

static const cmd_map_entry g_sym_map[] = {
    /* Lowercase Greek */
    {"alpha", "α"}, {"beta", "β"}, {"gamma", "γ"}, {"delta", "δ"},
    {"epsilon", "ε"}, {"varepsilon", "ε"}, {"zeta", "ζ"}, {"eta", "η"},
    {"theta", "θ"}, {"vartheta", "ϑ"}, {"iota", "ι"}, {"kappa", "κ"},
    {"lambda", "λ"}, {"mu", "μ"}, {"nu", "ν"}, {"xi", "ξ"},
    {"pi", "π"}, {"rho", "ρ"}, {"sigma", "σ"}, {"tau", "τ"},
    {"upsilon", "υ"}, {"phi", "φ"}, {"varphi", "ϕ"}, {"chi", "χ"},
    {"psi", "ψ"}, {"omega", "ω"},
    /* Uppercase Greek */
    {"Gamma", "Γ"}, {"Delta", "Δ"}, {"Theta", "Θ"}, {"Lambda", "Λ"},
    {"Xi", "Ξ"}, {"Pi", "Π"}, {"Sigma", "Σ"}, {"Upsilon", "Υ"},
    {"Phi", "Φ"}, {"Psi", "Ψ"}, {"Omega", "Ω"},
    /* Operators & relations */
    {"pm", "±"}, {"mp", "∓"}, {"times", "×"}, {"div", "÷"},
    {"cdot", "·"}, {"ast", "∗"}, {"star", "⋆"}, {"circ", "∘"},
    {"leq", "≤"}, {"le", "≤"}, {"geq", "≥"}, {"ge", "≥"},
    {"neq", "≠"}, {"ne", "≠"}, {"approx", "≈"}, {"equiv", "≡"},
    {"sim", "∼"}, {"propto", "∝"}, {"ll", "≪"}, {"gg", "≫"},
    {"to", "→"}, {"rightarrow", "→"}, {"leftarrow", "←"},
    {"leftrightarrow", "↔"}, {"Rightarrow", "⇒"}, {"Leftarrow", "⇐"},
    {"Leftrightarrow", "⇔"}, {"mapsto", "↦"},
    {"infty", "∞"}, {"partial", "∂"}, {"nabla", "∇"},
    {"forall", "∀"}, {"exists", "∃"}, {"nexists", "∄"},
    {"in", "∈"}, {"notin", "∉"}, {"ni", "∋"},
    {"subset", "⊂"}, {"subseteq", "⊆"}, {"supset", "⊃"}, {"supseteq", "⊇"},
    {"cup", "∪"}, {"cap", "∩"}, {"setminus", "∖"}, {"emptyset", "∅"},
    {"dots", "…"}, {"ldots", "…"}, {"cdots", "⋯"}, {"vdots", "⋮"},
    {"land", "∧"}, {"lor", "∨"}, {"neg", "¬"}, {"oplus", "⊕"}, {"otimes", "⊗"},
    {"perp", "⊥"}, {"parallel", "∥"}, {"angle", "∠"}, {"degree", "°"},
    {"quad", "  "}, {"qquad", "    "}, {" ", " "}, {",", " "}, {";", " "},
    {NULL, NULL}
};

static const char *lookup_symbol(const char *cmd, size_t len) {
    for (size_t i = 0; g_sym_map[i].name; ++i) {
        if (strlen(g_sym_map[i].name) == len && memcmp(g_sym_map[i].name, cmd, len) == 0) {
            return g_sym_map[i].utf8;
        }
    }
    return NULL;
}

static char *arena_strndup(td3_arena *arena, const char *s, size_t len) {
    char *out = (char *)td3_arena_alloc(arena, len + 1u, 1u);
    if (len > 0) memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

static td3_math_node *new_node(td3_arena *arena, td3_math_kind kind) {
    td3_math_node *n = (td3_math_node *)td3_arena_alloc(arena, sizeof(*n), _Alignof(td3_math_node));
    memset(n, 0, sizeof(*n));
    n->kind = kind;
    return n;
}

static td3_math_node *make_symbol(td3_arena *arena, const char *text, size_t len) {
    td3_math_node *n = new_node(arena, TD3_MATH_SYMBOL);
    n->text = arena_strndup(arena, text, len);
    n->text_len = len;
    return n;
}

static void skip_ws(math_parser *p) {
    while (p->pos < p->len && isspace((unsigned char)p->src[p->pos])) {
        p->pos++;
    }
}

static size_t read_command(math_parser *p, const char **out_cmd) {
    /* Assumes src[pos] == '\\' */
    p->pos++;
    size_t start = p->pos;
    if (p->pos < p->len && isalpha((unsigned char)p->src[p->pos])) {
        while (p->pos < p->len && isalpha((unsigned char)p->src[p->pos])) {
            p->pos++;
        }
    } else if (p->pos < p->len) {
        p->pos++;
    }
    *out_cmd = p->src + start;
    return p->pos - start;
}

static bool match_str(const char *s, size_t len, const char *lit) {
    size_t lit_len = strlen(lit);
    return len == lit_len && memcmp(s, lit, lit_len) == 0;
}

static bool peek_command_is(const math_parser *p, const char *name) {
    if (p->pos >= p->len || p->src[p->pos] != '\\') return false;
    size_t i = p->pos + 1u;
    size_t nlen = strlen(name);
    if (i + nlen > p->len) return false;
    if (memcmp(p->src + i, name, nlen) != 0) return false;
    if (i + nlen < p->len && isalpha((unsigned char)p->src[i + nlen])) return false;
    return true;
}

static const char *read_delim_token(math_parser *p) {
    skip_ws(p);
    if (p->pos >= p->len) return "";
    if (p->src[p->pos] == '.') {
        p->pos++;
        return "";
    }
    if (p->src[p->pos] == '\\') {
        const char *cmd = NULL;
        size_t clen = read_command(p, &cmd);
        if (match_str(cmd, clen, "{")) return "{";
        if (match_str(cmd, clen, "}")) return "}";
        if (match_str(cmd, clen, "langle")) return "⟨";
        if (match_str(cmd, clen, "rangle")) return "⟩";
        if (match_str(cmd, clen, "lfloor")) return "⌊";
        if (match_str(cmd, clen, "rfloor")) return "⌋";
        if (match_str(cmd, clen, "lceil")) return "⌈";
        if (match_str(cmd, clen, "rceil")) return "⌉";
        if (match_str(cmd, clen, "|") || match_str(cmd, clen, "Vert")) return "‖";
        return arena_strndup(p->arena, cmd, clen);
    }
    char ch = p->src[p->pos++];
    return arena_strndup(p->arena, &ch, 1u);
}

static td3_math_node *parse_row(math_parser *p, char stop_char, bool stop_right, bool stop_env);
static td3_math_node *parse_group_or_atom(math_parser *p);

static td3_math_node *parse_matrix(math_parser *p, const char *env_name, size_t env_len) {
    td3_math_node *mat = new_node(p->arena, TD3_MATH_MATRIX);
    if (match_str(env_name, env_len, "pmatrix")) {
        mat->open_delim = "(";
        mat->close_delim = ")";
    } else if (match_str(env_name, env_len, "bmatrix")) {
        mat->open_delim = "[";
        mat->close_delim = "]";
    } else if (match_str(env_name, env_len, "cases")) {
        mat->open_delim = "{";
        mat->close_delim = "";
    } else {
        mat->open_delim = "";
        mat->close_delim = "";
    }

    /* Collect rows/cols dynamically into temporary arena array */
    size_t row_cap = 16u;
    size_t max_cols = 0u;
    size_t row_count = 0u;
    td3_math_node ***rows_tmp = (td3_math_node ***)td3_arena_alloc(
        p->arena, row_cap * sizeof(*rows_tmp), _Alignof(td3_math_node **));
    size_t *col_counts = (size_t *)td3_arena_alloc(
        p->arena, row_cap * sizeof(*col_counts), _Alignof(size_t));

    while (p->pos < p->len) {
        skip_ws(p);
        if (peek_command_is(p, "end")) {
            const char *dummy = NULL;
            read_command(p, &dummy);
            skip_ws(p);
            if (p->pos < p->len && p->src[p->pos] == '{') {
                p->pos++;
                while (p->pos < p->len && p->src[p->pos] != '}') p->pos++;
                if (p->pos < p->len) p->pos++;
            }
            break;
        }

        size_t col_cap = 16u;
        size_t col_count = 0u;
        td3_math_node **cols_tmp = (td3_math_node **)td3_arena_alloc(
            p->arena, col_cap * sizeof(*cols_tmp), _Alignof(td3_math_node *));

        while (p->pos < p->len) {
            td3_math_node *cell = parse_row(p, '\0', false, true);
            if (col_count == col_cap) {
                size_t ncap = col_cap * 2u;
                td3_math_node **nc = (td3_math_node **)td3_arena_alloc(
                    p->arena, ncap * sizeof(*nc), _Alignof(td3_math_node *));
                memcpy(nc, cols_tmp, col_count * sizeof(*nc));
                cols_tmp = nc;
                col_cap = ncap;
            }
            cols_tmp[col_count++] = cell;

            if (p->pos < p->len && p->src[p->pos] == '&') {
                p->pos++;
                continue;
            }
            if (p->pos + 1u < p->len && p->src[p->pos] == '\\' && p->src[p->pos + 1u] == '\\') {
                p->pos += 2u;
                break;
            }
            break;
        }

        if (row_count == row_cap) {
            size_t ncap = row_cap * 2u;
            td3_math_node ***nr = (td3_math_node ***)td3_arena_alloc(
                p->arena, ncap * sizeof(*nr), _Alignof(td3_math_node **));
            size_t *nc = (size_t *)td3_arena_alloc(p->arena, ncap * sizeof(*nc), _Alignof(size_t));
            memcpy(nr, rows_tmp, row_count * sizeof(*nr));
            memcpy(nc, col_counts, row_count * sizeof(*nc));
            rows_tmp = nr;
            col_counts = nc;
            row_cap = ncap;
        }
        rows_tmp[row_count] = cols_tmp;
        col_counts[row_count] = col_count;
        if (col_count > max_cols) max_cols = col_count;
        row_count++;
    }

    if (row_count == 0 || max_cols == 0) {
        return mat;
    }
    mat->rows = row_count;
    mat->cols = max_cols;
    mat->cells = (td3_math_node **)td3_arena_alloc(
        p->arena, row_count * max_cols * sizeof(*mat->cells), _Alignof(td3_math_node *));
    memset(mat->cells, 0, row_count * max_cols * sizeof(*mat->cells));
    for (size_t r = 0; r < row_count; ++r) {
        for (size_t c = 0; c < col_counts[r]; ++c) {
            mat->cells[r * max_cols + c] = rows_tmp[r][c];
        }
    }
    return mat;
}

static size_t utf8_char_len(unsigned char c) {
    if ((c & 0x80u) == 0u) return 1u;
    if ((c & 0xE0u) == 0xC0u) return 2u;
    if ((c & 0xF0u) == 0xE0u) return 3u;
    if ((c & 0xF8u) == 0xF0u) return 4u;
    return 1u;
}

static td3_math_node *parse_atom(math_parser *p) {
    skip_ws(p);
    if (p->pos >= p->len) return NULL;
    if (p->depth >= TD3_MATH_MAX_DEPTH) {
        size_t start = p->pos;
        p->pos++;
        return make_symbol(p->arena, p->src + start, 1u);
    }

    char ch = p->src[p->pos];
    if (ch == '{') {
        p->pos++;
        return parse_row(p, '}', false, false);
    }

    if (ch == '\\') {
        if (peek_command_is(p, "right") || peek_command_is(p, "end")) {
            return NULL;
        }
        const char *cmd = NULL;
        size_t clen = read_command(p, &cmd);

        if (match_str(cmd, clen, "frac") || match_str(cmd, clen, "dfrac") || match_str(cmd, clen, "tfrac")) {
            td3_math_node *n = new_node(p->arena, TD3_MATH_FRAC);
            n->base = parse_group_or_atom(p);
            n->arg2 = parse_group_or_atom(p);
            return n;
        }
        if (match_str(cmd, clen, "sqrt")) {
            td3_math_node *n = new_node(p->arena, TD3_MATH_SQRT);
            skip_ws(p);
            if (p->pos < p->len && p->src[p->pos] == '[') {
                p->pos++;
                n->arg2 = parse_row(p, ']', false, false);
            }
            n->base = parse_group_or_atom(p);
            return n;
        }
        if (match_str(cmd, clen, "left")) {
            td3_math_node *n = new_node(p->arena, TD3_MATH_DELIM);
            n->open_delim = read_delim_token(p);
            n->base = parse_row(p, '\0', true, false);
            if (peek_command_is(p, "right")) {
                const char *dummy = NULL;
                read_command(p, &dummy);
                n->close_delim = read_delim_token(p);
            } else {
                n->close_delim = "";
            }
            return n;
        }
        if (match_str(cmd, clen, "sum") || match_str(cmd, clen, "int") ||
            match_str(cmd, clen, "prod") || match_str(cmd, clen, "lim")) {
            td3_math_node *n = new_node(p->arena, TD3_MATH_BIGOP);
            if (match_str(cmd, clen, "sum")) n->text = "∑";
            else if (match_str(cmd, clen, "int")) n->text = "∫";
            else if (match_str(cmd, clen, "prod")) n->text = "∏";
            else n->text = "lim";
            n->text_len = strlen(n->text);
            return n;
        }
        if (match_str(cmd, clen, "hat") || match_str(cmd, clen, "vec") ||
            match_str(cmd, clen, "bar") || match_str(cmd, clen, "tilde") ||
            match_str(cmd, clen, "dot")) {
            td3_math_node *n = new_node(p->arena, TD3_MATH_ACCENT);
            if (match_str(cmd, clen, "hat")) n->text = "^";
            else if (match_str(cmd, clen, "vec")) n->text = "→";
            else if (match_str(cmd, clen, "bar")) n->text = "¯";
            else if (match_str(cmd, clen, "tilde")) n->text = "~";
            else n->text = "·";
            n->text_len = strlen(n->text);
            n->base = parse_group_or_atom(p);
            return n;
        }
        if (match_str(cmd, clen, "begin")) {
            skip_ws(p);
            const char *env = "";
            size_t elen = 0;
            if (p->pos < p->len && p->src[p->pos] == '{') {
                p->pos++;
                size_t es = p->pos;
                while (p->pos < p->len && p->src[p->pos] != '}') p->pos++;
                env = p->src + es;
                elen = p->pos - es;
                if (p->pos < p->len) p->pos++;
            }
            return parse_matrix(p, env, elen);
        }
        if (match_str(cmd, clen, "text") || match_str(cmd, clen, "mathrm") ||
            match_str(cmd, clen, "mathbf") || match_str(cmd, clen, "mathit")) {
            return parse_group_or_atom(p);
        }
        if (match_str(cmd, clen, "{") || match_str(cmd, clen, "}") ||
            match_str(cmd, clen, "$") || match_str(cmd, clen, "%") ||
            match_str(cmd, clen, "_") || match_str(cmd, clen, "&")) {
            return make_symbol(p->arena, cmd, clen);
        }

        const char *mapped = lookup_symbol(cmd, clen);
        if (mapped) {
            return make_symbol(p->arena, mapped, strlen(mapped));
        }
        /* Graceful fallback for unknown command */
        size_t full_len = clen + 1u;
        char *buf = (char *)td3_arena_alloc(p->arena, full_len + 1u, 1u);
        buf[0] = '\\';
        memcpy(buf + 1u, cmd, clen);
        buf[full_len] = '\0';
        td3_math_node *n = new_node(p->arena, TD3_MATH_SYMBOL);
        n->text = buf;
        n->text_len = full_len;
        return n;
    }

    size_t cl = utf8_char_len((unsigned char)ch);
    if (p->pos + cl > p->len) cl = p->len - p->pos;
    td3_math_node *n = make_symbol(p->arena, p->src + p->pos, cl);
    p->pos += cl;
    return n;
}

static td3_math_node *parse_group_or_atom(math_parser *p) {
    skip_ws(p);
    td3_math_node *a = parse_atom(p);
    if (!a) return make_symbol(p->arena, "", 0);
    return a;
}

static td3_math_node *parse_scripted_atom(math_parser *p) {
    td3_math_node *base = parse_atom(p);
    if (!base) return NULL;

    td3_math_node *sub = NULL;
    td3_math_node *sup = NULL;
    for (;;) {
        skip_ws(p);
        if (p->pos < p->len && p->src[p->pos] == '_') {
            p->pos++;
            sub = parse_group_or_atom(p);
        } else if (p->pos < p->len && p->src[p->pos] == '^') {
            p->pos++;
            sup = parse_group_or_atom(p);
        } else {
            break;
        }
    }

    if (!sub && !sup) {
        return base;
    }
    if (base->kind == TD3_MATH_BIGOP) {
        base->sub = sub;
        base->sup = sup;
        return base;
    }
    td3_math_node *s = new_node(p->arena, TD3_MATH_SCRIPT);
    s->base = base;
    s->sub = sub;
    s->sup = sup;
    return s;
}

static td3_math_node *parse_row(math_parser *p, char stop_char, bool stop_right, bool stop_env) {
    td3_math_node *row = new_node(p->arena, TD3_MATH_ROW);
    if (p->depth >= TD3_MATH_MAX_DEPTH) {
        return row;
    }
    p->depth++;
    td3_math_node *tail = NULL;

    while (p->pos < p->len) {
        skip_ws(p);
        if (p->pos >= p->len) break;
        char c = p->src[p->pos];
        if (stop_char != '\0' && c == stop_char) {
            p->pos++;
            break;
        }
        if (stop_right && peek_command_is(p, "right")) {
            break;
        }
        if (stop_env) {
            if (c == '&') break;
            if (c == '\\' && p->pos + 1u < p->len && p->src[p->pos + 1u] == '\\') break;
            if (peek_command_is(p, "end")) break;
        }

        td3_math_node *atom = parse_scripted_atom(p);
        if (!atom) break;
        if (!row->first_child) {
            row->first_child = atom;
        } else {
            tail->next = atom;
        }
        tail = atom;
    }
    p->depth--;
    return row;
}

td3_math_node *td3_math_parse(const char *src, size_t len, td3_arena *arena) {
    if (!src || !arena) return NULL;
    math_parser p = {
        .src = src,
        .len = len,
        .pos = 0,
        .depth = 0,
        .arena = arena
    };
    return parse_row(&p, '\0', false, false);
}
