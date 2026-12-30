#include "core/td3_mem.h"
#include "doc/td3_highlight.h"
#include "test_common.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

static bool has_tok(const td3_hl_span *spans, size_t n, const char *line, td3_hl_tok kind, const char *needle) {
    size_t nlen = strlen(needle);
    for (size_t i = 0; i < n; ++i) {
        if (spans[i].kind != kind) continue;
        size_t slen = spans[i].end - spans[i].start;
        if (slen >= nlen) {
            for (size_t p = 0; p + nlen <= slen; ++p) {
                if (memcmp(line + spans[i].start + p, needle, nlen) == 0) return true;
            }
        }
    }
    return false;
}

int main(void) {
    td3_hl_span sp[64];
    td3_hl_state st = {0};

    /* Language detection including fence attributes */
    TD3_ASSERT_EQ(td3_hl_detect_lang("python :run :autorun", 20u), TD3_HL_PYTHON);
    TD3_ASSERT_EQ(td3_hl_detect_lang("py", 2u), TD3_HL_PYTHON);
    TD3_ASSERT_EQ(td3_hl_detect_lang("c", 1u), TD3_HL_C);
    TD3_ASSERT_EQ(td3_hl_detect_lang("toml", 4u), TD3_HL_TOML);
    TD3_ASSERT_EQ(td3_hl_detect_lang("maxima :run :format=latex", 25u), TD3_HL_MAXIMA);
    TD3_ASSERT_EQ(td3_hl_detect_lang("unknown", 7u), TD3_HL_NONE);
    TD3_ASSERT_EQ(td3_hl_detect_lang("", 0u), TD3_HL_NONE);

    /* C multiline block comment */
    st = (td3_hl_state){0};
    const char *c1 = "int x = 42; /* start";
    size_t n1 = td3_hl_scan_line(TD3_HL_C, c1, strlen(c1), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, n1, c1, TD3_TOK_TYPE, "int"));
    TD3_ASSERT(has_tok(sp, n1, c1, TD3_TOK_NUMBER, "42"));
    TD3_ASSERT(has_tok(sp, n1, c1, TD3_TOK_COMMENT, "/* start"));
    TD3_ASSERT_EQ(st.in_block_comment, 1);

    const char *c2 = "still comment */ return x;";
    size_t n2 = td3_hl_scan_line(TD3_HL_C, c2, strlen(c2), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, n2, c2, TD3_TOK_COMMENT, "still comment */"));
    TD3_ASSERT(has_tok(sp, n2, c2, TD3_TOK_KEYWORD, "return"));
    TD3_ASSERT_EQ(st.in_block_comment, 0);

    /* Python triple-quoted string */
    st = (td3_hl_state){0};
    const char *p1 = "s = \"\"\"hello";
    size_t np1 = td3_hl_scan_line(TD3_HL_PYTHON, p1, strlen(p1), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, np1, p1, TD3_TOK_STRING, "\"\"\"hello"));
    TD3_ASSERT_EQ(st.in_triple_quote, 2);

    const char *p2 = "world\"\"\" # comment";
    size_t np2 = td3_hl_scan_line(TD3_HL_PYTHON, p2, strlen(p2), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, np2, p2, TD3_TOK_STRING, "world\"\"\""));
    TD3_ASSERT(has_tok(sp, np2, p2, TD3_TOK_COMMENT, "# comment"));
    TD3_ASSERT_EQ(st.in_triple_quote, 0);

    /* TOML section & key/value */
    st = (td3_hl_state){0};
    const char *t1 = "[document]";
    size_t nt1 = td3_hl_scan_line(TD3_HL_TOML, t1, strlen(t1), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, nt1, t1, TD3_TOK_TYPE, "[document]"));

    const char *t2 = "font_size = 24 # px";
    size_t nt2 = td3_hl_scan_line(TD3_HL_TOML, t2, strlen(t2), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, nt2, t2, TD3_TOK_KEYWORD, "font_size"));
    TD3_ASSERT(has_tok(sp, nt2, t2, TD3_TOK_NUMBER, "24"));
    TD3_ASSERT(has_tok(sp, nt2, t2, TD3_TOK_COMMENT, "# px"));

    /* JSON key vs string */
    st = (td3_hl_state){0};
    const char *j1 = "{\"name\": \"td3\", \"ok\": true}";
    size_t nj1 = td3_hl_scan_line(TD3_HL_JSON, j1, strlen(j1), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, nj1, j1, TD3_TOK_TYPE, "\"name\""));
    TD3_ASSERT(has_tok(sp, nj1, j1, TD3_TOK_STRING, "\"td3\""));
    TD3_ASSERT(has_tok(sp, nj1, j1, TD3_TOK_KEYWORD, "true"));

    /* Unterminated string + UTF-8 safety */
    st = (td3_hl_state){0};
    const char *u1 = "print(\"αβγ — unterminated";
    size_t nu1 = td3_hl_scan_line(TD3_HL_PYTHON, u1, strlen(u1), &st, sp, 64u);
    TD3_ASSERT(nu1 >= 2u);
    TD3_ASSERT_EQ(sp[nu1 - 1u].end, (uint32_t)strlen(u1));

    /* SQL case-insensitive keyword */
    st = (td3_hl_state){0};
    const char *s1 = "select count(*) from notes -- end";
    size_t ns1 = td3_hl_scan_line(TD3_HL_SQL, s1, strlen(s1), &st, sp, 64u);
    TD3_ASSERT(has_tok(sp, ns1, s1, TD3_TOK_KEYWORD, "select"));
    TD3_ASSERT(has_tok(sp, ns1, s1, TD3_TOK_TYPE, "count"));
    TD3_ASSERT(has_tok(sp, ns1, s1, TD3_TOK_COMMENT, "-- end"));

    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);

    if (g_td3_test_failures != 0) return 1;
    printf("test_highlight: OK\n");
    return 0;
}
