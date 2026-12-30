#include "doc/td3_highlight.h"

#include <ctype.h>
#include <stdbool.h>
#include <string.h>

static bool eq_ci_n(const char *a, size_t alen, const char *b) {
    size_t blen = strlen(b);
    if (alen != blen) return false;
    for (size_t i = 0; i < alen; ++i) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

static bool eq_cs_n(const char *a, size_t alen, const char *b) {
    size_t blen = strlen(b);
    if (alen != blen) return false;
    return memcmp(a, b, alen) == 0;
}

static bool in_word_list(const char *word, size_t wlen, const char *const *list, bool ci) {
    for (size_t i = 0; list[i] != NULL; ++i) {
        if (ci ? eq_ci_n(word, wlen, list[i]) : eq_cs_n(word, wlen, list[i])) {
            return true;
        }
    }
    return false;
}

static bool is_ident_start(unsigned char c) {
    return isalpha(c) || c == '_';
}

static bool is_ident_cont(unsigned char c) {
    return isalnum(c) || c == '_';
}

static bool is_punct_char(unsigned char c) {
    switch (c) {
        case '+': case '-': case '*': case '/': case '=': case '<': case '>':
        case '!': case '&': case '|': case '^': case '~': case '%': case '?':
        case ':': case ';': case ',': case '.': case '(': case ')': case '[':
        case ']': case '{': case '}':
            return true;
        default:
            return false;
    }
}

static void emit_span(
    td3_hl_span *out,
    size_t max_spans,
    size_t *io_count,
    uint32_t start,
    uint32_t end,
    td3_hl_tok kind
) {
    if (end <= start || max_spans == 0) return;
    if (*io_count > 0 && out[*io_count - 1u].kind == kind && out[*io_count - 1u].end == start) {
        out[*io_count - 1u].end = end;
        return;
    }
    if (*io_count < max_spans) {
        out[*io_count].start = start;
        out[*io_count].end = end;
        out[*io_count].kind = kind;
        (*io_count)++;
    } else if (*io_count > 0) {
        out[*io_count - 1u].end = end;
    }
}

td3_hl_lang td3_hl_detect_lang(const char *info, size_t info_len) {
    if (!info || info_len == 0) return TD3_HL_NONE;
    size_t s = 0;
    while (s < info_len && isspace((unsigned char)info[s])) s++;
    size_t e = s;
    while (e < info_len && !isspace((unsigned char)info[e]) && info[e] != ',' && info[e] != '{') e++;
    if (e <= s) return TD3_HL_NONE;
    const char *t = info + s;
    size_t n = e - s;

    if (eq_ci_n(t, n, "c") || eq_ci_n(t, n, "h") || eq_ci_n(t, n, "cpp") ||
        eq_ci_n(t, n, "cc") || eq_ci_n(t, n, "cxx") || eq_ci_n(t, n, "hpp")) {
        return TD3_HL_C;
    }
    if (eq_ci_n(t, n, "python") || eq_ci_n(t, n, "py")) return TD3_HL_PYTHON;
    if (eq_ci_n(t, n, "rust") || eq_ci_n(t, n, "rs")) return TD3_HL_RUST;
    if (eq_ci_n(t, n, "bash") || eq_ci_n(t, n, "sh") ||
        eq_ci_n(t, n, "zsh") || eq_ci_n(t, n, "shell")) {
        return TD3_HL_BASH;
    }
    if (eq_ci_n(t, n, "toml")) return TD3_HL_TOML;
    if (eq_ci_n(t, n, "yaml") || eq_ci_n(t, n, "yml")) return TD3_HL_YAML;
    if (eq_ci_n(t, n, "json")) return TD3_HL_JSON;
    if (eq_ci_n(t, n, "sql")) return TD3_HL_SQL;
    if (eq_ci_n(t, n, "maxima") || eq_ci_n(t, n, "mac")) return TD3_HL_MAXIMA;
    if (eq_ci_n(t, n, "js") || eq_ci_n(t, n, "javascript") ||
        eq_ci_n(t, n, "ts") || eq_ci_n(t, n, "typescript")) {
        return TD3_HL_JS;
    }
    if (eq_ci_n(t, n, "md") || eq_ci_n(t, n, "markdown")) return TD3_HL_MARKDOWN;
    return TD3_HL_NONE;
}

static const char *const KW_C[] = {
    "auto", "break", "case", "const", "continue", "default", "do", "else",
    "enum", "extern", "for", "goto", "if", "inline", "register", "restrict",
    "return", "sizeof", "static", "struct", "switch", "typedef", "union",
    "volatile", "while", "class", "namespace", "template", "typename", "using",
    "public", "private", "protected", "virtual", "override", "new", "delete",
    "nullptr", "true", "false", "NULL", "include", "define", "ifdef", "ifndef",
    "endif", "pragma", "elif", NULL
};
static const char *const TY_C[] = {
    "void", "char", "short", "int", "long", "float", "double", "signed",
    "unsigned", "bool", "size_t", "ssize_t", "ptrdiff_t", "int8_t", "int16_t",
    "int32_t", "int64_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t",
    "FILE", "string", "vector", NULL
};

static const char *const KW_PY[] = {
    "and", "as", "assert", "async", "await", "break", "class", "continue",
    "def", "del", "elif", "else", "except", "finally", "for", "from", "global",
    "if", "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass",
    "raise", "return", "try", "while", "with", "yield", "True", "False", "None",
    "match", "case", NULL
};
static const char *const TY_PY[] = {
    "int", "float", "str", "bytes", "bool", "list", "dict", "set", "tuple",
    "object", "print", "len", "range", "enumerate", "zip", "map", "filter",
    "sum", "min", "max", "abs", "open", "isinstance", "type", "self", "cls", NULL
};

static const char *const KW_RS[] = {
    "as", "async", "await", "break", "const", "continue", "crate", "dyn",
    "else", "enum", "extern", "false", "fn", "for", "if", "impl", "in", "let",
    "loop", "match", "mod", "move", "mut", "pub", "ref", "return", "self",
    "Self", "static", "struct", "super", "trait", "true", "type", "unsafe",
    "use", "where", "while", NULL
};
static const char *const TY_RS[] = {
    "bool", "char", "str", "String", "Vec", "Option", "Result", "Box", "Rc",
    "Arc", "usize", "isize", "u8", "u16", "u32", "u64", "u128", "i8", "i16",
    "i32", "i64", "i128", "f32", "f64", "Some", "None", "Ok", "Err", NULL
};

static const char *const KW_SH[] = {
    "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done",
    "case", "esac", "in", "function", "return", "exit", "export", "local",
    "readonly", "unset", "shift", "source", "true", "false", NULL
};
static const char *const TY_SH[] = {
    "echo", "printf", "cd", "pwd", "ls", "cp", "mv", "rm", "mkdir", "cat",
    "grep", "sed", "awk", "find", "test", "chmod", "chown", "curl", "git", NULL
};

static const char *const KW_SQL[] = {
    "SELECT", "FROM", "WHERE", "INSERT", "INTO", "VALUES", "UPDATE", "SET",
    "DELETE", "CREATE", "TABLE", "ALTER", "DROP", "INDEX", "VIEW", "JOIN",
    "INNER", "LEFT", "RIGHT", "OUTER", "ON", "AS", "AND", "OR", "NOT", "NULL",
    "IS", "IN", "LIKE", "ORDER", "BY", "GROUP", "HAVING", "LIMIT", "OFFSET",
    "DISTINCT", "UNION", "ALL", "PRIMARY", "KEY", "FOREIGN", "REFERENCES",
    "BEGIN", "COMMIT", "ROLLBACK", "TRUE", "FALSE", NULL
};
static const char *const TY_SQL[] = {
    "INT", "INTEGER", "BIGINT", "REAL", "FLOAT", "DOUBLE", "NUMERIC", "TEXT",
    "VARCHAR", "CHAR", "BLOB", "BOOLEAN", "DATE", "TIMESTAMP", "COUNT", "SUM",
    "AVG", "MIN", "MAX", NULL
};

static const char *const KW_MAX[] = {
    "if", "then", "else", "elseif", "for", "thru", "step", "do", "while",
    "unless", "in", "and", "or", "not", "true", "false", "block", "local",
    "return", "lambda", "load", "batch", NULL
};
static const char *const TY_MAX[] = {
    "integrate", "diff", "limit", "sum", "product", "solve", "linsolve",
    "simplify", "ratsimp", "expand", "factor", "expand_wrt", "trigsimp",
    "matrix", "determinant", "invert", "eigenvalues", "plot2d", "plot3d",
    "tex", "float", "bfloat", "ev", "subst", "sin", "cos", "tan", "exp", "log",
    "sqrt", "pi", NULL
};

static const char *const KW_JS[] = {
    "async", "await", "break", "case", "catch", "class", "const", "continue",
    "default", "delete", "do", "else", "export", "extends", "false", "finally",
    "for", "from", "function", "if", "import", "in", "instanceof", "let", "new",
    "null", "of", "return", "static", "super", "switch", "this", "throw",
    "true", "try", "typeof", "undefined", "var", "void", "while", "yield",
    "interface", "type", "enum", "implements", "as", NULL
};
static const char *const TY_JS[] = {
    "Array", "Object", "String", "Number", "Boolean", "Promise", "Map", "Set",
    "RegExp", "Date", "Error", "Math", "JSON", "console", "any", "string",
    "number", "boolean", "unknown", "never", NULL
};

static const char *const KW_BOOL[] = {"true", "false", "null", "True", "False", "None", NULL};

static td3_hl_tok classify_ident(td3_hl_lang lang, const char *w, size_t wlen) {
    switch (lang) {
        case TD3_HL_C:
            if (in_word_list(w, wlen, KW_C, false)) return TD3_TOK_KEYWORD;
            if (in_word_list(w, wlen, TY_C, false)) return TD3_TOK_TYPE;
            break;
        case TD3_HL_PYTHON:
            if (in_word_list(w, wlen, KW_PY, false)) return TD3_TOK_KEYWORD;
            if (in_word_list(w, wlen, TY_PY, false)) return TD3_TOK_TYPE;
            break;
        case TD3_HL_RUST:
            if (in_word_list(w, wlen, KW_RS, false)) return TD3_TOK_KEYWORD;
            if (in_word_list(w, wlen, TY_RS, false)) return TD3_TOK_TYPE;
            break;
        case TD3_HL_BASH:
            if (in_word_list(w, wlen, KW_SH, false)) return TD3_TOK_KEYWORD;
            if (in_word_list(w, wlen, TY_SH, false)) return TD3_TOK_TYPE;
            break;
        case TD3_HL_SQL:
            if (in_word_list(w, wlen, KW_SQL, true)) return TD3_TOK_KEYWORD;
            if (in_word_list(w, wlen, TY_SQL, true)) return TD3_TOK_TYPE;
            break;
        case TD3_HL_MAXIMA:
            if (in_word_list(w, wlen, KW_MAX, false)) return TD3_TOK_KEYWORD;
            if (in_word_list(w, wlen, TY_MAX, false)) return TD3_TOK_TYPE;
            break;
        case TD3_HL_JS:
            if (in_word_list(w, wlen, KW_JS, false)) return TD3_TOK_KEYWORD;
            if (in_word_list(w, wlen, TY_JS, false)) return TD3_TOK_TYPE;
            break;
        case TD3_HL_TOML:
        case TD3_HL_YAML:
        case TD3_HL_JSON:
            if (in_word_list(w, wlen, KW_BOOL, false)) return TD3_TOK_KEYWORD;
            break;
        default:
            break;
    }
    return TD3_TOK_PLAIN;
}

static bool has_hash_comment(td3_hl_lang lang) {
    return lang == TD3_HL_PYTHON || lang == TD3_HL_BASH ||
           lang == TD3_HL_TOML || lang == TD3_HL_YAML;
}

static bool has_slash_comment(td3_hl_lang lang) {
    return lang == TD3_HL_C || lang == TD3_HL_RUST || lang == TD3_HL_JS;
}

static bool has_block_comment(td3_hl_lang lang) {
    return lang == TD3_HL_C || lang == TD3_HL_RUST || lang == TD3_HL_JS ||
           lang == TD3_HL_SQL || lang == TD3_HL_MAXIMA;
}

size_t td3_hl_scan_line(
    td3_hl_lang lang,
    const char *line,
    size_t len,
    td3_hl_state *state,
    td3_hl_span *out_spans,
    size_t max_spans
) {
    if (!line || len == 0 || !out_spans || max_spans == 0) return 0;
    if (lang == TD3_HL_NONE) {
        out_spans[0] = (td3_hl_span){0u, (uint32_t)len, TD3_TOK_PLAIN};
        return 1u;
    }

    td3_hl_state dummy = {0, 0};
    td3_hl_state *st = state ? state : &dummy;
    size_t count = 0;
    size_t i = 0;

    /* TOML section header: [section] or [[array]] */
    if (lang == TD3_HL_TOML && !st->in_block_comment && !st->in_triple_quote) {
        size_t p = 0;
        while (p < len && (line[p] == ' ' || line[p] == '\t')) p++;
        if (p < len && line[p] == '[') {
            if (p > 0) emit_span(out_spans, max_spans, &count, 0u, (uint32_t)p, TD3_TOK_PLAIN);
            size_t end = p;
            while (end < len && line[end] != '#') end++;
            emit_span(out_spans, max_spans, &count, (uint32_t)p, (uint32_t)end, TD3_TOK_TYPE);
            if (end < len) emit_span(out_spans, max_spans, &count, (uint32_t)end, (uint32_t)len, TD3_TOK_COMMENT);
            return count;
        }
    }

    /* Markdown heading / blockquote quick styling */
    if (lang == TD3_HL_MARKDOWN && !st->in_block_comment && !st->in_triple_quote) {
        size_t p = 0;
        while (p < len && (line[p] == ' ' || line[p] == '\t')) p++;
        if (p < len && line[p] == '#') {
            if (p > 0) emit_span(out_spans, max_spans, &count, 0u, (uint32_t)p, TD3_TOK_PLAIN);
            emit_span(out_spans, max_spans, &count, (uint32_t)p, (uint32_t)len, TD3_TOK_KEYWORD);
            return count;
        }
        if (p < len && line[p] == '>') {
            if (p > 0) emit_span(out_spans, max_spans, &count, 0u, (uint32_t)p, TD3_TOK_PLAIN);
            emit_span(out_spans, max_spans, &count, (uint32_t)p, (uint32_t)len, TD3_TOK_COMMENT);
            return count;
        }
    }

    /* Track line start for TOML/YAML key highlighting */
    bool at_line_key = (lang == TD3_HL_TOML || lang == TD3_HL_YAML);
    size_t lead_ws = 0;
    while (lead_ws < len && (line[lead_ws] == ' ' || line[lead_ws] == '\t')) lead_ws++;

    while (i < len) {
        /* Continuing multiline block comment */
        if (st->in_block_comment) {
            size_t start = i;
            while (i < len) {
                if (line[i] == '*' && i + 1u < len && line[i + 1u] == '/') {
                    i += 2u;
                    st->in_block_comment = 0;
                    break;
                }
                i++;
            }
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_COMMENT);
            continue;
        }

        /* Continuing Python triple-quoted string */
        if (st->in_triple_quote != 0) {
            char q = (st->in_triple_quote == 2) ? '"' : '\'';
            size_t start = i;
            while (i < len) {
                if (line[i] == '\\' && i + 1u < len) {
                    i += 2u;
                    continue;
                }
                if (line[i] == q && i + 2u < len && line[i + 1u] == q && line[i + 2u] == q) {
                    i += 3u;
                    st->in_triple_quote = 0;
                    break;
                }
                i++;
            }
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_STRING);
            continue;
        }

        unsigned char c = (unsigned char)line[i];

        /* Whitespace */
        if (c == ' ' || c == '\t' || c == '\r') {
            size_t start = i;
            while (i < len && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) i++;
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_PLAIN);
            continue;
        }

        /* C preprocessor line starting with # */
        if (lang == TD3_HL_C && c == '#' && i == lead_ws) {
            size_t start = i++;
            while (i < len && (line[i] == ' ' || line[i] == '\t')) i++;
            while (i < len && is_ident_cont((unsigned char)line[i])) i++;
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_KEYWORD);
            continue;
        }

        /* Hash comments */
        if (has_hash_comment(lang) && c == '#') {
            emit_span(out_spans, max_spans, &count, (uint32_t)i, (uint32_t)len, TD3_TOK_COMMENT);
            break;
        }

        /* Slash line comments */
        if (has_slash_comment(lang) && c == '/' && i + 1u < len && line[i + 1u] == '/') {
            emit_span(out_spans, max_spans, &count, (uint32_t)i, (uint32_t)len, TD3_TOK_COMMENT);
            break;
        }

        /* SQL -- comments */
        if (lang == TD3_HL_SQL && c == '-' && i + 1u < len && line[i + 1u] == '-') {
            emit_span(out_spans, max_spans, &count, (uint32_t)i, (uint32_t)len, TD3_TOK_COMMENT);
            break;
        }

        /* Block comments */
        if (has_block_comment(lang) && c == '/' && i + 1u < len && line[i + 1u] == '*') {
            size_t start = i;
            i += 2u;
            st->in_block_comment = 1;
            while (i < len) {
                if (line[i] == '*' && i + 1u < len && line[i + 1u] == '/') {
                    i += 2u;
                    st->in_block_comment = 0;
                    break;
                }
                i++;
            }
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_COMMENT);
            continue;
        }

        /* Python triple-quoted strings */
        if (lang == TD3_HL_PYTHON && (c == '"' || c == '\'') &&
            i + 2u < len && line[i + 1u] == (char)c && line[i + 2u] == (char)c) {
            char q = (char)c;
            size_t start = i;
            i += 3u;
            st->in_triple_quote = (q == '"') ? 2 : 1;
            while (i < len) {
                if (line[i] == '\\' && i + 1u < len) {
                    i += 2u;
                    continue;
                }
                if (line[i] == q && i + 2u < len && line[i + 1u] == q && line[i + 2u] == q) {
                    i += 3u;
                    st->in_triple_quote = 0;
                    break;
                }
                i++;
            }
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_STRING);
            continue;
        }

        /* Quoted strings */
        if (c == '"' || c == '\'' || (lang == TD3_HL_JS && c == '`')) {
            char q = (char)c;
            size_t start = i++;
            while (i < len) {
                if (line[i] == '\\' && q != '\'' && i + 1u < len) {
                    i += 2u;
                    continue;
                }
                if (line[i] == q) {
                    i++;
                    break;
                }
                i++;
            }
            td3_hl_tok kind = TD3_TOK_STRING;
            if (lang == TD3_HL_JSON && q == '"') {
                size_t p = i;
                while (p < len && (line[p] == ' ' || line[p] == '\t')) p++;
                if (p < len && line[p] == ':') kind = TD3_TOK_TYPE;
            }
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, kind);
            at_line_key = false;
            continue;
        }

        /* Numbers */
        if (isdigit(c)) {
            size_t start = i++;
            if (c == '0' && i < len && (line[i] == 'x' || line[i] == 'X' || line[i] == 'b' || line[i] == 'B')) {
                i++;
                while (i < len && (isxdigit((unsigned char)line[i]) || line[i] == '_')) i++;
            } else {
                while (i < len && (isdigit((unsigned char)line[i]) || line[i] == '.' || line[i] == '_')) i++;
                if (i < len && (line[i] == 'e' || line[i] == 'E')) {
                    size_t ep = i + 1u;
                    if (ep < len && (line[ep] == '+' || line[ep] == '-')) ep++;
                    if (ep < len && isdigit((unsigned char)line[ep])) {
                        i = ep;
                        while (i < len && isdigit((unsigned char)line[i])) i++;
                    }
                }
                while (i < len && (line[i] == 'u' || line[i] == 'U' || line[i] == 'l' || line[i] == 'L' ||
                                   line[i] == 'f' || line[i] == 'F')) i++;
            }
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_NUMBER);
            at_line_key = false;
            continue;
        }

        /* Identifiers / keywords */
        if (is_ident_start(c)) {
            size_t start = i++;
            while (i < len && (is_ident_cont((unsigned char)line[i]) ||
                               ((lang == TD3_HL_TOML || lang == TD3_HL_YAML) && line[i] == '-'))) {
                i++;
            }
            td3_hl_tok kind = classify_ident(lang, line + start, i - start);
            if (at_line_key && start == lead_ws) {
                size_t p = i;
                while (p < len && (line[p] == ' ' || line[p] == '\t')) p++;
                if (lang == TD3_HL_TOML && p < len && (line[p] == '=' || line[p] == '.')) {
                    kind = TD3_TOK_KEYWORD;
                } else if (lang == TD3_HL_YAML && p < len && line[p] == ':') {
                    kind = TD3_TOK_KEYWORD;
                }
                at_line_key = false;
            }
            emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, kind);
            continue;
        }

        /* Punctuation / operators */
        if (is_punct_char(c)) {
            emit_span(out_spans, max_spans, &count, (uint32_t)i, (uint32_t)(i + 1u), TD3_TOK_PUNCT);
            i++;
            at_line_key = false;
            continue;
        }

        /* Any other byte (including UTF-8 multibyte sequences) */
        size_t start = i++;
        while (i < len && ((unsigned char)line[i] & 0xC0u) == 0x80u) i++;
        emit_span(out_spans, max_spans, &count, (uint32_t)start, (uint32_t)i, TD3_TOK_PLAIN);
        at_line_key = false;
    }

    return count;
}
