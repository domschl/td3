#ifndef TD3_LAYOUT_H
#define TD3_LAYOUT_H

#include "core/td3_math.h"
#include "core/td3_mem.h"
#include "doc/td3_parse.h"
#include "text/td3_font.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum td3_box_kind {
    TD3_BOX_VBOX = 0,
    TD3_BOX_HBOX,
    TD3_BOX_GRID,
    TD3_BOX_GLYPH_RUN,
    TD3_BOX_RULE,
    TD3_BOX_GLUE
} td3_box_kind;

typedef struct td3_box td3_box;

struct td3_box {
    td3_box_kind kind;
    td3_box *next;
    td3_box *first_child;

    /* Position relative to parent box's top-left corner */
    float x;
    float y;
    /* TeX metrics: width, ascent above baseline (height), descent below baseline (depth) */
    float width;
    float height;
    float depth;

    /* Source byte mapping for hit-testing & Live Preview */
    uint32_t byte_start;
    uint32_t byte_end;
    bool has_source;

    /* Visual styling */
    td3_vec4 color;
    td3_vec4 bg_color;
    bool has_bg;
    float bg_pad_x;
    float bg_pad_y;

    /* Optional strikethrough or rule flag */
    bool strike;

    /* GLYPH_RUN */
    td3_font_id font_id;
    td3_shaped_glyph *glyphs;
    size_t glyph_count;

    /* GRID metadata */
    size_t grid_rows;
    size_t grid_cols;
};

typedef struct td3_rect_vert {
    td3_vec3 pos;
    td3_vec4 color;
} td3_rect_vert;

typedef struct td3_glyph_vert {
    td3_vec3 pos;
    td3_vec2 uv;
    td3_vec4 color;
} td3_glyph_vert;

td3_box *td3_layout_math(
    const td3_math_node *node,
    const td3_font_set *fonts,
    bool display_mode,
    td3_vec4 color,
    td3_arena *arena
);

td3_box *td3_layout_document(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    td3_arena *arena
);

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
);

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
);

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
);

bool td3_layout_hit_test(
    const td3_box *root,
    float x,
    float y,
    uint32_t *out_byte_offset
);

#endif /* TD3_LAYOUT_H */
