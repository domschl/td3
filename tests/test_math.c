#include "core/td3_math.h"
#include "test_common.h"

static void test_vec3(void) {
    td3_vec3 x = {1.0f, 0.0f, 0.0f};
    td3_vec3 y = {0.0f, 1.0f, 0.0f};
    td3_vec3 z = td3_vec3_cross(x, y);
    TD3_ASSERT_NEAR(z.x, 0.0f, 1e-6);
    TD3_ASSERT_NEAR(z.y, 0.0f, 1e-6);
    TD3_ASSERT_NEAR(z.z, 1.0f, 1e-6);
    TD3_ASSERT_NEAR(td3_vec3_dot(x, y), 0.0f, 1e-6);

    td3_vec3 n = td3_vec3_normalize((td3_vec3){3.0f, 4.0f, 0.0f});
    TD3_ASSERT_NEAR(td3_vec3_len(n), 1.0f, 1e-6);
    TD3_ASSERT_NEAR(n.x, 0.6f, 1e-6);
    TD3_ASSERT_NEAR(n.y, 0.8f, 1e-6);
}

static void test_matrices_vk(void) {
    td3_mat4 id = td3_mat4_identity();
    td3_mat4 t = td3_mat4_translate((td3_vec3){2.0f, -3.0f, 5.0f});
    td3_mat4 m = td3_mat4_mul(id, t);
    td3_vec4 p = td3_mat4_mul_vec4(m, (td3_vec4){1.0f, 2.0f, 3.0f, 1.0f});
    TD3_ASSERT_NEAR(p.x, 3.0f, 1e-6);
    TD3_ASSERT_NEAR(p.y, -1.0f, 1e-6);
    TD3_ASSERT_NEAR(p.z, 8.0f, 1e-6);
    TD3_ASSERT_NEAR(p.w, 1.0f, 1e-6);

    /* Vulkan perspective: inverted Y and [0, 1] depth range */
    td3_mat4 proj = td3_mat4_perspective_vk(1.0f, 16.0f / 9.0f, 0.1f, 100.0f);
    TD3_ASSERT(proj.m[5] < 0.0f);

    td3_vec4 near_pt = td3_mat4_mul_vec4(proj, (td3_vec4){0.0f, 0.0f, -0.1f, 1.0f});
    td3_vec4 far_pt = td3_mat4_mul_vec4(proj, (td3_vec4){0.0f, 0.0f, -100.0f, 1.0f});
    TD3_ASSERT_NEAR(near_pt.z / near_pt.w, 0.0f, 1e-5);
    TD3_ASSERT_NEAR(far_pt.z / far_pt.w, 1.0f, 1e-5);
}

static void test_camera(void) {
    td3_camera cam;
    td3_camera_init(&cam);
    float d0 = cam.distance;
    td3_camera_zoom(&cam, 1.0f);
    TD3_ASSERT(cam.distance < d0);

    td3_camera_orbit(&cam, 0.25f, 0.15f);
    td3_vec3 pos = td3_camera_position(&cam);
    float dist = td3_vec3_len(td3_vec3_sub(pos, cam.target));
    TD3_ASSERT_NEAR(dist, cam.distance, 1e-4);

    td3_mat4 view = td3_camera_view(&cam);
    td3_vec4 tgt_v = td3_mat4_mul_vec4(view, (td3_vec4){cam.target.x, cam.target.y, cam.target.z, 1.0f});
    TD3_ASSERT_NEAR(tgt_v.x, 0.0f, 1e-4);
    TD3_ASSERT_NEAR(tgt_v.y, 0.0f, 1e-4);
    TD3_ASSERT_NEAR(tgt_v.z, -cam.distance, 1e-4);
}

static void test_fly_camera(void) {
    td3_fly_camera fc;
    td3_fly_camera_init(&fc, (td3_vec3){0.0f, 2.0f, 10.0f}, 0.0f, -0.2f);

    td3_vec3 fwd, right, up;
    td3_fly_camera_basis(&fc, &fwd, &right, &up);
    TD3_ASSERT_NEAR(td3_vec3_len(fwd), 1.0f, 1e-5);
    TD3_ASSERT_NEAR(td3_vec3_len(right), 1.0f, 1e-5);
    TD3_ASSERT_NEAR(td3_vec3_len(up), 1.0f, 1e-5);
    TD3_ASSERT_NEAR(td3_vec3_dot(fwd, right), 0.0f, 1e-5);
    TD3_ASSERT_NEAR(td3_vec3_dot(fwd, up), 0.0f, 1e-5);

    td3_vec3 cray = td3_fly_camera_ray(&fc, 0.0f, 0.0f, 16.0f / 9.0f);
    TD3_ASSERT_NEAR(cray.x, fwd.x, 1e-5);
    TD3_ASSERT_NEAR(cray.y, fwd.y, 1e-5);
    TD3_ASSERT_NEAR(cray.z, fwd.z, 1e-5);

    td3_vec3 pivot = {0.0f, 0.0f, 0.0f};
    float d0 = td3_vec3_len(td3_vec3_sub(fc.pos, pivot));
    td3_fly_camera_orbit_pivot(&fc, pivot, 0.4f, 0.2f);
    float d1 = td3_vec3_len(td3_vec3_sub(fc.pos, pivot));
    TD3_ASSERT_NEAR(d0, d1, 1e-4);
    td3_fly_camera_basis(&fc, &fwd, NULL, NULL);
    td3_vec3 to_pivot = td3_vec3_normalize(td3_vec3_sub(pivot, fc.pos));
    TD3_ASSERT_NEAR(td3_vec3_dot(fwd, to_pivot), 1.0f, 1e-4);

    /* 6-DOF roll & level horizon */
    td3_fly_camera_rotate_local(&fc, 0.0f, 0.0f, 0.7f);
    td3_fly_camera_basis(&fc, &fwd, &right, &up);
    TD3_ASSERT(fabsf(right.y) > 0.2f);
    td3_fly_camera_level_horizon(&fc, 1.0f);
    td3_fly_camera_basis(&fc, &fwd, &right, &up);
    TD3_ASSERT_NEAR(right.y, 0.0f, 1e-4);
}

int main(void) {
    test_vec3();
    test_matrices_vk();
    test_camera();
    test_fly_camera();
    if (g_td3_test_failures != 0) {
        return 1;
    }
    printf("test_math: OK\n");
    return 0;
}
