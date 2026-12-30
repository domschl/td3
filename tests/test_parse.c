#include "core/td3_mem.h"
#include "doc/td3_math_parse.h"
#include "doc/td3_parse.h"
#include "test_common.h"

#include <string.h>

static void test_frontmatter_and_blocks(void) {
    const char *md =
        "---\n"
        "uuid: 1234-5678\n"
        "creation_date: 2026-12-27\n"
        "context: notes/test.md\n"
        "title: Sample Note\n"
        "tags: [alpha, beta]\n"
        "---\n"
        "# Heading One\n"
        "\n"
        "Hello <b>html</b> and `code $not_math$` and $E = mc^2$ with [[Target]] and [[Id|Label]].\n"
        "\n"
        "- [ ] todo\n"
        "- [x] done\n"
        "\n"
        "> quote line\n"
        "\n"
        "$$\n"
        "\\frac{a}{b} + \\sum_{i=1}^{n} \\sqrt{x_i} + \\begin{pmatrix} 1 & 2 \\\\ 3 & 4 \\end{pmatrix}\n"
        "$$\n"
        "\n"
        "| Col A | Col B | Col C |\n"
        "| :--- | :---: | ---: |\n"
        "| 1 | 2 | 3 |\n"
        "\n"
        "```c\n"
        "int x = 1;\n"
        "```\n"
        "\n"
        "---\n";

    td3_arena arena;
    td3_arena_init(&arena, 64u * 1024u);

    td3_doc *doc = td3_parse_document(md, strlen(md), &arena);
    TD3_ASSERT(doc != NULL);
    TD3_ASSERT(doc->frontmatter.present);
    TD3_ASSERT(doc->frontmatter.uuid && strcmp(doc->frontmatter.uuid, "1234-5678") == 0);
    TD3_ASSERT(doc->frontmatter.creation_date && strcmp(doc->frontmatter.creation_date, "2026-12-27") == 0);
    TD3_ASSERT(doc->frontmatter.context && strcmp(doc->frontmatter.context, "notes/test.md") == 0);
    TD3_ASSERT(doc->frontmatter.title && strcmp(doc->frontmatter.title, "Sample Note") == 0);
    TD3_ASSERT_EQ(doc->frontmatter.tag_count, 2);

    td3_block *b = doc->first_block;
    TD3_ASSERT(b && b->kind == TD3_BLK_HEADING && b->heading_level == 1);
    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_PARAGRAPH);

    bool saw_html_literal = false;
    bool saw_code = false;
    bool saw_math = false;
    int wikilinks = 0;
    for (td3_inline *inl = b->inlines; inl; inl = inl->next) {
        TD3_ASSERT(inl->byte_end >= inl->byte_start);
        if (inl->kind == TD3_INL_TEXT && strstr(inl->text, "<b>html</b>")) saw_html_literal = true;
        if (inl->kind == TD3_INL_CODE && strstr(inl->text, "$not_math$")) saw_code = true;
        if (inl->kind == TD3_INL_MATH && inl->math != NULL) saw_math = true;
        if (inl->kind == TD3_INL_WIKILINK) wikilinks++;
    }
    TD3_ASSERT(saw_html_literal);
    TD3_ASSERT(saw_code);
    TD3_ASSERT(saw_math);
    TD3_ASSERT_EQ(wikilinks, 2);

    /* Underscore italic/bold with word-boundary guard */
    const char *em_md = "Plain _italic_ and __bold__ plus foo_bar_baz.\n";
    td3_doc *edoc = td3_parse_document(em_md, strlen(em_md), &arena);
    TD3_ASSERT(edoc && edoc->first_block && edoc->first_block->kind == TD3_BLK_PARAGRAPH);
    bool saw_em = false, saw_strong = false, saw_snake = false;
    for (td3_inline *inl = edoc->first_block->inlines; inl; inl = inl->next) {
        if (inl->kind == TD3_INL_EM) saw_em = true;
        if (inl->kind == TD3_INL_STRONG) saw_strong = true;
        if (inl->kind == TD3_INL_TEXT && strstr(inl->text, "foo_bar_baz")) saw_snake = true;
    }
    TD3_ASSERT(saw_em);
    TD3_ASSERT(saw_strong);
    TD3_ASSERT(saw_snake);

    /* Image syntax: ![alt](local/path/to/img.png) */
    const char *img_md = "![Diagram](images/test.png)\n";
    td3_doc *idoc = td3_parse_document(img_md, strlen(img_md), &arena);
    TD3_ASSERT(idoc && idoc->first_block && idoc->first_block->inlines);
    td3_inline *i_inl = idoc->first_block->inlines;
    TD3_ASSERT(i_inl->kind == TD3_INL_IMAGE);
    TD3_ASSERT(i_inl->text && strcmp(i_inl->text, "Diagram") == 0);
    TD3_ASSERT(i_inl->target && strcmp(i_inl->target, "images/test.png") == 0);

    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_LIST);
    TD3_ASSERT(b->first_child && b->first_child->is_task && !b->first_child->task_checked);
    TD3_ASSERT(b->first_child->next && b->first_child->next->is_task && b->first_child->next->task_checked);

    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_BLOCKQUOTE);

    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_MATH_DISPLAY && b->math != NULL);
    bool saw_frac = false, saw_bigop = false, saw_mat = false;
    for (td3_math_node *m = b->math->first_child; m; m = m->next) {
        if (m->kind == TD3_MATH_FRAC) saw_frac = true;
        if (m->kind == TD3_MATH_BIGOP) saw_bigop = true;
        if (m->kind == TD3_MATH_MATRIX && m->rows == 2 && m->cols == 2) saw_mat = true;
    }
    TD3_ASSERT(saw_frac);
    TD3_ASSERT(saw_bigop);
    TD3_ASSERT(saw_mat);

    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_TABLE);
    TD3_ASSERT_EQ(b->table_rows, 2);
    TD3_ASSERT_EQ(b->table_cols, 3);
    TD3_ASSERT_EQ(b->table_aligns[0], TD3_ALIGN_LEFT);
    TD3_ASSERT_EQ(b->table_aligns[1], TD3_ALIGN_CENTER);
    TD3_ASSERT_EQ(b->table_aligns[2], TD3_ALIGN_RIGHT);

    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_CODE_FENCE);
    TD3_ASSERT(b->info && strcmp(b->info, "c") == 0);

    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_HR);

    td3_arena_destroy(&arena);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
}

static void test_table_interrupts_paragraph(void) {
    td3_arena arena;
    td3_arena_init(&arena, 16u * 1024u);
    const char *src =
        "Intro line\n"
        "| A | B |\n"
        "| --- | --- |\n"
        "| 1 | 2 |\n";
    td3_doc *doc = td3_parse_document(src, strlen(src), &arena);
    TD3_ASSERT(doc != NULL);
    td3_block *b = doc->first_block;
    TD3_ASSERT(b && b->kind == TD3_BLK_PARAGRAPH);
    b = b->next;
    TD3_ASSERT(b && b->kind == TD3_BLK_TABLE);
    TD3_ASSERT_EQ(b->table_rows, 2);
    td3_arena_destroy(&arena);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
}

static void test_deep_nesting_bounds(void) {
    td3_arena arena;
    td3_arena_init(&arena, 32u * 1024u);

    /* 200 nested LaTeX braces */
    char latex[512];
    size_t pos = 0;
    for (int i = 0; i < 200; ++i) latex[pos++] = '{';
    latex[pos++] = 'x';
    for (int i = 0; i < 200; ++i) latex[pos++] = '}';
    latex[pos] = '\0';
    td3_math_node *mn = td3_math_parse(latex, pos, &arena);
    TD3_ASSERT(mn != NULL);

    /* 200 nested Markdown blockquotes */
    char md[512];
    pos = 0;
    for (int i = 0; i < 200; ++i) {
        md[pos++] = '>';
        md[pos++] = ' ';
    }
    md[pos++] = 'x';
    md[pos++] = '\n';
    md[pos] = '\0';
    td3_doc *doc = td3_parse_document(md, pos, &arena);
    TD3_ASSERT(doc != NULL);

    td3_arena_destroy(&arena);
    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
}

int main(void) {
    test_frontmatter_and_blocks();
    test_table_interrupts_paragraph();
    test_deep_nesting_bounds();
    if (g_td3_test_failures != 0) return 1;
    printf("test_parse: OK\n");
    return 0;
}
