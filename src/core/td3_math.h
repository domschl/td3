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

#endif /* TD3_MATH_H */
