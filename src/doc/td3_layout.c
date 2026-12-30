#include "doc/td3_layout.h"
#include "doc/td3_exec.h"
#include "doc/td3_highlight.h"
#include "doc/td3_image.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef TD3_PI
#define TD3_PI 3.14159265358979323846f
#endif

/* Color palette (dark theme document card) */
static const td3_vec4 COL_TEXT       = {0.90f, 0.92f, 0.95f, 1.0f};
static const td3_vec4 COL_HEADING    = {0.96f, 0.97f, 1.00f, 1.0f};
static const td3_vec4 COL_MUTED      = {0.58f, 0.64f, 0.72f, 1.0f};
static const td3_vec4 COL_CODE       = {0.82f, 0.90f, 0.78f, 1.0f};
static const td3_vec4 COL_CODE_BG    = {0.10f, 0.12f, 0.16f, 1.0f};
static const td3_vec4 COL_MATH       = {0.94f, 0.88f, 0.72f, 1.0f};
static const td3_vec4 COL_MATH_BG    = {0.09f, 0.11f, 0.15f, 1.0f};
static const td3_vec4 COL_LINK       = {0.42f, 0.72f, 0.98f, 1.0f};
static const td3_vec4 COL_WIKILINK   = {0.62f, 0.56f, 0.98f, 1.0f};
static const td3_vec4 COL_RULE       = {0.32f, 0.37f, 0.45f, 1.0f};
static const td3_vec4 COL_QUOTE_BAR  = {0.40f, 0.58f, 0.85f, 1.0f};
static const td3_vec4 COL_TBL_HDR_BG = {0.13f, 0.16f, 0.22f, 1.0f};
static const td3_vec4 COL_CARD_BG    = {0.075f, 0.090f, 0.118f, 1.0f};

static td3_box *new_box(td3_arena *arena, td3_box_kind kind) {
    td3_box *b = (td3_box *)td3_arena_alloc(arena, sizeof(*b), _Alignof(td3_box));
    memset(b, 0, sizeof(*b));
    b->kind = kind;
    return b;
}

static void box_add_child(td3_box *parent, td3_box **tail, td3_box *child) {
    if (!child) return;
    child->next = NULL;
    if (!parent->first_child) {
        parent->first_child = child;
    } else {
        (*tail)->next = child;
    }
    *tail = child;
}

static td3_box *make_glue(td3_arena *arena, float w, float h, float d) {
    td3_box *g = new_box(arena, TD3_BOX_GLUE);
    g->width = w;
    g->height = h;
    g->depth = d;
    return g;
}

static td3_box *make_rule(td3_arena *arena, float w, float h, float d, td3_vec4 color) {
    td3_box *r = new_box(arena, TD3_BOX_RULE);
    r->width = w;
    r->height = h;
    r->depth = d;
    r->color = color;
    return r;
}

static td3_box *make_stroke(
    td3_arena *arena,
    float x0,
    float y0,
    float x1,
    float y1,
    float thickness,
    td3_vec4 color
) {
    td3_box *s = new_box(arena, TD3_BOX_STROKE);
    s->stroke_x0 = x0;
    s->stroke_y0 = y0;
    s->stroke_x1 = x1;
    s->stroke_y1 = y1;
    s->stroke_thickness = thickness;
    s->color = color;
    return s;
}

static bool math_symbol_is_italic(const char *s, size_t len) {
    if (!s || len == 0) return false;
    if (len == 1u) {
        return isalpha((unsigned char)s[0]) != 0;
    }
    /* Single 2-byte UTF-8 lowercase Greek letters: U+03B1..U+03C9, ϑ (U+03D1), ϕ (U+03D5), ϵ (U+03F5) */
    if (len == 2u) {
        unsigned char b0 = (unsigned char)s[0];
        unsigned char b1 = (unsigned char)s[1];
        if (b0 == 0xCEu && b1 >= 0xB1u && b1 <= 0xBFu) return true;
        if (b0 == 0xCFu && ((b1 >= 0x80u && b1 <= 0x89u) || b1 == 0x91u || b1 == 0x95u || b1 == 0xB5u)) return true;
    }
    return false;
}

static td3_font_id math_font_for_symbol(td3_font_id base_fid, bool italic) {
    if (base_fid == TD3_FONT_MATH_SCRIPT) {
        return italic ? TD3_FONT_MATH_SCRIPT_ITALIC : TD3_FONT_MATH_SCRIPT;
    }
    if (base_fid == TD3_FONT_BODY) {
        return italic ? TD3_FONT_BODY_ITALIC : TD3_FONT_BODY;
    }
    return base_fid;
}

static td3_box *make_scaled_delim(
    td3_arena *arena,
    const char *delim,
    float height,
    float depth,
    td3_vec4 color
) {
    float total_h = height + depth;
    if (total_h < 12.0f) total_h = 12.0f;
    td3_box *box = new_box(arena, TD3_BOX_HBOX);
    td3_box *tail = NULL;
    box->height = height;
    box->depth = depth;

    float t = 1.65f;
    if (strcmp(delim, "(") == 0 || strcmp(delim, ")") == 0) {
        bool is_open = (delim[0] == '(');
        float w = total_h * 0.16f;
        if (w < 6.0f) w = 6.0f;
        if (w > 12.0f) w = 12.0f;
        const int segs = 10;
        float px = is_open ? w : 0.0f;
        float py = 0.0f;
        for (int i = 1; i <= segs; ++i) {
            float u = (float)i / (float)segs;
            float s = sinf(u * TD3_PI);
            float nx = is_open ? (w - (w - 1.2f) * s) : ((w - 1.2f) * s);
            float ny = u * total_h;
            box_add_child(box, &tail, make_stroke(arena, px, py, nx, ny, t, color));
            px = nx;
            py = ny;
        }
        box->width = w;
        return box;
    }
    if (strcmp(delim, "[") == 0 || strcmp(delim, "]") == 0) {
        bool is_open = (delim[0] == '[');
        float w = 7.0f;
        float sx = is_open ? 1.5f : (w - 1.5f);
        float ex = is_open ? w : 0.0f;
        box_add_child(box, &tail, make_stroke(arena, sx, 0.5f, sx, total_h - 0.5f, t, color));
        box_add_child(box, &tail, make_stroke(arena, sx, 0.8f, ex, 0.8f, t, color));
        box_add_child(box, &tail, make_stroke(arena, sx, total_h - 0.8f, ex, total_h - 0.8f, t, color));
        box->width = w;
        return box;
    }
    if (strcmp(delim, "{") == 0 || strcmp(delim, "}") == 0) {
        bool is_open = (delim[0] == '{');
        float w = 10.0f;
        float mid_y = total_h * 0.5f;
        const int half_segs = 6;
        /* Upper half: outer edge -> stem -> cusp */
        float px = is_open ? w : 0.0f;
        float py = 0.0f;
        for (int i = 1; i <= half_segs; ++i) {
            float u = (float)i / (float)half_segs;
            float nx, ny = u * mid_y;
            float curve = 0.5f * (1.0f - cosf(u * TD3_PI));
            if (is_open) nx = (i < half_segs) ? (w * (0.45f + 0.55f * (1.0f - curve))) : 0.8f;
            else nx = (i < half_segs) ? (w * (0.55f * curve)) : (w - 0.8f);
            box_add_child(box, &tail, make_stroke(arena, px, py, nx, ny, t, color));
            px = nx;
            py = ny;
        }
        /* Lower half: cusp -> stem -> outer edge */
        for (int i = 1; i <= half_segs; ++i) {
            float u = (float)i / (float)half_segs;
            float nx, ny = mid_y + u * mid_y;
            float curve = 0.5f * (1.0f - cosf(u * TD3_PI));
            if (is_open) nx = (i == 1) ? (w * 0.45f) : (w * (0.45f + 0.55f * curve));
            else nx = (i == 1) ? (w * 0.55f) : (w * (0.55f * (1.0f - curve)));
            box_add_child(box, &tail, make_stroke(arena, px, py, nx, ny, t, color));
            px = nx;
            py = ny;
        }
        box->width = w;
        return box;
    }
    if (strcmp(delim, "||") == 0 || strcmp(delim, "∥") == 0 || strcmp(delim, "\\|") == 0) {
        box_add_child(box, &tail, make_stroke(arena, 1.5f, 0.5f, 1.5f, total_h - 0.5f, t, color));
        box_add_child(box, &tail, make_stroke(arena, 5.5f, 0.5f, 5.5f, total_h - 0.5f, t, color));
        box->width = 7.0f;
        return box;
    }
    if (strcmp(delim, "⟨") == 0 || strcmp(delim, "⟩") == 0 || strcmp(delim, "<") == 0 || strcmp(delim, ">") == 0) {
        bool is_open = (strcmp(delim, "⟨") == 0 || delim[0] == '<');
        float w = 8.0f;
        float mid_y = total_h * 0.5f;
        float ox = is_open ? w : 0.0f;
        float ix = is_open ? 1.0f : (w - 1.0f);
        box_add_child(box, &tail, make_stroke(arena, ox, 0.5f, ix, mid_y, t, color));
        box_add_child(box, &tail, make_stroke(arena, ix, mid_y, ox, total_h - 0.5f, t, color));
        box->width = w;
        return box;
    }
    /* Default: single vertical bar | */
    box_add_child(box, &tail, make_stroke(arena, 1.5f, 0.5f, 1.5f, total_h - 0.5f, 1.8f, color));
    box->width = 3.0f;
    return box;
}

static td3_box *make_glyph_run(
    td3_arena *arena,
    const td3_font_set *fonts,
    td3_font_id fid,
    const char *utf8,
    size_t len,
    td3_vec4 color,
    bool has_src,
    uint32_t bs,
    uint32_t be
) {
    td3_font_face *face = fonts->faces[fid];
    td3_font_metrics m = td3_font_face_metrics(face);
    td3_box *b = new_box(arena, TD3_BOX_GLYPH_RUN);
    b->font_id = fid;
    b->color = color;
    b->has_source = has_src;
    b->byte_start = bs;
    b->byte_end = be;
    b->height = m.ascender;
    b->depth = m.descender < 0.0f ? -m.descender : 0.0f;

    if (len > 0) {
        float adv = 0.0f;
        td3_font_shape_utf8(face, utf8, len, arena, &b->glyphs, &b->glyph_count, &adv);
        b->width = adv;
    }
    return b;
}

static td3_box *make_hbox_row(td3_arena *arena, td3_box **items, size_t count, float gap) {
    td3_box *hb = new_box(arena, TD3_BOX_HBOX);
    td3_box *tail = NULL;
    float x = 0.0f;
    float max_h = 0.0f;
    float max_d = 0.0f;

    for (size_t i = 0; i < count; ++i) {
        if (!items[i]) continue;
        if (i > 0 && gap > 0.0f) {
            td3_box *g = make_glue(arena, gap, 0.0f, 0.0f);
            g->x = x;
            g->y = 0.0f;
            x += gap;
            box_add_child(hb, &tail, g);
        }
        items[i]->x = x;
        items[i]->y = 0.0f;
        x += items[i]->width;
        if (items[i]->height > max_h) max_h = items[i]->height;
        if (items[i]->depth > max_d) max_d = items[i]->depth;
        box_add_child(hb, &tail, items[i]);
    }
    /* Normalize child y so baseline sits at max_h from top of hbox */
    for (td3_box *c = hb->first_child; c; c = c->next) {
        c->y = max_h - c->height;
    }
    hb->width = x;
    hb->height = max_h;
    hb->depth = max_d;
    return hb;
}

static void hbox_finalize_baseline(td3_box *hb) {
    float max_h = 0.0f;
    float max_d = 0.0f;
    float max_x = 0.0f;
    for (td3_box *c = hb->first_child; c; c = c->next) {
        if (c->height - c->y > max_h) max_h = c->height - c->y;
        if (c->depth + c->y > max_d) max_d = c->depth + c->y;
        if (c->x + c->width > max_x) max_x = c->x + c->width;
    }
    for (td3_box *c = hb->first_child; c; c = c->next) {
        c->y = max_h + c->y - c->height;
    }
    hb->width = max_x;
    hb->height = max_h;
    hb->depth = max_d;
}

static td3_box *make_vbox_stack(td3_arena *arena, td3_box **items, size_t count, float gap, bool center_h) {
    td3_box *vb = new_box(arena, TD3_BOX_VBOX);
    td3_box *tail = NULL;
    float max_w = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        if (items[i] && items[i]->width > max_w) max_w = items[i]->width;
    }
    float y = 0.0f;
    for (size_t i = 0; i < count; ++i) {
        if (!items[i]) continue;
        if (i > 0 && gap > 0.0f) {
            y += gap;
        }
        items[i]->x = center_h ? (max_w - items[i]->width) * 0.5f : 0.0f;
        items[i]->y = y;
        y += items[i]->height + items[i]->depth;
        box_add_child(vb, &tail, items[i]);
    }
    vb->width = max_w;
    vb->height = y;
    vb->depth = 0.0f;
    return vb;
}

/* 2-pass GRID builder used by BOTH GFM tables and LaTeX matrices */
static td3_box *build_grid(
    td3_arena *arena,
    td3_box **cells,
    size_t rows,
    size_t cols,
    const td3_align *aligns,
    float col_gap,
    float row_gap,
    float pad_x,
    float pad_y,
    bool table_chrome
) {
    td3_box *grid = new_box(arena, TD3_BOX_GRID);
    grid->grid_rows = rows;
    grid->grid_cols = cols;
    if (rows == 0 || cols == 0) return grid;

    /* Pass 1: measure max width per column, max height & depth per row */
    float *col_w = (float *)td3_arena_alloc(arena, cols * sizeof(float), _Alignof(float));
    float *row_h = (float *)td3_arena_alloc(arena, rows * sizeof(float), _Alignof(float));
    float *row_d = (float *)td3_arena_alloc(arena, rows * sizeof(float), _Alignof(float));
    memset(col_w, 0, cols * sizeof(float));
    memset(row_h, 0, rows * sizeof(float));
    memset(row_d, 0, rows * sizeof(float));

    for (size_t r = 0; r < rows; ++r) {
        for (size_t c = 0; c < cols; ++c) {
            td3_box *cell = cells[r * cols + c];
            if (!cell) continue;
            if (cell->width > col_w[c]) col_w[c] = cell->width;
            if (cell->height > row_h[r]) row_h[r] = cell->height;
            if (cell->depth > row_d[r]) row_d[r] = cell->depth;
        }
    }

    float total_w = 0.0f;
    for (size_t c = 0; c < cols; ++c) {
        total_w += col_w[c] + pad_x * 2.0f;
        if (c + 1u < cols) total_w += col_gap;
    }

    /* Pass 2: position cells & optional table chrome */
    td3_box *tail = NULL;
    float y = 0.0f;
    for (size_t r = 0; r < rows; ++r) {
        float rh = row_h[r] + row_d[r] + pad_y * 2.0f;
        if (table_chrome && r == 0) {
            td3_box *hdr_bg = make_rule(arena, total_w, rh, 0.0f, COL_TBL_HDR_BG);
            hdr_bg->x = 0.0f;
            hdr_bg->y = y;
            box_add_child(grid, &tail, hdr_bg);
        }

        float x = 0.0f;
        for (size_t c = 0; c < cols; ++c) {
            td3_box *cell = cells[r * cols + c];
            float slot_w = col_w[c] + pad_x * 2.0f;
            if (cell) {
                td3_align al = aligns ? aligns[c] : TD3_ALIGN_CENTER;
                float cx = x + pad_x;
                if (al == TD3_ALIGN_CENTER) cx = x + (slot_w - cell->width) * 0.5f;
                else if (al == TD3_ALIGN_RIGHT) cx = x + slot_w - pad_x - cell->width;

                cell->x = cx;
                cell->y = y + pad_y + (row_h[r] - cell->height);
                box_add_child(grid, &tail, cell);
            }
            x += slot_w + col_gap;
        }

        y += rh;
        if (table_chrome) {
            float sep_h = (r == 0) ? 2.4f : 1.6f;
            td3_box *sep = make_rule(arena, total_w, sep_h, 0.0f, COL_RULE);
            sep->x = 0.0f;
            sep->y = y;
            box_add_child(grid, &tail, sep);
            y += sep_h;
        }
        if (r + 1u < rows) y += row_gap;
    }

    grid->width = total_w;
    grid->height = y * 0.5f;
    grid->depth = y * 0.5f;
    return grid;
}

static bool sym_in(const char *s, size_t len, const char *const *list) {
    for (size_t i = 0; list[i]; ++i) {
        if (strlen(list[i]) == len && memcmp(s, list[i], len) == 0) return true;
    }
    return false;
}

static void math_node_spacing(const td3_math_node *n, bool is_first, float *out_left, float *out_right) {
    *out_left = 0.0f;
    *out_right = 0.0f;
    if (!n || n->kind != TD3_MATH_SYMBOL || !n->text || n->text_len == 0) return;

    static const char *const rels[] = {
        "=", "≤", "≥", "≠", "≈", "≡", "<", ">",
        "→", "⇒", "←", "⇐", "↔", "⇔", "↦",
        "∈", "∉", "⊂", "⊆", "⊃", "⊇", NULL
    };
    static const char *const binops[] = {
        "+", "-", "±", "∓", "×", "÷", "·", "∪", "∩", "⊕", "⊗", NULL
    };
    static const char *const punct[] = {
        ",", ";", NULL
    };

    if (sym_in(n->text, n->text_len, rels)) {
        *out_left = 7.0f;
        *out_right = 7.0f;
    } else if (!is_first && sym_in(n->text, n->text_len, binops)) {
        *out_left = 4.5f;
        *out_right = 4.5f;
    } else if (sym_in(n->text, n->text_len, punct)) {
        *out_right = 3.5f;
    }
}

static td3_box *layout_math_inner(
    const td3_math_node *node,
    const td3_font_set *fonts,
    td3_font_id fid,
    bool display_mode,
    td3_vec4 color,
    td3_arena *arena
) {
    if (!node) return make_glue(arena, 0.0f, 0.0f, 0.0f);
    td3_font_face *face = fonts->faces[fid];
    td3_font_metrics fm = td3_font_face_metrics(face);
    float math_axis = fm.ascender * 0.34f;

    switch (node->kind) {
        case TD3_MATH_SYMBOL: {
            const char *sym = node->text ? node->text : "";
            td3_font_id sfid = math_font_for_symbol(fid, math_symbol_is_italic(sym, node->text_len));
            return make_glyph_run(arena, fonts, sfid, sym, node->text_len, color, false, 0, 0);
        }

        case TD3_MATH_ROW: {
            td3_box *hb = new_box(arena, TD3_BOX_HBOX);
            td3_box *tail = NULL;
            float x = 0.0f;
            bool is_first = true;
            for (const td3_math_node *ch = node->first_child; ch; ch = ch->next) {
                float pad_l = 0.0f, pad_r = 0.0f;
                math_node_spacing(ch, is_first, &pad_l, &pad_r);
                td3_box *cb = layout_math_inner(ch, fonts, fid, display_mode, color, arena);
                cb->x = x + pad_l;
                cb->y = 0.0f;
                x += pad_l + cb->width + pad_r + 1.0f;
                box_add_child(hb, &tail, cb);
                is_first = false;
            }
            hbox_finalize_baseline(hb);
            return hb;
        }

        case TD3_MATH_FRAC: {
            td3_font_id sub_fid = display_mode ? fid : TD3_FONT_MATH_SCRIPT;
            td3_box *num = layout_math_inner(node->base, fonts, sub_fid, false, color, arena);
            td3_box *den = layout_math_inner(node->arg2, fonts, sub_fid, false, color, arena);
            float bar_w = (num->width > den->width ? num->width : den->width) + 8.0f;
            float bar_h = 2.0f;
            td3_box *bar = make_rule(arena, bar_w, bar_h, 0.0f, color);
            td3_box *parts[3] = {num, bar, den};
            td3_box *vb = make_vbox_stack(arena, parts, 3, 3.0f, true);
            float total_h = vb->height;
            /* Center fraction bar on math axis */
            float bar_mid = bar->y + bar_h * 0.5f;
            vb->height = bar_mid + math_axis;
            vb->depth = total_h > vb->height ? total_h - vb->height : 0.0f;
            return vb;
        }

        case TD3_MATH_SQRT: {
            /* Pure vector-drawn radical symbol (no glyph concatenation) */
            td3_box *body = layout_math_inner(node->base, fonts, fid, false, color, arena);
            float top_pad = 4.0f;
            float bot_pad = 2.0f;
            float base_y = body->height + top_pad;
            float bot_y = base_y + body->depth + bot_pad;
            float total_h = bot_y;
            float rad_w = total_h * 0.42f;
            if (rad_w < 11.0f) rad_w = 11.0f;
            if (rad_w > 20.0f) rad_w = 20.0f;

            td3_box *box = new_box(arena, TD3_BOX_HBOX);
            td3_box *tail = NULL;
            float x0 = 0.0f;
            if (node->arg2) {
                td3_box *deg = layout_math_inner(node->arg2, fonts, TD3_FONT_MATH_SCRIPT, false, color, arena);
                deg->x = 0.0f;
                deg->y = (base_y - total_h * 0.46f) - (deg->height + deg->depth);
                if (deg->y < 0.0f) deg->y = 0.0f;
                x0 = deg->width - rad_w * 0.30f;
                if (x0 < 0.0f) x0 = 0.0f;
                box_add_child(box, &tail, deg);
            }

            float hook_x0 = x0;
            float hook_y0 = base_y - total_h * 0.28f;
            float hook_x1 = x0 + rad_w * 0.24f;
            float hook_y1 = base_y - total_h * 0.36f;
            float val_x = x0 + rad_w * 0.56f;
            float val_y = bot_y - 1.2f;
            float top_x = x0 + rad_w;
            float top_y = 1.0f;
            float end_x = top_x + body->width + 4.0f;

            box_add_child(box, &tail, make_stroke(arena, hook_x0, hook_y0, hook_x1, hook_y1, 1.45f, color));
            box_add_child(box, &tail, make_stroke(arena, hook_x1, hook_y1, val_x, val_y, 2.25f, color));
            box_add_child(box, &tail, make_stroke(arena, val_x, val_y, top_x, top_y, 1.60f, color));
            box_add_child(box, &tail, make_stroke(arena, top_x, top_y, end_x, top_y, 1.80f, color));

            body->x = top_x + 2.0f;
            body->y = top_pad;
            box_add_child(box, &tail, body);

            box->width = end_x + 1.0f;
            box->height = base_y;
            box->depth = bot_y - base_y;
            return box;
        }

        case TD3_MATH_SCRIPT: {
            td3_box *base = layout_math_inner(node->base, fonts, fid, display_mode, color, arena);
            td3_box *hb = new_box(arena, TD3_BOX_HBOX);
            td3_box *tail = NULL;
            base->x = 0.0f;
            base->y = 0.0f;
            box_add_child(hb, &tail, base);

            float sx = base->width + 1.0f;
            if (node->sup) {
                td3_box *sup = layout_math_inner(node->sup, fonts, TD3_FONT_MATH_SCRIPT, false, color, arena);
                sup->x = sx;
                sup->y = -(base->height * 0.48f);
                box_add_child(hb, &tail, sup);
            }
            if (node->sub) {
                td3_box *sub = layout_math_inner(node->sub, fonts, TD3_FONT_MATH_SCRIPT, false, color, arena);
                sub->x = sx;
                sub->y = base->depth + fm.ascender * 0.25f;
                box_add_child(hb, &tail, sub);
            }
            hbox_finalize_baseline(hb);
            return hb;
        }

        case TD3_MATH_BIGOP: {
            td3_font_id op_fid = display_mode ? TD3_FONT_HEADING : fid;
            td3_box *op = make_glyph_run(arena, fonts, op_fid, node->text ? node->text : "", node->text_len, color, false, 0, 0);
            if (!node->sub && !node->sup) {
                return op;
            }
            if (display_mode) {
                td3_box *parts[3];
                size_t pcount = 0;
                td3_box *sup = NULL;
                td3_box *sub = NULL;
                if (node->sup) {
                    sup = layout_math_inner(node->sup, fonts, TD3_FONT_MATH_SCRIPT, false, color, arena);
                    parts[pcount++] = sup;
                }
                parts[pcount++] = op;
                if (node->sub) {
                    sub = layout_math_inner(node->sub, fonts, TD3_FONT_MATH_SCRIPT, false, color, arena);
                    parts[pcount++] = sub;
                }
                td3_box *vb = make_vbox_stack(arena, parts, pcount, 2.0f, true);
                float total_h = vb->height;
                float op_mid = op->y + op->height * 0.62f;
                if (op->glyph_count > 0 && op->glyphs[0].h > 0.0f) {
                    op_mid = op->y + op->height + op->glyphs[0].y + op->glyphs[0].h * 0.5f;
                }
                vb->height = op_mid + math_axis;
                vb->depth = total_h > vb->height ? total_h - vb->height : 0.0f;
                return vb;
            }
            /* Inline: side scripts */
            td3_box *hb = new_box(arena, TD3_BOX_HBOX);
            td3_box *tail = NULL;
            op->x = 0.0f;
            op->y = 0.0f;
            box_add_child(hb, &tail, op);
            float sx = op->width + 1.0f;
            if (node->sup) {
                td3_box *sup = layout_math_inner(node->sup, fonts, TD3_FONT_MATH_SCRIPT, false, color, arena);
                sup->x = sx;
                sup->y = -op->height * 0.4f;
                box_add_child(hb, &tail, sup);
            }
            if (node->sub) {
                td3_box *sub = layout_math_inner(node->sub, fonts, TD3_FONT_MATH_SCRIPT, false, color, arena);
                sub->x = sx;
                sub->y = op->depth + fm.ascender * 0.2f;
                box_add_child(hb, &tail, sub);
            }
            hbox_finalize_baseline(hb);
            return hb;
        }

        case TD3_MATH_DELIM: {
            td3_box *body = layout_math_inner(node->base, fonts, fid, display_mode, color, arena);
            td3_box *items[3];
            size_t n = 0;
            if (node->open_delim && node->open_delim[0]) {
                items[n++] = make_scaled_delim(arena, node->open_delim, body->height, body->depth, color);
            }
            items[n++] = body;
            if (node->close_delim && node->close_delim[0]) {
                items[n++] = make_scaled_delim(arena, node->close_delim, body->height, body->depth, color);
            }
            return make_hbox_row(arena, items, n, 2.5f);
        }

        case TD3_MATH_ACCENT: {
            td3_box *acc = make_glyph_run(arena, fonts, TD3_FONT_MATH_SCRIPT, node->text ? node->text : "", node->text_len, color, false, 0, 0);
            td3_box *body = layout_math_inner(node->base, fonts, fid, false, color, arena);
            td3_box *parts[2] = {acc, body};
            td3_box *vb = make_vbox_stack(arena, parts, 2, -2.0f, true);
            vb->height = body->y + body->height;
            vb->depth = body->depth;
            return vb;
        }

        case TD3_MATH_MATRIX: {
            if (node->rows == 0 || node->cols == 0) {
                return make_glue(arena, 0.0f, 0.0f, 0.0f);
            }
            td3_box **cells = (td3_box **)td3_arena_alloc(
                arena, node->rows * node->cols * sizeof(*cells), _Alignof(td3_box *));
            for (size_t i = 0; i < node->rows * node->cols; ++i) {
                cells[i] = layout_math_inner(node->cells[i], fonts, fid, false, color, arena);
            }
            td3_box *grid = build_grid(arena, cells, node->rows, node->cols, NULL, 12.0f, 6.0f, 4.0f, 2.0f, false);
            float gh = grid->height + grid->depth;
            grid->height = gh * 0.5f + math_axis;
            grid->depth = gh - grid->height;

            bool has_open = node->open_delim && node->open_delim[0];
            bool has_close = node->close_delim && node->close_delim[0];
            if (!has_open && !has_close) {
                return grid;
            }
            td3_box *items[3];
            size_t n = 0;
            if (has_open) {
                items[n++] = make_scaled_delim(arena, node->open_delim, grid->height, grid->depth, color);
            }
            items[n++] = grid;
            if (has_close) {
                items[n++] = make_scaled_delim(arena, node->close_delim, grid->height, grid->depth, color);
            }
            return make_hbox_row(arena, items, n, 5.0f);
        }
    }
    return make_glue(arena, 0.0f, 0.0f, 0.0f);
}

td3_box *td3_layout_math(
    const td3_math_node *node,
    const td3_font_set *fonts,
    bool display_mode,
    td3_vec4 color,
    td3_arena *arena
) {
    return layout_math_inner(node, fonts, TD3_FONT_BODY, display_mode, color, arena);
}

/* Inline flow collector + greedy line breaker */
typedef struct flow_list {
    td3_box **items;
    size_t count;
    size_t cap;
} flow_list;

static void flow_push(flow_list *fl, td3_arena *arena, td3_box *b) {
    if (!b) return;
    if (fl->count == fl->cap) {
        size_t ncap = fl->cap ? fl->cap * 2u : 64u;
        td3_box **ni = (td3_box **)td3_arena_alloc(arena, ncap * sizeof(*ni), _Alignof(td3_box *));
        if (fl->count > 0) memcpy(ni, fl->items, fl->count * sizeof(*ni));
        fl->items = ni;
        fl->cap = ncap;
    }
    fl->items[fl->count++] = b;
}

static size_t utf8_prev_boundary(const char *s, size_t pos) {
    while (pos > 0 && (((unsigned char)s[pos]) & 0xC0u) == 0x80u) pos--;
    return pos;
}

static size_t utf8_next_boundary(const char *s, size_t len, size_t pos) {
    if (pos >= len) return len;
    unsigned char b0 = (unsigned char)s[pos];
    size_t step = 1u;
    if ((b0 & 0xE0u) == 0xC0u) step = 2u;
    else if ((b0 & 0xF0u) == 0xE0u) step = 3u;
    else if ((b0 & 0xF8u) == 0xF0u) step = 4u;
    return (pos + step <= len) ? (pos + step) : len;
}

static bool is_utf8_break_after(const char *s, size_t len, size_t pos, size_t *out_end) {
    if (pos + 3u <= len) {
        unsigned char b0 = (unsigned char)s[pos];
        unsigned char b1 = (unsigned char)s[pos + 1u];
        unsigned char b2 = (unsigned char)s[pos + 2u];
        /* Tibetan tsheg (U+0F0B), shad (U+0F0D), nyis shad (U+0F0E) */
        if (b0 == 0xE0u && b1 == 0xBCu && (b2 == 0x8Bu || b2 == 0x8Du || b2 == 0x8Eu)) {
            *out_end = pos + 3u;
            return true;
        }
        /* Devanagari danda (U+0964), double danda (U+0965) */
        if (b0 == 0xE0u && b1 == 0xA5u && (b2 == 0xA4u || b2 == 0xA5u)) {
            *out_end = pos + 3u;
            return true;
        }
        /* CJK ideographic space (U+3000) */
        if (b0 == 0xE3u && b1 == 0x80u && b2 == 0x80u) {
            *out_end = pos + 3u;
            return true;
        }
    }
    return false;
}

static void push_token_wrapped(
    flow_list *fl,
    td3_arena *arena,
    const td3_font_set *fonts,
    td3_font_id fid,
    const char *text,
    size_t len,
    float max_width,
    td3_vec4 color,
    bool strike,
    uint32_t bs,
    uint32_t be
) {
    if (len == 0) return;
    td3_box *run = make_glyph_run(arena, fonts, fid, text, len, color, true, bs, be);
    run->strike = strike;
    if (max_width <= 40.0f || run->width <= max_width || utf8_next_boundary(text, len, 0) >= len) {
        flow_push(fl, arena, run);
        return;
    }

    /* Split overlong token (e.g. long URL or space-free script run) on UTF-8 boundaries */
    size_t start = 0;
    while (start < len) {
        size_t rem = len - start;
        td3_box *whole = make_glyph_run(arena, fonts, fid, text + start, rem, color, true,
                                        bs + (uint32_t)start, be);
        whole->strike = strike;
        if (whole->width <= max_width || utf8_next_boundary(text, len, start) >= len) {
            flow_push(fl, arena, whole);
            break;
        }

        /* Proportional initial guess refined backward/forward on UTF-8 boundaries */
        size_t est = (size_t)((float)rem * (max_width / whole->width));
        if (est < 1u) est = 1u;
        if (est >= rem) est = rem - 1u;
        size_t split = utf8_prev_boundary(text + start, est);
        if (split == 0) split = utf8_next_boundary(text, len, start) - start;

        td3_box *chunk = make_glyph_run(arena, fonts, fid, text + start, split, color, true,
                                        bs + (uint32_t)start, bs + (uint32_t)(start + split));
        while (chunk->width > max_width && split > 0) {
            size_t prev = utf8_prev_boundary(text + start, split - 1u);
            if (prev == 0) break;
            split = prev;
            chunk = make_glyph_run(arena, fonts, fid, text + start, split, color, true,
                                   bs + (uint32_t)start, bs + (uint32_t)(start + split));
        }
        chunk->strike = strike;
        flow_push(fl, arena, chunk);
        start += split;
    }
}

static void collect_text_words(
    flow_list *fl,
    td3_arena *arena,
    const td3_font_set *fonts,
    td3_font_id fid,
    const char *text,
    size_t len,
    float max_width,
    td3_vec4 color,
    bool strike,
    uint32_t bs,
    uint32_t be
) {
    float space_w = 0.0f;
    td3_shaped_glyph *tmp = NULL;
    size_t tmp_n = 0;
    td3_font_shape_utf8(fonts->faces[fid], " ", 1, arena, &tmp, &tmp_n, &space_w);
    if (space_w < 3.0f) space_w = 6.0f;

    size_t i = 0;
    while (i < len) {
        if (text[i] == ' ' || text[i] == '\t' || text[i] == '\n') {
            flow_push(fl, arena, make_glue(arena, space_w, 0.0f, 0.0f));
            while (i < len && (text[i] == ' ' || text[i] == '\t' || text[i] == '\n')) i++;
            continue;
        }
        size_t ws = i;
        while (i < len && text[i] != ' ' && text[i] != '\t' && text[i] != '\n') {
            size_t brk_end = i;
            if (is_utf8_break_after(text, len, i, &brk_end)) {
                i = brk_end;
                break;
            }
            i++;
        }
        uint32_t wbs = bs + (uint32_t)ws;
        uint32_t wbe = bs + (uint32_t)i;
        if (wbe > be) wbe = be;
        push_token_wrapped(fl, arena, fonts, fid, text + ws, i - ws, max_width, color, strike, wbs, wbe);
    }
}

static bool resolve_image_path(
    const char *target,
    const char *base_dir,
    const char *root_dir,
    char *out_buf,
    size_t out_cap
) {
    if (!target || !target[0] || !out_buf || out_cap == 0) return false;
    if (strncmp(target, "http://", 7) == 0 || strncmp(target, "https://", 8) == 0) return false;
    if (target[0] == '/') {
        if (access(target, R_OK) == 0) {
            snprintf(out_buf, out_cap, "%s", target);
            return true;
        }
        return false;
    }
    if (base_dir && base_dir[0]) {
        snprintf(out_buf, out_cap, "%s/%s", base_dir, target);
        if (access(out_buf, R_OK) == 0) return true;
    }
    if (root_dir && root_dir[0]) {
        snprintf(out_buf, out_cap, "%s/%s", root_dir, target);
        if (access(out_buf, R_OK) == 0) return true;
    }
    if (access(target, R_OK) == 0) {
        snprintf(out_buf, out_cap, "%s", target);
        return true;
    }
    return false;
}

static char *arena_copy_str(td3_arena *arena, const char *s) {
    size_t len = strlen(s);
    char *p = (char *)td3_arena_alloc(arena, len + 1u, 1u);
    memcpy(p, s, len);
    p[len] = '\0';
    return p;
}

static void collect_inlines(
    flow_list *fl,
    td3_arena *arena,
    const td3_font_set *fonts,
    const td3_inline *inl,
    td3_font_id base_fid,
    float max_width,
    td3_vec4 base_color,
    bool strike,
    const char *base_dir,
    const char *root_dir
) {
    for (; inl; inl = inl->next) {
        switch (inl->kind) {
            case TD3_INL_TEXT:
                collect_text_words(fl, arena, fonts, base_fid, inl->text, inl->text_len, max_width, base_color, strike, inl->byte_start, inl->byte_end);
                break;
            case TD3_INL_STRONG: {
                td3_font_id sfid = (base_fid == TD3_FONT_HEADING) ? TD3_FONT_HEADING : TD3_FONT_BODY_BOLD;
                collect_inlines(fl, arena, fonts, inl->first_child, sfid, max_width, COL_HEADING, strike, base_dir, root_dir);
                break;
            }
            case TD3_INL_EM: {
                td3_font_id efid = (base_fid == TD3_FONT_HEADING) ? TD3_FONT_HEADING : TD3_FONT_BODY_ITALIC;
                collect_inlines(fl, arena, fonts, inl->first_child, efid, max_width, base_color, strike, base_dir, root_dir);
                break;
            }
            case TD3_INL_STRIKE:
                collect_inlines(fl, arena, fonts, inl->first_child, base_fid, max_width, COL_MUTED, true, base_dir, root_dir);
                break;
            case TD3_INL_CODE: {
                td3_box *cb = make_glyph_run(arena, fonts, TD3_FONT_MONO, inl->text, inl->text_len, COL_CODE, true, inl->byte_start, inl->byte_end);
                cb->has_bg = true;
                cb->bg_color = COL_CODE_BG;
                cb->bg_pad_x = 3.0f;
                cb->bg_pad_y = 2.0f;
                flow_push(fl, arena, cb);
                break;
            }
            case TD3_INL_MATH: {
                td3_box *mb = td3_layout_math(inl->math, fonts, false, COL_MATH, arena);
                mb->has_source = true;
                mb->byte_start = inl->byte_start;
                mb->byte_end = inl->byte_end;
                flow_push(fl, arena, mb);
                break;
            }
            case TD3_INL_LINK: {
                size_t before = fl->count;
                collect_inlines(fl, arena, fonts, inl->first_child, base_fid, max_width, COL_LINK, strike, base_dir, root_dir);
                if (inl->target && inl->target[0]) {
                    for (size_t k = before; k < fl->count; ++k) {
                        if (fl->items[k]->kind == TD3_BOX_GLYPH_RUN) {
                            fl->items[k]->link_target = inl->target;
                            fl->items[k]->link_kind = TD3_LINK_EXTERNAL;
                        }
                    }
                }
                break;
            }
            case TD3_INL_WIKILINK: {
                size_t before = fl->count;
                collect_text_words(fl, arena, fonts, base_fid, inl->text, inl->text_len, max_width, COL_WIKILINK, strike, inl->byte_start, inl->byte_end);
                for (size_t k = before; k < fl->count; ++k) {
                    if (fl->items[k]->kind == TD3_BOX_GLYPH_RUN) {
                        fl->items[k]->link_target = inl->target;
                        fl->items[k]->link_kind = TD3_LINK_WIKILINK;
                    }
                }
                break;
            }
            case TD3_INL_IMAGE: {
                char resolved[1024];
                uint32_t iw = 0, ih = 0;
                if (resolve_image_path(inl->target, base_dir, root_dir, resolved, sizeof(resolved)) &&
                    td3_image_probe_size(resolved, &iw, &ih) && iw > 0 && ih > 0) {
                    float w = (float)iw;
                    float h = (float)ih;
                    float max_w = max_width > 24.0f ? max_width : 24.0f;
                    const float max_h = 420.0f;
                    if (w > max_w) {
                        float sc = max_w / w;
                        w *= sc;
                        h *= sc;
                    }
                    if (h > max_h) {
                        float sc = max_h / h;
                        w *= sc;
                        h *= sc;
                    }
                    td3_box *ib = new_box(arena, TD3_BOX_IMAGE);
                    ib->width = w;
                    ib->height = h;
                    ib->depth = 0.0f;
                    ib->has_source = true;
                    ib->byte_start = inl->byte_start;
                    ib->byte_end = inl->byte_end;
                    ib->image_path = arena_copy_str(arena, resolved);
                    flow_push(fl, arena, ib);
                } else {
                    char fallback[256];
                    if (inl->text && inl->text_len > 0) {
                        snprintf(fallback, sizeof(fallback), "[image: %.*s]",
                                 (int)(inl->text_len < 200u ? inl->text_len : 200u), inl->text);
                    } else {
                        snprintf(fallback, sizeof(fallback), "[image]");
                    }
                    td3_box *fb = make_glyph_run(arena, fonts, TD3_FONT_BODY_ITALIC, fallback, strlen(fallback),
                                                 COL_MUTED, true, inl->byte_start, inl->byte_end);
                    flow_push(fl, arena, fb);
                }
                break;
            }
        }
    }
}

static td3_box *wrap_flow(flow_list *fl, float max_width, float line_gap, td3_arena *arena) {
    td3_box *vb = new_box(arena, TD3_BOX_VBOX);
    td3_box *vtail = NULL;
    float y = 0.0f;
    float max_line_w = 0.0f;

    size_t idx = 0;
    while (idx < fl->count) {
        /* Skip leading glue */
        while (idx < fl->count && fl->items[idx]->kind == TD3_BOX_GLUE) idx++;
        if (idx >= fl->count) break;

        td3_box *line = new_box(arena, TD3_BOX_HBOX);
        td3_box *ltail = NULL;
        float x = 0.0f;
        size_t on_line = 0;

        while (idx < fl->count) {
            td3_box *it = fl->items[idx];
            if (on_line > 0 && x + it->width > max_width && it->kind != TD3_BOX_GLUE) {
                break;
            }
            it->x = x;
            it->y = 0.0f;
            x += it->width;
            box_add_child(line, &ltail, it);
            on_line++;
            idx++;
        }

        hbox_finalize_baseline(line);
        line->x = 0.0f;
        line->y = y;
        y += line->height + line->depth + line_gap;
        if (line->width > max_line_w) max_line_w = line->width;
        box_add_child(vb, &vtail, line);
    }

    vb->width = max_line_w;
    vb->height = y;
    vb->depth = 0.0f;
    return vb;
}

static td3_vec4 hl_tok_color(td3_hl_tok tok) {
    switch (tok) {
        case TD3_TOK_COMMENT: return (td3_vec4){0.50f, 0.57f, 0.65f, 1.0f};
        case TD3_TOK_STRING:  return (td3_vec4){0.62f, 0.84f, 0.56f, 1.0f};
        case TD3_TOK_NUMBER:  return (td3_vec4){0.94f, 0.72f, 0.44f, 1.0f};
        case TD3_TOK_KEYWORD: return (td3_vec4){0.78f, 0.58f, 0.96f, 1.0f};
        case TD3_TOK_TYPE:    return (td3_vec4){0.46f, 0.78f, 0.95f, 1.0f};
        case TD3_TOK_PUNCT:   return (td3_vec4){0.70f, 0.76f, 0.84f, 1.0f};
        default:              return COL_CODE;
    }
}

static td3_box *make_code_fence_box(
    const td3_block *blk,
    const td3_font_set *fonts,
    float max_width,
    bool show_header,
    uint32_t fence_idx,
    td3_arena *arena
) {
    td3_box *vb = new_box(arena, TD3_BOX_VBOX);
    vb->has_bg = true;
    vb->bg_color = blk->is_exec_result ? (td3_vec4){0.08f, 0.13f, 0.12f, 0.94f} : COL_CODE_BG;
    vb->bg_pad_x = 12.0f;
    vb->bg_pad_y = 8.0f;
    vb->has_source = true;
    vb->byte_start = blk->byte_start;
    vb->byte_end = blk->byte_end;

    td3_fence_exec_opts fo;
    (void)td3_exec_parse_fence_info(blk->info, blk->info_len, &fo);

    td3_box *tail = NULL;
    float y = 0.0f;
    float max_w = 0.0f;

    /* Compact header bar: language/flags + clickable [Run] pill (or "output" for results) */
    if (show_header && (blk->is_exec_result || blk->info_len > 0)) {
        td3_box *hdr = new_box(arena, TD3_BOX_HBOX);
        td3_box *htail = NULL;
        float hdr_h = 16.0f;
        float hdr_d = 4.0f;

        if (blk->is_exec_result) {
            const char *olbl = "output";
            td3_box *lb = make_glyph_run(arena, fonts, TD3_FONT_SCRIPT, olbl, strlen(olbl),
                                         (td3_vec4){0.42f, 0.82f, 0.68f, 0.92f}, false, 0u, 0u);
            lb->x = 0.0f;
            lb->y = 0.0f;
            if (lb->height > hdr_h) hdr_h = lb->height;
            if (lb->depth > hdr_d) hdr_d = lb->depth;
            box_add_child(hdr, &htail, lb);
        } else {
            char info_buf[128];
            size_t il = blk->info_len < sizeof(info_buf) - 1u ? blk->info_len : sizeof(info_buf) - 1u;
            memcpy(info_buf, blk->info, il);
            info_buf[il] = '\0';
            td3_box *lb = make_glyph_run(arena, fonts, TD3_FONT_SCRIPT, info_buf, il,
                                         (td3_vec4){0.58f, 0.68f, 0.82f, 0.92f}, false, 0u, 0u);
            lb->x = 0.0f;
            lb->y = 0.0f;
            if (lb->width > max_w) max_w = lb->width;
            if (lb->height > hdr_h) hdr_h = lb->height;
            if (lb->depth > hdr_d) hdr_d = lb->depth;
            box_add_child(hdr, &htail, lb);

            if (fo.runnable) {
                char idx_str[16];
                snprintf(idx_str, sizeof(idx_str), "%u", (unsigned)fence_idx);
                char *idx_copy = (char *)td3_arena_alloc(arena, strlen(idx_str) + 1u, 1u);
                memcpy(idx_copy, idx_str, strlen(idx_str) + 1u);
                const char *rlbl = "[Run]";
                td3_box *rb = make_glyph_run(arena, fonts, TD3_FONT_SCRIPT, rlbl, strlen(rlbl),
                                             (td3_vec4){0.50f, 0.88f, 0.70f, 1.0f}, false, 0u, 0u);
                float rx = max_width - 28.0f - rb->width;
                if (rx < lb->width + 18.0f) rx = lb->width + 18.0f;
                rb->x = rx;
                rb->y = 0.0f;
                rb->link_kind = TD3_LINK_RUN_BLOCK;
                rb->link_target = idx_copy;
                if (rx + rb->width > max_w) max_w = rx + rb->width;
                if (rb->height > hdr_h) hdr_h = rb->height;
                if (rb->depth > hdr_d) hdr_d = rb->depth;
                box_add_child(hdr, &htail, rb);
            }
        }
        hdr->x = 0.0f;
        hdr->y = y;
        hdr->width = max_w;
        hdr->height = hdr_h;
        hdr->depth = hdr_d;
        y += hdr_h + hdr_d + 6.0f;
        box_add_child(vb, &tail, hdr);
    }

    const char *s = blk->text ? blk->text : "";
    size_t len = blk->text_len;
    size_t pos = 0;
    td3_hl_lang lang = blk->is_exec_result ? TD3_HL_NONE : td3_hl_detect_lang(blk->info, blk->info_len);
    td3_hl_state hl_st = {0, 0};
    td3_hl_span hl_spans[128];

    while (pos < len) {
        size_t le = pos;
        while (le < len && s[le] != '\n') le++;
        size_t line_len = le - pos;
        if (line_len > 0 && s[pos + line_len - 1u] == '\r') line_len--;
        size_t sc = (lang != TD3_HL_NONE && line_len > 0)
            ? td3_hl_scan_line(lang, s + pos, line_len, &hl_st, hl_spans, 128u)
            : 0u;
        if (sc > 1u || (sc == 1u && hl_spans[0].kind != TD3_TOK_PLAIN)) {
            td3_box *hb = new_box(arena, TD3_BOX_HBOX);
            hb->has_source = true;
            hb->byte_start = blk->content_start + (uint32_t)pos;
            hb->byte_end = blk->content_start + (uint32_t)(pos + line_len);
            td3_box *htail = NULL;
            float lx = 0.0f;
            float max_h = 0.0f;
            float max_d = 0.0f;
            for (size_t si = 0; si < sc; ++si) {
                uint32_t a = hl_spans[si].start;
                uint32_t b = hl_spans[si].end;
                if (b <= a || b > line_len) continue;
                td3_box *run = make_glyph_run(arena, fonts, TD3_FONT_MONO,
                                              s + pos + a, b - a,
                                              hl_tok_color(hl_spans[si].kind), true,
                                              blk->content_start + (uint32_t)pos + a,
                                              blk->content_start + (uint32_t)pos + b);
                run->x = lx;
                run->y = 0.0f;
                lx += run->width;
                if (run->height > max_h) max_h = run->height;
                if (run->depth > max_d) max_d = run->depth;
                box_add_child(hb, &htail, run);
            }
            hb->x = 0.0f;
            hb->y = y;
            hb->width = lx;
            hb->height = max_h > 0.0f ? max_h : 16.0f;
            hb->depth = max_d;
            y += hb->height + hb->depth + 4.0f;
            if (lx > max_w) max_w = lx;
            box_add_child(vb, &tail, hb);
        } else {
            td3_vec4 col = blk->is_exec_result ? (td3_vec4){0.80f, 0.94f, 0.88f, 1.0f} : COL_CODE;
            td3_box *run = make_glyph_run(arena, fonts, TD3_FONT_MONO, s + pos, line_len, col, true,
                                          blk->content_start + (uint32_t)pos,
                                          blk->content_start + (uint32_t)(pos + line_len));
            run->x = 0.0f;
            run->y = y;
            y += run->height + run->depth + 4.0f;
            if (run->width > max_w) max_w = run->width;
            box_add_child(vb, &tail, run);
        }
        pos = (le < len) ? le + 1u : len;
    }

    float total_h = y > 0.0f ? y : 24.0f;
    /* Left accent bar: cool-blue for source code, teal/green for exec results */
    td3_box *accent = new_box(arena, TD3_BOX_RULE);
    accent->x = -vb->bg_pad_x;
    accent->y = -vb->bg_pad_y;
    accent->width = 3.0f;
    accent->height = total_h + vb->bg_pad_y * 2.0f;
    accent->depth = 0.0f;
    accent->color = blk->is_exec_result
        ? (td3_vec4){0.30f, 0.80f, 0.65f, 0.95f}
        : (td3_vec4){0.38f, 0.58f, 0.92f, 0.90f};
    box_add_child(vb, &tail, accent);

    vb->width = max_w > max_width - 24.0f ? max_w : max_width - 24.0f;
    vb->height = total_h;
    vb->depth = 0.0f;
    return vb;
}

static td3_box *layout_block(
    const td3_block *blk,
    const td3_font_set *fonts,
    float max_width,
    const char *base_dir,
    const char *root_dir,
    td3_arena *arena
) {
    switch (blk->kind) {
        case TD3_BLK_HEADING: {
            flow_list fl = {0};
            collect_inlines(&fl, arena, fonts, blk->inlines, TD3_FONT_HEADING, max_width, COL_HEADING, false, base_dir, root_dir);
            td3_box *vb = wrap_flow(&fl, max_width, 6.0f, arena);
            vb->has_source = true;
            vb->byte_start = blk->byte_start;
            vb->byte_end = blk->byte_end;
            return vb;
        }
        case TD3_BLK_PARAGRAPH: {
            flow_list fl = {0};
            collect_inlines(&fl, arena, fonts, blk->inlines, TD3_FONT_BODY, max_width, COL_TEXT, false, base_dir, root_dir);
            td3_box *vb = wrap_flow(&fl, max_width, 6.0f, arena);
            vb->has_source = true;
            vb->byte_start = blk->byte_start;
            vb->byte_end = blk->byte_end;
            return vb;
        }
        case TD3_BLK_CODE_FENCE:
            return make_code_fence_box(blk, fonts, max_width, false, 0u, arena);
        case TD3_BLK_MATH_DISPLAY: {
            td3_box *mb = td3_layout_math(blk->math, fonts, true, COL_MATH, arena);
            td3_box *wrap = new_box(arena, TD3_BOX_VBOX);
            wrap->has_bg = true;
            wrap->bg_color = COL_MATH_BG;
            wrap->bg_pad_x = 12.0f;
            wrap->bg_pad_y = 10.0f;
            wrap->has_source = true;
            wrap->byte_start = blk->byte_start;
            wrap->byte_end = blk->byte_end;
            float w = max_width - 24.0f;
            if (mb->width > w) w = mb->width;
            mb->x = (w - mb->width) * 0.5f;
            mb->y = 0.0f;
            wrap->first_child = mb;
            wrap->width = w;
            wrap->height = mb->height + mb->depth;
            wrap->depth = 0.0f;
            return wrap;
        }
        case TD3_BLK_BLOCKQUOTE: {
            td3_box *hb = new_box(arena, TD3_BOX_HBOX);
            td3_box *tail = NULL;
            td3_box *inner = new_box(arena, TD3_BOX_VBOX);
            td3_box *itail = NULL;
            float y = 0.0f;
            float mw = 0.0f;
            for (const td3_block *c = blk->first_child; c; c = c->next) {
                td3_box *cb = layout_block(c, fonts, max_width - 24.0f, base_dir, root_dir, arena);
                cb->x = 0.0f;
                cb->y = y;
                y += cb->height + cb->depth + 6.0f;
                if (cb->width > mw) mw = cb->width;
                box_add_child(inner, &itail, cb);
            }
            inner->width = mw;
            inner->height = y;
            td3_box *bar = make_rule(arena, 4.0f, y > 0.0f ? y - 6.0f : 16.0f, 0.0f, COL_QUOTE_BAR);
            bar->x = 0.0f;
            bar->y = 0.0f;
            inner->x = 14.0f;
            inner->y = 0.0f;
            box_add_child(hb, &tail, bar);
            box_add_child(hb, &tail, inner);
            hb->width = 14.0f + mw;
            hb->height = y;
            return hb;
        }
        case TD3_BLK_LIST: {
            td3_box *vb = new_box(arena, TD3_BOX_VBOX);
            td3_box *tail = NULL;
            float y = 0.0f;
            float mw = 0.0f;
            int num = blk->list_start;
            for (const td3_block *it = blk->first_child; it; it = it->next) {
                char marker[32];
                if (it->is_task) {
                    snprintf(marker, sizeof(marker), "%s", it->task_checked ? "[x] " : "[ ] ");
                } else if (blk->list_ordered) {
                    snprintf(marker, sizeof(marker), "%d. ", num++);
                } else {
                    snprintf(marker, sizeof(marker), "• ");
                }
                td3_box *mk = make_glyph_run(arena, fonts, TD3_FONT_BODY, marker, strlen(marker),
                                             it->is_task ? COL_LINK : COL_MUTED, false, 0, 0);
                flow_list fl = {0};
                collect_inlines(&fl, arena, fonts, it->inlines, TD3_FONT_BODY, max_width - 28.0f, COL_TEXT, false, base_dir, root_dir);
                td3_box *body = wrap_flow(&fl, max_width - 28.0f, 4.0f, arena);

                td3_box *row = new_box(arena, TD3_BOX_HBOX);
                td3_box *rtail = NULL;
                mk->x = 0.0f;
                mk->y = 0.0f;
                body->x = 28.0f;
                body->y = 0.0f;
                box_add_child(row, &rtail, mk);
                box_add_child(row, &rtail, body);
                row->width = 28.0f + body->width;
                row->height = body->height > mk->height + mk->depth ? body->height : mk->height + mk->depth;
                row->x = 0.0f;
                row->y = y;
                row->has_source = true;
                row->byte_start = it->byte_start;
                row->byte_end = it->byte_end;
                y += row->height + 4.0f;
                if (row->width > mw) mw = row->width;
                box_add_child(vb, &tail, row);
            }
            vb->width = mw;
            vb->height = y;
            return vb;
        }
        case TD3_BLK_TABLE: {
            if (blk->table_rows == 0 || blk->table_cols == 0) {
                return make_glue(arena, 0.0f, 0.0f, 0.0f);
            }
            size_t rows = blk->table_rows;
            size_t cols = blk->table_cols;
            bool compact = (cols >= 5u);
            td3_font_id cell_fid = compact ? TD3_FONT_MATH_SCRIPT : TD3_FONT_BODY;
            float col_gap = compact ? 8.0f : 12.0f;
            float pad_x = compact ? 5.0f : 7.0f;
            float overhead = (float)cols * (2.0f * pad_x) + (cols > 1u ? (float)(cols - 1u) * col_gap : 0.0f);
            float avail_w = max_width - overhead;
            if (avail_w < 40.0f) avail_w = 40.0f;

            float *min_w = (float *)td3_arena_alloc(arena, cols * sizeof(float), _Alignof(float));
            float *nat_w = (float *)td3_arena_alloc(arena, cols * sizeof(float), _Alignof(float));
            float *col_w = (float *)td3_arena_alloc(arena, cols * sizeof(float), _Alignof(float));
            for (size_t c = 0; c < cols; ++c) {
                min_w[c] = 24.0f;
                nat_w[c] = 24.0f;
            }

            /* Pass 1: measure longest single token (min_w) and full unwrapped width (nat_w) per column */
            for (size_t r = 0; r < rows; ++r) {
                for (size_t c = 0; c < cols; ++c) {
                    const td3_table_cell *tc = &blk->table_cells[r * cols + c];
                    flow_list fl = {0};
                    collect_inlines(&fl, arena, fonts, tc->inlines, cell_fid, avail_w,
                                    (r == 0) ? COL_HEADING : COL_TEXT, false, base_dir, root_dir);
                    float wsum = 0.0f;
                    for (size_t k = 0; k < fl.count; ++k) {
                        const td3_box *it = fl.items[k];
                        wsum += it->width;
                        if (it->kind != TD3_BOX_GLUE) {
                            float tok_w = it->width;
                            if (tok_w > 130.0f) tok_w = 130.0f;
                            if (tok_w > min_w[c]) min_w[c] = tok_w;
                        }
                    }
                    if (wsum > nat_w[c]) nat_w[c] = wsum;
                    if (nat_w[c] < min_w[c]) nat_w[c] = min_w[c];
                }
            }

            /* Allocate min_w first (keeps dates/words intact), then distribute surplus proportionally */
            float total_nat = 0.0f;
            float total_min = 0.0f;
            for (size_t c = 0; c < cols; ++c) {
                total_nat += nat_w[c];
                total_min += min_w[c];
            }
            if (total_nat <= avail_w) {
                for (size_t c = 0; c < cols; ++c) col_w[c] = nat_w[c];
            } else if (total_min >= avail_w) {
                for (size_t c = 0; c < cols; ++c) {
                    col_w[c] = (total_min > 0.0f) ? (avail_w * (min_w[c] / total_min)) : (avail_w / (float)cols);
                }
            } else {
                float surplus = avail_w - total_min;
                float extra_nat = 0.0f;
                for (size_t c = 0; c < cols; ++c) {
                    extra_nat += (nat_w[c] - min_w[c]);
                }
                for (size_t c = 0; c < cols; ++c) {
                    float ex = nat_w[c] - min_w[c];
                    col_w[c] = min_w[c] + ((extra_nat > 0.0f) ? (surplus * (ex / extra_nat)) : 0.0f);
                }
            }

            /* Pass 2: wrap each cell inside its assigned column width */
            td3_box **cells = (td3_box **)td3_arena_alloc(
                arena, rows * cols * sizeof(*cells), _Alignof(td3_box *));
            for (size_t r = 0; r < rows; ++r) {
                for (size_t c = 0; c < cols; ++c) {
                    const td3_table_cell *tc = &blk->table_cells[r * cols + c];
                    flow_list fl = {0};
                    collect_inlines(&fl, arena, fonts, tc->inlines, cell_fid, col_w[c],
                                    (r == 0) ? COL_HEADING : COL_TEXT, false, base_dir, root_dir);
                    td3_box *cb = wrap_flow(&fl, col_w[c], 4.0f, arena);
                    cb->has_source = true;
                    cb->byte_start = tc->byte_start;
                    cb->byte_end = tc->byte_end;
                    cells[r * cols + c] = cb;
                }
            }
            td3_box *g = build_grid(arena, cells, rows, cols,
                                    blk->table_aligns, col_gap, 0.0f, pad_x, 5.0f, true);
            float th = g->height + g->depth;
            g->height = th;
            g->depth = 0.0f;
            g->has_source = true;
            g->byte_start = blk->byte_start;
            g->byte_end = blk->byte_end;
            return g;
        }
        case TD3_BLK_HR:
            return make_rule(arena, max_width, 2.4f, 0.0f, COL_RULE);
        case TD3_BLK_LIST_ITEM:
            break;
    }
    return make_glue(arena, 0.0f, 0.0f, 0.0f);
}

static float measure_utf8_advance(
    const td3_font_set *fonts,
    td3_font_id fid,
    const char *s,
    size_t len,
    td3_arena *arena
) {
    if (!s || len == 0 || !fonts->faces[fid]) return 0.0f;
    td3_shaped_glyph *glyphs = NULL;
    size_t gcount = 0;
    float adv = 0.0f;
    if (!td3_font_shape_utf8(fonts->faces[fid], s, len, arena, &glyphs, &gcount, &adv)) {
        return 0.0f;
    }
    return adv;
}

static size_t snap_utf8_boundary(const char *s, size_t len, size_t pos) {
    if (pos >= len) return len;
    while (pos > 0 && (((unsigned char)s[pos]) & 0xC0u) == 0x80u) {
        pos--;
    }
    return pos;
}

static td3_box *layout_raw_edit_block(
    const td3_doc *doc,
    size_t range_start,
    size_t range_end,
    const td3_font_set *fonts,
    float max_width,
    td3_live_edit_state *edit,
    td3_arena *arena
) {
    if (range_start > doc->src_len) range_start = doc->src_len;
    if (range_end > doc->src_len) range_end = doc->src_len;
    if (range_end < range_start) range_end = range_start;

    td3_box *vbox = new_box(arena, TD3_BOX_VBOX);
    vbox->has_bg = true;
    vbox->bg_color = (td3_vec4){0.10f, 0.13f, 0.19f, 0.96f};
    vbox->bg_pad_x = 8.0f;
    vbox->bg_pad_y = 6.0f;

    td3_font_metrics fm = td3_font_face_metrics(fonts->faces[TD3_FONT_MONO]);
    float line_h = fm.line_height > 0.0f ? (fm.line_height + 2.0f) : 22.0f;
    float wrap_w = max_width - 12.0f;
    if (wrap_w < 120.0f) wrap_w = 120.0f;
    float text_x = 8.0f;

    td3_box *tail = NULL;
    float y = 0.0f;
    size_t pos = range_start;
    for (;;) {
        size_t nl = pos;
        while (nl < range_end && doc->src[nl] != '\n') {
            nl++;
        }

        size_t seg = pos;
        for (;;) {
            size_t seg_end = nl;
            bool wrapped = false;
            if (nl > seg) {
                float full_w = measure_utf8_advance(fonts, TD3_FONT_MONO, doc->src + seg, nl - seg, arena);
                if (full_w > wrap_w) {
                    /* Estimate wrap point proportionally, then back up to a UTF-8 boundary that fits */
                    size_t est = seg + (size_t)((float)(nl - seg) * (wrap_w / full_w));
                    if (est <= seg) est = seg + 1u;
                    if (est > nl) est = nl;
                    est = snap_utf8_boundary(doc->src, nl, est);
                    while (est > seg + 1u &&
                           measure_utf8_advance(fonts, TD3_FONT_MONO, doc->src + seg, est - seg, arena) > wrap_w) {
                        est = snap_utf8_boundary(doc->src, nl, est - 1u);
                    }
                    if (est <= seg) {
                        est = seg + 1u;
                        while (est < nl && (((unsigned char)doc->src[est]) & 0xC0u) == 0x80u) est++;
                    }
                    /* Prefer breaking on a space if reasonably close */
                    size_t sp = est;
                    while (sp > seg + 1u && (est - sp) < 24u && doc->src[sp - 1u] != ' ') sp--;
                    if (sp > seg + 1u && doc->src[sp - 1u] == ' ') est = sp;
                    seg_end = est;
                    wrapped = (seg_end < nl);
                }
            }

            /* Selection highlight on this visual line */
            if (edit->sel_start < edit->sel_end &&
                edit->sel_end > seg && edit->sel_start < seg_end) {
                size_t ov0 = edit->sel_start > seg ? edit->sel_start : seg;
                size_t ov1 = edit->sel_end < seg_end ? edit->sel_end : seg_end;
                float sx0 = text_x + measure_utf8_advance(fonts, TD3_FONT_MONO, doc->src + seg, ov0 - seg, arena);
                float sx1 = text_x + measure_utf8_advance(fonts, TD3_FONT_MONO, doc->src + seg, ov1 - seg, arena);
                if (sx1 < sx0 + 4.0f) sx1 = sx0 + 4.0f;
                td3_box *sb = make_rule(arena, sx1 - sx0, line_h, 0.0f, (td3_vec4){0.24f, 0.44f, 0.74f, 0.55f});
                sb->x = sx0;
                sb->y = y;
                box_add_child(vbox, &tail, sb);
            }

            bool caret_here = (!edit->out_has_cursor &&
                               edit->cursor >= seg &&
                               (wrapped ? (edit->cursor < seg_end) : (edit->cursor <= seg_end)));

            const char *line_txt = doc->src + seg;
            size_t line_len = seg_end - seg;
            float pre_w = 0.0f;
            float pre_off = 0.0f;
            if (caret_here && edit->preedit && edit->preedit_len > 0) {
                size_t off = edit->cursor - seg;
                size_t comb_len = line_len + edit->preedit_len;
                char *comb = (char *)td3_arena_alloc(arena, comb_len + 1u, 1u);
                if (off > 0) memcpy(comb, line_txt, off);
                memcpy(comb + off, edit->preedit, edit->preedit_len);
                if (line_len > off) memcpy(comb + off + edit->preedit_len, line_txt + off, line_len - off);
                comb[comb_len] = '\0';
                pre_off = measure_utf8_advance(fonts, TD3_FONT_MONO, line_txt, off, arena);
                pre_w = measure_utf8_advance(fonts, TD3_FONT_MONO, edit->preedit, edit->preedit_len, arena);
                line_txt = comb;
                line_len = comb_len;
            }

            td3_box *run = make_glyph_run(arena, fonts, TD3_FONT_MONO, line_txt, line_len,
                                          (td3_vec4){0.92f, 0.95f, 1.0f, 1.0f}, true,
                                          (uint32_t)seg, (uint32_t)seg_end);
            run->x = text_x;
            run->y = y;
            if (run->height + run->depth < line_h) {
                run->height = fm.ascender > 0.0f ? fm.ascender : (line_h * 0.78f);
                run->depth = line_h - run->height;
            }
            box_add_child(vbox, &tail, run);

            if (caret_here) {
                float cx = text_x + (edit->preedit_len > 0
                    ? (pre_off + pre_w)
                    : measure_utf8_advance(fonts, TD3_FONT_MONO, doc->src + seg, edit->cursor - seg, arena));
                if (pre_w > 0.0f) {
                    td3_box *ul = make_rule(arena, pre_w, 1.5f, 0.0f, (td3_vec4){0.98f, 0.86f, 0.35f, 0.90f});
                    ul->x = text_x + pre_off;
                    ul->y = y + line_h - 2.0f;
                    box_add_child(vbox, &tail, ul);
                }
                td3_box *cur = make_rule(arena, 2.0f, line_h, 0.0f, (td3_vec4){0.98f, 0.86f, 0.35f, 1.0f});
                cur->x = cx;
                cur->y = y;
                box_add_child(vbox, &tail, cur);

                edit->out_cursor_x = cx;
                edit->out_cursor_y = y;
                edit->out_cursor_h = line_h;
                edit->out_has_cursor = true;
            }

            y += line_h;
            if (!wrapped) break;
            seg = seg_end;
        }

        if (nl >= range_end) break;
        pos = nl + 1u;
    }

    if (y < line_h) y = line_h;
    td3_box *accent = make_rule(arena, 3.0f, y, 0.0f, (td3_vec4){0.42f, 0.74f, 1.0f, 0.95f});
    accent->x = -2.0f;
    accent->y = 0.0f;
    box_add_child(vbox, &tail, accent);

    vbox->width = max_width;
    vbox->height = y;
    vbox->depth = 0.0f;
    return vbox;
}

static void box_shift_bytes(td3_box *b, uint32_t offset) {
    if (!b || offset == 0) return;
    if (b->has_source) {
        b->byte_start += offset;
        b->byte_end += offset;
    }
    for (td3_box *c = b->first_child; c; c = c->next) {
        box_shift_bytes(c, offset);
    }
}

static bool slice_has_non_ws(const char *s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)s[i];
        if (ch != ' ' && ch != '\t' && ch != '\r' && ch != '\n') return true;
    }
    return false;
}

static void emit_rendered_slice(
    const char *slice,
    size_t slice_len,
    uint32_t base_offset,
    const td3_font_set *fonts,
    float max_width,
    const char *base_dir,
    const char *root_dir,
    td3_arena *arena,
    td3_box *root,
    td3_box **tail,
    float *io_y,
    float gap
) {
    if (!slice || slice_len == 0 || !slice_has_non_ws(slice, slice_len)) return;
    td3_doc *sub = td3_parse_document(slice, slice_len, arena);
    if (!sub) return;
    for (const td3_block *sb = sub->first_block; sb; sb = sb->next) {
        td3_box *b = layout_block(sb, fonts, max_width, base_dir, root_dir, arena);
        box_shift_bytes(b, base_offset);
        b->x = 0.0f;
        b->y = *io_y;
        *io_y += b->height + b->depth + gap;
        box_add_child(root, tail, b);
    }
}

static void emit_gap_lines(
    const td3_doc *doc,
    size_t gap_start,
    size_t gap_end,
    const td3_font_set *fonts,
    float max_width,
    float mono_line_h,
    td3_live_edit_state *edit,
    td3_arena *arena,
    td3_box *root,
    td3_box **tail,
    float *io_y
) {
    if (gap_end > doc->src_len) gap_end = doc->src_len;
    size_t gl_s = gap_start;
    while (gl_s < gap_end) {
        size_t gl_e = gl_s;
        while (gl_e < gap_end && doc->src[gl_e] != '\n') gl_e++;
        size_t gl_c = (gl_e > gl_s && doc->src[gl_e - 1u] == '\r') ? (gl_e - 1u) : gl_e;
        if (!edit->out_has_cursor && edit->cursor >= gl_s && edit->cursor <= gl_e) {
            td3_box *gb = layout_raw_edit_block(doc, gl_s, gl_c, fonts, max_width, edit, arena);
            gb->x = 0.0f;
            gb->y = *io_y;
            if (edit->out_has_cursor) edit->out_cursor_y += *io_y;
            *io_y += gb->height + gb->depth;
            box_add_child(root, tail, gb);
        } else {
            td3_box *sp = new_box(arena, TD3_BOX_VBOX);
            sp->x = 0.0f;
            sp->y = *io_y;
            sp->width = max_width;
            sp->height = mono_line_h;
            sp->depth = 0.0f;
            sp->has_source = true;
            sp->byte_start = (uint32_t)gl_s;
            sp->byte_end = (uint32_t)gl_c;
            *io_y += mono_line_h;
            box_add_child(root, tail, sp);
        }
        if (gl_e >= gap_end) break;
        gl_s = gl_e + 1u;
    }
}

static void append_inline_plain(const td3_inline *inl, char *buf, size_t cap, size_t *io_len) {
    for (const td3_inline *it = inl; it; it = it->next) {
        if (it->text && it->text_len > 0) {
            size_t avail = (cap > *io_len + 1u) ? (cap - *io_len - 1u) : 0u;
            size_t n = it->text_len < avail ? it->text_len : avail;
            if (n > 0) {
                memcpy(buf + *io_len, it->text, n);
                *io_len += n;
            }
        }
        if (it->first_child) {
            append_inline_plain(it->first_child, buf, cap, io_len);
        }
    }
}

static bool block_matches_title_ci(const td3_block *blk, const char *title) {
    if (!blk || !title || !title[0]) return false;
    if (blk->kind != TD3_BLK_HEADING || blk->heading_level != 1) return false;
    char plain[512];
    size_t plen = 0;
    append_inline_plain(blk->inlines, plain, sizeof(plain), &plen);
    while (plen > 0 && (plain[plen - 1u] == ' ' || plain[plen - 1u] == '\t')) plen--;
    size_t s = 0;
    while (s < plen && (plain[s] == ' ' || plain[s] == '\t')) s++;
    const char *t = title;
    while (*t == ' ' || *t == '\t') t++;
    size_t tlen = strlen(t);
    while (tlen > 0 && (t[tlen - 1u] == ' ' || t[tlen - 1u] == '\t')) tlen--;
    if (plen - s != tlen) return false;
    for (size_t i = 0; i < tlen; ++i) {
        unsigned char ca = (unsigned char)plain[s + i];
        unsigned char cb = (unsigned char)t[i];
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) return false;
    }
    return true;
}

static td3_box *make_synthetic_h1(
    td3_arena *arena,
    const td3_font_set *fonts,
    const char *title,
    float max_width
) {
    flow_list fl = {0};
    collect_text_words(&fl, arena, fonts, TD3_FONT_HEADING, title, strlen(title),
                       max_width, COL_HEADING, false, 0u, 0u);
    td3_box *vb = wrap_flow(&fl, max_width, 6.0f, arena);
    vb->has_source = false;
    for (td3_box *line = vb->first_child; line; line = line->next) {
        line->has_source = false;
        for (td3_box *ch = line->first_child; ch; ch = ch->next) {
            ch->has_source = false;
        }
    }
    return vb;
}

td3_box *td3_layout_document_with_opts(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    const td3_layout_opts *opts,
    td3_live_edit_state *edit,
    td3_arena *arena
) {
    const char *base_dir = opts ? opts->base_dir : NULL;
    const char *root_dir = opts ? opts->root_dir : NULL;
    const bool want_h1 = (opts && opts->filename_is_h1 && opts->doc_title && opts->doc_title[0] &&
                          !block_matches_title_ci(doc->first_block, opts->doc_title));

    if (!edit || !edit->active) {
        td3_box *root = new_box(arena, TD3_BOX_VBOX);
        root->has_bg = true;
        root->bg_color = COL_CARD_BG;
        root->bg_pad_x = 24.0f;
        root->bg_pad_y = 22.0f;

        td3_box *tail = NULL;
        float y = 0.0f;

        if (doc->frontmatter.present && (doc->frontmatter.title || doc->frontmatter.context)) {
            const char *meta = doc->frontmatter.context ? doc->frontmatter.context : doc->frontmatter.uuid;
            if (meta && meta[0]) {
                td3_box *mb = make_glyph_run(arena, fonts, TD3_FONT_MONO, meta, strlen(meta), COL_MUTED,
                                             true, doc->frontmatter.byte_start, doc->frontmatter.byte_end);
                mb->x = 0.0f;
                mb->y = 0.0f;
                y += mb->height + mb->depth + 10.0f;
                box_add_child(root, &tail, mb);
            }
        }

        if (want_h1) {
            td3_box *hb = make_synthetic_h1(arena, fonts, opts->doc_title, max_width);
            hb->x = 0.0f;
            hb->y = y;
            y += hb->height + hb->depth + 14.0f;
            box_add_child(root, &tail, hb);
        }

        uint32_t fence_idx = 0;
        const bool show_hdr = opts ? opts->code_header : true;
        const td3_code_vis cvis = opts ? opts->code_visibility : TD3_CODE_VIS_ALL;
        for (const td3_block *blk = doc->first_block; blk; blk = blk->next) {
            if (blk->kind == TD3_BLK_CODE_FENCE) {
                uint32_t cur_fi = fence_idx++;
                if (!blk->is_exec_result) {
                    td3_fence_exec_opts fo;
                    (void)td3_exec_parse_fence_info(blk->info, blk->info_len, &fo);
                    bool hide = fo.force_hide ||
                                (cvis == TD3_CODE_VIS_HIDE_AUTORUN && fo.autorun && !fo.force_show) ||
                                (cvis == TD3_CODE_VIS_RESULTS_ONLY && fo.runnable && !fo.force_show);
                    if (hide) continue;
                }
                td3_box *b = make_code_fence_box(blk, fonts, max_width, show_hdr, cur_fi, arena);
                b->x = 0.0f;
                b->y = y;
                y += b->height + b->depth + 14.0f;
                box_add_child(root, &tail, b);
                continue;
            }
            td3_box *b = layout_block(blk, fonts, max_width, base_dir, root_dir, arena);
            b->x = 0.0f;
            b->y = y;
            if (blk->is_exec_result && cvis == TD3_CODE_VIS_ALL) {
                td3_box *bar = new_box(arena, TD3_BOX_RULE);
                bar->x = -12.0f;
                bar->y = y;
                bar->width = 3.0f;
                bar->height = b->height + b->depth;
                bar->depth = 0.0f;
                bar->color = (td3_vec4){0.30f, 0.80f, 0.65f, 0.85f};
                box_add_child(root, &tail, bar);
            }
            y += b->height + b->depth + 14.0f;
            box_add_child(root, &tail, b);
        }

        root->width = max_width;
        root->height = y;
        root->depth = 0.0f;
        return root;
    }

    td3_font_metrics mono_fm = td3_font_face_metrics(fonts->faces[TD3_FONT_MONO]);
    float mono_line_h = mono_fm.line_height > 0.0f ? (mono_fm.line_height + 2.0f) : 22.0f;

    edit->out_has_cursor = false;
    edit->out_cursor_x = 0.0f;
    edit->out_cursor_y = 0.0f;
    edit->out_cursor_h = mono_line_h;

    td3_box *root = new_box(arena, TD3_BOX_VBOX);
    root->has_bg = true;
    root->bg_color = COL_CARD_BG;
    root->bg_pad_x = 24.0f;
    root->bg_pad_y = 22.0f;

    td3_box *tail = NULL;
    float y = 0.0f;
    size_t prev_end = 0;

    if (doc->frontmatter.present) {
        bool fm_ends_nl = (doc->frontmatter.byte_end > doc->frontmatter.byte_start &&
                           doc->frontmatter.byte_end <= doc->src_len &&
                           doc->src[doc->frontmatter.byte_end - 1u] == '\n');
        bool cur_in_fm = (edit->cursor >= doc->frontmatter.byte_start &&
                          (fm_ends_nl ? (edit->cursor < doc->frontmatter.byte_end)
                                      : (edit->cursor <= doc->frontmatter.byte_end)));
        if (cur_in_fm) {
            size_t fm_raw_end = doc->frontmatter.byte_end;
            if (fm_raw_end > doc->frontmatter.byte_start && doc->src[fm_raw_end - 1u] == '\n') fm_raw_end--;
            if (fm_raw_end > doc->frontmatter.byte_start && doc->src[fm_raw_end - 1u] == '\r') fm_raw_end--;
            td3_box *fb = layout_raw_edit_block(doc, doc->frontmatter.byte_start,
                                                fm_raw_end, fonts, max_width, edit, arena);
            fb->x = 0.0f;
            fb->y = y;
            if (edit->out_has_cursor) edit->out_cursor_y += y;
            y += fb->height + fb->depth + 4.0f;
            box_add_child(root, &tail, fb);
        } else if (doc->frontmatter.title || doc->frontmatter.context) {
            const char *meta = doc->frontmatter.context ? doc->frontmatter.context : doc->frontmatter.uuid;
            if (meta && meta[0]) {
                td3_box *mb = make_glyph_run(arena, fonts, TD3_FONT_MONO, meta, strlen(meta), COL_MUTED,
                                             true, doc->frontmatter.byte_start, doc->frontmatter.byte_end);
                mb->x = 0.0f;
                mb->y = y;
                y += mb->height + mb->depth + 4.0f;
                box_add_child(root, &tail, mb);
            }
        }
        prev_end = doc->frontmatter.byte_end;
    }

    if (want_h1) {
        td3_box *hb = make_synthetic_h1(arena, fonts, opts->doc_title, max_width);
        hb->x = 0.0f;
        hb->y = y;
        y += hb->height + hb->depth + 10.0f;
        box_add_child(root, &tail, hb);
    }

    for (const td3_block *blk = doc->first_block; blk; blk = blk->next) {
        if (blk->byte_start > prev_end) {
            emit_gap_lines(doc, prev_end, blk->byte_start, fonts, max_width, mono_line_h,
                           edit, arena, root, &tail, &y);
        }

        bool was_placed = edit->out_has_cursor;
        bool ends_with_nl = (blk->byte_end > blk->byte_start && blk->byte_end <= doc->src_len &&
                             doc->src[blk->byte_end - 1u] == '\n');
        bool cursor_in_blk = (!was_placed && edit->cursor >= blk->byte_start &&
                              (ends_with_nl ? (edit->cursor < blk->byte_end) : (edit->cursor <= blk->byte_end)));

        if (cursor_in_blk) {
            if (blk->kind == TD3_BLK_CODE_FENCE ||
                blk->kind == TD3_BLK_MATH_DISPLAY ||
                blk->kind == TD3_BLK_TABLE) {
                size_t raw_end = blk->byte_end;
                if (raw_end > blk->byte_start && raw_end <= doc->src_len && doc->src[raw_end - 1u] == '\n') raw_end--;
                if (raw_end > blk->byte_start && raw_end <= doc->src_len && doc->src[raw_end - 1u] == '\r') raw_end--;
                td3_box *b = layout_raw_edit_block(doc, blk->byte_start, raw_end,
                                                   fonts, max_width, edit, arena);
                b->x = 0.0f;
                b->y = y;
                if (edit->out_has_cursor) edit->out_cursor_y += y;
                y += b->height + b->depth + 4.0f;
                box_add_child(root, &tail, b);
            } else {
                /* Line-level Live Preview: render surrounding lines, keep only cursor line raw */
                size_t ls = edit->cursor;
                if (ls > blk->byte_end) ls = blk->byte_end;
                while (ls > blk->byte_start && doc->src[ls - 1u] != '\n') ls--;
                size_t le = edit->cursor;
                if (le > blk->byte_end) le = blk->byte_end;
                while (le < blk->byte_end && doc->src[le] != '\n') le++;
                size_t lc = (le > ls && doc->src[le - 1u] == '\r') ? (le - 1u) : le;

                if (ls > blk->byte_start) {
                    emit_rendered_slice(doc->src + blk->byte_start, ls - blk->byte_start,
                                        blk->byte_start, fonts, max_width, base_dir, root_dir,
                                        arena, root, &tail, &y, 4.0f);
                }

                td3_box *cb = layout_raw_edit_block(doc, ls, lc, fonts, max_width, edit, arena);
                cb->x = 0.0f;
                cb->y = y;
                if (edit->out_has_cursor) edit->out_cursor_y += y;
                y += cb->height + cb->depth + 4.0f;
                box_add_child(root, &tail, cb);

                size_t after_s = (le < blk->byte_end && doc->src[le] == '\n') ? (le + 1u) : le;
                if (blk->byte_end > after_s) {
                    emit_rendered_slice(doc->src + after_s, blk->byte_end - after_s,
                                        (uint32_t)after_s, fonts, max_width, base_dir, root_dir,
                                        arena, root, &tail, &y, 4.0f);
                }
            }
        } else {
            td3_box *b = layout_block(blk, fonts, max_width, base_dir, root_dir, arena);
            b->x = 0.0f;
            b->y = y;
            y += b->height + b->depth + 4.0f;
            box_add_child(root, &tail, b);
        }
        prev_end = blk->byte_end;
    }

    if (doc->src_len > prev_end) {
        emit_gap_lines(doc, prev_end, doc->src_len, fonts, max_width, mono_line_h,
                       edit, arena, root, &tail, &y);
    }

    if (!edit->out_has_cursor) {
        size_t ls = edit->cursor;
        if (ls > doc->src_len) ls = doc->src_len;
        while (ls > 0 && doc->src[ls - 1u] != '\n') ls--;
        size_t le = edit->cursor;
        if (le > doc->src_len) le = doc->src_len;
        while (le < doc->src_len && doc->src[le] != '\n') le++;
        size_t lc = (le > ls && doc->src[le - 1u] == '\r') ? (le - 1u) : le;
        td3_box *eb = layout_raw_edit_block(doc, ls, lc, fonts, max_width, edit, arena);
        eb->x = 0.0f;
        eb->y = y;
        if (edit->out_has_cursor) edit->out_cursor_y += y;
        y += eb->height + eb->depth + 4.0f;
        box_add_child(root, &tail, eb);
    }

    root->width = max_width;
    root->height = y;
    root->depth = 0.0f;
    return root;
}

td3_box *td3_layout_document_live(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    const char *base_dir,
    const char *root_dir,
    td3_live_edit_state *edit,
    td3_arena *arena
) {
    td3_layout_opts opts = {
        .base_dir = base_dir,
        .root_dir = root_dir,
        .doc_title = NULL,
        .filename_is_h1 = false,
    };
    return td3_layout_document_with_opts(doc, fonts, max_width, &opts, edit, arena);
}

td3_box *td3_layout_document_ex(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    const char *base_dir,
    const char *root_dir,
    td3_arena *arena
) {
    td3_layout_opts opts = {
        .base_dir = base_dir,
        .root_dir = root_dir,
        .doc_title = NULL,
        .filename_is_h1 = false,
    };
    return td3_layout_document_with_opts(doc, fonts, max_width, &opts, NULL, arena);
}

td3_box *td3_layout_document(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    td3_arena *arena
) {
    return td3_layout_document_ex(doc, fonts, max_width, NULL, NULL, arena);
}

typedef struct emit_ctx {
    bool is_3d;
    td3_vec3 origin;
    td3_vec3 right;
    td3_vec3 down;
    td3_vec3 normal;
    float scale;

    td3_rect_vert *rects;
    size_t max_rects;
    size_t *rect_count;

    td3_glyph_vert *text;
    size_t max_text;
    size_t *text_count;

    td3_image_quad *images;
    size_t max_images;
    size_t *image_count;

    float max_local_x; /* 0 = unlimited */
    float min_local_y; /* scroll start */
    float max_local_y; /* 0 = unlimited */
    float y_shift;     /* applied to scrolled content (depth > 0) */
} emit_ctx;

static td3_vec3 map_pt(const emit_ctx *ctx, float lx, float ly, float z_layer) {
    if (!ctx->is_3d) {
        return (td3_vec3){ctx->origin.x + lx, ctx->origin.y + ly, 0.0f};
    }
    td3_vec3 p = td3_vec3_add(ctx->origin, td3_vec3_scale(ctx->right, lx * ctx->scale));
    p = td3_vec3_add(p, td3_vec3_scale(ctx->down, ly * ctx->scale));
    return td3_vec3_add(p, td3_vec3_scale(ctx->normal, z_layer * 0.004f));
}

static void emit_quad_poly(
    const emit_ctx *ctx,
    float x0, float y0,
    float x1, float y1,
    float x2, float y2,
    float x3, float y3,
    td3_vec4 col,
    float z_layer
) {
    if (*ctx->rect_count + 6 > ctx->max_rects) return;
    td3_vec3 p0 = map_pt(ctx, x0, y0, z_layer);
    td3_vec3 p1 = map_pt(ctx, x1, y1, z_layer);
    td3_vec3 p2 = map_pt(ctx, x2, y2, z_layer);
    td3_vec3 p3 = map_pt(ctx, x3, y3, z_layer);
    size_t i = *ctx->rect_count;
    ctx->rects[i++] = (td3_rect_vert){p0, col};
    ctx->rects[i++] = (td3_rect_vert){p1, col};
    ctx->rects[i++] = (td3_rect_vert){p2, col};
    ctx->rects[i++] = (td3_rect_vert){p0, col};
    ctx->rects[i++] = (td3_rect_vert){p2, col};
    ctx->rects[i++] = (td3_rect_vert){p3, col};
    *ctx->rect_count = i;
}

static void emit_quad_rect(const emit_ctx *ctx, float x0, float y0, float x1, float y1, td3_vec4 col, float z_layer) {
    emit_quad_poly(ctx, x0, y0, x1, y0, x1, y1, x0, y1, col, z_layer);
}

static void emit_box(const emit_ctx *ctx, const td3_box *b, float px, float py, int depth) {
    float x = px + b->x;
    float y = py + b->y;
    float box_h = b->height + b->depth;
    if (ctx->max_local_y > 0.0f && depth > 0) {
        if (y > ctx->max_local_y) return;
        if (y + box_h < ctx->min_local_y) return;
    }

    if (b->has_bg) {
        float bg_layer = (depth == 0) ? 0.0f : 1.0f;
        if (depth == 0 && ctx->max_local_y > 0.0f) {
            float vh = ctx->max_local_y - ctx->min_local_y;
            if (vh > box_h) vh = box_h;
            if (vh > 0.0f) {
                emit_quad_rect(ctx, x - b->bg_pad_x, -b->bg_pad_y,
                               x + b->width + b->bg_pad_x, vh + b->bg_pad_y, b->bg_color, bg_layer);
            }
        } else {
            float top = y + ctx->y_shift;
            float bot = y + box_h + ctx->y_shift;
            if (ctx->max_local_y > 0.0f) {
                float vh = ctx->max_local_y - ctx->min_local_y;
                if (top < 0.0f) top = 0.0f;
                if (bot > vh) bot = vh;
            }
            if (bot > top) {
                float rx0 = x - b->bg_pad_x;
                float rx1 = x + b->width + b->bg_pad_x;
                if (depth > 0 && ctx->max_local_x > 0.0f) {
                    if (rx0 >= ctx->max_local_x) rx1 = rx0;
                    else if (rx1 > ctx->max_local_x) rx1 = ctx->max_local_x;
                }
                if (rx1 > rx0) {
                    emit_quad_rect(ctx, rx0, top - b->bg_pad_y,
                                   rx1, bot + b->bg_pad_y, b->bg_color, bg_layer);
                }
            }
        }
    }

    if (b->kind == TD3_BOX_IMAGE && b->image_path) {
        if (ctx->images && ctx->image_count && *ctx->image_count < ctx->max_images && b->height > 0.0f && b->width > 0.0f) {
            float top = y + ctx->y_shift;
            float bot = y + b->height + ctx->y_shift;
            float v0 = 0.0f;
            float v1 = 1.0f;
            if (ctx->max_local_y > 0.0f) {
                float vh = ctx->max_local_y - ctx->min_local_y;
                if (top < 0.0f) {
                    v0 = (-top) / b->height;
                    top = 0.0f;
                }
                if (bot > vh) {
                    v1 = 1.0f - (bot - vh) / b->height;
                    bot = vh;
                }
            }
            if (bot > top && v1 > v0) {
                td3_image_quad *q = &ctx->images[(*ctx->image_count)++];
                q->path = b->image_path;
                q->p0 = map_pt(ctx, x, top, 2.5f);
                q->p1 = map_pt(ctx, x + b->width, top, 2.5f);
                q->p2 = map_pt(ctx, x + b->width, bot, 2.5f);
                q->p3 = map_pt(ctx, x, bot, 2.5f);
                q->uv0 = (td3_vec2){0.0f, v0};
                q->uv1 = (td3_vec2){1.0f, v1};
            }
        }
        return;
    }

    if (b->kind == TD3_BOX_STROKE) {
        float sx0 = px + b->stroke_x0;
        float sy0 = py + b->stroke_y0 + ctx->y_shift;
        float sx1 = px + b->stroke_x1;
        float sy1 = py + b->stroke_y1 + ctx->y_shift;
        if (ctx->max_local_y > 0.0f) {
            float vh = ctx->max_local_y - ctx->min_local_y;
            float min_sy = sy0 < sy1 ? sy0 : sy1;
            float max_sy = sy0 > sy1 ? sy0 : sy1;
            if (max_sy < 0.0f || min_sy > vh) return;
        }
        float dx = sx1 - sx0;
        float dy = sy1 - sy0;
        float len = sqrtf(dx * dx + dy * dy);
        if (len > 1e-4f) {
            float half_t = b->stroke_thickness * 0.5f;
            float ux = dx / len;
            float uy = dy / len;
            float nx = -uy * half_t;
            float ny = ux * half_t;
            /* Slight endpoint cap extension so connected strokes join seamlessly */
            float cap = half_t * 0.35f;
            float ax = sx0 - ux * cap;
            float ay = sy0 - uy * cap;
            float bx = sx1 + ux * cap;
            float by = sy1 + uy * cap;
            emit_quad_poly(ctx,
                           ax + nx, ay + ny,
                           bx + nx, by + ny,
                           bx - nx, by - ny,
                           ax - nx, ay - ny,
                           b->color, 2.0f);
        }
        return;
    }

    if (b->kind == TD3_BOX_RULE) {
        float top = y + ctx->y_shift;
        float bot = y + box_h + ctx->y_shift;
        if (ctx->max_local_y > 0.0f) {
            float vh = ctx->max_local_y - ctx->min_local_y;
            if (top < 0.0f || bot > vh) return;
        }
        float rx1 = x + b->width;
        if (ctx->max_local_x > 0.0f) {
            if (x >= ctx->max_local_x) return;
            if (rx1 > ctx->max_local_x) rx1 = ctx->max_local_x;
        }
        if (rx1 > x) {
            emit_quad_rect(ctx, x, top, rx1, bot, b->color, 2.0f);
        }
        return;
    }

    if (b->kind == TD3_BOX_GLYPH_RUN) {
        float base_y = y + b->height + ctx->y_shift;
        float vh = (ctx->max_local_y > 0.0f) ? (ctx->max_local_y - ctx->min_local_y) : 0.0f;
        if (ctx->max_local_y > 0.0f) {
            if (base_y + b->depth > vh || base_y - b->height < 0.0f) return;
        }
        for (size_t g = 0; g < b->glyph_count; ++g) {
            const td3_shaped_glyph *sg = &b->glyphs[g];
            if (sg->w <= 0.0f || sg->h <= 0.0f) continue;
            if (*ctx->text_count + 6 > ctx->max_text) break;
            float gx0 = x + sg->x;
            float gy0 = base_y + sg->y;
            float gx1 = gx0 + sg->w;
            if (ctx->max_local_x > 0.0f && (gx0 >= ctx->max_local_x || gx1 > ctx->max_local_x + 4.0f)) continue;
            float gy1 = gy0 + sg->h;
            if (ctx->max_local_y > 0.0f && (gy0 < 0.0f || gy1 > vh)) continue;
            td3_vec3 p0 = map_pt(ctx, gx0, gy0, 3.0f);
            td3_vec3 p1 = map_pt(ctx, gx1, gy0, 3.0f);
            td3_vec3 p2 = map_pt(ctx, gx1, gy1, 3.0f);
            td3_vec3 p3 = map_pt(ctx, gx0, gy1, 3.0f);
            size_t i = *ctx->text_count;
            ctx->text[i++] = (td3_glyph_vert){p0, {sg->u0, sg->v0}, b->color};
            ctx->text[i++] = (td3_glyph_vert){p1, {sg->u1, sg->v0}, b->color};
            ctx->text[i++] = (td3_glyph_vert){p2, {sg->u1, sg->v1}, b->color};
            ctx->text[i++] = (td3_glyph_vert){p0, {sg->u0, sg->v0}, b->color};
            ctx->text[i++] = (td3_glyph_vert){p2, {sg->u1, sg->v1}, b->color};
            ctx->text[i++] = (td3_glyph_vert){p3, {sg->u0, sg->v1}, b->color};
            *ctx->text_count = i;
        }
        if (b->strike) {
            float sy = base_y - b->height * 0.35f;
            float rx1 = x + b->width;
            if (ctx->max_local_x > 0.0f && rx1 > ctx->max_local_x) rx1 = ctx->max_local_x;
            if (rx1 > x) {
                emit_quad_rect(ctx, x, sy, rx1, sy + 1.5f, b->color, 2.0f);
            }
        }
        return;
    }

    for (const td3_box *c = b->first_child; c; c = c->next) {
        emit_box(ctx, c, x, y, depth + 1);
    }
}

void td3_layout_emit_2d_ex(
    const td3_box *root,
    float origin_x,
    float origin_y,
    td3_rect_vert *out_rects,
    size_t max_rects,
    size_t *io_rect_count,
    td3_glyph_vert *out_text,
    size_t max_text,
    size_t *io_text_count,
    td3_image_quad *out_images,
    size_t max_images,
    size_t *io_image_count
) {
    if (!root) return;
    emit_ctx ctx = {
        .is_3d = false,
        .origin = {origin_x, origin_y, 0.0f},
        .rects = out_rects,
        .max_rects = max_rects,
        .rect_count = io_rect_count,
        .text = out_text,
        .max_text = max_text,
        .text_count = io_text_count,
        .images = out_images,
        .max_images = max_images,
        .image_count = io_image_count,
        .max_local_x = root->has_bg ? (root->width + 8.0f) : 0.0f,
    };
    emit_box(&ctx, root, 0.0f, 0.0f, 0);
}

void td3_layout_emit_2d(
    const td3_box *root,
    float origin_x,
    float origin_y,
    td3_rect_vert *out_rects,
    size_t max_rects,
    size_t *io_rect_count,
    td3_glyph_vert *out_text,
    size_t max_text,
    size_t *io_text_count
) {
    td3_layout_emit_2d_ex(root, origin_x, origin_y, out_rects, max_rects, io_rect_count,
                          out_text, max_text, io_text_count, NULL, 0, NULL);
}

void td3_layout_emit_3d_window_ex(
    const td3_box *root,
    td3_vec3 origin,
    td3_vec3 right_axis,
    td3_vec3 down_axis,
    float scale,
    float scroll_y,
    float view_h,
    td3_rect_vert *out_rects,
    size_t max_rects,
    size_t *io_rect_count,
    td3_glyph_vert *out_text,
    size_t max_text,
    size_t *io_text_count,
    td3_image_quad *out_images,
    size_t max_images,
    size_t *io_image_count
) {
    if (!root) return;
    if (scroll_y < 0.0f) scroll_y = 0.0f;
    td3_vec3 normal = td3_vec3_normalize(td3_vec3_cross(right_axis, td3_vec3_scale(down_axis, -1.0f)));
    emit_ctx ctx = {
        .is_3d = true,
        .origin = origin,
        .right = right_axis,
        .down = down_axis,
        .normal = normal,
        .scale = scale,
        .rects = out_rects,
        .max_rects = max_rects,
        .rect_count = io_rect_count,
        .text = out_text,
        .max_text = max_text,
        .text_count = io_text_count,
        .images = out_images,
        .max_images = max_images,
        .image_count = io_image_count,
        .max_local_x = root->has_bg ? (root->width + 8.0f) : 0.0f,
        .min_local_y = (view_h > 0.0f) ? scroll_y : 0.0f,
        .max_local_y = (view_h > 0.0f) ? (scroll_y + view_h) : 0.0f,
        .y_shift = (view_h > 0.0f) ? -scroll_y : 0.0f,
    };
    emit_box(&ctx, root, 0.0f, 0.0f, 0);

    /* Subtle scrollbar when document exceeds viewport height */
    if (view_h > 0.0f && root->height > view_h) {
        float sb_x0 = root->width + 11.0f;
        float sb_x1 = root->width + 16.0f;
        emit_quad_rect(&ctx, sb_x0, 0.0f, sb_x1, view_h, (td3_vec4){0.18f, 0.22f, 0.28f, 0.65f}, 1.5f);
        float thumb_h = view_h * (view_h / root->height);
        if (thumb_h < 28.0f) thumb_h = 28.0f;
        float max_scroll = root->height - view_h;
        float t = max_scroll > 0.0f ? (scroll_y / max_scroll) : 0.0f;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        float thumb_y = t * (view_h - thumb_h);
        emit_quad_rect(&ctx, sb_x0, thumb_y, sb_x1, thumb_y + thumb_h, (td3_vec4){0.52f, 0.64f, 0.82f, 0.90f}, 2.2f);
    }
}

void td3_layout_emit_3d_window(
    const td3_box *root,
    td3_vec3 origin,
    td3_vec3 right_axis,
    td3_vec3 down_axis,
    float scale,
    float scroll_y,
    float view_h,
    td3_rect_vert *out_rects,
    size_t max_rects,
    size_t *io_rect_count,
    td3_glyph_vert *out_text,
    size_t max_text,
    size_t *io_text_count
) {
    td3_layout_emit_3d_window_ex(root, origin, right_axis, down_axis, scale, scroll_y, view_h,
                                 out_rects, max_rects, io_rect_count,
                                 out_text, max_text, io_text_count, NULL, 0, NULL);
}

void td3_layout_emit_3d_clipped(
    const td3_box *root,
    td3_vec3 origin,
    td3_vec3 right_axis,
    td3_vec3 down_axis,
    float scale,
    float max_local_y,
    td3_rect_vert *out_rects,
    size_t max_rects,
    size_t *io_rect_count,
    td3_glyph_vert *out_text,
    size_t max_text,
    size_t *io_text_count
) {
    td3_layout_emit_3d_window(root, origin, right_axis, down_axis, scale, 0.0f, max_local_y,
                              out_rects, max_rects, io_rect_count,
                              out_text, max_text, io_text_count);
}

void td3_layout_emit_3d(
    const td3_box *root,
    td3_vec3 origin,
    td3_vec3 right_axis,
    td3_vec3 down_axis,
    float scale,
    td3_rect_vert *out_rects,
    size_t max_rects,
    size_t *io_rect_count,
    td3_glyph_vert *out_text,
    size_t max_text,
    size_t *io_text_count
) {
    td3_layout_emit_3d_clipped(root, origin, right_axis, down_axis, scale, 0.0f,
                               out_rects, max_rects, io_rect_count,
                               out_text, max_text, io_text_count);
}

static bool hit_test_inner(const td3_box *b, float px, float py, float tx, float ty, uint32_t *out_off) {
    float x = px + b->x;
    float y = py + b->y;
    for (const td3_box *c = b->first_child; c; c = c->next) {
        if (hit_test_inner(c, x, y, tx, ty, out_off)) {
            return true;
        }
    }
    if (b->has_source) {
        float top = y;
        float bot = y + b->height + b->depth;
        if (tx >= x && tx <= x + b->width && ty >= top && ty <= bot) {
            *out_off = b->byte_start;
            return true;
        }
    }
    return false;
}

static const char *hit_test_link_inner(
    const td3_box *b,
    float px,
    float py,
    float tx,
    float ty,
    td3_link_kind *out_kind
) {
    float x = px + b->x;
    float y = py + b->y;
    for (const td3_box *c = b->first_child; c; c = c->next) {
        const char *hit = hit_test_link_inner(c, x, y, tx, ty, out_kind);
        if (hit) return hit;
    }
    if (b->link_target && b->link_target[0]) {
        float top = y;
        float bot = y + b->height + b->depth;
        if (tx >= x - 2.0f && tx <= x + b->width + 2.0f && ty >= top - 2.0f && ty <= bot + 2.0f) {
            if (out_kind) {
                *out_kind = b->link_kind != TD3_LINK_NONE ? b->link_kind : TD3_LINK_WIKILINK;
            }
            return b->link_target;
        }
    }
    return NULL;
}

const char *td3_layout_hit_test_link_ex(
    const td3_box *root,
    float x,
    float y,
    td3_link_kind *out_kind
) {
    if (out_kind) *out_kind = TD3_LINK_NONE;
    if (!root) return NULL;
    return hit_test_link_inner(root, 0.0f, 0.0f, x, y, out_kind);
}

const char *td3_layout_hit_test_link(const td3_box *root, float x, float y) {
    return td3_layout_hit_test_link_ex(root, x, y, NULL);
}

bool td3_layout_hit_test(const td3_box *root, float x, float y, uint32_t *out_byte_offset) {
    if (!root || !out_byte_offset) return false;
    return hit_test_inner(root, 0.0f, 0.0f, x, y, out_byte_offset);
}

typedef struct byte_hit_state {
    bool exact;
    float best_dist_y;
    float best_dist_x;
    size_t best_byte;
} byte_hit_state;

static void hit_test_byte_inner(
    const td3_box *b,
    float px,
    float py,
    float tx,
    float ty,
    byte_hit_state *st
) {
    float x = px + b->x;
    float y = py + b->y;
    bool visited_child_src = false;
    for (const td3_box *c = b->first_child; c; c = c->next) {
        size_t prev_b = st->best_byte;
        bool prev_e = st->exact;
        hit_test_byte_inner(c, x, y, tx, ty, st);
        if (st->exact && (!prev_e || st->best_byte != prev_b)) {
            visited_child_src = true;
        }
    }
    if (b->has_source && b->byte_end >= b->byte_start && !visited_child_src) {
        float top = y;
        float bot = y + b->height + b->depth;
        if (bot < top + 1.0f) bot = top + 1.0f;
        float dy = 0.0f;
        if (ty < top) dy = top - ty;
        else if (ty > bot) dy = ty - bot;

        float dx = 0.0f;
        if (tx < x) dx = x - tx;
        else if (tx > x + b->width) dx = tx - (x + b->width);

        bool better = false;
        if (dy == 0.0f && dx == 0.0f) {
            if (!st->exact || b->kind == TD3_BOX_GLYPH_RUN) better = true;
        } else if (!st->exact) {
            if (dy < st->best_dist_y - 0.5f ||
                (fabsf(dy - st->best_dist_y) <= 0.5f && dx < st->best_dist_x)) {
                better = true;
            }
        }
        if (better) {
            size_t span = (size_t)(b->byte_end - b->byte_start);
            size_t off = b->byte_start;
            if (span > 0 && b->width > 1.0f) {
                float u = (tx - x) / b->width;
                if (u < 0.0f) u = 0.0f;
                if (u > 1.0f) u = 1.0f;
                off = b->byte_start + (size_t)lroundf(u * (float)span);
            }
            st->best_byte = off;
            st->best_dist_y = dy;
            st->best_dist_x = dx;
            if (dy == 0.0f && dx == 0.0f && b->kind == TD3_BOX_GLYPH_RUN) {
                st->exact = true;
            }
        }
    }
}

size_t td3_layout_hit_test_byte(
    const td3_box *root,
    const char *src,
    size_t src_len,
    float local_x,
    float local_y
) {
    if (!root || !src || src_len == 0) return 0;
    byte_hit_state st = {
        .exact = false,
        .best_dist_y = 1e9f,
        .best_dist_x = 1e9f,
        .best_byte = 0,
    };
    hit_test_byte_inner(root, 0.0f, 0.0f, local_x, local_y, &st);
    return snap_utf8_boundary(src, src_len, st.best_byte);
}
