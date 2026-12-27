#include "core/td3_math.h"

#include <math.h>

#define TD3_PI 3.14159265358979323846f

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

td3_vec3 td3_vec3_add(td3_vec3 a, td3_vec3 b) {
    return (td3_vec3){a.x + b.x, a.y + b.y, a.z + b.z};
}

td3_vec3 td3_vec3_sub(td3_vec3 a, td3_vec3 b) {
    return (td3_vec3){a.x - b.x, a.y - b.y, a.z - b.z};
}

td3_vec3 td3_vec3_scale(td3_vec3 v, float s) {
    return (td3_vec3){v.x * s, v.y * s, v.z * s};
}

float td3_vec3_dot(td3_vec3 a, td3_vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

td3_vec3 td3_vec3_cross(td3_vec3 a, td3_vec3 b) {
    return (td3_vec3){
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

float td3_vec3_len(td3_vec3 v) {
    return sqrtf(td3_vec3_dot(v, v));
}

td3_vec3 td3_vec3_normalize(td3_vec3 v) {
    float len = td3_vec3_len(v);
    if (len < 1e-8f) {
        return (td3_vec3){0.0f, 0.0f, 0.0f};
    }
    return td3_vec3_scale(v, 1.0f / len);
}

td3_mat4 td3_mat4_identity(void) {
    td3_mat4 r = {0};
    r.m[0] = 1.0f;
    r.m[5] = 1.0f;
    r.m[10] = 1.0f;
    r.m[15] = 1.0f;
    return r;
}

td3_mat4 td3_mat4_mul(td3_mat4 a, td3_mat4 b) {
    td3_mat4 r = {0};
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a.m[k * 4 + row] * b.m[col * 4 + k];
            }
            r.m[col * 4 + row] = sum;
        }
    }
    return r;
}

td3_mat4 td3_mat4_translate(td3_vec3 t) {
    td3_mat4 r = td3_mat4_identity();
    r.m[12] = t.x;
    r.m[13] = t.y;
    r.m[14] = t.z;
    return r;
}

td3_mat4 td3_mat4_look_at(td3_vec3 eye, td3_vec3 target, td3_vec3 up) {
    td3_vec3 f = td3_vec3_normalize(td3_vec3_sub(target, eye));
    td3_vec3 s = td3_vec3_normalize(td3_vec3_cross(f, up));
    td3_vec3 u = td3_vec3_cross(s, f);

    td3_mat4 r = td3_mat4_identity();
    r.m[0] = s.x;
    r.m[4] = s.y;
    r.m[8] = s.z;

    r.m[1] = u.x;
    r.m[5] = u.y;
    r.m[9] = u.z;

    r.m[2] = -f.x;
    r.m[6] = -f.y;
    r.m[10] = -f.z;

    r.m[12] = -td3_vec3_dot(s, eye);
    r.m[13] = -td3_vec3_dot(u, eye);
    r.m[14] = td3_vec3_dot(f, eye);
    return r;
}

td3_mat4 td3_mat4_perspective_vk(float fov_y_rad, float aspect, float near_z, float far_z) {
    float f = 1.0f / tanf(fov_y_rad * 0.5f);
    td3_mat4 r = {0};
    r.m[0] = f / aspect;
    r.m[5] = -f; /* Vulkan inverted Y */
    r.m[10] = far_z / (near_z - far_z);
    r.m[11] = -1.0f;
    r.m[14] = (far_z * near_z) / (near_z - far_z);
    return r;
}

td3_mat4 td3_mat4_ortho_vk(float left, float right, float top, float bottom, float near_z, float far_z) {
    td3_mat4 r = {0};
    r.m[0] = 2.0f / (right - left);
    r.m[5] = 2.0f / (bottom - top);
    r.m[10] = 1.0f / (near_z - far_z);
    r.m[12] = -(right + left) / (right - left);
    r.m[13] = -(bottom + top) / (bottom - top);
    r.m[14] = near_z / (near_z - far_z);
    r.m[15] = 1.0f;
    return r;
}

td3_vec4 td3_mat4_mul_vec4(td3_mat4 m, td3_vec4 v) {
    return (td3_vec4){
        m.m[0] * v.x + m.m[4] * v.y + m.m[8] * v.z + m.m[12] * v.w,
        m.m[1] * v.x + m.m[5] * v.y + m.m[9] * v.z + m.m[13] * v.w,
        m.m[2] * v.x + m.m[6] * v.y + m.m[10] * v.z + m.m[14] * v.w,
        m.m[3] * v.x + m.m[7] * v.y + m.m[11] * v.z + m.m[15] * v.w
    };
}

void td3_camera_init(td3_camera *cam) {
    cam->target = (td3_vec3){0.0f, 0.5f, 0.0f};
    cam->yaw = 0.65f;
    cam->pitch = 0.42f;
    cam->distance = 12.0f;
    cam->fov_y = 50.0f * (TD3_PI / 180.0f);
    cam->near_z = 0.1f;
    cam->far_z = 500.0f;
}

void td3_camera_orbit(td3_camera *cam, float delta_yaw, float delta_pitch) {
    cam->yaw -= delta_yaw;
    cam->pitch = clampf(cam->pitch + delta_pitch, -1.48f, 1.48f);
}

void td3_camera_pan(td3_camera *cam, float dx, float dy) {
    td3_vec3 pos = td3_camera_position(cam);
    td3_vec3 forward = td3_vec3_normalize(td3_vec3_sub(cam->target, pos));
    td3_vec3 world_up = {0.0f, 1.0f, 0.0f};
    td3_vec3 right = td3_vec3_normalize(td3_vec3_cross(forward, world_up));
    td3_vec3 up = td3_vec3_cross(right, forward);

    float scale = cam->distance * 0.0018f;
    cam->target = td3_vec3_add(cam->target, td3_vec3_scale(right, -dx * scale));
    cam->target = td3_vec3_add(cam->target, td3_vec3_scale(up, dy * scale));
}

void td3_camera_zoom(td3_camera *cam, float delta_scroll) {
    float factor = expf(-delta_scroll * 0.12f);
    cam->distance = clampf(cam->distance * factor, 0.8f, 200.0f);
}

void td3_camera_move_local(td3_camera *cam, float forward_amt, float right_amt, float up_amt) {
    td3_vec3 pos = td3_camera_position(cam);
    td3_vec3 forward = td3_vec3_normalize(td3_vec3_sub(cam->target, pos));
    td3_vec3 world_up = {0.0f, 1.0f, 0.0f};
    td3_vec3 right = td3_vec3_normalize(td3_vec3_cross(forward, world_up));

    cam->target = td3_vec3_add(cam->target, td3_vec3_scale(forward, forward_amt));
    cam->target = td3_vec3_add(cam->target, td3_vec3_scale(right, right_amt));
    cam->target = td3_vec3_add(cam->target, td3_vec3_scale(world_up, up_amt));
}

td3_vec3 td3_camera_position(const td3_camera *cam) {
    float cp = cosf(cam->pitch);
    td3_vec3 offset = {
        sinf(cam->yaw) * cp * cam->distance,
        sinf(cam->pitch) * cam->distance,
        cosf(cam->yaw) * cp * cam->distance
    };
    return td3_vec3_add(cam->target, offset);
}

td3_mat4 td3_camera_view(const td3_camera *cam) {
    return td3_mat4_look_at(
        td3_camera_position(cam),
        cam->target,
        (td3_vec3){0.0f, 1.0f, 0.0f}
    );
}

td3_mat4 td3_camera_proj(const td3_camera *cam, float aspect) {
    return td3_mat4_perspective_vk(cam->fov_y, aspect, cam->near_z, cam->far_z);
}
