// The host contract (pkg/host/c/zh.h) on Linux: one window of Wayland, its loop, and the event queue of ui_host_shim.c. The rest is in linux_*.c.
#if defined(__linux__) && !defined(__ANDROID__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#define ZLX_TABLES
#include "linux_host.h"
#include "ui_host_shim.h"
#include "zh.h"

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

// The first slots of `zw_host`, which ui_host_shim.c fills in: what is called here.
typedef struct window_calls {
    void *user;
    void *on_frame, *on_resize;
    void (*on_close)(void *user);
} window_calls;

enum { MAX_OUTPUTS = 8, MIN_W = 200, MIN_H = 120 };
typedef struct output { void *proxy; uint32_t name; int32_t scale, mhz; bool here; } output;

zlx_wl_fns zlx_wl;
zlx_state zlx;
static output g_outputs[MAX_OUTPUTS];
static int g_wake = -1;
static volatile sig_atomic_t g_signal;
static struct sigaction g_old_int, g_old_term;
static void *g_frame_done;       // asked for, not answered
static bool g_frames;
static float g_said_scale;       // by the compositor, 0 when it said nothing
static uint32_t g_want_w, g_want_h, g_float_w, g_float_h;
static bool g_new_max, g_new_full, g_new_tiled, g_new_active;

uint64_t zlx_now(void) { return zh_now_ns(); }

void zlx_wake(void) {
    uint64_t one = 1;
    if (g_wake >= 0) { ssize_t n = write(g_wake, &one, sizeof one); (void)n; }
}

bool zlx_load(const char *library, const zlx_symbol *symbols, size_t n) {
    void *lib = dlopen(library, RTLD_LAZY | RTLD_LOCAL);
    if (!lib) return false;
    for (size_t i = 0; i < n; i++) if (!(*symbols[i].at = dlsym(lib, symbols[i].name))) return false;
    return true;
}

void zlx_listen(void *proxy, zlx_dispatcher fn) { if (proxy) WL(wl_proxy_add_dispatcher)(proxy, fn, NULL, NULL); }

void zlx_drop(void **proxy, int32_t destroy_opcode) {
    if (!*proxy) return;
    if (destroy_opcode >= 0) REQ(*proxy, (uint32_t)destroy_opcode);
    WL(wl_proxy_destroy)(*proxy);
    *proxy = NULL;
}

int zlx_memory(size_t size, void **map) {
    int fd = memfd_create("zrowui", MFD_CLOEXEC);
    if (fd < 0) return -1;
    *map = ftruncate(fd, (off_t)size) == 0 ? mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    if (*map == MAP_FAILED) { close(fd); return -1; }
    return fd;
}

// ---- Size and scale ----

static float output_scale(void) {
    int32_t most = 0;
    for (int i = 0; i < MAX_OUTPUTS; i++) if (g_outputs[i].proxy && g_outputs[i].here && g_outputs[i].scale > most) most = g_outputs[i].scale;
    // Before the window is on a display the first one is as good a guess as any.
    for (int i = 0; i < MAX_OUTPUTS && !most; i++) if (g_outputs[i].proxy) most = g_outputs[i].scale;
    return most > 0 ? (float)most : 1.0f;
}

static float frame_ms(void) {
    int32_t mhz = 0;
    for (int i = 0; i < MAX_OUTPUTS; i++) if (g_outputs[i].proxy && g_outputs[i].here && g_outputs[i].mhz > mhz) mhz = g_outputs[i].mhz;
    return mhz > 0 ? 1.0e6f / (float)mhz : 1000.0f / 60.0f;
}

static uint32_t pixels(uint32_t points) { return (uint32_t)(floorf((float)points * zlx.scale + 0.5f)); }

static void put_screen(void) {
    zlx_look look = zlx_desktop_look();
    zh_screen_info s = { .w_px = pixels(zlx.w), .h_px = pixels(zlx.h), .scale = zlx.scale, .text_scale = look.text };
    if (look.dark) s.flags |= ZH_SCREEN_DARK;
    if (look.still) s.flags |= ZH_SCREEN_REDUCED_MOTION;
    if (look.contrast) s.flags |= ZH_SCREEN_CONTRAST;
    zh_put_screen(&s);
}

static void commit(void) { if (zlx.mapped) REQ(zlx.surface, wl_surface_commit); }

// Tells the compositor of the size; the app draws a frame of it, and with that frame all of this is shown at once.
static void put_size(void) {
    uint32_t bar = zlx_frame_bar();
    REQ(zlx.xdg_surface, xdg_surface_set_window_geometry, 0, -(int32_t)bar, (int32_t)zlx.w, (int32_t)(zlx.h + bar));
    if (zlx.viewport) REQ(zlx.viewport, wp_viewport_set_destination, (int32_t)zlx.w, (int32_t)zlx.h);
    else if (WL(wl_proxy_get_version)(zlx.surface) >= 3) REQ(zlx.surface, wl_surface_set_buffer_scale, (int32_t)zlx.scale);
    zlx_frame_put();
    put_screen();
}

static void rescale(void) {
    float s = g_said_scale > 0.0f ? g_said_scale : output_scale();
    // Without a viewport a pixel of a buffer is a whole part of a point.
    if (!zlx.viewport) s = ceilf(s);
    if (s < 0.5f || s > 8.0f || s == zlx.scale) return;
    zlx.scale = s;
    if (zlx.configured) put_size();
}

// ---- What the compositor says ----

static int on_output(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)m;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        output *o = &g_outputs[i];
        if (o->proxy != target) continue;
        if (op == wl_output_EV_mode && (a[0].u & 1u)) o->mhz = a[3].i;
        if (op == wl_output_EV_scale) o->scale = a[0].i;
        if (op == wl_output_EV_done) rescale();
    }
    return 0;
}

static int on_wm(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)m;
    if (op == xdg_wm_base_EV_ping) REQ(target, xdg_wm_base_pong, a[0].u);
    return 0;
}

static int on_seat(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    if (op == wl_seat_EV_capabilities) zlx_input_seat(a[0].u);
    return 0;
}

static int on_nothing(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)op; (void)m; (void)a;
    return 0;
}

static void *take(uint32_t name, const struct wl_interface *iface, uint32_t has, uint32_t know) {
    uint32_t version = has < know ? has : know;
    return WL(wl_proxy_marshal_constructor_versioned)(zlx.registry, wl_registry_bind, iface, version, name, iface->name, version, NULL);
}

static int on_registry(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    if (op == wl_registry_EV_global_remove) {
        for (int i = 0; i < MAX_OUTPUTS; i++) {
            if (!g_outputs[i].proxy || g_outputs[i].name != a[0].u) continue;
            WL(wl_proxy_destroy)(g_outputs[i].proxy);
            memset(&g_outputs[i], 0, sizeof g_outputs[i]);
        }
        return 0;
    }
    uint32_t name = a[0].u, has = a[2].u;
    const char *what = a[1].s;
    // The version is the newest one all of whose events are answered here.
    const struct { void **at; const struct wl_interface *iface; uint32_t know; zlx_dispatcher fn; } wanted[] = {
        { &zlx.compositor, &zlx_wl_compositor, 6, NULL }, { &zlx.subcompositor, &zlx_wl_subcompositor, 1, NULL }, { &zlx.shm, &zlx_wl_shm, 1, on_nothing },
        { &zlx.seat, &zlx_wl_seat, 8, on_seat }, { &zlx.wm, &zlx_xdg_wm_base, 5, on_wm }, { &zlx.viewporter, &zlx_wp_viewporter, 1, NULL },
        { &zlx.fractions, &zlx_wp_fractional_scale_manager_v1, 1, NULL }, { &zlx.decorations, &zlx_zxdg_decoration_manager_v1, 1, NULL },
        { &zlx.cursor_shapes, &zlx_wp_cursor_shape_manager_v1, 1, NULL }, { &zlx.texts, &zlx_zwp_text_input_manager_v3, 1, NULL },
        { &zlx.data_devices, &zlx_wl_data_device_manager, 3, NULL },
    };
    for (size_t i = 0; i < sizeof wanted / sizeof wanted[0]; i++) {
        if (*wanted[i].at || strcmp(what, wanted[i].iface->name)) continue;
        *wanted[i].at = take(name, wanted[i].iface, has, wanted[i].know);
        if (wanted[i].fn) zlx_listen(*wanted[i].at, wanted[i].fn);
        return 0;
    }
    if (strcmp(what, "wl_output")) return 0;
    for (int i = 0; i < MAX_OUTPUTS; i++) {
        if (g_outputs[i].proxy) continue;
        g_outputs[i] = (output){ .proxy = take(name, &zlx_wl_output, has, 4), .name = name, .scale = 1 };
        zlx_listen(g_outputs[i].proxy, on_output);
        break;
    }
    return 0;
}

static int on_surface(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    if (op == wl_surface_EV_preferred_buffer_scale) {
        if (!zlx.fraction) g_said_scale = (float)a[0].i;
    } else if (op == wl_surface_EV_enter || op == wl_surface_EV_leave) {
        for (int i = 0; i < MAX_OUTPUTS; i++) if (g_outputs[i].proxy && g_outputs[i].proxy == a[0].o) g_outputs[i].here = op == wl_surface_EV_enter;
    } else return 0;
    rescale();
    return 0;
}

static int on_fraction(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    if (op == wp_fractional_scale_v1_EV_preferred_scale) { g_said_scale = (float)a[0].u / 120.0f; rescale(); }
    return 0;
}

static int on_decoration(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    if (op == zxdg_toplevel_decoration_v1_EV_configure) zlx.own_frame = a[0].u != 2u;  // 2: the desktop draws it
    return 0;
}

void zlx_ask_close(void) {
    window_calls *c = (window_calls *)(uintptr_t)zui_macos_host_ptr(zlx.queue);
    if (c) c->on_close(c->user);
}

static int on_toplevel(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    enum { MAXIMIZED = 1, FULLSCREEN = 2, ACTIVATED = 4, TILED_LEFT = 5, TILED_BOTTOM = 8 };
    (void)kind; (void)target; (void)m;
    if (op == xdg_toplevel_EV_close) zlx_ask_close();
    if (op != xdg_toplevel_EV_configure) return 0;
    g_want_w = a[0].i > 0 ? (uint32_t)a[0].i : 0u;
    g_want_h = a[1].i > 0 ? (uint32_t)a[1].i : 0u;
    g_new_max = g_new_full = g_new_tiled = g_new_active = false;
    const uint32_t *states = a[2].a->data;
    for (size_t i = 0; i < a[2].a->size / sizeof *states; i++) {
        if (states[i] == MAXIMIZED) g_new_max = true;
        if (states[i] == FULLSCREEN) g_new_full = true;
        if (states[i] == ACTIVATED) g_new_active = true;
        if (states[i] >= TILED_LEFT && states[i] <= TILED_BOTTOM) g_new_tiled = true;
    }
    return 0;
}

static int on_xdg_surface(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)m;
    if (op != xdg_surface_EV_configure) return 0;
    bool was_free = !zlx.maximized && !zlx.fullscreen && !zlx.tiled, first = !zlx.configured;
    if (zlx.active != g_new_active || first) {
        uint32_t life = g_new_active ? ZH_LIFE_ACTIVE : ZH_LIFE_INACTIVE;
        zh_push(ZH_EV_LIFE, &life, 1, NULL, 0, 0, NULL, 0);
    }
    zlx.maximized = g_new_max;
    zlx.fullscreen = g_new_full;
    zlx.tiled = g_new_tiled;
    zlx.active = g_new_active;
    bool is_free = !zlx.maximized && !zlx.fullscreen && !zlx.tiled;
    if (was_free && !is_free && !first) { g_float_w = zlx.w; g_float_h = zlx.h; }
    uint32_t bar = zlx_frame_bar(), w = zlx.w, h = zlx.h;
    if (g_want_w && g_want_h) { w = g_want_w; h = g_want_h > bar ? g_want_h - bar : 1u; }
    else if (is_free && !was_free && g_float_w) { w = g_float_w; h = g_float_h; }
    bool same = w == zlx.w && h == zlx.h;
    zlx.w = w;
    zlx.h = h;
    zlx.configured = true;
    REQ(zlx.xdg_surface, xdg_surface_ack_configure, a[0].u);
    put_size();
    // A new size is shown with the frame the app draws for it. The rest would wait for a frame that nobody needs.
    if (same) commit();
    return 0;
}

static int on_frame(const void *kind, void *target, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)kind; (void)target; (void)op; (void)m; (void)a;
    WL(wl_proxy_destroy)(g_frame_done);
    g_frame_done = NULL;
    if (g_frames) zh_push_frame(frame_ms());
    return 0;
}

// ---- The contract ----

static void on_signal(int number) { (void)number; g_signal = 1; zlx_wake(); }

// Like the system does without us: a program started with the signal ignored keeps ignoring it.
static void hear(int number, struct sigaction *old) {
    sigaction(number, NULL, old);
    if (old->sa_handler != SIG_DFL) return;
    struct sigaction mine = { .sa_handler = on_signal };
    sigaction(number, &mine, NULL);
}

static void deafen(int number, const struct sigaction *old) { if (old->sa_handler == SIG_DFL) sigaction(number, old, NULL); }

static bool load_wayland(void) {
#define ROW(ret, name, args) { #name, (void **)&zlx_wl.name },
    static const zlx_symbol rows[] = { ZLX_WL(ROW) };
#undef ROW
    return zlx_load("libwayland-client.so.0", rows, sizeof rows / sizeof rows[0]);
}

static void app_id(char *out, size_t cap) {
    char path[1024];
    ssize_t n = readlink("/proc/self/exe", path, sizeof path - 1u);
    path[n > 0 ? n : 0] = 0;
    const char *base = strrchr(path, '/');
    snprintf(out, cap, "%s", base ? base + 1 : "zrowui");
}

static void linux_close(void) {
    zlx_input_close();
    zlx_frame_close();
    if (g_frame_done) { WL(wl_proxy_destroy)(g_frame_done); g_frame_done = NULL; }
    if (zlx.display) {
        zlx_drop(&zlx.decoration, zxdg_toplevel_decoration_v1_destroy);
        zlx_drop(&zlx.toplevel, xdg_toplevel_destroy);
        zlx_drop(&zlx.xdg_surface, xdg_surface_destroy);
        zlx_drop(&zlx.fraction, wp_fractional_scale_v1_destroy);
        zlx_drop(&zlx.viewport, wp_viewport_destroy);
        zlx_drop(&zlx.surface, wl_surface_destroy);
        void **globals[] = { &zlx.registry, &zlx.compositor, &zlx.subcompositor, &zlx.shm, &zlx.seat, &zlx.wm, &zlx.viewporter, &zlx.fractions,
                             &zlx.decorations, &zlx.cursor_shapes, &zlx.texts, &zlx.data_devices };
        for (size_t i = 0; i < sizeof globals / sizeof globals[0]; i++) zlx_drop(globals[i], -1);
        for (int i = 0; i < MAX_OUTPUTS; i++) if (g_outputs[i].proxy) WL(wl_proxy_destroy)(g_outputs[i].proxy);
        WL(wl_display_flush)(zlx.display);
        WL(wl_display_disconnect)(zlx.display);
        deafen(SIGINT, &g_old_int);
        deafen(SIGTERM, &g_old_term);
    }
    if (zlx.queue) zui_macos_host_destroy(zlx.queue);
    memset(&zlx, 0, sizeof zlx);
    memset(g_outputs, 0, sizeof g_outputs);
    g_said_scale = 0.0f;
    g_frames = false;
    g_float_w = g_float_h = 0u;
}

static int32_t refuse(const char *why) {
    fprintf(stderr, "zrowui: no window can be opened: %s\n", why);
    if (zlx.display) linux_close();
    return ZH_UNAVAILABLE;
}

static int32_t linux_open(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device) {
    (void)flags; (void)gpu_device;
    if (zlx.display) return ZH_UNAVAILABLE;
    if (g_wake < 0 && (g_wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) < 0) return refuse("the system has no event file left");
    if (!load_wayland()) return refuse("libwayland-client.so.0 is missing or too old. Install the package libwayland-client0 (libwayland-client on Fedora, wayland on Arch)");
    zlx_desktop_start();
    zlx.display = WL(wl_display_connect)(NULL);
    if (!zlx.display) {
        return refuse(getenv("WAYLAND_DISPLAY") ? "the Wayland compositor does not answer"
                                                : "there is no Wayland session (WAYLAND_DISPLAY is not set). A session of X11 is not supported: log in with Wayland");
    }
    zlx.registry = NEW(zlx.display, 1u /* get_registry */, wl_registry, NULL);
    zlx_listen(zlx.registry, on_registry);
    WL(wl_display_roundtrip)(zlx.display);
    WL(wl_display_roundtrip)(zlx.display);
    if (!zlx.compositor || !zlx.wm || !zlx.shm) return refuse("the Wayland compositor has no xdg_wm_base");
    zlx.queue = zui_macos_host_create();
    zlx.surface = zlx.queue ? NEW(zlx.compositor, wl_compositor_create_surface, wl_surface, NULL) : NULL;
    if (!zlx.surface) return refuse("no memory");
    zlx_listen(zlx.surface, on_surface);
    if (zlx.viewporter) zlx.viewport = NEW(zlx.viewporter, wp_viewporter_get_viewport, wp_viewport, NULL, zlx.surface);
    if (zlx.viewport && zlx.fractions) {
        zlx.fraction = NEW(zlx.fractions, wp_fractional_scale_manager_v1_get_fractional_scale, wp_fractional_scale_v1, NULL, zlx.surface);
        zlx_listen(zlx.fraction, on_fraction);
    }
    zlx.w = w < MIN_W ? MIN_W : w;
    zlx.h = h < MIN_H ? MIN_H : h;
    zlx.bg = bg_rgb;
    zlx.scale = zlx.viewport ? output_scale() : ceilf(output_scale());
    zlx.xdg_surface = NEW(zlx.wm, xdg_wm_base_get_xdg_surface, xdg_surface, NULL, zlx.surface);
    zlx_listen(zlx.xdg_surface, on_xdg_surface);
    zlx.toplevel = NEW(zlx.xdg_surface, xdg_surface_get_toplevel, xdg_toplevel, NULL);
    zlx_listen(zlx.toplevel, on_toplevel);
    char id[256];
    app_id(id, sizeof id);
    REQ(zlx.toplevel, xdg_toplevel_set_app_id, id);
    REQ(zlx.toplevel, xdg_toplevel_set_title, title);
    REQ(zlx.toplevel, xdg_toplevel_set_min_size, MIN_W, MIN_H + ZLX_BAR);
    zlx.own_frame = true;
    if (zlx.decorations) {
        zlx.decoration = NEW(zlx.decorations, zxdg_decoration_manager_v1_get_toplevel_decoration, zxdg_toplevel_decoration_v1, NULL, zlx.toplevel);
        zlx_listen(zlx.decoration, on_decoration);
        REQ(zlx.decoration, zxdg_toplevel_decoration_v1_set_mode, 2u);
    }
    zlx_input_ready();
    // The first commit has no picture: it asks for a size.
    REQ(zlx.surface, wl_surface_commit);
    zlx_desktop_wait(120);
    while (!zlx.configured) if (WL(wl_display_dispatch)(zlx.display) < 0) return refuse("the Wayland compositor closed the connection");
    g_signal = 0;
    hear(SIGINT, &g_old_int);
    hear(SIGTERM, &g_old_term);
    zh_put_surface(zlx.surface, ZH_SURFACE_WAYLAND);
    return ZH_OK;
}

// The first frame is on the surface, which is what shows a window of Wayland.
static void linux_show(void) { zlx.mapped = zlx.surface != NULL; }

static int32_t lost(void) {
    const struct wl_interface *iface = NULL;
    uint32_t id = 0;
    int e = WL(wl_display_get_error)(zlx.display);
    if (e == EPROTO) {
        uint32_t code = WL(wl_display_get_protocol_error)(zlx.display, &iface, &id);
        fprintf(stderr, "zrowui: the Wayland compositor refused a request: %s, error %u\n", iface ? iface->name : "?", code);
    } else fprintf(stderr, "zrowui: the connection to the Wayland compositor is lost: %s\n", strerror(e));
    return ZH_STOPPED;
}

static int32_t linux_wait(uint32_t timeout_ms) {
    if (!zlx.display) return ZH_STOPPED;
    // An empty commit carries the question for the next frame, whether or not a frame was drawn just now.
    if (g_frames && !g_frame_done && zlx.mapped) {
        g_frame_done = NEW(zlx.surface, wl_surface_frame, wl_callback, NULL);
        zlx_listen(g_frame_done, on_frame);
        commit();
    }
    while (WL(wl_display_prepare_read)(zlx.display) != 0) {
        if (WL(wl_display_dispatch_pending)(zlx.display) < 0) return lost();
        timeout_ms = 0;
    }
    uint32_t due = zlx_input_timers(zlx_now());
    if (due < timeout_ms) timeout_ms = due;
    struct pollfd fds[8] = { { .fd = WL(wl_display_get_fd)(zlx.display), .events = POLLIN }, { .fd = g_wake, .events = POLLIN } };
    int pipes[6];
    int more = zlx_input_fds(pipes, 6);
    for (int i = 0; i < more; i++) fds[2 + i] = (struct pollfd){ .fd = pipes[i], .events = POLLIN };
    if (WL(wl_display_flush)(zlx.display) < 0) {
        if (errno == EAGAIN) fds[0].events |= POLLOUT;
        else if (errno != EPIPE) { WL(wl_display_cancel_read)(zlx.display); return lost(); }
    }
    int n = poll(fds, (nfds_t)(2 + more), timeout_ms > 0x7FFFFFFFu ? -1 : (int)timeout_ms);
    if (n > 0 && (fds[0].revents & (POLLIN | POLLERR | POLLHUP))) {
        if (WL(wl_display_read_events)(zlx.display) < 0) return lost();
    } else WL(wl_display_cancel_read)(zlx.display);
    if (WL(wl_display_dispatch_pending)(zlx.display) < 0) return lost();
    if (n > 0 && (fds[1].revents & POLLIN)) {
        uint64_t times;
        ssize_t got = read(g_wake, &times, sizeof times);
        (void)got;
        put_screen();  // the desktop may have become dark
    }
    for (int i = 0; i < more && n > 0; i++) if (fds[2 + i].revents) zlx_input_readable(pipes[i]);
    zlx_input_timers(zlx_now());
    return g_signal ? ZH_STOPPED : ZH_OK;
}

static int32_t linux_poll(uint32_t *u, float *f, uint64_t *ts_ns, uint8_t *chars, uint32_t *chars_len) {
    return zlx.queue ? zui_macos_host_poll(zlx.queue, u, 8, f, 4, ts_ns, chars, 16, chars_len) : ZH_EV_NONE;
}

static int32_t linux_text(uint8_t *out, size_t cap, uint32_t *len) { return zlx.queue ? zui_macos_host_event_text(zlx.queue, out, cap, len) : -1; }
static void linux_frames(int on) { g_frames = on != 0; }
static void linux_cursor(int kind) { if (zlx.display) zlx_input_cursor(kind); }
static void linux_ground(uint32_t rgb) { if (zlx.display) { zlx_frame_colour(rgb); commit(); } }
static void *linux_display(void) { return zlx.display; }

static void linux_editor(const zh_editor *e) {
    if (!zlx.queue || !e) return;
    zui_macos_host_set_text_active(zlx.queue, e->active ? 1 : 0);
    zlx_input_editor(e->active != 0, (e->traits & ZH_TRAIT_SECURE) != 0, (e->traits & ZH_TRAIT_MULTILINE) != 0, e->caret);
}

__attribute__((constructor)) static void linux_register(void) {
    static zh_system s = {
        .open = linux_open, .show = linux_show, .close = linux_close, .wait = linux_wait, .poll = linux_poll, .text = linux_text, .frames = linux_frames,
        .editor = linux_editor, .cursor = linux_cursor, .ground = linux_ground, .ask = zlx_desktop_ask, .info = zlx_desktop_info, .wake = zlx_wake,
        .display = linux_display,
    };
    s.uses = UINT64_MAX;  // nothing has to be declared
    s.caps = 1ull << 2 | 1ull << 6;  // Clipboard, OpenUrl
    zh_register(&s);
}
#endif
