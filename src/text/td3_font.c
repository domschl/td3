#include "text/td3_font.h"

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ft.h>

#include <stdio.h>
#include <string.h>

#define TD3_GLYPH_MAP_CAP 32768u
#define TD3_ATLAS_PAD 1u

struct td3_font_system {
    FT_Library ft;
    FcConfig *fc;
};

struct td3_font_atlas {
    uint32_t size;
    uint8_t *pixels;
    uint32_t shelf_x;
    uint32_t shelf_y;
    uint32_t shelf_h;
    bool dirty;
    td3_glyph_entry *map;
    size_t map_cap;
    uint32_t next_face_id;
};

struct td3_font_face {
    td3_font_system *sys;
    FT_Face ft_face;
    hb_font_t *hb_font;
    uint32_t pixel_size;
    uint32_t face_id;
    td3_font_metrics metrics;
    td3_font_atlas *atlas;
    bool owns_atlas;
    char path[512];
    td3_font_face **fallbacks;
    size_t fallback_count;
    size_t fallback_cap;
    uint32_t miss_cps[64];
    size_t miss_count;
};

td3_font_system *td3_font_system_create(void) {
    td3_font_system *sys = (td3_font_system *)td3_calloc(1, sizeof(*sys));
    if (FT_Init_FreeType(&sys->ft) != 0) {
        td3_free(sys);
        return NULL;
    }
    sys->fc = FcInitLoadConfigAndFonts();
    if (!sys->fc) {
        FT_Done_FreeType(sys->ft);
        td3_free(sys);
        return NULL;
    }
    return sys;
}

void td3_font_system_destroy(td3_font_system *sys) {
    if (!sys) {
        return;
    }
    if (sys->fc) {
        FcConfigDestroy(sys->fc);
    }
    FcFini();
    if (sys->ft) {
        FT_Done_FreeType(sys->ft);
    }
    td3_free(sys);
}

bool td3_font_find_path(
    td3_font_system *sys,
    const char *family_pattern,
    char *out_path,
    size_t out_cap
) {
    if (!sys || !sys->fc || !family_pattern || !out_path || out_cap == 0) {
        return false;
    }
    FcPattern *pat = FcNameParse((const FcChar8 *)family_pattern);
    if (!pat) {
        return false;
    }
    FcConfigSubstitute(sys->fc, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult result = FcResultNoMatch;
    FcPattern *match = FcFontMatch(sys->fc, pat, &result);
    FcPatternDestroy(pat);
    if (!match) {
        return false;
    }

    FcChar8 *file = NULL;
    bool ok = false;
    if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file) {
        size_t len = strlen((const char *)file);
        if (len + 1 <= out_cap) {
            memcpy(out_path, file, len + 1);
            ok = true;
        }
    }
    FcPatternDestroy(match);
    return ok;
}

td3_font_atlas *td3_font_atlas_create(uint32_t atlas_size) {
    if (atlas_size == 0) {
        atlas_size = 2048u;
    }
    td3_font_atlas *atlas = (td3_font_atlas *)td3_calloc(1, sizeof(*atlas));
    atlas->size = atlas_size;
    atlas->pixels = (uint8_t *)td3_calloc((size_t)atlas_size * (size_t)atlas_size, 1);
    atlas->shelf_x = TD3_ATLAS_PAD;
    atlas->shelf_y = TD3_ATLAS_PAD;
    atlas->shelf_h = 0;
    atlas->dirty = true;
    atlas->map_cap = TD3_GLYPH_MAP_CAP;
    atlas->map = (td3_glyph_entry *)td3_calloc(atlas->map_cap, sizeof(*atlas->map));
    return atlas;
}

void td3_font_atlas_destroy(td3_font_atlas *atlas) {
    if (!atlas) {
        return;
    }
    td3_free(atlas->pixels);
    td3_free(atlas->map);
    td3_free(atlas);
}

const uint8_t *td3_font_atlas_pixels(const td3_font_atlas *atlas, uint32_t *out_size) {
    if (out_size) {
        *out_size = atlas->size;
    }
    return atlas->pixels;
}

bool td3_font_atlas_dirty(const td3_font_atlas *atlas) {
    return atlas->dirty;
}

void td3_font_atlas_clear_dirty(td3_font_atlas *atlas) {
    atlas->dirty = false;
}

static uint64_t hash_key(uint64_t k) {
    k ^= k >> 33;
    k *= 0xff51afd7ed558ccdULL;
    k ^= k >> 33;
    k *= 0xc4ceb9fe1a85ec53ULL;
    k ^= k >> 33;
    return k;
}

static const td3_glyph_entry *atlas_find_or_load(td3_font_face *face, uint32_t glyph_id) {
    td3_font_atlas *atlas = face->atlas;
    uint64_t key = ((uint64_t)face->face_id << 32) | (uint64_t)glyph_id;
    size_t mask = atlas->map_cap - 1u;
    size_t idx = (size_t)hash_key(key) & mask;

    for (size_t i = 0; i < atlas->map_cap; ++i) {
        td3_glyph_entry *e = &atlas->map[(idx + i) & mask];
        if (!e->occupied) {
            if (FT_Load_Glyph(face->ft_face, glyph_id, FT_LOAD_RENDER) != 0) {
                return NULL;
            }
            FT_GlyphSlot slot = face->ft_face->glyph;
            uint32_t gw = (uint32_t)slot->bitmap.width;
            uint32_t gh = (uint32_t)slot->bitmap.rows;

            e->occupied = true;
            e->key = key;
            e->width = (uint16_t)gw;
            e->height = (uint16_t)gh;
            e->bearing_x = (int16_t)slot->bitmap_left;
            e->bearing_y = (int16_t)slot->bitmap_top;

            if (gw == 0 || gh == 0) {
                e->u0 = e->v0 = e->u1 = e->v1 = 0.0f;
                return e;
            }

            if (atlas->shelf_x + gw + TD3_ATLAS_PAD > atlas->size) {
                atlas->shelf_x = TD3_ATLAS_PAD;
                atlas->shelf_y += atlas->shelf_h + TD3_ATLAS_PAD;
                atlas->shelf_h = 0;
            }
            if (atlas->shelf_y + gh + TD3_ATLAS_PAD > atlas->size) {
                e->u0 = e->v0 = e->u1 = e->v1 = 0.0f;
                e->width = 0;
                e->height = 0;
                return e;
            }

            uint32_t dst_x = atlas->shelf_x;
            uint32_t dst_y = atlas->shelf_y;
            for (uint32_t row = 0; row < gh; ++row) {
                uint8_t *dst = atlas->pixels + (size_t)(dst_y + row) * atlas->size + dst_x;
                const uint8_t *src = slot->bitmap.buffer + (size_t)row * (size_t)slot->bitmap.pitch;
                memcpy(dst, src, gw);
            }

            float inv = 1.0f / (float)atlas->size;
            e->u0 = (float)dst_x * inv;
            e->v0 = (float)dst_y * inv;
            e->u1 = (float)(dst_x + gw) * inv;
            e->v1 = (float)(dst_y + gh) * inv;

            atlas->shelf_x += gw + TD3_ATLAS_PAD;
            if (gh > atlas->shelf_h) {
                atlas->shelf_h = gh;
            }
            atlas->dirty = true;
            return e;
        }
        if (e->key == key) {
            return e;
        }
    }
    return NULL;
}

static td3_font_face *face_load_into_atlas_index(
    td3_font_system *sys,
    const char *font_path,
    FT_Long face_index,
    uint32_t pixel_size,
    td3_font_atlas *atlas,
    uint32_t face_id
) {
    if (!sys || !font_path || pixel_size == 0 || !atlas) {
        return NULL;
    }

    td3_font_face *face = (td3_font_face *)td3_calloc(1, sizeof(*face));
    if (FT_New_Face(sys->ft, font_path, face_index, &face->ft_face) != 0) {
        td3_free(face);
        return NULL;
    }
    if (FT_Set_Pixel_Sizes(face->ft_face, 0, pixel_size) != 0) {
        FT_Done_Face(face->ft_face);
        td3_free(face);
        return NULL;
    }

    face->hb_font = hb_ft_font_create_referenced(face->ft_face);
    if (!face->hb_font) {
        FT_Done_Face(face->ft_face);
        td3_free(face);
        return NULL;
    }

    face->sys = sys;
    face->pixel_size = pixel_size;
    if (face_id == UINT32_MAX) {
        face_id = atlas->next_face_id++;
    } else if (face_id >= atlas->next_face_id) {
        atlas->next_face_id = face_id + 1u;
    }
    face->face_id = face_id;
    size_t plen = strlen(font_path);
    if (plen >= sizeof(face->path)) plen = sizeof(face->path) - 1u;
    memcpy(face->path, font_path, plen);
    face->path[plen] = '\0';

    face->metrics.ascender = (float)face->ft_face->size->metrics.ascender / 64.0f;
    face->metrics.descender = (float)face->ft_face->size->metrics.descender / 64.0f;
    face->metrics.line_height = (float)face->ft_face->size->metrics.height / 64.0f;
    face->atlas = atlas;
    face->owns_atlas = false;
    return face;
}

td3_font_face *td3_font_face_load_into_atlas(
    td3_font_system *sys,
    const char *font_path,
    uint32_t pixel_size,
    td3_font_atlas *atlas,
    uint32_t face_id
) {
    return face_load_into_atlas_index(sys, font_path, 0, pixel_size, atlas, face_id);
}

td3_font_face *td3_font_face_load(
    td3_font_system *sys,
    const char *font_path,
    uint32_t pixel_size,
    uint32_t atlas_size
) {
    td3_font_atlas *atlas = td3_font_atlas_create(atlas_size ? atlas_size : 1024u);
    if (!atlas) {
        return NULL;
    }
    td3_font_face *face = td3_font_face_load_into_atlas(sys, font_path, pixel_size, atlas, 0u);
    if (!face) {
        td3_font_atlas_destroy(atlas);
        return NULL;
    }
    face->owns_atlas = true;
    return face;
}

void td3_font_face_destroy(td3_font_face *face) {
    if (!face) {
        return;
    }
    for (size_t i = 0; i < face->fallback_count; ++i) {
        td3_font_face_destroy(face->fallbacks[i]);
    }
    td3_free(face->fallbacks);
    if (face->hb_font) {
        hb_font_destroy(face->hb_font);
    }
    if (face->ft_face) {
        FT_Done_Face(face->ft_face);
    }
    if (face->owns_atlas && face->atlas) {
        td3_font_atlas_destroy(face->atlas);
    }
    td3_free(face);
}

td3_font_metrics td3_font_face_metrics(const td3_font_face *face) {
    return face->metrics;
}

const uint8_t *td3_font_face_atlas_pixels(const td3_font_face *face, uint32_t *out_size) {
    return td3_font_atlas_pixels(face->atlas, out_size);
}

bool td3_font_face_atlas_dirty(const td3_font_face *face) {
    return td3_font_atlas_dirty(face->atlas);
}

void td3_font_face_atlas_clear_dirty(td3_font_face *face) {
    td3_font_atlas_clear_dirty(face->atlas);
}

static uint32_t decode_utf8_cp(const char *s, size_t len, size_t *io_pos) {
    size_t i = *io_pos;
    if (i >= len) return 0u;
    unsigned char b0 = (unsigned char)s[i];
    if (b0 < 0x80u) {
        *io_pos = i + 1u;
        return (uint32_t)b0;
    }
    if ((b0 & 0xE0u) == 0xC0u && i + 1u < len) {
        unsigned char b1 = (unsigned char)s[i + 1u];
        *io_pos = i + 2u;
        return ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(b1 & 0x3Fu);
    }
    if ((b0 & 0xF0u) == 0xE0u && i + 2u < len) {
        unsigned char b1 = (unsigned char)s[i + 1u];
        unsigned char b2 = (unsigned char)s[i + 2u];
        *io_pos = i + 3u;
        return ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)(b1 & 0x3Fu) << 6) | (uint32_t)(b2 & 0x3Fu);
    }
    if ((b0 & 0xF8u) == 0xF0u && i + 3u < len) {
        unsigned char b1 = (unsigned char)s[i + 1u];
        unsigned char b2 = (unsigned char)s[i + 2u];
        unsigned char b3 = (unsigned char)s[i + 3u];
        *io_pos = i + 4u;
        return ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)(b1 & 0x3Fu) << 12) |
               ((uint32_t)(b2 & 0x3Fu) << 6) | (uint32_t)(b3 & 0x3Fu);
    }
    *io_pos = i + 1u;
    return 0xFFFDu;
}

static td3_font_face *resolve_fallback_face(td3_font_face *primary, uint32_t cp) {
    if (FT_Get_Char_Index(primary->ft_face, cp) != 0u) {
        return primary;
    }
    for (size_t i = 0; i < primary->fallback_count; ++i) {
        if (FT_Get_Char_Index(primary->fallbacks[i]->ft_face, cp) != 0u) {
            return primary->fallbacks[i];
        }
    }
    for (size_t i = 0; i < primary->miss_count; ++i) {
        if (primary->miss_cps[i] == cp) {
            return primary;
        }
    }
    if (!primary->sys || !primary->sys->fc) {
        return primary;
    }

    FcPattern *pat = FcPatternCreate();
    FcCharSet *cs = FcCharSetCreate();
    if (!pat || !cs) {
        if (pat) FcPatternDestroy(pat);
        if (cs) FcCharSetDestroy(cs);
        return primary;
    }
    FcCharSetAddChar(cs, (FcChar32)cp);
    FcPatternAddCharSet(pat, FC_CHARSET, cs);
    FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)"serif");
    FcConfigSubstitute(primary->sys->fc, pat, FcMatchPattern);
    FcDefaultSubstitute(pat);

    FcResult res = FcResultNoMatch;
    FcPattern *match = FcFontMatch(primary->sys->fc, pat, &res);
    FcCharSetDestroy(cs);
    FcPatternDestroy(pat);

    td3_font_face *chosen = primary;
    if (match) {
        FcChar8 *file = NULL;
        int fc_index = 0;
        FcPatternGetInteger(match, FC_INDEX, 0, &fc_index);
        if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file) {
            const char *path = (const char *)file;
            bool dup = (strcmp(path, primary->path) == 0);
            if (!dup) {
                for (size_t i = 0; i < primary->fallback_count; ++i) {
                    if (strcmp(path, primary->fallbacks[i]->path) == 0) {
                        chosen = primary->fallbacks[i];
                        dup = true;
                        break;
                    }
                }
            }
            if (!dup) {
                td3_font_face *fb = face_load_into_atlas_index(
                    primary->sys, path, (FT_Long)fc_index, primary->pixel_size,
                    primary->atlas, primary->atlas->next_face_id++
                );
                if (fb) {
                    if (FT_Get_Char_Index(fb->ft_face, cp) != 0u) {
                        if (primary->fallback_count == primary->fallback_cap) {
                            size_t ncap = primary->fallback_cap ? primary->fallback_cap * 2u : 8u;
                            td3_font_face **arr = (td3_font_face **)td3_alloc(ncap * sizeof(*arr));
                            if (primary->fallback_count > 0) {
                                memcpy(arr, primary->fallbacks, primary->fallback_count * sizeof(*arr));
                            }
                            td3_free(primary->fallbacks);
                            primary->fallbacks = arr;
                            primary->fallback_cap = ncap;
                        }
                        primary->fallbacks[primary->fallback_count++] = fb;
                        chosen = fb;
                    } else {
                        td3_font_face_destroy(fb);
                    }
                }
            }
        }
        FcPatternDestroy(match);
    }

    if (chosen == primary && primary->miss_count < 64u) {
        primary->miss_cps[primary->miss_count++] = cp;
    }
    return chosen;
}

static bool shape_single_run(
    td3_font_face *face,
    const char *utf8,
    size_t len,
    float base_pen_x,
    td3_shaped_glyph **io_buf,
    size_t *io_count,
    size_t *io_cap,
    float *io_pen_x
) {
    hb_buffer_t *buf = hb_buffer_create();
    if (!buf) {
        return false;
    }
    hb_buffer_add_utf8(buf, utf8, (int)len, 0, (int)len);
    hb_buffer_guess_segment_properties(buf);
    hb_shape(face->hb_font, buf, NULL, 0);

    unsigned int glyph_count = 0;
    hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buf, &glyph_count);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &glyph_count);

    if (glyph_count > 0 && *io_count + glyph_count > *io_cap) {
        size_t ncap = *io_cap ? *io_cap : 64u;
        while (ncap < *io_count + glyph_count) ncap *= 2u;
        td3_shaped_glyph *nb = (td3_shaped_glyph *)td3_alloc(ncap * sizeof(*nb));
        if (*io_count > 0) {
            memcpy(nb, *io_buf, *io_count * sizeof(*nb));
        }
        td3_free(*io_buf);
        *io_buf = nb;
        *io_cap = ncap;
    }

    float pen_x = base_pen_x;
    float pen_y = 0.0f;
    for (unsigned int i = 0; i < glyph_count; ++i) {
        const td3_glyph_entry *e = atlas_find_or_load(face, infos[i].codepoint);
        float x_off = (float)pos[i].x_offset / 64.0f;
        float y_off = (float)pos[i].y_offset / 64.0f;
        float x_adv = (float)pos[i].x_advance / 64.0f;
        float y_adv = (float)pos[i].y_advance / 64.0f;

        td3_shaped_glyph *g = &(*io_buf)[(*io_count)++];
        g->glyph_id = infos[i].codepoint;
        if (e && e->width > 0 && e->height > 0) {
            g->x = pen_x + x_off + (float)e->bearing_x;
            g->y = pen_y - y_off - (float)e->bearing_y;
            g->w = (float)e->width;
            g->h = (float)e->height;
            g->u0 = e->u0;
            g->v0 = e->v0;
            g->u1 = e->u1;
            g->v1 = e->v1;
        } else {
            g->x = pen_x;
            g->y = pen_y;
            g->w = 0.0f;
            g->h = 0.0f;
            g->u0 = g->v0 = g->u1 = g->v1 = 0.0f;
        }
        pen_x += x_adv;
        pen_y += y_adv;
    }

    hb_buffer_destroy(buf);
    *io_pen_x = pen_x;
    return true;
}

bool td3_font_shape_utf8(
    td3_font_face *face,
    const char *utf8,
    size_t len,
    td3_arena *arena,
    td3_shaped_glyph **out_glyphs,
    size_t *out_count,
    float *out_advance_x
) {
    if (!face || !utf8 || !arena || !out_glyphs || !out_count) {
        return false;
    }
    if (len == 0) {
        *out_glyphs = NULL;
        *out_count = 0;
        if (out_advance_x) *out_advance_x = 0.0f;
        return true;
    }

    /* Fast path: check if primary face covers every codepoint */
    bool needs_fallback = false;
    size_t scan = 0;
    while (scan < len) {
        uint32_t cp = decode_utf8_cp(utf8, len, &scan);
        if (cp != 0x200Cu && cp != 0x200Du && FT_Get_Char_Index(face->ft_face, cp) == 0u) {
            needs_fallback = true;
            break;
        }
    }

    if (!needs_fallback) {
        hb_buffer_t *buf = hb_buffer_create();
        if (!buf) {
            return false;
        }
        hb_buffer_add_utf8(buf, utf8, (int)len, 0, (int)len);
        hb_buffer_guess_segment_properties(buf);
        hb_shape(face->hb_font, buf, NULL, 0);

        unsigned int glyph_count = 0;
        hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buf, &glyph_count);
        hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buf, &glyph_count);

        td3_shaped_glyph *out = NULL;
        if (glyph_count > 0) {
            out = (td3_shaped_glyph *)td3_arena_alloc(
                arena,
                (size_t)glyph_count * sizeof(*out),
                _Alignof(td3_shaped_glyph)
            );
        }

        float pen_x = 0.0f;
        float pen_y = 0.0f;
        for (unsigned int i = 0; i < glyph_count; ++i) {
            const td3_glyph_entry *e = atlas_find_or_load(face, infos[i].codepoint);
            float x_off = (float)pos[i].x_offset / 64.0f;
            float y_off = (float)pos[i].y_offset / 64.0f;
            float x_adv = (float)pos[i].x_advance / 64.0f;
            float y_adv = (float)pos[i].y_advance / 64.0f;

            out[i].glyph_id = infos[i].codepoint;
            if (e && e->width > 0 && e->height > 0) {
                out[i].x = pen_x + x_off + (float)e->bearing_x;
                out[i].y = pen_y - y_off - (float)e->bearing_y;
                out[i].w = (float)e->width;
                out[i].h = (float)e->height;
                out[i].u0 = e->u0;
                out[i].v0 = e->v0;
                out[i].u1 = e->u1;
                out[i].v1 = e->v1;
            } else {
                out[i].x = pen_x;
                out[i].y = pen_y;
                out[i].w = 0.0f;
                out[i].h = 0.0f;
                out[i].u0 = out[i].v0 = out[i].u1 = out[i].v1 = 0.0f;
            }

            pen_x += x_adv;
            pen_y += y_adv;
        }

        hb_buffer_destroy(buf);
        *out_glyphs = out;
        *out_count = (size_t)glyph_count;
        if (out_advance_x) {
            *out_advance_x = pen_x;
        }
        return true;
    }

    /* Multi-script path: partition into contiguous runs per resolved face */
    td3_shaped_glyph *tmp = NULL;
    size_t tmp_count = 0;
    size_t tmp_cap = 0;
    float pen_x = 0.0f;

    size_t pos = 0;
    size_t run_start = 0;
    td3_font_face *cur_face = NULL;
    while (pos < len) {
        size_t cp_start = pos;
        uint32_t cp = decode_utf8_cp(utf8, len, &pos);
        td3_font_face *next_face;
        if (cur_face && (cp == 0x200Cu || cp == 0x200Du)) {
            next_face = cur_face;
        } else if (cur_face && cur_face != face && FT_Get_Char_Index(cur_face->ft_face, cp) != 0u) {
            next_face = cur_face;
        } else {
            next_face = resolve_fallback_face(face, cp);
        }

        if (!cur_face) {
            cur_face = next_face;
            run_start = cp_start;
        } else if (next_face != cur_face) {
            shape_single_run(cur_face, utf8 + run_start, cp_start - run_start,
                             pen_x, &tmp, &tmp_count, &tmp_cap, &pen_x);
            cur_face = next_face;
            run_start = cp_start;
        }
    }
    if (cur_face && run_start < len) {
        shape_single_run(cur_face, utf8 + run_start, len - run_start,
                         pen_x, &tmp, &tmp_count, &tmp_cap, &pen_x);
    }

    td3_shaped_glyph *out = NULL;
    if (tmp_count > 0) {
        out = (td3_shaped_glyph *)td3_arena_alloc(
            arena,
            tmp_count * sizeof(*out),
            _Alignof(td3_shaped_glyph)
        );
        memcpy(out, tmp, tmp_count * sizeof(*out));
    }
    td3_free(tmp);

    *out_glyphs = out;
    *out_count = tmp_count;
    if (out_advance_x) {
        *out_advance_x = pen_x;
    }
    return true;
}

bool td3_font_set_init_ex(
    td3_font_set *set,
    td3_font_system *sys,
    uint32_t atlas_size,
    uint32_t base_px,
    const char *serif_family,
    const char *mono_family
) {
    memset(set, 0, sizeof(*set));
    set->atlas = td3_font_atlas_create(atlas_size ? atlas_size : 4096u);
    if (!set->atlas) {
        return false;
    }

    if (base_px == 0) base_px = 22u;
    if (base_px < 12u) base_px = 12u;
    if (base_px > 48u) base_px = 48u;

    const char *serif = (serif_family && serif_family[0]) ? serif_family : "serif";
    const char *mono = (mono_family && mono_family[0]) ? mono_family : "monospace";

    char pat_serif[160], pat_serif_b[160], pat_serif_i[160], pat_mono[160];
    snprintf(pat_serif, sizeof(pat_serif), "%s", serif);
    snprintf(pat_serif_b, sizeof(pat_serif_b), "%s:bold", serif);
    snprintf(pat_serif_i, sizeof(pat_serif_i), "%s:italic", serif);
    snprintf(pat_mono, sizeof(pat_mono), "%s", mono);

    const char *patterns[TD3_FONT_COUNT] = {
        pat_serif,
        pat_serif_b,
        pat_serif_i,
        pat_serif_b,
        pat_mono,
        "sans-serif",
        pat_serif,
        pat_serif_i
    };
    const uint32_t h_px = (uint32_t)((float)base_px * 1.45f + 0.5f);
    const uint32_t m_px = (uint32_t)((float)base_px * 0.91f + 0.5f);
    const uint32_t s_px = (uint32_t)((float)base_px * 0.68f + 0.5f);
    const uint32_t sizes[TD3_FONT_COUNT] = {
        base_px, base_px, base_px,
        h_px > 12u ? h_px : 12u,
        m_px > 10u ? m_px : 10u,
        s_px > 9u ? s_px : 9u,
        s_px > 9u ? s_px : 9u,
        s_px > 9u ? s_px : 9u
    };

    for (uint32_t i = 0; i < TD3_FONT_COUNT; ++i) {
        char path[512];
        if (!td3_font_find_path(sys, patterns[i], path, sizeof(path))) {
            if (!td3_font_find_path(sys, "serif", path, sizeof(path)) &&
                !td3_font_find_path(sys, "sans-serif", path, sizeof(path))) {
                td3_font_set_destroy(set);
                return false;
            }
        }
        set->faces[i] = td3_font_face_load_into_atlas(sys, path, sizes[i], set->atlas, i);
        if (!set->faces[i]) {
            td3_font_set_destroy(set);
            return false;
        }
    }
    return true;
}

bool td3_font_set_init(td3_font_set *set, td3_font_system *sys, uint32_t atlas_size) {
    return td3_font_set_init_ex(set, sys, atlas_size, 22u, "serif", "monospace");
}

void td3_font_set_destroy(td3_font_set *set) {
    if (!set) {
        return;
    }
    for (uint32_t i = 0; i < TD3_FONT_COUNT; ++i) {
        if (set->faces[i]) {
            td3_font_face_destroy(set->faces[i]);
            set->faces[i] = NULL;
        }
    }
    if (set->atlas) {
        td3_font_atlas_destroy(set->atlas);
        set->atlas = NULL;
    }
}
