// test_wayland_compositor.cpp -- minimal Wayland compositor
// for the desktop shell protocol proof (no weston/cage on the
// build host). Implements just enough of wl_compositor,
// xdg_wm_base/xdg_surface/xdg_toplevel, wl_seat (keyboard +
// pointer), wl_shm and wl_output (scale 2) to drive the real
// client through: registry bind, toplevel configure/ack,
// title/app_id, shm buffer commit (pixels verified), keyboard
// keymap + key, pointer enter/button/wheel, then 'q' to quit.
//
// Usage: test_wayland_compositor SOCKET_NAME
// (XDG_RUNTIME_DIR must point at a private dir; the client is
// started by run_desktop.sh with WAYLAND_DISPLAY=SOCKET_NAME.)
// Exit 0 + WAYLAND COMPOSITOR OK when every check passed.
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <string>

#include <wayland-server.h>
#include <xkbcommon/xkbcommon.h>

#include "xdg-shell-server-protocol.h"

namespace {

int failures = 0;
void check(bool ok, const char *name) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    fflush(stdout);
    if (!ok) failures++;
}

struct Server {
    wl_display *display = nullptr;
    wl_resource *surface = nullptr;
    wl_resource *xdg_surf = nullptr;
    wl_resource *toplevel = nullptr;
    wl_resource *keyboard = nullptr;
    wl_resource *pointer = nullptr;
    wl_resource *seat = nullptr;
    bool got_title = false;
    bool got_app_id = false;
    bool got_ack = false;
    bool sent_configure = false;
    bool sent_input = false;
    int buffers_committed = 0;
    uint32_t serial = 1;
};

Server g;

// ---- wl_surface / wl_compositor ------------------------------
void surface_destroy(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
void surface_attach(wl_client *, wl_resource *res,
                    wl_resource *buffer, int32_t, int32_t) {
    wl_resource_set_user_data(res, buffer);
}
void surface_damage(wl_client *, wl_resource *, int32_t, int32_t,
                    int32_t, int32_t) {}
void surface_frame(wl_client *client, wl_resource *, uint32_t id) {
    wl_resource *cb = wl_resource_create(client, &wl_callback_interface,
                                         1, id);
    wl_callback_send_done(cb, 0);
    wl_resource_destroy(cb);
}
void surface_set_opaque(wl_client *, wl_resource *,
                        wl_resource *) {}
void surface_set_input(wl_client *, wl_resource *, wl_resource *) {}
void surface_commit(wl_client *, wl_resource *res) {
    wl_resource *buffer = (wl_resource *)wl_resource_get_user_data(res);
    if (!buffer) {
        // Initial commit: answer with configure.
        if (g.toplevel && !g.sent_configure) {
            g.sent_configure = true;
            wl_array states;
            wl_array_init(&states);
            xdg_toplevel_send_configure(g.toplevel, 0, 0, &states);
            wl_array_release(&states);
            xdg_surface_send_configure(g.xdg_surf, g.serial++);
        }
        return;
    }
    wl_shm_buffer *shm = wl_shm_buffer_get(buffer);
    check(shm != nullptr, "committed buffer is wl_shm");
    if (shm) {
        int w = wl_shm_buffer_get_width(shm);
        int h = wl_shm_buffer_get_height(shm);
        uint32_t format = wl_shm_buffer_get_format(shm);
        printf("     buffer %dx%d format=%u\n", w, h, format);
        check(w == 840 && h == 1520,
              "buffer is logical*output-scale (840x1520)");
        // Our shm fallback commits ARGB8888; the Vulkan
        // loader WSI swapchain commits XRGB8888. Both are
        // the same byte layout for an opaque scene.
        check(format == WL_SHM_FORMAT_ARGB8888 ||
                  format == WL_SHM_FORMAT_XRGB8888,
              "buffer format ARGB/XRGB8888");
        wl_shm_buffer_begin_access(shm);
        unsigned char *px =
            (unsigned char *)wl_shm_buffer_get_data(shm);
        int stride = wl_shm_buffer_get_stride(shm);
        // Corner = app-bar primary #6C63FF, ARGB8888 LE bytes.
        check(px[0] == 255 && px[1] == 99 && px[2] == 108 &&
                  px[3] == 255,
              "buffer corner pixel is app-bar primary");
        int distinct = 0;
        bool seen[256] = {false};
        for (int y = 0; y < h; y += 16)
            for (int x = 0; x < w; x += 16) {
                unsigned char *p = px + y * stride + x * 4;
                int key = (p[0] ^ p[1] ^ p[2]) & 255;
                if (!seen[key]) {
                    seen[key] = true;
                    distinct++;
                }
            }
        printf("     sampled colour buckets=%d\n", distinct);
        check(distinct > 20, "buffer holds a rich scene");
        wl_shm_buffer_end_access(shm);
    }
    g.buffers_committed++;
    wl_buffer_send_release(buffer);
    wl_resource_set_user_data(res, nullptr);
    if (!g.sent_input) {
        g.sent_input = true;
        // Keyboard enter + pointer enter/button/wheel + 'q'.
        wl_array keys;
        wl_array_init(&keys);
        if (g.keyboard)
            wl_keyboard_send_enter(g.keyboard, g.serial++, res,
                                   &keys);
        wl_array_release(&keys);
        if (g.pointer) {
            wl_pointer_send_enter(g.pointer, g.serial++, res,
                                  wl_fixed_from_int(100),
                                  wl_fixed_from_int(100));
            wl_pointer_send_button(
                g.pointer, g.serial++, 0, 0x110,
                WL_POINTER_BUTTON_STATE_PRESSED);
            wl_pointer_send_button(
                g.pointer, g.serial++, 0, 0x110,
                WL_POINTER_BUTTON_STATE_RELEASED);
            wl_pointer_send_axis(g.pointer, 0,
                                 WL_POINTER_AXIS_VERTICAL_SCROLL,
                                 wl_fixed_from_int(10));
        }
        if (g.keyboard) {
            // evdev KEY_Q = 16; client adds 8 for xkb.
            wl_keyboard_send_key(g.keyboard, g.serial++, 0, 16,
                                 WL_KEYBOARD_KEY_STATE_PRESSED);
            wl_keyboard_send_key(g.keyboard, g.serial++, 0, 16,
                                 WL_KEYBOARD_KEY_STATE_RELEASED);
        }
        wl_display_flush_clients(g.display);
    }
}
void surface_set_buffer_transform(wl_client *, wl_resource *,
                                  int32_t) {}
void surface_set_buffer_scale(wl_client *, wl_resource *,
                              int32_t scale) {
    printf("     client set buffer scale %d\n", scale);
    check(scale == 2, "client applied output scale as buffer scale");
}
void surface_damage_buffer(wl_client *, wl_resource *, int32_t,
                           int32_t, int32_t, int32_t) {}
void surface_offset(wl_client *, wl_resource *, int32_t, int32_t) {}
const struct wl_surface_interface kSurfaceImpl = {
    surface_destroy, surface_attach, surface_damage, surface_frame,
    surface_set_opaque, surface_set_input, surface_commit,
    surface_set_buffer_transform, surface_set_buffer_scale,
    surface_damage_buffer, surface_offset};

void compositor_create_surface(wl_client *client, wl_resource *,
                               uint32_t id) {
    g.surface = wl_resource_create(client, &wl_surface_interface, 4,
                                   id);
    wl_resource_set_implementation(g.surface, &kSurfaceImpl, nullptr,
                                   nullptr);
}
void compositor_create_region(wl_client *client, wl_resource *,
                              uint32_t id) {
    wl_resource *region =
        wl_resource_create(client, &wl_region_interface, 1, id);
    static const struct wl_region_interface impl = {
        [](wl_client *, wl_resource *r) { wl_resource_destroy(r); },
        [](wl_client *, wl_resource *, int32_t, int32_t, int32_t,
           int32_t) {},
        [](wl_client *, wl_resource *, int32_t, int32_t, int32_t,
           int32_t) {}};
    wl_resource_set_implementation(region, &impl, nullptr, nullptr);
}
const struct wl_compositor_interface kCompositorImpl = {
    compositor_create_surface, compositor_create_region};
void bind_compositor(wl_client *client, void *, uint32_t version,
                     uint32_t id) {
    wl_resource *res = wl_resource_create(
        client, &wl_compositor_interface, (int)version, id);
    wl_resource_set_implementation(res, &kCompositorImpl, nullptr,
                                   nullptr);
}

// ---- xdg-shell ------------------------------------------------
void wm_base_destroy(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
void wm_base_create_positioner(wl_client *client, wl_resource *,
                               uint32_t id) {
    wl_resource *res =
        wl_resource_create(client, &xdg_positioner_interface, 1, id);
    static const struct xdg_positioner_interface impl = {
        [](wl_client *, wl_resource *r) { wl_resource_destroy(r); },
        [](wl_client *, wl_resource *, int32_t, int32_t) {},
        [](wl_client *, wl_resource *, int32_t, int32_t, int32_t,
           int32_t) {}};
    wl_resource_set_implementation(res, &impl, nullptr, nullptr);
}
void xdg_surface_destroy(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
void toplevel_destroy(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
void toplevel_set_parent(wl_client *, wl_resource *,
                         wl_resource *) {}
void toplevel_set_title(wl_client *, wl_resource *,
                        const char *title) {
    printf("     title=%s\n", title);
    g.got_title = title && strstr(title, "PhageUI") != nullptr;
}
void toplevel_set_app_id(wl_client *, wl_resource *,
                         const char *app_id) {
    printf("     app_id=%s\n", app_id);
    g.got_app_id = app_id && strlen(app_id) > 0;
}
void toplevel_noop_seat(wl_client *, wl_resource *, wl_resource *,
                        uint32_t, int32_t, int32_t) {}
void toplevel_move(wl_client *, wl_resource *, wl_resource *,
                   uint32_t) {}
void toplevel_resize(wl_client *, wl_resource *, wl_resource *,
                     uint32_t, uint32_t) {}
void toplevel_size(wl_client *, wl_resource *, int32_t, int32_t) {}
void toplevel_plain(wl_client *, wl_resource *) {}
void toplevel_fullscreen(wl_client *, wl_resource *,
                         wl_resource *) {}
const struct xdg_toplevel_interface kToplevelImpl = {
    toplevel_destroy, toplevel_set_parent, toplevel_set_title,
    toplevel_set_app_id, toplevel_noop_seat, toplevel_move,
    toplevel_resize, toplevel_size, toplevel_size, toplevel_plain,
    toplevel_plain, toplevel_fullscreen, toplevel_plain,
    toplevel_plain};
void xdg_surface_get_toplevel(wl_client *client, wl_resource *,
                              uint32_t id) {
    g.toplevel =
        wl_resource_create(client, &xdg_toplevel_interface, 1, id);
    wl_resource_set_implementation(g.toplevel, &kToplevelImpl,
                                   nullptr, nullptr);
}
void xdg_surface_get_popup(wl_client *client, wl_resource *,
                           uint32_t id, wl_resource *,
                           wl_resource *) {
    wl_resource *res =
        wl_resource_create(client, &xdg_popup_interface, 1, id);
    static const struct xdg_popup_interface impl = {
        [](wl_client *, wl_resource *r) { wl_resource_destroy(r); },
        [](wl_client *, wl_resource *, wl_resource *, uint32_t) {}};
    wl_resource_set_implementation(res, &impl, nullptr, nullptr);
}
void xdg_surface_geometry(wl_client *, wl_resource *, int32_t,
                          int32_t, int32_t, int32_t) {}
void xdg_surface_ack(wl_client *, wl_resource *, uint32_t) {
    g.got_ack = true;
}
const struct xdg_surface_interface kXdgSurfaceImpl = {
    xdg_surface_destroy, xdg_surface_get_toplevel,
    xdg_surface_get_popup, xdg_surface_geometry, xdg_surface_ack};
void wm_base_get_xdg_surface(wl_client *client, wl_resource *,
                             uint32_t id, wl_resource *) {
    g.xdg_surf =
        wl_resource_create(client, &xdg_surface_interface, 1, id);
    wl_resource_set_implementation(g.xdg_surf, &kXdgSurfaceImpl,
                                   nullptr, nullptr);
}
void wm_base_pong(wl_client *, wl_resource *, uint32_t) {}
const struct xdg_wm_base_interface kWmBaseImpl = {
    wm_base_destroy, wm_base_create_positioner,
    wm_base_get_xdg_surface, wm_base_pong};
void bind_wm_base(wl_client *client, void *, uint32_t version,
                  uint32_t id) {
    wl_resource *res = wl_resource_create(
        client, &xdg_wm_base_interface, (int)version, id);
    wl_resource_set_implementation(res, &kWmBaseImpl, nullptr,
                                   nullptr);
}

// ---- seat -----------------------------------------------------
void send_keymap(wl_resource *keyboard) {
    xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    xkb_rule_names names = {};
    names.rules = "evdev";
    names.model = "pc105";
    names.layout = "us";
    xkb_keymap *keymap = xkb_keymap_new_from_names(
        ctx, &names, XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!keymap) {
        check(false, "server keymap compiles");
        return;
    }
    char *str = xkb_keymap_get_as_string(
        keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t size = strlen(str) + 1;
    int fd = memfd_create("fusion-keymap", MFD_CLOEXEC);
    if (fd >= 0) {
        if (ftruncate(fd, (off_t)size) == 0) {
            void *map = mmap(nullptr, size, PROT_READ | PROT_WRITE,
                             MAP_SHARED, fd, 0);
            if (map != MAP_FAILED) {
                memcpy(map, str, size);
                munmap(map, size);
                wl_keyboard_send_keymap(
                    keyboard, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                    (uint32_t)size);
            }
        }
        close(fd);
    }
    free(str);
    xkb_keymap_unref(keymap);
    xkb_context_unref(ctx);
}
void keyboard_release(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
const struct wl_keyboard_interface kKeyboardImpl = {keyboard_release};
void pointer_set_cursor(wl_client *, wl_resource *, uint32_t,
                        wl_resource *, int32_t, int32_t) {}
void pointer_release(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
const struct wl_pointer_interface kPointerImpl = {pointer_set_cursor,
                                                   pointer_release};
void seat_get_pointer(wl_client *client, wl_resource *, uint32_t id) {
    g.pointer =
        wl_resource_create(client, &wl_pointer_interface, 5, id);
    wl_resource_set_implementation(g.pointer, &kPointerImpl, nullptr,
                                   nullptr);
}
void seat_get_keyboard(wl_client *client, wl_resource *,
                       uint32_t id) {
    g.keyboard =
        wl_resource_create(client, &wl_keyboard_interface, 5, id);
    wl_resource_set_implementation(g.keyboard, &kKeyboardImpl,
                                   nullptr, nullptr);
    send_keymap(g.keyboard);
}
void seat_get_touch(wl_client *client, wl_resource *, uint32_t id) {
    wl_resource *res =
        wl_resource_create(client, &wl_touch_interface, 1, id);
    static const struct wl_touch_interface impl = {
        [](wl_client *, wl_resource *r) { wl_resource_destroy(r); }};
    wl_resource_set_implementation(res, &impl, nullptr, nullptr);
}
void seat_release(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
const struct wl_seat_interface kSeatImpl = {seat_get_pointer,
                                             seat_get_keyboard,
                                             seat_get_touch,
                                             seat_release};
void bind_seat(wl_client *client, void *, uint32_t version,
               uint32_t id) {
    g.seat = wl_resource_create(client, &wl_seat_interface,
                                (int)version, id);
    wl_resource_set_implementation(g.seat, &kSeatImpl, nullptr,
                                   nullptr);
    wl_seat_send_capabilities(
        g.seat, WL_SEAT_CAPABILITY_KEYBOARD |
                    WL_SEAT_CAPABILITY_POINTER);
    if (version >= 2) wl_seat_send_name(g.seat, "fusion-test-seat");
}

// ---- output ---------------------------------------------------
void output_release(wl_client *, wl_resource *res) {
    wl_resource_destroy(res);
}
const struct wl_output_interface kOutputImpl = {output_release};
void bind_output(wl_client *client, void *, uint32_t version,
                 uint32_t id) {
    wl_resource *res = wl_resource_create(client, &wl_output_interface,
                                          (int)version, id);
    wl_resource_set_implementation(res, &kOutputImpl, nullptr,
                                   nullptr);
    wl_output_send_geometry(res, 0, 0, 270, 480, 0, "PhageUI",
                            "Test Output", 0);
    wl_output_send_mode(res, WL_OUTPUT_MODE_CURRENT, 840, 1520,
                        60000);
    if (version >= 2) {
        wl_output_send_scale(res, 2);
        wl_output_send_done(res);
    }
}

} // namespace

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("usage: test_wayland_compositor SOCKET_NAME\n");
        return 2;
    }
    g.display = wl_display_create();
    if (!g.display) {
        printf("FAIL wl_display_create\n");
        return 1;
    }
    wl_display_init_shm(g.display);
    wl_global_create(g.display, &wl_compositor_interface, 4, nullptr,
                     bind_compositor);
    wl_global_create(g.display, &xdg_wm_base_interface, 1, nullptr,
                     bind_wm_base);
    wl_global_create(g.display, &wl_seat_interface, 5, nullptr,
                     bind_seat);
    wl_global_create(g.display, &wl_output_interface, 2, nullptr,
                     bind_output);
    if (wl_display_add_socket(g.display, argv[1]) != 0) {
        printf("FAIL wl_display_add_socket %s\n", argv[1]);
        return 1;
    }
    printf("compositor ready on %s\n", argv[1]);
    fflush(stdout);
    // Run until the client disconnects after input, or timeout.
    wl_event_loop *loop = wl_display_get_event_loop(g.display);
    for (int i = 0; i < 300; i++) { // 30 s ceiling
        wl_event_loop_dispatch(loop, 100);
        wl_display_flush_clients(g.display);
        if (g.sent_input && g.buffers_committed > 0) {
            // Client should quit on 'q'; give it a moment, then
            // check whether it disconnected (surface gone is
            // hard to observe; the script checks client exit).
            static int grace = 0;
            if (++grace > 30) break;
        }
    }
    check(g.got_title, "toplevel title set");
    check(g.got_app_id, "toplevel app_id set");
    check(g.got_ack, "configure acked");
    check(g.buffers_committed > 0, "shm buffer committed");
    printf(failures ? "WAYLAND COMPOSITOR FAIL (%d)\n"
                    : "WAYLAND COMPOSITOR OK\n",
           failures);
    return failures ? 1 : 0;
}
