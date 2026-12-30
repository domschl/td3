#ifndef TD3_WAYLAND_H
#define TD3_WAYLAND_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct wl_display;
struct wl_surface;

typedef struct td3_wl_input {
    float orbit_dx, orbit_dy;
    float pan_dx, pan_dy;
    float scroll_dy;
    bool key_w, key_a, key_s, key_d, key_q, key_e, key_r, key_f;
    bool key_z, key_x, key_c;
    bool key_shift, key_alt, key_ctrl;
    bool key_page_up, key_page_down;
    bool toggle_mode;
    bool key_enter;
    bool key_slash;
    bool key_backspace;
    bool key_delete;
    bool key_home, key_end;
    bool key_i;
    bool key_ctrl_s, key_ctrl_z, key_ctrl_y, key_ctrl_a, key_ctrl_c, key_ctrl_x, key_ctrl_v;
    bool key_ctrl_n, key_ctrl_shift_n;
    bool key_ctrl_plus, key_ctrl_minus, key_ctrl_zero;
    bool key_ctrl_shift_p, key_f1, key_f2;
    bool key_question, key_ctrl_enter;
    bool key_ctrl_h, key_hist_back, key_hist_fwd;
    bool key_escape;
    bool key_space;
    bool key_l;
    bool nav_up, nav_down, nav_left, nav_right;
    bool arrow_up, arrow_down, arrow_left, arrow_right;
    bool arrow_up_press, arrow_down_press, arrow_left_press, arrow_right_press;
    bool click_event;
    bool double_click;
    float click_x, click_y;
    float pointer_fb_x, pointer_fb_y;
    char text_buf[128];
    size_t text_len;
    char preedit_buf[128];
    size_t preedit_len;
} td3_wl_input;

typedef struct td3_wayland td3_wayland;

td3_wayland *td3_wl_create(const char *title, uint32_t width, uint32_t height);
void td3_wl_destroy(td3_wayland *wl);

bool td3_wl_poll_events(td3_wayland *wl);
bool td3_wl_should_close(const td3_wayland *wl);

struct wl_display *td3_wl_display(const td3_wayland *wl);
struct wl_surface *td3_wl_surface(const td3_wayland *wl);

void td3_wl_fb_size(const td3_wayland *wl, uint32_t *out_w, uint32_t *out_h);
void td3_wl_logical_size(const td3_wayland *wl, uint32_t *out_w, uint32_t *out_h);
float td3_wl_scale(const td3_wayland *wl);
bool td3_wl_consume_resize(td3_wayland *wl);
void td3_wl_consume_input(td3_wayland *wl, td3_wl_input *out_input);
void td3_wl_set_text_input(td3_wayland *wl, bool active, int32_t x, int32_t y, int32_t w, int32_t h);

#endif /* TD3_WAYLAND_H */
