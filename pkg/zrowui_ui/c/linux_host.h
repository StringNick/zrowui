// What the parts of the Linux host share: host_linux.c has the window and the loop, linux_input.c the keyboard, the pointer and the clipboard,
// linux_frame.c the frame around a window where the desktop draws none, linux_desktop.c the settings of the desktop and its folders.
//
// Nothing of Wayland is linked: a program for Linux starts on a machine without it, and builds on one without its headers.
#ifndef ZROWUI_LINUX_HOST_H
#define ZROWUI_LINUX_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "wl_tables.h"

struct wl_array { size_t size, alloc; void *data; };
union wl_argument { int32_t i; uint32_t u; int32_t f; const char *s; void *o; uint32_t n; struct wl_array *a; int32_t h; };
typedef int (*zlx_dispatcher)(const void *kind, void *target, uint32_t opcode, const struct wl_message *msg, union wl_argument *args);

// Of libwayland-client.so.0
#define ZLX_WL(X) \
    X(void *, wl_display_connect, (const char *name)) \
    X(void, wl_display_disconnect, (void *d)) \
    X(int, wl_display_get_fd, (void *d)) \
    X(int, wl_display_get_error, (void *d)) \
    X(uint32_t, wl_display_get_protocol_error, (void *d, const struct wl_interface **iface, uint32_t *id)) \
    X(int, wl_display_roundtrip, (void *d)) \
    X(int, wl_display_flush, (void *d)) \
    X(int, wl_display_prepare_read, (void *d)) \
    X(int, wl_display_read_events, (void *d)) \
    X(void, wl_display_cancel_read, (void *d)) \
    X(int, wl_display_dispatch, (void *d)) \
    X(int, wl_display_dispatch_pending, (void *d)) \
    X(void, wl_proxy_marshal, (void *p, uint32_t opcode, ...)) \
    X(void *, wl_proxy_marshal_constructor, (void *p, uint32_t opcode, const struct wl_interface *iface, ...)) \
    X(void *, wl_proxy_marshal_constructor_versioned, (void *p, uint32_t opcode, const struct wl_interface *iface, uint32_t version, ...)) \
    X(int, wl_proxy_add_dispatcher, (void *p, zlx_dispatcher fn, const void *kind, void *data)) \
    X(uint32_t, wl_proxy_get_version, (void *p)) \
    X(void, wl_proxy_destroy, (void *p))

#define ZLX_FIELD(ret, name, args) ret (*name) args;
typedef struct zlx_wl_fns { ZLX_WL(ZLX_FIELD) } zlx_wl_fns;
extern zlx_wl_fns zlx_wl;
#define WL(name) zlx_wl.name
#define REQ(p, ...) WL(wl_proxy_marshal)((p), __VA_ARGS__)
#define NEW(p, op, iface, ...) WL(wl_proxy_marshal_constructor)((p), (op), &zlx_##iface, __VA_ARGS__)

// Fills a table of functions from a library, `false` when one is missing.
typedef struct zlx_symbol { const char *name; void **at; } zlx_symbol;
bool zlx_load(const char *library, const zlx_symbol *symbols, size_t n);

typedef struct zlx_state {
    void *display, *registry, *compositor, *subcompositor, *shm, *seat, *wm, *viewporter, *fractions, *decorations, *cursor_shapes, *texts, *data_devices;
    void *surface, *viewport, *fraction, *xdg_surface, *toplevel, *decoration;
    uint64_t queue;             // zui_macos_host_*: events of input for the app
    uint32_t w, h;              // of the content, in points
    float scale;
    bool configured, mapped, own_frame, maximized, fullscreen, tiled, active;
    uint32_t bg;                // 0xBBGGRR
    uint32_t serial;            // of the last press, for what the compositor lets only a person do
    void *pointer_on;           // the surface under the pointer
    uint32_t pointer_serial;
} zlx_state;
extern zlx_state zlx;

uint64_t zlx_now(void);
void zlx_wake(void);
void zlx_listen(void *proxy, zlx_dispatcher fn);
void zlx_drop(void **proxy, int32_t destroy_opcode);  // -1: it has no request for it
int zlx_memory(size_t size, void **map);              // a file in memory that a compositor can map
void zlx_ask_close(void);

// ---- linux_frame.c ----
enum { ZLX_BAR = 36, ZLX_MARGIN = 14 };
enum { ZLX_HIT_NONE = 0, ZLX_HIT_MOVE = 16, ZLX_HIT_MIN = 17, ZLX_HIT_MAX = 18, ZLX_HIT_CLOSE = 19 };  // 1..10 are the edges of xdg_toplevel.resize
uint32_t zlx_frame_bar(void);                         // points the bar takes now
void zlx_frame_put(void);                             // after a change of the size, the scale or the state; shown with the next commit
void zlx_frame_colour(uint32_t bg);
uint32_t zlx_frame_hit(void *surface, float x, float y);
void zlx_frame_hover(uint32_t hit);
void zlx_frame_close(void);

// ---- linux_input.c ----
void zlx_input_seat(uint32_t capabilities);
void zlx_input_ready(void);                           // all globals are known
void zlx_input_cursor(int kind);
void zlx_input_editor(bool on, bool secure, bool multiline, const float *caret);
uint32_t zlx_input_timers(uint64_t now);              // runs what is due; ms until the next
int zlx_input_fds(int *fds, int cap);                 // pipes a paste is read from
void zlx_input_readable(int fd);
int32_t zlx_input_copy(const char *text, size_t len);
int32_t zlx_input_paste(uint64_t id);
void zlx_input_close(void);

// ---- linux_desktop.c ----
typedef struct zlx_look { bool dark, contrast, still; float text; } zlx_look;
void zlx_desktop_start(void);
bool zlx_desktop_wait(uint32_t ms);                   // for the first answer
zlx_look zlx_desktop_look(void);
int32_t zlx_desktop_ask(uint64_t id, const char *json, size_t len);
int32_t zlx_desktop_info(uint32_t what, char *out, size_t cap);

#endif
