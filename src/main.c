#include "core/td3_math.h"
#include "core/td3_mem.h"
#include "doc/td3_layout.h"
#include "doc/td3_parse.h"
#include "gfx/td3_vulkan.h"
#include "platform/td3_wayland.h"
#include "text/td3_font.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef TD3_SHADER_DIR
#define TD3_SHADER_DIR "shaders"
#endif

static const char *g_demo_markdown =
    "---\n"
    "uuid: 550e8400-e29b-41d4-a716-446655440000\n"
    "creation_date: 2026-12-27\n"
    "context: demo/phase1-showcase.md\n"
    "title: td3 Phase 1 Showcase\n"
    "tags: [td3, markdown, latex, vulkan]\n"
    "---\n"
    "# td3 — Unified VBOX / HBOX / GRID Engine\n"
    "\n"
    "This document is parsed by our custom **zero-dependency C** GFM+LaTeX parser and laid out with TeX-style `(width, height, depth)` boxes. Inline math like $E = mc^2$ and $\\alpha + \\beta = \\gamma$ shares the same baseline as prose. Raw HTML like <b>literal</b> is never rendered.\n"
    "\n"
    "Links: [[EmbeddingGemma-2]] and [[UMAP Projection|UMAP in 3D]], plus `inline $not_math$ code` and ~~old ideas~~.\n"
    "\n"
    "## Display Mathematics\n"
    "\n"
    "$$\n"
    "\\frac{1}{\\sqrt{2\\pi\\sigma^2}} + \\sum_{i=1}^{n} x_i^2 = \\begin{pmatrix} a & b \\\\ c & d \\end{pmatrix}\n"
    "$$\n"
    "\n"
    "> Unified layout means prose, tables, code blocks, and equations share one geometry and hit-testing tree.\n"
    "\n"
    "## Tasks & Lists\n"
    "\n"
    "- [x] Native Wayland + Vulkan shell (Phase 0)\n"
    "- [x] Custom GFM + LaTeX parser & box-model layout (Phase 1)\n"
    "- [ ] ~/Wiki ingestion + UMAP 3D cloud (Phase 2)\n"
    "- [ ] Obsidian-style Live Preview editor (Phase 3)\n"
    "\n"
    "## Comparison Table\n"
    "\n"
    "| Subsystem | Library | Status |\n"
    "| :--- | :---: | ---: |\n"
    "| Markdown | Custom C | Done |\n"
    "| Layout | VBOX/HBOX/GRID | Done |\n"
    "| Embeddings | llama-server :8180 | Next |\n"
    "\n"
    "```c\n"
    "td3_doc *doc = td3_parse_document(src, len, &arena);\n"
    "td3_box *root = td3_layout_document(doc, &fonts, 760.0f, &arena);\n"
    "```\n"
    "\n"
    "---\n"
    "Press **Tab** to toggle between 3D plane view and scrollable 2D reading view.\n";

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static char *read_file_readonly(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "td3: failed to open '%s' (read-only)\n", path);
        return NULL;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    fseek(f, 0, SEEK_SET);
    char *buf = (char *)td3_alloc((size_t)sz + 1u);
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

static size_t emit_hud_text(
    td3_font_face *face,
    td3_arena *arena,
    const char *text,
    float x,
    float y,
    td3_vec4 color,
    td3_text_vertex *out,
    size_t max_verts
) {
    td3_shaped_glyph *glyphs = NULL;
    size_t gcount = 0;
    if (!td3_font_shape_utf8(face, text, strlen(text), arena, &glyphs, &gcount, NULL)) {
        return 0;
    }
    size_t v = 0;
    for (size_t i = 0; i < gcount && v + 6 <= max_verts; ++i) {
        if (glyphs[i].w <= 0.0f || glyphs[i].h <= 0.0f) continue;
        float x0 = x + glyphs[i].x;
        float y0 = y + glyphs[i].y;
        float x1 = x0 + glyphs[i].w;
        float y1 = y0 + glyphs[i].h;
        float u0 = glyphs[i].u0, v0 = glyphs[i].v0;
        float u1 = glyphs[i].u1, v1 = glyphs[i].v1;
        out[v++] = (td3_text_vertex){{x0, y0, 0.0f}, {u0, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y0, 0.0f}, {u1, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y1, 0.0f}, {u1, v1}, color};
        out[v++] = (td3_text_vertex){{x0, y0, 0.0f}, {u0, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y1, 0.0f}, {u1, v1}, color};
        out[v++] = (td3_text_vertex){{x0, y1, 0.0f}, {u0, v1}, color};
    }
    return v;
}

static size_t build_grid_lines(td3_grid_vertex *out, size_t max_verts) {
    size_t v = 0;
    const int half = 10;
    td3_vec4 grid_col = {0.20f, 0.24f, 0.30f, 0.70f};
    for (int i = -half; i <= half && v + 4 <= max_verts; ++i) {
        float p = (float)i;
        out[v++] = (td3_grid_vertex){{p, 0.0f, (float)-half}, grid_col};
        out[v++] = (td3_grid_vertex){{p, 0.0f, (float)half}, grid_col};
        out[v++] = (td3_grid_vertex){{(float)-half, 0.0f, p}, grid_col};
        out[v++] = (td3_grid_vertex){{(float)half, 0.0f, p}, grid_col};
    }
    return v;
}

static size_t build_sample_cloud(td3_grid_vertex *out, size_t max_verts) {
    size_t v = 0;
    uint32_t rng = 0x12345678u;
    const td3_vec3 centers[3] = {
        {-5.5f, 1.8f, -2.5f},
        {5.4f, 2.2f, -1.8f},
        {0.0f, 1.5f, -6.2f},
    };
    const td3_vec4 colors[3] = {
        {0.35f, 0.78f, 0.98f, 0.85f},
        {0.98f, 0.65f, 0.28f, 0.85f},
        {0.58f, 0.92f, 0.45f, 0.85f},
    };
    for (int i = 0; i < 900 && v < max_verts; ++i) {
        int c = i % 3;
        rng = rng * 1664525u + 1013904223u;
        float rx = ((float)(rng & 0xFFFFu) / 32767.5f) - 1.0f;
        rng = rng * 1664525u + 1013904223u;
        float ry = ((float)(rng & 0xFFFFu) / 32767.5f) - 1.0f;
        rng = rng * 1664525u + 1013904223u;
        float rz = ((float)(rng & 0xFFFFu) / 32767.5f) - 1.0f;
        out[v++] = (td3_grid_vertex){
            {centers[c].x + rx * 2.0f, centers[c].y + ry * 1.1f, centers[c].z + rz * 2.0f},
            colors[c]
        };
    }
    return v;
}

int main(int argc, char **argv) {
    char *loaded_buf = NULL;
    const char *doc_src = g_demo_markdown;
    size_t doc_len = strlen(g_demo_markdown);
    const char *doc_label = "demo/phase1-showcase.md";

    if (argc >= 2) {
        loaded_buf = read_file_readonly(argv[1], &doc_len);
        if (!loaded_buf) {
            return 1;
        }
        doc_src = loaded_buf;
        doc_label = argv[1];
    }

    td3_font_system *font_sys = td3_font_system_create();
    if (!font_sys) {
        fprintf(stderr, "td3: failed to initialize font system\n");
        td3_free(loaded_buf);
        return 1;
    }

    td3_font_set fonts;
    if (!td3_font_set_init(&fonts, font_sys, 2048u)) {
        fprintf(stderr, "td3: failed to initialize system font set\n");
        td3_font_system_destroy(font_sys);
        td3_free(loaded_buf);
        return 1;
    }

    td3_arena doc_arena;
    td3_arena_init(&doc_arena, 128u * 1024u);

    td3_doc *doc = td3_parse_document(doc_src, doc_len, &doc_arena);
    td3_box *layout = td3_layout_document(doc, &fonts, 780.0f, &doc_arena);

    td3_wayland *wl = td3_wl_create("td3 — Phase 1", 1280, 800);
    if (!wl) {
        td3_arena_destroy(&doc_arena);
        td3_font_set_destroy(&fonts);
        td3_font_system_destroy(font_sys);
        td3_free(loaded_buf);
        return 1;
    }

    td3_vulkan *vk = td3_vk_create(wl, fonts.atlas, TD3_SHADER_DIR);
    if (!vk) {
        td3_wl_destroy(wl);
        td3_arena_destroy(&doc_arena);
        td3_font_set_destroy(&fonts);
        td3_font_system_destroy(font_sys);
        td3_free(loaded_buf);
        return 1;
    }

    td3_camera cam;
    td3_camera_init(&cam);
    cam.target = (td3_vec3){0.0f, 2.6f, 0.0f};
    cam.yaw = 0.0f;
    cam.pitch = 0.12f;
    cam.distance = 8.5f;

    td3_arena frame_arena;
    td3_arena_init(&frame_arena, 64u * 1024u);

    td3_grid_vertex *line_verts = (td3_grid_vertex *)td3_alloc(256 * sizeof(*line_verts));
    size_t line_count = build_grid_lines(line_verts, 256);

    td3_grid_vertex *point_verts = (td3_grid_vertex *)td3_alloc(900 * sizeof(*point_verts));
    size_t point_count = build_sample_cloud(point_verts, 900);

    const size_t max_rects = 16384u;
    const size_t max_text = 65536u;
    td3_rect_vert *doc_rects = (td3_rect_vert *)td3_alloc(max_rects * sizeof(*doc_rects));
    td3_glyph_vert *doc_text = (td3_glyph_vert *)td3_alloc(max_text * sizeof(*doc_text));
    td3_grid_vertex *r_buf = (td3_grid_vertex *)td3_alloc(max_rects * sizeof(*r_buf));
    td3_text_vertex *t_buf = (td3_text_vertex *)td3_alloc(max_text * sizeof(*t_buf));
    td3_text_vertex *hud_buf = (td3_text_vertex *)td3_alloc(4096 * sizeof(*hud_buf));

    bool mode_2d = false;
    float scroll_y = 0.0f;
    double last_t = now_sec();
    double fps_t = last_t;
    int fps_frames = 0;
    double fps_val = 0.0;

    while (td3_wl_poll_events(wl)) {
        double now = now_sec();
        float dt = (float)(now - last_t);
        if (dt > 0.1f) dt = 0.1f;
        last_t = now;

        fps_frames++;
        if (now - fps_t >= 0.5) {
            fps_val = (double)fps_frames / (now - fps_t);
            fps_frames = 0;
            fps_t = now;
        }

        td3_wl_input in;
        td3_wl_consume_input(wl, &in);
        if (in.toggle_mode) {
            mode_2d = !mode_2d;
        }

        if (mode_2d) {
            scroll_y += in.scroll_dy * 32.0f;
            if (scroll_y < 0.0f) scroll_y = 0.0f;
            float max_scroll = layout->height > 400.0f ? layout->height - 400.0f : 0.0f;
            if (scroll_y > max_scroll) scroll_y = max_scroll;
        } else {
            if (in.orbit_dx != 0.0f || in.orbit_dy != 0.0f) {
                td3_camera_orbit(&cam, in.orbit_dx * 0.005f, in.orbit_dy * 0.005f);
            }
            if (in.pan_dx != 0.0f || in.pan_dy != 0.0f) {
                td3_camera_pan(&cam, in.pan_dx, in.pan_dy);
            }
            if (in.scroll_dy != 0.0f) {
                td3_camera_zoom(&cam, -in.scroll_dy);
            }
            float move_speed = 6.0f * dt;
            float fwd = (in.key_w ? move_speed : 0.0f) - (in.key_s ? move_speed : 0.0f);
            float rgt = (in.key_d ? move_speed : 0.0f) - (in.key_a ? move_speed : 0.0f);
            float up = (in.key_e ? move_speed : 0.0f) - (in.key_q ? move_speed : 0.0f);
            if (fwd != 0.0f || rgt != 0.0f || up != 0.0f) {
                td3_camera_move_local(&cam, fwd, rgt, up);
            }
        }

        uint32_t fb_w = 1, fb_h = 1;
        td3_wl_fb_size(wl, &fb_w, &fb_h);
        float aspect = (float)fb_w / (float)fb_h;

        td3_mat4 view_proj = td3_mat4_mul(td3_camera_proj(&cam, aspect), td3_camera_view(&cam));
        td3_mat4 hud_proj = td3_mat4_ortho_vk(0.0f, (float)fb_w, 0.0f, (float)fb_h, -1.0f, 1.0f);

        size_t doc_rect_count = 0;
        size_t doc_text_count = 0;
        td3_arena_reset(&frame_arena);

        if (mode_2d) {
            float ox = ((float)fb_w - layout->width) * 0.5f;
            if (ox < 32.0f) ox = 32.0f;
            td3_layout_emit_2d(layout, ox, 70.0f - scroll_y,
                               doc_rects, max_rects, &doc_rect_count,
                               doc_text, max_text, &doc_text_count);
        } else {
            float scale = 0.0075f;
            td3_vec3 origin = {
                -layout->width * 0.5f * scale,
                4.8f,
                0.0f
            };
            td3_layout_emit_3d(layout,
                               origin,
                               (td3_vec3){1.0f, 0.0f, 0.0f},
                               (td3_vec3){0.0f, -1.0f, 0.0f},
                               scale,
                               doc_rects, max_rects, &doc_rect_count,
                               doc_text, max_text, &doc_text_count);
        }

        for (size_t i = 0; i < doc_rect_count; ++i) {
            r_buf[i].pos = doc_rects[i].pos;
            r_buf[i].color = doc_rects[i].color;
        }
        for (size_t i = 0; i < doc_text_count; ++i) {
            t_buf[i].pos = doc_text[i].pos;
            t_buf[i].uv = doc_text[i].uv;
            t_buf[i].color = doc_text[i].color;
        }

        char status[256];
        snprintf(status, sizeof(status),
                 "td3 Phase 1 [%s]  |  %.0f FPS  |  %s  |  Tab: 2D/3D  Esc: Quit",
                 mode_2d ? "2D" : "3D", fps_val, doc_label);
        size_t hud_count = emit_hud_text(fonts.faces[TD3_FONT_MONO], &frame_arena, status,
                                         16.0f, 28.0f, (td3_vec4){0.82f, 0.88f, 0.96f, 0.95f},
                                         hud_buf, 4096);

        td3_frame_data frame = {
            .view_proj = view_proj,
            .hud_proj = hud_proj,
            .line_verts = mode_2d ? NULL : line_verts,
            .line_vert_count = mode_2d ? 0 : line_count,
            .point_verts = mode_2d ? NULL : point_verts,
            .point_vert_count = mode_2d ? 0 : point_count,
            .rect3d_verts = mode_2d ? NULL : r_buf,
            .rect3d_vert_count = mode_2d ? 0 : doc_rect_count,
            .rect2d_verts = mode_2d ? r_buf : NULL,
            .rect2d_vert_count = mode_2d ? doc_rect_count : 0,
            .text3d_verts = mode_2d ? NULL : t_buf,
            .text3d_vert_count = mode_2d ? 0 : doc_text_count,
            .text2d_verts = hud_buf,
            .text2d_vert_count = hud_count,
        };
        if (mode_2d) {
            /* Emit doc text + HUD together into text2d buffer */
            size_t avail = max_text - doc_text_count;
            size_t copy_hud = hud_count < avail ? hud_count : avail;
            if (copy_hud > 0) {
                memcpy(t_buf + doc_text_count, hud_buf, copy_hud * sizeof(td3_text_vertex));
            }
            frame.text2d_verts = t_buf;
            frame.text2d_vert_count = doc_text_count + copy_hud;
        }

        if (!td3_vk_render_frame(vk, wl, fonts.atlas, &frame)) {
            fprintf(stderr, "td3: render_frame failed\n");
            break;
        }
    }

    td3_free(hud_buf);
    td3_free(t_buf);
    td3_free(r_buf);
    td3_free(doc_text);
    td3_free(doc_rects);
    td3_free(point_verts);
    td3_free(line_verts);
    td3_arena_destroy(&frame_arena);
    td3_vk_destroy(vk);
    td3_wl_destroy(wl);
    td3_arena_destroy(&doc_arena);
    td3_font_set_destroy(&fonts);
    td3_font_system_destroy(font_sys);
    td3_free(loaded_buf);

    if (td3_mem_live_allocs() != 0) {
        fprintf(stderr, "td3: memory leak detected: %zu allocs (%zu bytes)\n",
                td3_mem_live_allocs(), td3_mem_live_bytes());
        return 2;
    }
    return 0;
}
