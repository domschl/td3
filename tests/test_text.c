#include "core/td3_mem.h"
#include "test_common.h"
#include "text/td3_font.h"

#include <string.h>

int main(void) {
    td3_font_system *sys = td3_font_system_create();
    TD3_ASSERT(sys != NULL);
    if (!sys) {
        return 1;
    }

    char path[512];
    bool found = td3_font_find_path(sys, "serif", path, sizeof(path));
    TD3_ASSERT(found);
    if (!found) {
        td3_font_system_destroy(sys);
        return 1;
    }

    td3_font_face *face = td3_font_face_load(sys, path, 24, 1024);
    TD3_ASSERT(face != NULL);
    if (!face) {
        td3_font_system_destroy(sys);
        return 1;
    }

    td3_font_metrics m = td3_font_face_metrics(face);
    TD3_ASSERT(m.ascender > 0.0f);
    TD3_ASSERT(m.line_height > 0.0f);

    td3_arena arena;
    td3_arena_init(&arena, 16u * 1024u);

    const char *sample = "td3: α + β = ∑ x²";
    td3_shaped_glyph *glyphs = NULL;
    size_t count = 0;
    float adv = 0.0f;
    bool ok = td3_font_shape_utf8(face, sample, strlen(sample), &arena, &glyphs, &count, &adv);
    TD3_ASSERT(ok);
    TD3_ASSERT(count > 0);
    TD3_ASSERT(adv > 0.0f);

    for (size_t i = 0; i < count; ++i) {
        TD3_ASSERT(glyphs[i].u0 >= 0.0f && glyphs[i].u1 <= 1.0f);
        TD3_ASSERT(glyphs[i].v0 >= 0.0f && glyphs[i].v1 <= 1.0f);
    }

    /* Multi-script fallback: Tibetan and Devanagari should resolve real glyphs (no .notdef) */
    const char *tibetan = "བོད་སྐད་ཀྱི་ཚིག་གྲུབ་";
    td3_shaped_glyph *tb_glyphs = NULL;
    size_t tb_count = 0;
    float tb_adv = 0.0f;
    TD3_ASSERT(td3_font_shape_utf8(face, tibetan, strlen(tibetan), &arena, &tb_glyphs, &tb_count, &tb_adv));
    TD3_ASSERT(tb_count > 0);
    TD3_ASSERT(tb_adv > 0.0f);
    for (size_t i = 0; i < tb_count; ++i) {
        TD3_ASSERT(tb_glyphs[i].glyph_id != 0u);
    }

    const char *deva = "हिन्दी भाषा में परीक्षण";
    td3_shaped_glyph *dv_glyphs = NULL;
    size_t dv_count = 0;
    float dv_adv = 0.0f;
    TD3_ASSERT(td3_font_shape_utf8(face, deva, strlen(deva), &arena, &dv_glyphs, &dv_count, &dv_adv));
    TD3_ASSERT(dv_count > 0);
    TD3_ASSERT(dv_adv > 0.0f);
    for (size_t i = 0; i < dv_count; ++i) {
        TD3_ASSERT(dv_glyphs[i].glyph_id != 0u);
    }

    TD3_ASSERT(td3_font_face_atlas_dirty(face));
    td3_font_face_atlas_clear_dirty(face);
    TD3_ASSERT(!td3_font_face_atlas_dirty(face));

    /* M2: td3_font_set_init_ex scales font metrics proportionally with base_px */
    td3_font_set fs_small, fs_large;
    TD3_ASSERT(td3_font_set_init_ex(&fs_small, sys, 1024u, 16u, "serif", "monospace"));
    TD3_ASSERT(td3_font_set_init_ex(&fs_large, sys, 1024u, 32u, "serif", "monospace"));
    td3_font_metrics ms = td3_font_face_metrics(fs_small.faces[TD3_FONT_BODY]);
    td3_font_metrics ml = td3_font_face_metrics(fs_large.faces[TD3_FONT_BODY]);
    TD3_ASSERT(ml.line_height > ms.line_height * 1.5f);
    td3_font_metrics msh = td3_font_face_metrics(fs_small.faces[TD3_FONT_HEADING]);
    TD3_ASSERT(msh.line_height > ms.line_height * 1.2f);
    td3_font_set_destroy(&fs_small);
    td3_font_set_destroy(&fs_large);

    td3_arena_destroy(&arena);
    td3_font_face_destroy(face);
    td3_font_system_destroy(sys);

    TD3_ASSERT_EQ(td3_mem_live_allocs(), 0);
    TD3_ASSERT_EQ(td3_mem_live_bytes(), 0);

    if (g_td3_test_failures != 0) {
        return 1;
    }
    printf("test_text: OK (%s, %zu glyphs, adv=%.1f)\n", path, count, (double)adv);
    return 0;
}
