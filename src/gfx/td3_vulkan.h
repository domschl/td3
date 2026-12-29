#ifndef TD3_VULKAN_H
#define TD3_VULKAN_H

#include "core/td3_math.h"
#include "doc/td3_layout.h"
#include "platform/td3_wayland.h"
#include "text/td3_font.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct td3_grid_vertex {
    td3_vec3 pos;
    td3_vec4 color;
} td3_grid_vertex;

typedef struct td3_text_vertex {
    td3_vec3 pos;
    td3_vec2 uv;
    td3_vec4 color;
} td3_text_vertex;

typedef struct td3_frame_data {
    td3_mat4 view_proj;
    td3_mat4 hud_proj;

    uint32_t split_x; /* 0 = single pane; > 0 = left [0, split_x) 2D doc, right [split_x, w) 3D cloud */

    const td3_grid_vertex *line_verts;
    size_t line_vert_count;

    const td3_grid_vertex *point_verts;
    size_t point_vert_count;

    const td3_grid_vertex *rect3d_verts;
    size_t rect3d_vert_count;

    const td3_text_vertex *text3d_verts;
    size_t text3d_vert_count;

    const td3_grid_vertex *doc2d_rects;
    size_t doc2d_rect_count;

    const td3_text_vertex *doc2d_text;
    size_t doc2d_text_count;

    const td3_grid_vertex *rect2d_verts;
    size_t rect2d_vert_count;

    const td3_text_vertex *text2d_verts;
    size_t text2d_vert_count;

    const td3_image_quad *image3d_quads;
    size_t image3d_quad_count;

    const td3_image_quad *image2d_quads;
    size_t image2d_quad_count;
} td3_frame_data;

typedef struct td3_vulkan td3_vulkan;

td3_vulkan *td3_vk_create(td3_wayland *wl, td3_font_atlas *atlas, const char *shader_dir);
void td3_vk_destroy(td3_vulkan *vk);

bool td3_vk_render_frame(td3_vulkan *vk, td3_wayland *wl, td3_font_atlas *atlas, const td3_frame_data *frame);

#endif /* TD3_VULKAN_H */
