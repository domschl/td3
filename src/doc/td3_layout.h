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
    TD3_BOX_IMAGE,
    TD3_BOX_RULE,
    TD3_BOX_STROKE,
    TD3_BOX_GLUE
} td3_box_kind;

typedef enum td3_link_kind {
    TD3_LINK_NONE = 0,
    TD3_LINK_WIKILINK = 1,
    TD3_LINK_EXTERNAL = 2,
    TD3_LINK_RUN_BLOCK = 3
} td3_link_kind;

typedef enum td3_code_vis {
    TD3_CODE_VIS_ALL = 0,
    TD3_CODE_VIS_HIDE_AUTORUN = 1,
    TD3_CODE_VIS_RESULTS_ONLY = 2
} td3_code_vis;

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
    const char *link_target; /* Wikilink target or external URL (NULL for non-links) */
    td3_link_kind link_kind;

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

    /* IMAGE */
    const char *image_path;

    /* STROKE (line segment in parent-relative coords, y down) */
    float stroke_x0, stroke_y0;
    float stroke_x1, stroke_y1;
    float stroke_thickness;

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

typedef struct td3_image_quad {
    const char *path;
    td3_vec3 p0, p1, p2, p3;
    td3_vec2 uv0, uv1;
} td3_image_quad;

td3_box *td3_layout_math(
    const td3_math_node *node,
    const td3_font_set *fonts,
    bool display_mode,
    td3_vec4 color,
    td3_arena *arena
);

typedef struct td3_live_edit_state {
    bool active;
    size_t cursor;
    size_t sel_start;
    size_t sel_end;
    const char *preedit;
    size_t preedit_len;
    float out_cursor_x;
    float out_cursor_y;
    float out_cursor_h;
    bool out_has_cursor;
} td3_live_edit_state;

typedef struct td3_layout_opts {
    const char *base_dir;
    const char *root_dir;
    const char *doc_title;
    bool filename_is_h1;
    bool code_header;
    td3_code_vis code_visibility;
} td3_layout_opts;

td3_box *td3_layout_document_with_opts(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    const td3_layout_opts *opts,
    td3_live_edit_state *edit,
    td3_arena *arena
);

td3_box *td3_layout_document_ex(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    const char *base_dir,
    const char *root_dir,
    td3_arena *arena
);

td3_box *td3_layout_document_live(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    const char *base_dir,
    const char *root_dir,
    td3_live_edit_state *edit,
    td3_arena *arena
);

td3_box *td3_layout_document(
    const td3_doc *doc,
    const td3_font_set *fonts,
    float max_width,
    td3_arena *arena
);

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
);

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

const char *td3_layout_hit_test_link_ex(
    const td3_box *root,
    float x,
    float y,
    td3_link_kind *out_kind
);

const char *td3_layout_hit_test_link(
    const td3_box *root,
    float x,
    float y
);

size_t td3_layout_hit_test_byte(
    const td3_box *root,
    const char *src,
    size_t src_len,
    float local_x,
    float local_y
);

#endif /* TD3_LAYOUT_H */
