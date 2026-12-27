#include "core/td3_mem.h"
#include "doc/td3_layout.h"
#include "doc/td3_parse.h"
#include "test_common.h"
#include "text/td3_font.h"

#include <string.h>

int main(void) {
    td3_font_system *sys = td3_font_system_create();
    TD3_ASSERT(sys != NULL);
    if (!sys) return 1;

    td3_font_set fonts;
    bool ok = td3_font_set_init(&fonts, sys, 1024u);
    TD3_ASSERT(ok);
    if (!ok) {
        td3_font_system_destroy(sys);
        return 1;
    }

    const char *md =
        "---\n"
        "uuid: test-uuid\n"
        "context: docs/layout.md\n"
        "---\n"
        "# Layout Test\n"
        "\n"
        "Inline math $\\frac{\\alpha}{\\beta} + x_i^2$ inside a wrapped paragraph.\n"
        "\n"
        "$$\n"
        "\\sum_{k=1}^{n} k = \\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}\n"
        "$$\n"
        "\n"
        "| Key | Value |\n"
        "| :--- | ---: |\n"
        "| A | 100 |\n"
        "| B | 200 |\n";

    td3_arena arena;
    td3_arena_init(&arena, 128u * 1024u);

    td3_doc *doc = td3_parse_document(md, strlen(md), &arena);
    td3_box *root = td3_layout_document(doc, &fonts, 600.0f, &arena);
    TD3_ASSERT(root != NULL);
    TD3_ASSERT(root->width > 0.0f);
    TD3_ASSERT(root->height > 100.0f);

    const size_t max_r = 4096u;
    const size_t max_t = 16384u;
    td3_rect_vert *rects = (td3_rect_vert *)td3_alloc(max_r * sizeof(*rects));
    td3_glyph_vert *text = (td3_glyph_vert *)td3_alloc(max_t * sizeof(*text));
    size_t rc = 0, tc = 0;

    td3_layout_emit_2d(root, 0.0f, 0.0f, rects, max_r, &rc, text, max_t, &tc);
    TD3_ASSERT(rc > 0);
    TD3_ASSERT(tc > 0);

    for (size_t i = 0; i < tc; ++i) {
        TD3_ASSERT(text[i].pos.y >= -40.0f);
        TD3_ASSERT(text[i].pos.y <= root->height + 40.0f);
    }

    /* Regression: math vertical bounds must stay tight around box [0, height+depth] */
    const char *expr = "\\frac{\\alpha}{\\beta} + \\sum_{k=1}^{n} x_k^2 = \\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}";
    td3_math_node *mn = td3_math_parse(expr, strlen(expr), &arena);
    td3_box *mb = td3_layout_math(mn, &fonts, true, (td3_vec4){1.0f, 1.0f, 1.0f, 1.0f}, &arena);
    TD3_ASSERT(mb != NULL);
    size_t mrc = 0, mtc = 0;
    td3_layout_emit_2d(mb, 0.0f, 0.0f, rects, max_r, &mrc, text, max_t, &mtc);
    TD3_ASSERT(mtc > 0);
    TD3_ASSERT(mrc > 0);
    float m_total_h = mb->height + mb->depth;
    for (size_t i = 0; i < mtc; ++i) {
        TD3_ASSERT(text[i].pos.y >= -6.0f);
        TD3_ASSERT(text[i].pos.y <= m_total_h + 6.0f);
    }
    for (size_t i = 0; i < mrc; ++i) {
        TD3_ASSERT(rects[i].pos.y >= -6.0f);
        TD3_ASSERT(rects[i].pos.y <= m_total_h + 6.0f);
    }

    size_t rc3 = 0, tc3 = 0;
    td3_layout_emit_3d(root, (td3_vec3){0, 0, 0}, (td3_vec3){1, 0, 0}, (td3_vec3){0, -1, 0},
                       0.01f, rects, max_r, &rc3, text, max_t, &tc3);
    TD3_ASSERT_EQ(rc3, rc);
    TD3_ASSERT_EQ(tc3, tc);

    uint32_t hit_off = 0;
    bool hit = td3_layout_hit_test(root, 40.0f, 40.0f, &hit_off);
    TD3_ASSERT(hit);

    float root_h = root->height;

    td3_free(text);
    td3_free(rects);
    td3_arena_destroy(&arena);
    td3_font_set_destroy(&fonts);
    td3_font_system_destroy(sys);

    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);

    if (g_td3_test_failures != 0) return 1;
    printf("test_layout: OK (h=%.1f, rects=%zu, text_verts=%zu, hit=%u)\n",
           (double)root_h, rc, tc, hit_off);
    return 0;
}
