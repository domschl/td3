#include "core/td3_math.h"
#include "core/td3_mem.h"
#include "gfx/td3_vulkan.h"
#include "platform/td3_wayland.h"
#include "text/td3_font.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef TD3_SHADER_DIR
#define TD3_SHADER_DIR "shaders"
#endif

static double now_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static size_t emit_text_quads_2d(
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
        if (glyphs[i].w <= 0.0f || glyphs[i].h <= 0.0f) {
            continue;
        }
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

static size_t emit_text_quads_3d(
    td3_font_face *face,
    td3_arena *arena,
    const char *text,
    td3_vec3 origin,
    float scale,
    td3_vec4 color,
    td3_text_vertex *out,
    size_t max_verts
) {
    td3_shaped_glyph *glyphs = NULL;
    size_t gcount = 0;
    float adv = 0.0f;
    if (!td3_font_shape_utf8(face, text, strlen(text), arena, &glyphs, &gcount, &adv)) {
        return 0;
    }
    float ox = origin.x - adv * 0.5f * scale;
    size_t v = 0;
    for (size_t i = 0; i < gcount && v + 6 <= max_verts; ++i) {
        if (glyphs[i].w <= 0.0f || glyphs[i].h <= 0.0f) {
            continue;
        }
        float x0 = ox + glyphs[i].x * scale;
        float y0 = origin.y - glyphs[i].y * scale;
        float x1 = x0 + glyphs[i].w * scale;
        float y1 = y0 - glyphs[i].h * scale;
        float z = origin.z;
        float u0 = glyphs[i].u0, v0 = glyphs[i].v0;
        float u1 = glyphs[i].u1, v1 = glyphs[i].v1;

        out[v++] = (td3_text_vertex){{x0, y0, z}, {u0, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y0, z}, {u1, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y1, z}, {u1, v1}, color};
        out[v++] = (td3_text_vertex){{x0, y0, z}, {u0, v0}, color};
        out[v++] = (td3_text_vertex){{x1, y1, z}, {u1, v1}, color};
        out[v++] = (td3_text_vertex){{x0, y1, z}, {u0, v1}, color};
    }
    return v;
}

static size_t build_grid_lines(td3_grid_vertex *out, size_t max_verts) {
    size_t v = 0;
    const int half = 10;
    td3_vec4 grid_col = {0.22f, 0.26f, 0.32f, 0.85f};
    for (int i = -half; i <= half && v + 4 <= max_verts; ++i) {
        float p = (float)i;
        out[v++] = (td3_grid_vertex){{p, 0.0f, (float)-half}, grid_col};
        out[v++] = (td3_grid_vertex){{p, 0.0f, (float)half}, grid_col};
        out[v++] = (td3_grid_vertex){{(float)-half, 0.0f, p}, grid_col};
        out[v++] = (td3_grid_vertex){{(float)half, 0.0f, p}, grid_col};
    }
    /* RGB Axes */
    if (v + 6 <= max_verts) {
        out[v++] = (td3_grid_vertex){{0.0f, 0.01f, 0.0f}, {0.9f, 0.25f, 0.25f, 1.0f}};
        out[v++] = (td3_grid_vertex){{3.0f, 0.01f, 0.0f}, {0.9f, 0.25f, 0.25f, 1.0f}};
        out[v++] = (td3_grid_vertex){{0.0f, 0.01f, 0.0f}, {0.25f, 0.9f, 0.35f, 1.0f}};
        out[v++] = (td3_grid_vertex){{0.0f, 3.01f, 0.0f}, {0.25f, 0.9f, 0.35f, 1.0f}};
        out[v++] = (td3_grid_vertex){{0.0f, 0.01f, 0.0f}, {0.3f, 0.55f, 0.95f, 1.0f}};
        out[v++] = (td3_grid_vertex){{0.0f, 0.01f, 3.0f}, {0.3f, 0.55f, 0.95f, 1.0f}};
    }
    return v;
}

static size_t build_sample_cloud(td3_grid_vertex *out, size_t max_verts) {
    /* Deterministic sample cloud preview (1,200 points in 3 clusters) */
    size_t v = 0;
    uint32_t rng = 0x12345678u;
    const td3_vec3 centers[3] = {
        {-3.2f, 1.4f, -1.8f},
        {3.1f, 2.0f, 1.4f},
        {0.2f, 1.1f, -3.5f},
    };
    const td3_vec4 colors[3] = {
        {0.35f, 0.78f, 0.98f, 0.95f},
        {0.98f, 0.65f, 0.28f, 0.95f},
        {0.58f, 0.92f, 0.45f, 0.95f},
    };
    for (int i = 0; i < 1200 && v < max_verts; ++i) {
        int c = i % 3;
        rng = rng * 1664525u + 1013904223u;
        float rx = ((float)(rng & 0xFFFFu) / 32767.5f) - 1.0f;
        rng = rng * 1664525u + 1013904223u;
        float ry = ((float)(rng & 0xFFFFu) / 32767.5f) - 1.0f;
        rng = rng * 1664525u + 1013904223u;
        float rz = ((float)(rng & 0xFFFFu) / 32767.5f) - 1.0f;
        td3_vec3 p = {
            centers[c].x + rx * 1.8f,
            centers[c].y + ry * 1.0f,
            centers[c].z + rz * 1.8f,
        };
        out[v++] = (td3_grid_vertex){p, colors[c]};
    }
    return v;
}

int main(void) {
    td3_font_system *font_sys = td3_font_system_create();
    if (!font_sys) {
        fprintf(stderr, "td3: failed to initialize font system\n");
        return 1;
    }

    char font_path[512];
    if (!td3_font_find_path(font_sys, "sans-serif", font_path, sizeof(font_path))) {
        fprintf(stderr, "td3: failed to find system sans-serif font\n");
        td3_font_system_destroy(font_sys);
        return 1;
    }
    td3_font_face *font = td3_font_face_load(font_sys, font_path, 28, 1024);
    if (!font) {
        fprintf(stderr, "td3: failed to load font %s\n", font_path);
        td3_font_system_destroy(font_sys);
        return 1;
    }

    td3_wayland *wl = td3_wl_create("td3 — Phase 0", 1280, 720);
    if (!wl) {
        td3_font_face_destroy(font);
        td3_font_system_destroy(font_sys);
        return 1;
    }

    td3_vulkan *vk = td3_vk_create(wl, font, TD3_SHADER_DIR);
    if (!vk) {
        td3_wl_destroy(wl);
        td3_font_face_destroy(font);
        td3_font_system_destroy(font_sys);
        return 1;
    }

    td3_camera cam;
    td3_camera_init(&cam);

    td3_arena frame_arena;
    td3_arena_init(&frame_arena, 64u * 1024u);

    td3_grid_vertex *line_verts = (td3_grid_vertex *)td3_alloc(256 * sizeof(*line_verts));
    size_t line_count = build_grid_lines(line_verts, 256);

    td3_grid_vertex *point_verts = (td3_grid_vertex *)td3_alloc(1200 * sizeof(*point_verts));
    size_t point_count = build_sample_cloud(point_verts, 1200);

    td3_text_vertex *text3d_verts = (td3_text_vertex *)td3_alloc(4096 * sizeof(*text3d_verts));
    td3_text_vertex *text2d_verts = (td3_text_vertex *)td3_alloc(4096 * sizeof(*text2d_verts));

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

        uint32_t fb_w = 1, fb_h = 1;
        td3_wl_fb_size(wl, &fb_w, &fb_h);
        float aspect = (float)fb_w / (float)fb_h;

        td3_mat4 view_proj = td3_mat4_mul(td3_camera_proj(&cam, aspect), td3_camera_view(&cam));
        td3_mat4 hud_proj = td3_mat4_ortho_vk(0.0f, (float)fb_w, 0.0f, (float)fb_h, -1.0f, 1.0f);

        td3_arena_reset(&frame_arena);

        size_t t3_count = emit_text_quads_3d(
            font,
            &frame_arena,
            "td3 — Wayland + Vulkan + HarfBuzz",
            (td3_vec3){0.0f, 2.2f, 0.0f},
            0.025f,
            (td3_vec4){0.92f, 0.95f, 1.0f, 1.0f},
            text3d_verts,
            4096
        );

        char hud_buf[256];
        snprintf(
            hud_buf,
            sizeof(hud_buf),
            "td3 Phase 0  |  %.0f FPS  |  %ux%u (scale %.2f)  |  Drag: Orbit  Right-Drag: Pan  Wheel: Zoom  WASD/QE: Move  Esc: Quit",
            fps_val,
            fb_w,
            fb_h,
            (double)td3_wl_scale(wl)
        );
        size_t t2_count = emit_text_quads_2d(
            font,
            &frame_arena,
            hud_buf,
            18.0f,
            34.0f,
            (td3_vec4){0.85f, 0.90f, 0.96f, 0.95f},
            text2d_verts,
            4096
        );

        td3_frame_data frame = {
            .view_proj = view_proj,
            .hud_proj = hud_proj,
            .line_verts = line_verts,
            .line_vert_count = line_count,
            .point_verts = point_verts,
            .point_vert_count = point_count,
            .text3d_verts = text3d_verts,
            .text3d_vert_count = t3_count,
            .text2d_verts = text2d_verts,
            .text2d_vert_count = t2_count,
        };
        if (!td3_vk_render_frame(vk, wl, font, &frame)) {
            fprintf(stderr, "td3: render_frame failed\n");
            break;
        }
    }

    td3_free(text2d_verts);
    td3_free(text3d_verts);
    td3_free(point_verts);
    td3_free(line_verts);
    td3_arena_destroy(&frame_arena);
    td3_vk_destroy(vk);
    td3_wl_destroy(wl);
    td3_font_face_destroy(font);
    td3_font_system_destroy(font_sys);

    if (td3_mem_live_allocs() != 0) {
        fprintf(stderr, "td3: memory leak detected: %zu allocs (%zu bytes)\n",
                td3_mem_live_allocs(), td3_mem_live_bytes());
        return 2;
    }
    return 0;
}
