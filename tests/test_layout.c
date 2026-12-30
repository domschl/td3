#include "core/td3_mem.h"
#include "doc/td3_layout.h"
#include "doc/td3_image.h"
#include "doc/td3_parse.h"
#include "test_common.h"
#include "text/td3_font.h"

#include <stdio.h>
#include <string.h>

static int count_strokes(const td3_box *b) {
    if (!b) return 0;
    int n = (b->kind == TD3_BOX_STROKE) ? 1 : 0;
    for (const td3_box *c = b->first_child; c; c = c->next) {
        n += count_strokes(c);
    }
    return n;
}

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

    /* Math serif italic convention: variables & lowercase Greek italic, digits & uppercase Greek upright */
    const char *it_expr = "x + 2 = \\alpha + \\Gamma";
    td3_math_node *imn = td3_math_parse(it_expr, strlen(it_expr), &arena);
    td3_box *imb = td3_layout_math(imn, &fonts, false, (td3_vec4){1.0f, 1.0f, 1.0f, 1.0f}, &arena);
    TD3_ASSERT(imb != NULL);
    int italic_hits = 0, upright_hits = 0;
    for (td3_box *c = imb->first_child; c; c = c->next) {
        if (c->kind == TD3_BOX_GLYPH_RUN) {
            if (c->font_id == TD3_FONT_BODY_ITALIC) italic_hits++;
            if (c->font_id == TD3_FONT_BODY) upright_hits++;
        }
    }
    TD3_ASSERT(italic_hits >= 2);  /* x, alpha */
    TD3_ASSERT(upright_hits >= 2); /* 2, Gamma, +, = */

    /* Scalable sqrt uses pure vector strokes (no glyph concatenation) */
    const char *sq_expr = "\\sqrt{\\frac{a}{b}}";
    td3_math_node *sqn = td3_math_parse(sq_expr, strlen(sq_expr), &arena);
    td3_box *sqb = td3_layout_math(sqn, &fonts, true, (td3_vec4){1.0f, 1.0f, 1.0f, 1.0f}, &arena);
    TD3_ASSERT(sqb != NULL);
    int stroke_count = count_strokes(sqb);
    TD3_ASSERT(stroke_count >= 4);
    size_t sq_rc = 0, sq_tc = 0;
    td3_layout_emit_2d(sqb, 0.0f, 0.0f, rects, max_r, &sq_rc, text, max_t, &sq_tc);
    TD3_ASSERT(sq_rc >= 24u); /* 4 radical strokes + fraction bar */

    size_t rc3 = 0, tc3 = 0;
    td3_layout_emit_3d(root, (td3_vec3){0, 0, 0}, (td3_vec3){1, 0, 0}, (td3_vec3){0, -1, 0},
                       0.01f, rects, max_r, &rc3, text, max_t, &tc3);
    TD3_ASSERT_EQ(rc3, rc);
    TD3_ASSERT_EQ(tc3, tc);

    uint32_t hit_off = 0;
    bool hit = td3_layout_hit_test(root, 40.0f, 40.0f, &hit_off);
    TD3_ASSERT(hit);

    /* Bold must stay at body size (strictly smaller than heading size) */
    const char *bold_md = "# Heading\n\nNormal **bold** text.\n";
    td3_doc *bdoc = td3_parse_document(bold_md, strlen(bold_md), &arena);
    td3_box *broot = td3_layout_document(bdoc, &fonts, 400.0f, &arena);
    TD3_ASSERT(broot != NULL);
    td3_box *hblk = broot->first_child;
    td3_box *pblk = hblk ? hblk->next : NULL;
    TD3_ASSERT(hblk && pblk);
    if (hblk && pblk && hblk->first_child && pblk->first_child) {
        td3_box *hline = hblk->first_child;
        td3_box *pline = pblk->first_child;
        bool saw_bold = false;
        for (td3_box *c = pline->first_child; c; c = c->next) {
            if (c->kind == TD3_BOX_GLYPH_RUN && c->font_id == TD3_FONT_BODY_BOLD) {
                saw_bold = true;
                TD3_ASSERT(c->height < hline->height);
            }
        }
        TD3_ASSERT(saw_bold);
    }

    /* Long Tibetan text without ASCII spaces must wrap within max_width + clipping pad */
    const char *tib_md =
        "བོད་སྐད་ཀྱི་ཚིག་གྲུབ་བོད་སྐད་ཀྱི་ཚིག་གྲུབ་"
        "བོད་སྐད་ཀྱི་ཚིག་གྲུབ་བོད་སྐད་ཀྱི་ཚིག་གྲུབ་"
        "བོད་སྐད་ཀྱི་ཚིག་གྲུབ་བོད་སྐད་ཀྱི་ཚིག་གྲུབ་";
    td3_doc *tdoc = td3_parse_document(tib_md, strlen(tib_md), &arena);
    td3_box *troot = td3_layout_document(tdoc, &fonts, 400.0f, &arena);
    TD3_ASSERT(troot != NULL);
    size_t trc = 0, ttc = 0;
    td3_layout_emit_2d(troot, 0.0f, 0.0f, rects, max_r, &trc, text, max_t, &ttc);
    TD3_ASSERT(ttc > 0);
    for (size_t i = 0; i < ttc; ++i) {
        TD3_ASSERT(text[i].pos.x <= 408.0f + 24.0f);
    }

    /* Underscore italic uses TD3_FONT_BODY_ITALIC */
    const char *it_md = "Normal _italic_ word.\n";
    td3_doc *idoc = td3_parse_document(it_md, strlen(it_md), &arena);
    td3_box *iroot = td3_layout_document(idoc, &fonts, 400.0f, &arena);
    bool saw_italic_font = false;
    if (iroot && iroot->first_child && iroot->first_child->first_child) {
        for (td3_box *c = iroot->first_child->first_child->first_child; c; c = c->next) {
            if (c->kind == TD3_BOX_GLYPH_RUN && c->font_id == TD3_FONT_BODY_ITALIC) {
                saw_italic_font = true;
            }
        }
    }
    TD3_ASSERT(saw_italic_font);

    /* Wikilink hit-testing returns target; external link returns NULL */
    const char *lnk_md = "[[Target|Label]] and [Ext](https://example.com)\n";
    td3_doc *ldoc = td3_parse_document(lnk_md, strlen(lnk_md), &arena);
    td3_box *lroot = td3_layout_document(ldoc, &fonts, 400.0f, &arena);
    TD3_ASSERT(lroot != NULL);
    const char *wl_hit = td3_layout_hit_test_link(lroot, 12.0f, 12.0f);
    TD3_ASSERT(wl_hit != NULL && strcmp(wl_hit, "Target") == 0);
    const char *ext_hit = td3_layout_hit_test_link(lroot, 140.0f, 12.0f);
    TD3_ASSERT(ext_hit == NULL);

    /* 3D scroll windowing emits cleanly within [0, view_h] */
    size_t wrc = 0, wtc = 0;
    td3_layout_emit_3d_window(root, (td3_vec3){0, 0, 0}, (td3_vec3){1, 0, 0}, (td3_vec3){0, -1, 0},
                              1.0f, 20.0f, 120.0f, rects, max_r, &wrc, text, max_t, &wtc);
    TD3_ASSERT(wrc > 0);
    for (size_t i = 0; i < wtc; ++i) {
        TD3_ASSERT(text[i].pos.y <= 1.0f);
        TD3_ASSERT(text[i].pos.y >= -121.0f);
    }

    /* Image probe, decode, layout, and quad emission using a tiny valid 1x1 PNG */
    static const unsigned char tiny_png[69] = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A,
        0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x02, 0x00, 0x00, 0x00, 0x90, 0x77, 0x53,
        0xDE, 0x00, 0x00, 0x00, 0x0C, 0x49, 0x44, 0x41,
        0x54, 0x08, 0xD7, 0x63, 0xF8, 0xCF, 0xC0, 0x00,
        0x00, 0x03, 0x01, 0x01, 0x00, 0x18, 0xDD, 0x8D,
        0xB0, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E,
        0x44, 0xAE, 0x42, 0x60, 0x82
    };
    const char *tmp_img = "/tmp/td3_test_img.png";
    FILE *img_fp = fopen(tmp_img, "wb");
    TD3_ASSERT(img_fp != NULL);
    if (img_fp) {
        fwrite(tiny_png, 1, sizeof(tiny_png), img_fp);
        fclose(img_fp);
        uint32_t iw = 0, ih = 0;
        TD3_ASSERT(td3_image_probe_size(tmp_img, &iw, &ih));
        TD3_ASSERT_EQ(iw, 1u);
        TD3_ASSERT_EQ(ih, 1u);
        td3_image_data decoded = {0};
        TD3_ASSERT(td3_image_load_file(tmp_img, 1024u, &decoded));
        TD3_ASSERT(decoded.rgba != NULL);
        td3_image_free(&decoded);

        const char *img_md = "![Box](/tmp/td3_test_img.png)\n";
        td3_doc *img_doc = td3_parse_document(img_md, strlen(img_md), &arena);
        td3_box *img_root = td3_layout_document_ex(img_doc, &fonts, 400.0f, NULL, NULL, &arena);
        td3_image_quad iquads[4];
        size_t irc = 0, itc = 0, iqc = 0;
        td3_layout_emit_3d_window_ex(img_root, (td3_vec3){0, 0, 0}, (td3_vec3){1, 0, 0}, (td3_vec3){0, -1, 0},
                                     1.0f, 0.0f, 400.0f, rects, max_r, &irc, text, max_t, &itc,
                                     iquads, 4u, &iqc);
        TD3_ASSERT_EQ(iqc, 1u);
        TD3_ASSERT(iquads[0].uv0.y >= 0.0f && iquads[0].uv1.y <= 1.0f);
        remove(tmp_img);
    }

    /* Wide 6-column table fits/clips cleanly within max_width + card padding */
    const char *tbl_md =
        "| Yr | Name | Category | Description with longer text | Status | Notes |\n"
        "| --- | --- | --- | --- | --- | --- |\n"
        "| 2026 | Alpha | Core | Verylongunbreakabletokenexceedingcolumn | Done | Extra remarks here |\n";
    td3_doc *tbldoc = td3_parse_document(tbl_md, strlen(tbl_md), &arena);
    td3_box *tblroot = td3_layout_document(tbldoc, &fonts, 500.0f, &arena);
    TD3_ASSERT(tblroot != NULL);
    size_t tbl_rc = 0, tbl_tc = 0;
    td3_layout_emit_2d(tblroot, 0.0f, 0.0f, rects, max_r, &tbl_rc, text, max_t, &tbl_tc);
    TD3_ASSERT(tbl_rc > 0 && tbl_tc > 0);
    for (size_t i = 0; i < tbl_rc; ++i) {
        TD3_ASSERT(rects[i].pos.x <= 500.0f + 24.0f + 8.0f);
    }
    for (size_t i = 0; i < tbl_tc; ++i) {
        TD3_ASSERT(text[i].pos.x <= 500.0f + 24.0f + 8.0f);
    }

    /* Date column must stay on a single line next to a long prose column */
    const char *date_tbl_md =
        "| Date | Event |\n"
        "| --- | --- |\n"
        "| 1993-01-04 | This is a very long multi-word event description that spans many words and should wrap cleanly inside the second column without starving the date column at all. |\n";
    td3_doc *dtbl_doc = td3_parse_document(date_tbl_md, strlen(date_tbl_md), &arena);
    td3_box *dtbl_root = td3_layout_document(dtbl_doc, &fonts, 500.0f, &arena);
    TD3_ASSERT(dtbl_root != NULL && dtbl_root->first_child != NULL);
    /* Grid children: row 0 bg? + header cells (0,1) + header rule + row 1 cells (col 0 = date) */
    const td3_box *date_cell = NULL;
    for (const td3_box *c = dtbl_root->first_child->first_child; c; c = c->next) {
        if (c->kind == TD3_BOX_VBOX && c->x < 20.0f && c->y > 10.0f) {
            date_cell = c;
            break;
        }
    }
    TD3_ASSERT(date_cell != NULL);
    if (date_cell) {
        int line_count = 0;
        for (const td3_box *l = date_cell->first_child; l; l = l->next) line_count++;
        TD3_ASSERT_EQ(line_count, 1);
    }

    /* Line-level Live Preview: 3-line paragraph with cursor on line 2 splits into 3+ boxes */
    const char *live_md = "Line one **bold**\nLine two\nLine three\n";
    td3_doc *live_doc = td3_parse_document(live_md, strlen(live_md), &arena);
    td3_live_edit_state live_st = {
        .active = true,
        .cursor = strlen("Line one **bold**\nLine "),
    };
    td3_box *live_root = td3_layout_document_live(live_doc, &fonts, 500.0f, NULL, NULL, &live_st, &arena);
    TD3_ASSERT(live_root != NULL);
    TD3_ASSERT(live_st.out_has_cursor);
    int live_children = 0;
    for (const td3_box *c = live_root->first_child; c; c = c->next) live_children++;
    TD3_ASSERT(live_children >= 3);

    /* Cursor immediately after heading's trailing newline keeps heading rendered */
    const char *hd_nl = "# Title\n";
    td3_doc *hd_doc = td3_parse_document(hd_nl, strlen(hd_nl), &arena);
    td3_live_edit_state hd_st = {
        .active = true,
        .cursor = strlen(hd_nl),
    };
    td3_box *hd_root = td3_layout_document_live(hd_doc, &fonts, 500.0f, NULL, NULL, &hd_st, &arena);
    TD3_ASSERT(hd_root != NULL && hd_st.out_has_cursor);
    int hd_children = 0;
    for (const td3_box *c = hd_root->first_child; c; c = c->next) hd_children++;
    TD3_ASSERT(hd_children >= 2);

    /* Blank line between two paragraphs keeps consistent height whether cursor is on it or not */
    const char *gap_md = "Para A\n\nPara B\n";
    td3_doc *gap_doc = td3_parse_document(gap_md, strlen(gap_md), &arena);
    td3_live_edit_state gs_on = { .active = true, .cursor = strlen("Para A\n") };
    td3_box *gr_on = td3_layout_document_live(gap_doc, &fonts, 500.0f, NULL, NULL, &gs_on, &arena);
    td3_live_edit_state gs_off = { .active = true, .cursor = strlen("Para A\n\n") };
    td3_box *gr_off = td3_layout_document_live(gap_doc, &fonts, 500.0f, NULL, NULL, &gs_off, &arena);
    TD3_ASSERT(gr_on != NULL && gr_off != NULL);
    TD3_ASSERT(gs_on.out_has_cursor && gs_off.out_has_cursor);
    /* Within serif/mono line-height delta: no extra blank line box is inserted */
    TD3_ASSERT(fabsf(gr_on->height - gr_off->height) < 8.0f);

    /* Cursor inside table renders table as a single atomic raw block */
    const char *lt_md = "| A | B |\n| --- | --- |\n| 1 | 2 |\n| 3 | 4 |\n";
    td3_doc *lt_doc = td3_parse_document(lt_md, strlen(lt_md), &arena);
    td3_live_edit_state lt_st = { .active = true, .cursor = 2u };
    td3_box *lt_root = td3_layout_document_live(lt_doc, &fonts, 500.0f, NULL, NULL, &lt_st, &arena);
    TD3_ASSERT(lt_root != NULL && lt_st.out_has_cursor);
    int lt_children = 0;
    for (const td3_box *c = lt_root->first_child; c; c = c->next) lt_children++;
    TD3_ASSERT_EQ(lt_children, 1);

    /* Click-to-cursor on raw edit block maps accurately and clamps past end-of-line */
    const char *raw_md = "Hello world\n";
    td3_doc *raw_doc = td3_parse_document(raw_md, strlen(raw_md), &arena);
    td3_live_edit_state raw_st = { .active = true, .cursor = 0u };
    td3_box *raw_root = td3_layout_document_live(raw_doc, &fonts, 500.0f, NULL, NULL, &raw_st, &arena);
    TD3_ASSERT(raw_root != NULL && raw_st.out_has_cursor);
    size_t mid_b = td3_layout_hit_test_byte(raw_root, raw_md, strlen(raw_md), 74.0f, 10.0f);
    TD3_ASSERT(mid_b >= 3u && mid_b <= 9u);
    size_t end_b = td3_layout_hit_test_byte(raw_root, raw_md, strlen(raw_md), 400.0f, 10.0f);
    TD3_ASSERT_EQ(end_b, strlen("Hello world"));

    /* M2: Implicit filename-as-H1 synthesis & duplicate-H1 suppression */
    const char *no_h1_md = "Body paragraph without title.\n";
    td3_doc *no_h1_doc = td3_parse_document(no_h1_md, strlen(no_h1_md), &arena);
    td3_layout_opts h1_off = { .doc_title = "My Note", .filename_is_h1 = false };
    td3_layout_opts h1_on  = { .doc_title = "My Note", .filename_is_h1 = true };
    td3_box *box_off = td3_layout_document_with_opts(no_h1_doc, &fonts, 500.0f, &h1_off, NULL, &arena);
    td3_box *box_on  = td3_layout_document_with_opts(no_h1_doc, &fonts, 500.0f, &h1_on, NULL, &arena);
    TD3_ASSERT(box_off != NULL && box_on != NULL);
    TD3_ASSERT(box_on->height > box_off->height + 10.0f);
    TD3_ASSERT(box_on->first_child != NULL && !box_on->first_child->has_source);

    const char *dup_h1_md = "# my note\n\nBody text.\n";
    td3_doc *dup_h1_doc = td3_parse_document(dup_h1_md, strlen(dup_h1_md), &arena);
    td3_box *dup_off = td3_layout_document_with_opts(dup_h1_doc, &fonts, 500.0f, &h1_off, NULL, &arena);
    td3_box *dup_on  = td3_layout_document_with_opts(dup_h1_doc, &fonts, 500.0f, &h1_on, NULL, &arena);
    TD3_ASSERT(fabsf(dup_on->height - dup_off->height) < 0.01f);

    /* M3: External link vs wikilink hit testing */
    const char *lk_md = "Visit [Example](https://example.com) or [[Target Note]] now.\n";
    td3_doc *lk_doc = td3_parse_document(lk_md, strlen(lk_md), &arena);
    td3_box *lk_root = td3_layout_document(lk_doc, &fonts, 700.0f, &arena);
    bool saw_ext = false, saw_wiki = false;
    for (float sx = 4.0f; sx < 680.0f; sx += 8.0f) {
        td3_link_kind lk = TD3_LINK_NONE;
        const char *tgt = td3_layout_hit_test_link_ex(lk_root, sx, 10.0f, &lk);
        if (tgt && lk == TD3_LINK_EXTERNAL && strcmp(tgt, "https://example.com") == 0) saw_ext = true;
        if (tgt && lk == TD3_LINK_WIKILINK && strcmp(tgt, "Target Note") == 0) saw_wiki = true;
    }
    TD3_ASSERT(saw_ext);
    TD3_ASSERT(saw_wiki);

    /* UX Step 3 M1: Highlighted python code fence emits multiple colored glyph runs */
    const char *hl_md = "```python\ndef f(x):\n    return x + 42 # ok\n```\n";
    td3_doc *hl_doc = td3_parse_document(hl_md, strlen(hl_md), &arena);
    td3_box *hl_root = td3_layout_document(hl_doc, &fonts, 600.0f, &arena);
    TD3_ASSERT(hl_root != NULL && hl_root->first_child != NULL);
    int hl_runs = 0;
    for (const td3_box *line = hl_root->first_child->first_child; line; line = line->next) {
        if (line->kind == TD3_BOX_HBOX) {
            for (const td3_box *r = line->first_child; r; r = r->next) {
                if (r->kind == TD3_BOX_GLYPH_RUN) hl_runs++;
            }
        }
    }
    TD3_ASSERT(hl_runs >= 6);

    /* Code block header, clickable [Run] badge, is_exec_result tagging & visibility */
    const char *vis_md =
        "```python :run :autorun\nprint('hi')\n```\n"
        "<!-- td3:result -->\n"
        "```text\nhi\n```\n"
        "<!-- /td3:result -->\n";
    td3_doc *vis_doc = td3_parse_document(vis_md, strlen(vis_md), &arena);
    TD3_ASSERT(vis_doc->first_block != NULL && !vis_doc->first_block->is_exec_result);
    TD3_ASSERT(vis_doc->first_block->next != NULL && vis_doc->first_block->next->is_exec_result);

    td3_layout_opts vo_all = { .code_header = true, .code_visibility = TD3_CODE_VIS_ALL };
    td3_layout_opts vo_hide = { .code_header = true, .code_visibility = TD3_CODE_VIS_HIDE_AUTORUN };
    td3_box *vb_all = td3_layout_document_with_opts(vis_doc, &fonts, 600.0f, &vo_all, NULL, &arena);
    td3_box *vb_hide = td3_layout_document_with_opts(vis_doc, &fonts, 600.0f, &vo_hide, NULL, &arena);
    TD3_ASSERT(vb_all->height > vb_hide->height + 20.0f);

    bool saw_run_badge = false;
    for (float sx = 10.0f; sx < 590.0f && !saw_run_badge; sx += 12.0f) {
        for (float sy = 4.0f; sy < 40.0f; sy += 6.0f) {
            td3_link_kind lk = TD3_LINK_NONE;
            const char *tgt = td3_layout_hit_test_link_ex(vb_all, sx, sy, &lk);
            if (tgt && lk == TD3_LINK_RUN_BLOCK && strcmp(tgt, "0") == 0) {
                saw_run_badge = true;
                break;
            }
        }
    }
    TD3_ASSERT(saw_run_badge);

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
