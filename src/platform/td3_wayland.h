#ifndef TD3_WAYLAND_H
#define TD3_WAYLAND_H

#include <stdbool.h>
#include <stdint.h>

struct wl_display;
struct wl_surface;

typedef struct td3_wl_input {
    float orbit_dx, orbit_dy;
    float pan_dx, pan_dy;
    float scroll_dy;
    bool key_w, key_a, key_s, key_d, key_q, key_e;
    bool toggle_mode;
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

#endif /* TD3_WAYLAND_H */
