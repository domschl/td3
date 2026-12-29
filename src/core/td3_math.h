#ifndef TD3_MATH_H
#define TD3_MATH_H

typedef struct td3_vec2 {
    float x, y;
} td3_vec2;

typedef struct td3_vec3 {
    float x, y, z;
} td3_vec3;

typedef struct td3_vec4 {
    float x, y, z, w;
} td3_vec4;

/* Column-major 4x4 matrix */
typedef struct td3_mat4 {
    float m[16];
} td3_mat4;

td3_vec3 td3_vec3_add(td3_vec3 a, td3_vec3 b);
td3_vec3 td3_vec3_sub(td3_vec3 a, td3_vec3 b);
td3_vec3 td3_vec3_scale(td3_vec3 v, float s);
float    td3_vec3_dot(td3_vec3 a, td3_vec3 b);
td3_vec3 td3_vec3_cross(td3_vec3 a, td3_vec3 b);
float    td3_vec3_len(td3_vec3 v);
td3_vec3 td3_vec3_normalize(td3_vec3 v);

td3_mat4 td3_mat4_identity(void);
td3_mat4 td3_mat4_mul(td3_mat4 a, td3_mat4 b);
td3_mat4 td3_mat4_translate(td3_vec3 t);
td3_mat4 td3_mat4_look_at(td3_vec3 eye, td3_vec3 target, td3_vec3 up);
td3_mat4 td3_mat4_perspective_vk(float fov_y_rad, float aspect, float near_z, float far_z);
td3_mat4 td3_mat4_ortho_vk(float left, float right, float top, float bottom, float near_z, float far_z);
td3_vec4 td3_mat4_mul_vec4(td3_mat4 m, td3_vec4 v);

typedef struct td3_camera {
    td3_vec3 target;
    float yaw;
    float pitch;
    float distance;
    float fov_y;
    float near_z;
    float far_z;
} td3_camera;

void     td3_camera_init(td3_camera *cam);
void     td3_camera_orbit(td3_camera *cam, float delta_yaw, float delta_pitch);
void     td3_camera_pan(td3_camera *cam, float dx, float dy);
void     td3_camera_zoom(td3_camera *cam, float delta_scroll);
void     td3_camera_move_local(td3_camera *cam, float forward, float right, float up);
td3_vec3 td3_camera_position(const td3_camera *cam);
td3_mat4 td3_camera_view(const td3_camera *cam);
td3_mat4 td3_camera_proj(const td3_camera *cam, float aspect);

/* Unit quaternion (x, y, z, w) */
typedef struct td3_quat {
    float x, y, z, w;
} td3_quat;

td3_quat td3_quat_identity(void);
td3_quat td3_quat_normalize(td3_quat q);
td3_quat td3_quat_mul(td3_quat a, td3_quat b);
td3_quat td3_quat_from_axis_angle(td3_vec3 axis, float angle_rad);
td3_vec3 td3_quat_rotate_vec3(td3_quat q, td3_vec3 v);
td3_quat td3_quat_slerp(td3_quat a, td3_quat b, float t);
td3_quat td3_quat_look_rotation(td3_vec3 fwd, td3_vec3 up_hint);

/* True 6-DOF Quaternion Spaceship camera */
typedef struct td3_fly_camera {
    td3_vec3 pos;
    td3_vec3 vel;
    td3_quat ori;
    float fov_y;
    float near_z;
    float far_z;
} td3_fly_camera;

void     td3_fly_camera_init(td3_fly_camera *cam, td3_vec3 pos, float yaw, float pitch);
void     td3_fly_camera_basis(const td3_fly_camera *cam, td3_vec3 *out_fwd, td3_vec3 *out_right, td3_vec3 *out_up);
void     td3_fly_camera_rotate_local(td3_fly_camera *cam, float dyaw, float dpitch, float droll);
void     td3_fly_camera_look(td3_fly_camera *cam, float dyaw, float dpitch);
void     td3_fly_camera_orbit_pivot(td3_fly_camera *cam, td3_vec3 pivot, float dyaw, float dpitch);
void     td3_fly_camera_level_horizon(td3_fly_camera *cam, float alpha);
td3_vec3 td3_fly_camera_ray(const td3_fly_camera *cam, float ndc_x, float ndc_y, float aspect);
td3_mat4 td3_fly_camera_view(const td3_fly_camera *cam);
td3_mat4 td3_fly_camera_proj(const td3_fly_camera *cam, float aspect);

#endif /* TD3_MATH_H */
