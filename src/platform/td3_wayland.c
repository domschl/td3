#include "platform/td3_wayland.h"

#include "core/td3_mem.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#define BTN_LEFT_CODE   272u
#define BTN_RIGHT_CODE  273u
#define BTN_MIDDLE_CODE 274u

struct td3_wayland {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_seat *seat;
    struct wl_keyboard *keyboard;
    struct wl_pointer *pointer;
    struct xdg_wm_base *wm_base;
    struct zxdg_decoration_manager_v1 *deco_mgr;
    struct wp_fractional_scale_manager_v1 *frac_scale_mgr;
    struct wp_viewporter *viewporter;

    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct zxdg_toplevel_decoration_v1 *toplevel_deco;
    struct wp_fractional_scale_v1 *frac_scale;
    struct wp_viewport *viewport;

    struct xkb_context *xkb_ctx;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;

    uint32_t width;
    uint32_t height;
    uint32_t scale_120;
    uint32_t fb_width;
    uint32_t fb_height;
    bool resize_pending;
    bool configured;
    bool closed;

    bool pointer_valid;
    bool btn_left;
    bool btn_middle;
    bool btn_right;
    bool left_dragged;
    double left_down_x;
    double left_down_y;
    uint32_t last_click_time;
    double last_click_x;
    double last_click_y;
    double pointer_x;
    double pointer_y;

    td3_wl_input input;
};

static void update_fb_size(td3_wayland *wl) {
    uint32_t new_w = (wl->width * wl->scale_120 + 60u) / 120u;
    uint32_t new_h = (wl->height * wl->scale_120 + 60u) / 120u;
    if (new_w < 1u) new_w = 1u;
    if (new_h < 1u) new_h = 1u;
    if (new_w != wl->fb_width || new_h != wl->fb_height) {
        wl->fb_width = new_w;
        wl->fb_height = new_h;
        wl->resize_pending = true;
    }
    if (wl->viewport) {
        wp_viewport_set_destination(wl->viewport, (int32_t)wl->width, (int32_t)wl->height);
    }
}

/* xdg_wm_base */
static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial) {
    xdg_wm_base_pong(wm_base, serial);
}
static const struct xdg_wm_base_listener g_wm_base_listener = {
    .ping = wm_base_ping,
};

/* xdg_surface */
static void xdg_surface_configure(void *data, struct xdg_surface *xdg_surface, uint32_t serial) {
    td3_wayland *wl = (td3_wayland *)data;
    xdg_surface_ack_configure(xdg_surface, serial);
    wl->configured = true;
    update_fb_size(wl);
}
static const struct xdg_surface_listener g_xdg_surface_listener = {
    .configure = xdg_surface_configure,
};

/* xdg_toplevel */
static void toplevel_configure(
    void *data,
    struct xdg_toplevel *toplevel,
    int32_t width,
    int32_t height,
    struct wl_array *states
) {
    td3_wayland *wl = (td3_wayland *)data;
    if (width > 0 && height > 0) {
        wl->width = (uint32_t)width;
        wl->height = (uint32_t)height;
        update_fb_size(wl);
    }
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel) {
    td3_wayland *wl = (td3_wayland *)data;
    wl->closed = true;
}

static void toplevel_configure_bounds(void *data, struct xdg_toplevel *toplevel, int32_t w, int32_t h) {}
static void toplevel_wm_capabilities(void *data, struct xdg_toplevel *toplevel, struct wl_array *caps) {}

static const struct xdg_toplevel_listener g_toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
    .configure_bounds = toplevel_configure_bounds,
    .wm_capabilities = toplevel_wm_capabilities,
};

/* wp_fractional_scale_v1 */
static void frac_scale_preferred(void *data, struct wp_fractional_scale_v1 *fs, uint32_t scale) {
    td3_wayland *wl = (td3_wayland *)data;
    if (scale > 0 && scale != wl->scale_120) {
        wl->scale_120 = scale;
        update_fb_size(wl);
    }
}
static const struct wp_fractional_scale_v1_listener g_frac_scale_listener = {
    .preferred_scale = frac_scale_preferred,
};

/* wl_keyboard */
static void kb_keymap(void *data, struct wl_keyboard *kb, uint32_t format, int32_t fd, uint32_t size) {
    td3_wayland *wl = (td3_wayland *)data;
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        close(fd);
        return;
    }
    char *map_str = (char *)mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    if (map_str == MAP_FAILED) {
        close(fd);
        return;
    }
    struct xkb_keymap *km = xkb_keymap_new_from_string(
        wl->xkb_ctx,
        map_str,
        XKB_KEYMAP_FORMAT_TEXT_V1,
        XKB_KEYMAP_COMPILE_NO_FLAGS
    );
    munmap(map_str, size);
    close(fd);
    if (!km) {
        return;
    }
    struct xkb_state *st = xkb_state_new(km);
    if (!st) {
        xkb_keymap_unref(km);
        return;
    }
    if (wl->xkb_state) xkb_state_unref(wl->xkb_state);
    if (wl->xkb_keymap) xkb_keymap_unref(wl->xkb_keymap);
    wl->xkb_keymap = km;
    wl->xkb_state = st;
}

static void kb_enter(void *data, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *s, struct wl_array *keys) {}
static void kb_leave(void *data, struct wl_keyboard *kb, uint32_t serial, struct wl_surface *s) {
    td3_wayland *wl = (td3_wayland *)data;
    wl->input.key_w = wl->input.key_a = wl->input.key_s = wl->input.key_d = false;
    wl->input.arrow_up = wl->input.arrow_down = wl->input.arrow_left = wl->input.arrow_right = false;
    wl->input.key_q = wl->input.key_e = wl->input.key_r = wl->input.key_f = false;
    wl->input.key_z = wl->input.key_x = wl->input.key_c = false;
    wl->input.key_shift = wl->input.key_alt = false;
    wl->input.key_page_up = wl->input.key_page_down = false;
}

static void kb_key(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
    td3_wayland *wl = (td3_wayland *)data;
    if (!wl->xkb_state) {
        return;
    }
    bool pressed = (state == WL_KEYBOARD_KEY_STATE_PRESSED);
    switch (key) {
        case KEY_W:
            if (pressed && wl->input.key_alt) wl->input.nav_up = true;
            else wl->input.key_w = pressed;
            break;
        case KEY_S:
            if (pressed && wl->input.key_alt) wl->input.nav_down = true;
            else wl->input.key_s = pressed;
            break;
        case KEY_A:
            if (pressed && wl->input.key_alt) wl->input.nav_left = true;
            else wl->input.key_a = pressed;
            break;
        case KEY_D:
            if (pressed && wl->input.key_alt) wl->input.nav_right = true;
            else wl->input.key_d = pressed;
            break;
        case KEY_UP:
            if (pressed && wl->input.key_alt) wl->input.nav_up = true;
            else {
                wl->input.arrow_up = pressed;
                if (pressed) wl->input.arrow_up_press = true;
            }
            break;
        case KEY_DOWN:
            if (pressed && wl->input.key_alt) wl->input.nav_down = true;
            else {
                wl->input.arrow_down = pressed;
                if (pressed) wl->input.arrow_down_press = true;
            }
            break;
        case KEY_LEFT:
            if (pressed && wl->input.key_alt) wl->input.nav_left = true;
            else {
                wl->input.arrow_left = pressed;
                if (pressed) wl->input.arrow_left_press = true;
            }
            break;
        case KEY_RIGHT:
            if (pressed && wl->input.key_alt) wl->input.nav_right = true;
            else {
                wl->input.arrow_right = pressed;
                if (pressed) wl->input.arrow_right_press = true;
            }
            break;
        case KEY_Q:
            wl->input.key_q = pressed;
            break;
        case KEY_E:
            wl->input.key_e = pressed;
            break;
        case KEY_R:
            wl->input.key_r = pressed;
            break;
        case KEY_F:
            wl->input.key_f = pressed;
            break;
        case KEY_Z:
            wl->input.key_z = pressed;
            break;
        case KEY_X:
            wl->input.key_x = pressed;
            break;
        case KEY_C:
            wl->input.key_c = pressed;
            break;
        default:
            break;
    }
    xkb_keysym_t sym = xkb_state_key_get_one_sym(wl->xkb_state, key + 8u);
    switch (sym) {
        case XKB_KEY_Escape:
            if (pressed) wl->input.key_escape = true;
            break;
        case XKB_KEY_space:
            if (pressed) wl->input.key_space = true;
            break;
        case XKB_KEY_l:
        case XKB_KEY_L:
            if (pressed) wl->input.key_l = true;
            break;
        case XKB_KEY_Tab:
            if (pressed) wl->input.toggle_mode = true;
            break;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter:
            if (pressed) wl->input.key_enter = true;
            break;
        case XKB_KEY_BackSpace:
            if (pressed) wl->input.key_backspace = true;
            break;
        case XKB_KEY_slash:
            if (pressed) wl->input.key_slash = true;
            break;
        case XKB_KEY_Shift_L:
        case XKB_KEY_Shift_R:
            wl->input.key_shift = pressed;
            break;
        case XKB_KEY_Alt_L:
        case XKB_KEY_Alt_R:
            wl->input.key_alt = pressed;
            break;
        case XKB_KEY_Page_Up:
            wl->input.key_page_up = pressed;
            break;
        case XKB_KEY_Page_Down:
            wl->input.key_page_down = pressed;
            break;
        default:
            break;
    }
    if (pressed) {
        char utf8[16];
        int n = xkb_state_key_get_utf8(wl->xkb_state, key + 8u, utf8, sizeof(utf8));
        if (n > 0 && (unsigned char)utf8[0] >= 0x20u && (unsigned char)utf8[0] != 0x7fu) {
            size_t add = (size_t)n;
            if (wl->input.text_len + add < sizeof(wl->input.text_buf)) {
                memcpy(wl->input.text_buf + wl->input.text_len, utf8, add);
                wl->input.text_len += add;
                wl->input.text_buf[wl->input.text_len] = '\0';
            }
        }
    }
}

static void kb_modifiers(
    void *data,
    struct wl_keyboard *kb,
    uint32_t serial,
    uint32_t dep,
    uint32_t lat,
    uint32_t lock,
    uint32_t group
) {
    td3_wayland *wl = (td3_wayland *)data;
    if (wl->xkb_state) {
        xkb_state_update_mask(wl->xkb_state, dep, lat, lock, 0, 0, group);
    }
}
static void kb_repeat_info(void *data, struct wl_keyboard *kb, int32_t rate, int32_t delay) {}

static const struct wl_keyboard_listener g_kb_listener = {
    .keymap = kb_keymap,
    .enter = kb_enter,
    .leave = kb_leave,
    .key = kb_key,
    .modifiers = kb_modifiers,
    .repeat_info = kb_repeat_info,
};

/* wl_pointer */
static void ptr_enter(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t sx, wl_fixed_t sy) {
    td3_wayland *wl = (td3_wayland *)data;
    wl->pointer_x = wl_fixed_to_double(sx);
    wl->pointer_y = wl_fixed_to_double(sy);
    float sc = (float)wl->scale_120 / 120.0f;
    wl->input.pointer_fb_x = (float)wl->pointer_x * sc;
    wl->input.pointer_fb_y = (float)wl->pointer_y * sc;
    wl->pointer_valid = true;
}

static void ptr_leave(void *data, struct wl_pointer *p, uint32_t serial, struct wl_surface *s) {
    td3_wayland *wl = (td3_wayland *)data;
    wl->pointer_valid = false;
    wl->btn_left = wl->btn_middle = wl->btn_right = false;
}

static void ptr_motion(void *data, struct wl_pointer *p, uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
    td3_wayland *wl = (td3_wayland *)data;
    double nx = wl_fixed_to_double(sx);
    double ny = wl_fixed_to_double(sy);
    if (wl->pointer_valid) {
        float dx = (float)(nx - wl->pointer_x);
        float dy = (float)(ny - wl->pointer_y);
        if (wl->btn_left) {
            wl->input.orbit_dx += dx;
            wl->input.orbit_dy += dy;
            double ddx = nx - wl->left_down_x;
            double ddy = ny - wl->left_down_y;
            if (ddx * ddx + ddy * ddy > 25.0) {
                wl->left_dragged = true;
            }
        } else if (wl->btn_middle || wl->btn_right) {
            wl->input.pan_dx += dx;
            wl->input.pan_dy += dy;
        }
    }
    wl->pointer_x = nx;
    wl->pointer_y = ny;
    float sc = (float)wl->scale_120 / 120.0f;
    wl->input.pointer_fb_x = (float)nx * sc;
    wl->input.pointer_fb_y = (float)ny * sc;
    wl->pointer_valid = true;
}

static void ptr_button(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
    td3_wayland *wl = (td3_wayland *)data;
    bool pressed = (state == WL_POINTER_BUTTON_STATE_PRESSED);
    if (button == BTN_LEFT_CODE) {
        if (pressed) {
            wl->left_down_x = wl->pointer_x;
            wl->left_down_y = wl->pointer_y;
            wl->left_dragged = false;
        } else if (wl->btn_left && !wl->left_dragged) {
            float sc = (float)wl->scale_120 / 120.0f;
            wl->input.click_event = true;
            wl->input.click_x = (float)wl->pointer_x * sc;
            wl->input.click_y = (float)wl->pointer_y * sc;
            double dcx = wl->pointer_x - wl->last_click_x;
            double dcy = wl->pointer_y - wl->last_click_y;
            if (wl->last_click_time != 0u &&
                (time - wl->last_click_time) <= 350u &&
                (dcx * dcx + dcy * dcy) <= 100.0) {
                wl->input.double_click = true;
                wl->last_click_time = 0u;
            } else {
                wl->last_click_time = time;
                wl->last_click_x = wl->pointer_x;
                wl->last_click_y = wl->pointer_y;
            }
        }
        wl->btn_left = pressed;
    } else if (button == BTN_MIDDLE_CODE) {
        wl->btn_middle = pressed;
    } else if (button == BTN_RIGHT_CODE) {
        wl->btn_right = pressed;
    }
}

static void ptr_axis(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis, wl_fixed_t value) {
    td3_wayland *wl = (td3_wayland *)data;
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) {
        wl->input.scroll_dy += (float)wl_fixed_to_double(value) / 15.0f;
    }
}

static void ptr_frame(void *data, struct wl_pointer *p) {}
static void ptr_axis_source(void *data, struct wl_pointer *p, uint32_t src) {}
static void ptr_axis_stop(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis) {}
static void ptr_axis_discrete(void *data, struct wl_pointer *p, uint32_t axis, int32_t discrete) {}
static void ptr_axis_value120(void *data, struct wl_pointer *p, uint32_t axis, int32_t value120) {}
static void ptr_axis_relative_direction(void *data, struct wl_pointer *p, uint32_t axis, uint32_t dir) {}

static const struct wl_pointer_listener g_ptr_listener = {
    .enter = ptr_enter,
    .leave = ptr_leave,
    .motion = ptr_motion,
    .button = ptr_button,
    .axis = ptr_axis,
    .frame = ptr_frame,
    .axis_source = ptr_axis_source,
    .axis_stop = ptr_axis_stop,
    .axis_discrete = ptr_axis_discrete,
    .axis_value120 = ptr_axis_value120,
    .axis_relative_direction = ptr_axis_relative_direction,
};

/* wl_seat */
static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    td3_wayland *wl = (td3_wayland *)data;
    if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !wl->keyboard) {
        wl->keyboard = wl_seat_get_keyboard(seat);
        wl_keyboard_add_listener(wl->keyboard, &g_kb_listener, wl);
    } else if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && wl->keyboard) {
        wl_keyboard_destroy(wl->keyboard);
        wl->keyboard = NULL;
    }
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !wl->pointer) {
        wl->pointer = wl_seat_get_pointer(seat);
        wl_pointer_add_listener(wl->pointer, &g_ptr_listener, wl);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && wl->pointer) {
        wl_pointer_destroy(wl->pointer);
        wl->pointer = NULL;
    }
}
static void seat_name(void *data, struct wl_seat *seat, const char *name) {}

static const struct wl_seat_listener g_seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

/* wl_registry */
static void reg_global(void *data, struct wl_registry *reg, uint32_t name, const char *iface, uint32_t ver) {
    td3_wayland *wl = (td3_wayland *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        wl->compositor = (struct wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, ver < 4u ? ver : 4u);
    } else if (strcmp(iface, wl_seat_interface.name) == 0) {
        wl->seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, ver < 5u ? ver : 5u);
        wl_seat_add_listener(wl->seat, &g_seat_listener, wl);
    } else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
        wl->wm_base = (struct xdg_wm_base *)wl_registry_bind(reg, name, &xdg_wm_base_interface, ver < 2u ? ver : 2u);
        xdg_wm_base_add_listener(wl->wm_base, &g_wm_base_listener, wl);
    } else if (strcmp(iface, zxdg_decoration_manager_v1_interface.name) == 0) {
        wl->deco_mgr = (struct zxdg_decoration_manager_v1 *)wl_registry_bind(reg, name, &zxdg_decoration_manager_v1_interface, 1u);
    } else if (strcmp(iface, wp_fractional_scale_manager_v1_interface.name) == 0) {
        wl->frac_scale_mgr = (struct wp_fractional_scale_manager_v1 *)wl_registry_bind(reg, name, &wp_fractional_scale_manager_v1_interface, 1u);
    } else if (strcmp(iface, wp_viewporter_interface.name) == 0) {
        wl->viewporter = (struct wp_viewporter *)wl_registry_bind(reg, name, &wp_viewporter_interface, 1u);
    }
}
static void reg_global_remove(void *data, struct wl_registry *reg, uint32_t name) {}

static const struct wl_registry_listener g_reg_listener = {
    .global = reg_global,
    .global_remove = reg_global_remove,
};

td3_wayland *td3_wl_create(const char *title, uint32_t width, uint32_t height) {
    td3_wayland *wl = (td3_wayland *)td3_calloc(1, sizeof(*wl));
    wl->width = width;
    wl->height = height;
    wl->scale_120 = 120u;
    wl->fb_width = width;
    wl->fb_height = height;

    wl->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!wl->xkb_ctx) {
        td3_wl_destroy(wl);
        return NULL;
    }

    wl->display = wl_display_connect(NULL);
    if (!wl->display) {
        fprintf(stderr, "td3_wl: failed to connect to Wayland display\n");
        td3_wl_destroy(wl);
        return NULL;
    }

    wl->registry = wl_display_get_registry(wl->display);
    wl_registry_add_listener(wl->registry, &g_reg_listener, wl);
    wl_display_roundtrip(wl->display);

    if (!wl->compositor || !wl->wm_base) {
        fprintf(stderr, "td3_wl: missing wl_compositor or xdg_wm_base\n");
        td3_wl_destroy(wl);
        return NULL;
    }

    wl->surface = wl_compositor_create_surface(wl->compositor);
    wl->xdg_surface = xdg_wm_base_get_xdg_surface(wl->wm_base, wl->surface);
    xdg_surface_add_listener(wl->xdg_surface, &g_xdg_surface_listener, wl);

    wl->toplevel = xdg_surface_get_toplevel(wl->xdg_surface);
    xdg_toplevel_add_listener(wl->toplevel, &g_toplevel_listener, wl);
    xdg_toplevel_set_title(wl->toplevel, title ? title : "td3");
    xdg_toplevel_set_app_id(wl->toplevel, "td3");

    if (wl->deco_mgr) {
        wl->toplevel_deco = zxdg_decoration_manager_v1_get_toplevel_decoration(wl->deco_mgr, wl->toplevel);
        zxdg_toplevel_decoration_v1_set_mode(wl->toplevel_deco, ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
    if (wl->frac_scale_mgr && wl->viewporter) {
        wl->frac_scale = wp_fractional_scale_manager_v1_get_fractional_scale(wl->frac_scale_mgr, wl->surface);
        wp_fractional_scale_v1_add_listener(wl->frac_scale, &g_frac_scale_listener, wl);
        wl->viewport = wp_viewporter_get_viewport(wl->viewporter, wl->surface);
        wp_viewport_set_destination(wl->viewport, (int32_t)wl->width, (int32_t)wl->height);
    }

    wl_surface_commit(wl->surface);
    wl_display_roundtrip(wl->display);
    wl->resize_pending = false;
    return wl;
}

void td3_wl_destroy(td3_wayland *wl) {
    if (!wl) {
        return;
    }
    if (wl->viewport) wp_viewport_destroy(wl->viewport);
    if (wl->frac_scale) wp_fractional_scale_v1_destroy(wl->frac_scale);
    if (wl->toplevel_deco) zxdg_toplevel_decoration_v1_destroy(wl->toplevel_deco);
    if (wl->toplevel) xdg_toplevel_destroy(wl->toplevel);
    if (wl->xdg_surface) xdg_surface_destroy(wl->xdg_surface);
    if (wl->surface) wl_surface_destroy(wl->surface);
    if (wl->pointer) wl_pointer_destroy(wl->pointer);
    if (wl->keyboard) wl_keyboard_destroy(wl->keyboard);
    if (wl->seat) wl_seat_destroy(wl->seat);
    if (wl->viewporter) wp_viewporter_destroy(wl->viewporter);
    if (wl->frac_scale_mgr) wp_fractional_scale_manager_v1_destroy(wl->frac_scale_mgr);
    if (wl->deco_mgr) zxdg_decoration_manager_v1_destroy(wl->deco_mgr);
    if (wl->wm_base) xdg_wm_base_destroy(wl->wm_base);
    if (wl->compositor) wl_compositor_destroy(wl->compositor);
    if (wl->registry) wl_registry_destroy(wl->registry);
    if (wl->display) wl_display_disconnect(wl->display);
    if (wl->xkb_state) xkb_state_unref(wl->xkb_state);
    if (wl->xkb_keymap) xkb_keymap_unref(wl->xkb_keymap);
    if (wl->xkb_ctx) xkb_context_unref(wl->xkb_ctx);
    td3_free(wl);
}

bool td3_wl_poll_events(td3_wayland *wl) {
    if (!wl || !wl->display) {
        return false;
    }
    while (wl_display_prepare_read(wl->display) != 0) {
        if (wl_display_dispatch_pending(wl->display) < 0) {
            return false;
        }
    }
    wl_display_flush(wl->display);

    struct pollfd pfd;
    pfd.fd = wl_display_get_fd(wl->display);
    pfd.events = POLLIN;
    pfd.revents = 0;

    int ret = poll(&pfd, 1, 0);
    if (ret > 0 && (pfd.revents & POLLIN)) {
        if (wl_display_read_events(wl->display) < 0) {
            return false;
        }
    } else {
        wl_display_cancel_read(wl->display);
    }

    if (wl_display_dispatch_pending(wl->display) < 0) {
        return false;
    }
    return !wl->closed;
}

bool td3_wl_should_close(const td3_wayland *wl) {
    return !wl || wl->closed;
}

struct wl_display *td3_wl_display(const td3_wayland *wl) {
    return wl->display;
}

struct wl_surface *td3_wl_surface(const td3_wayland *wl) {
    return wl->surface;
}

void td3_wl_fb_size(const td3_wayland *wl, uint32_t *out_w, uint32_t *out_h) {
    if (out_w) *out_w = wl->fb_width;
    if (out_h) *out_h = wl->fb_height;
}

void td3_wl_logical_size(const td3_wayland *wl, uint32_t *out_w, uint32_t *out_h) {
    if (out_w) *out_w = wl->width;
    if (out_h) *out_h = wl->height;
}

float td3_wl_scale(const td3_wayland *wl) {
    return (float)wl->scale_120 / 120.0f;
}

bool td3_wl_consume_resize(td3_wayland *wl) {
    bool r = wl->resize_pending;
    wl->resize_pending = false;
    return r;
}

void td3_wl_consume_input(td3_wayland *wl, td3_wl_input *out_input) {
    *out_input = wl->input;
    wl->input.orbit_dx = 0.0f;
    wl->input.orbit_dy = 0.0f;
    wl->input.pan_dx = 0.0f;
    wl->input.pan_dy = 0.0f;
    wl->input.scroll_dy = 0.0f;
    wl->input.toggle_mode = false;
    wl->input.key_enter = false;
    wl->input.key_slash = false;
    wl->input.key_backspace = false;
    wl->input.key_escape = false;
    wl->input.key_space = false;
    wl->input.key_l = false;
    wl->input.nav_up = wl->input.nav_down = wl->input.nav_left = wl->input.nav_right = false;
    wl->input.arrow_up_press = wl->input.arrow_down_press = wl->input.arrow_left_press = wl->input.arrow_right_press = false;
    wl->input.click_event = false;
    wl->input.double_click = false;
    wl->input.text_len = 0;
    wl->input.text_buf[0] = '\0';
}
