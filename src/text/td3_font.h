#ifndef TD3_FONT_H
#define TD3_FONT_H

#include "core/td3_mem.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct td3_font_system td3_font_system;
typedef struct td3_font_atlas td3_font_atlas;
typedef struct td3_font_face td3_font_face;

typedef enum td3_font_id {
    TD3_FONT_BODY = 0,
    TD3_FONT_BODY_BOLD = 1,
    TD3_FONT_BODY_ITALIC = 2,
    TD3_FONT_HEADING = 3,
    TD3_FONT_MONO = 4,
    TD3_FONT_SCRIPT = 5,
    TD3_FONT_MATH_SCRIPT = 6,
    TD3_FONT_MATH_SCRIPT_ITALIC = 7,
    TD3_FONT_COUNT = 8
} td3_font_id;

typedef struct td3_font_set {
    td3_font_atlas *atlas;
    td3_font_face *faces[TD3_FONT_COUNT];
} td3_font_set;

typedef struct td3_glyph_entry {
    uint64_t key;
    bool occupied;
    uint16_t width;
    uint16_t height;
    int16_t bearing_x;
    int16_t bearing_y;
    float u0, v0, u1, v1;
} td3_glyph_entry;

typedef struct td3_shaped_glyph {
    float x, y;          /* Top-left position relative to pen origin */
    float w, h;          /* Quad width and height in pixels */
    float u0, v0, u1, v1;
    uint32_t glyph_id;
} td3_shaped_glyph;

typedef struct td3_font_metrics {
    float ascender;
    float descender;
    float line_height;
} td3_font_metrics;

td3_font_system *td3_font_system_create(void);
void td3_font_system_destroy(td3_font_system *sys);

bool td3_font_find_path(
    td3_font_system *sys,
    const char *family_pattern,
    char *out_path,
    size_t out_cap
);

/* Shared multi-face R8 glyph atlas */
td3_font_atlas *td3_font_atlas_create(uint32_t atlas_size);
void td3_font_atlas_destroy(td3_font_atlas *atlas);
const uint8_t *td3_font_atlas_pixels(const td3_font_atlas *atlas, uint32_t *out_size);
bool td3_font_atlas_dirty(const td3_font_atlas *atlas);
void td3_font_atlas_clear_dirty(td3_font_atlas *atlas);

/* Single-face standalone load (owns its own atlas) */
td3_font_face *td3_font_face_load(
    td3_font_system *sys,
    const char *font_path,
    uint32_t pixel_size,
    uint32_t atlas_size
);
/* Shared-atlas face load */
td3_font_face *td3_font_face_load_into_atlas(
    td3_font_system *sys,
    const char *font_path,
    uint32_t pixel_size,
    td3_font_atlas *atlas,
    uint32_t face_id
);
void td3_font_face_destroy(td3_font_face *face);

td3_font_metrics td3_font_face_metrics(const td3_font_face *face);
const uint8_t *td3_font_face_atlas_pixels(const td3_font_face *face, uint32_t *out_size);
bool td3_font_face_atlas_dirty(const td3_font_face *face);
void td3_font_face_atlas_clear_dirty(td3_font_face *face);

bool td3_font_shape_utf8(
    td3_font_face *face,
    const char *utf8,
    size_t len,
    td3_arena *arena,
    td3_shaped_glyph **out_glyphs,
    size_t *out_count,
    float *out_advance_x
);

/* Convenience font set (body, heading, mono, script sharing one atlas) */
bool td3_font_set_init_ex(
    td3_font_set *set,
    td3_font_system *sys,
    uint32_t atlas_size,
    uint32_t base_px,
    const char *serif_family,
    const char *mono_family
);
bool td3_font_set_init(td3_font_set *set, td3_font_system *sys, uint32_t atlas_size);
void td3_font_set_destroy(td3_font_set *set);

#endif /* TD3_FONT_H */
