// A hand for a window on a compositor of wlroots: a mouse, a touchpad, a keyboard (us and ru) and an input method that stay while commands are read from stdin.
//   move X Y W H | down N | up N | wheel STEPS | pad DY | lift | preedit TEXT | commit TEXT | sleep MS
//   press CODE | release CODE | mods MASK LAYOUT   (codes of linux/input-event-codes.h; mask 1 Shift, 4 Control, 8 Alt)
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

extern const struct wl_interface pointer_interface, method_interface, keyboard_interface;
#define M(n, s, t) { n, s, t }
static const struct wl_interface *none[8], *make_pointer[] = { &wl_seat_interface, &pointer_interface }, *make_keyboard[] = { &wl_seat_interface, &keyboard_interface }, *make_method[] = { &wl_seat_interface, &method_interface };
static const struct wl_message pointer_requests[] = {
    M("motion", "uff", none), M("motion_absolute", "uuuuu", none), M("button", "uuu", none), M("axis", "uuf", none), M("frame", "", none),
    M("axis_source", "u", none), M("axis_stop", "uu", none), M("axis_discrete", "uufi", none), M("destroy", "", none),
};
const struct wl_interface pointer_interface = { "zwlr_virtual_pointer_v1", 1, 9, pointer_requests, 0, NULL };
static const struct wl_message pointers_requests[] = { M("create_virtual_pointer", "?on", make_pointer), M("destroy", "", none) };
static const struct wl_interface pointers_interface = { "zwlr_virtual_pointer_manager_v1", 1, 2, pointers_requests, 0, NULL };
static const struct wl_message method_requests[] = { M("commit_string", "s", none), M("set_preedit_string", "sii", none), M("delete_surrounding_text", "uu", none), M("commit", "u", none) };
static const struct wl_message method_events[] = {
    M("activate", "", none), M("deactivate", "", none), M("surrounding_text", "suu", none), M("text_change_cause", "u", none), M("content_type", "uu", none), M("done", "", none), M("unavailable", "", none),
};
const struct wl_interface method_interface = { "zwp_input_method_v2", 1, 4, method_requests, 7, method_events };
static const struct wl_message methods_requests[] = { M("get_input_method", "on", make_method), M("destroy", "", none) };
static const struct wl_interface methods_interface = { "zwp_input_method_manager_v2", 1, 2, methods_requests, 0, NULL };

static const struct wl_message keyboard_requests[] = { M("keymap", "uhu", none), M("key", "uuu", none), M("modifiers", "uuuu", none), M("destroy", "", none) };
const struct wl_interface keyboard_interface = { "zwp_virtual_keyboard_v1", 1, 4, keyboard_requests, 0, NULL };
static const struct wl_message keyboards_requests[] = { M("create_virtual_keyboard", "on", make_keyboard) };
static const struct wl_interface keyboards_interface = { "zwp_virtual_keyboard_manager_v1", 1, 1, keyboards_requests, 0, NULL };

static struct wl_proxy *seat, *pointers, *methods, *keyboards, *mouse, *pad, *method, *keys;
static uint32_t done, active;

static void global(void *d, struct wl_registry *r, uint32_t name, const char *what, uint32_t v) {
    (void)d; (void)v;
    if (!strcmp(what, "wl_seat")) seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
    if (!strcmp(what, pointers_interface.name)) pointers = wl_registry_bind(r, name, &pointers_interface, 1);
    if (!strcmp(what, keyboards_interface.name)) keyboards = wl_registry_bind(r, name, &keyboards_interface, 1);
    if (!strcmp(what, methods_interface.name)) methods = wl_registry_bind(r, name, &methods_interface, 1);
}
static void gone(void *d, struct wl_registry *r, uint32_t name) { (void)d; (void)r; (void)name; }
static const struct wl_registry_listener registry = { global, gone };

static int on_method(const void *k, void *p, uint32_t op, const struct wl_message *m, union wl_argument *a) {
    (void)k; (void)p; (void)m; (void)a;
    if (op == 0u) active = 1;
    if (op == 1u) active = 0;
    if (op == 5u) { done++; printf("input method %s\n", active ? "on" : "off"); fflush(stdout); }
    return 0;
}

static uint32_t now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000); }

static void plug_keyboard(void) {
    struct xkb_context *x = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    struct xkb_rule_names names = { .layout = "us,ru" };
    char *map = xkb_keymap_get_as_string(xkb_keymap_new_from_names(x, &names, XKB_KEYMAP_COMPILE_NO_FLAGS), XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t n = strlen(map) + 1u;
    int fd = memfd_create("keymap", MFD_CLOEXEC);
    if (fd < 0 || write(fd, map, n) != (ssize_t)n) { perror("hand: keymap"); exit(1); }
    keys = wl_proxy_marshal_constructor(keyboards, 0, &keyboard_interface, seat, NULL);
    wl_proxy_marshal(keys, 0, 1, fd, (uint32_t)n);
}

int main(void) {
    struct wl_display *d = wl_display_connect(NULL);
    if (!d) return 1;
    struct wl_registry *r = wl_display_get_registry(d);
    wl_registry_add_listener(r, &registry, NULL);
    wl_display_roundtrip(d);
    if (!seat || !pointers) { fprintf(stderr, "hand: the compositor has no virtual pointer\n"); return 1; }
    mouse = wl_proxy_marshal_constructor(pointers, 0, &pointer_interface, seat, NULL);
    pad = wl_proxy_marshal_constructor(pointers, 0, &pointer_interface, seat, NULL);
    if (methods) wl_proxy_add_dispatcher(method = wl_proxy_marshal_constructor(methods, 0, &method_interface, seat, NULL), on_method, NULL, NULL);
    if (keyboards) plug_keyboard();
    char line[512], word[32];
    while (wl_display_roundtrip(d) >= 0 && fgets(line, sizeof line, stdin)) {
        int a = 0, b = 0, c = 0, e = 0, n = 0;
        line[strcspn(line, "\n")] = 0;
        if (sscanf(line, "%31s%n", word, &n) != 1) continue;
        const char *rest = line[n] ? line + n + 1 : "";
        sscanf(rest, "%d %d %d %d", &a, &b, &c, &e);
        wl_display_roundtrip(d);
        if (!strcmp(word, "move")) wl_proxy_marshal(mouse, 1, now(), a, b, c, e);
        else if (!strcmp(word, "down") || !strcmp(word, "up")) wl_proxy_marshal(mouse, 2, now(), 0x110 + a, *word == 'd');
        else if (!strcmp(word, "wheel")) { wl_proxy_marshal(mouse, 5, 0); wl_proxy_marshal(mouse, 7, now(), 0, wl_fixed_from_int(a * 15), a); }
        else if (!strcmp(word, "pad")) { wl_proxy_marshal(pad, 5, 1); wl_proxy_marshal(pad, 3, now(), 0, wl_fixed_from_int(a)); }
        else if (!strcmp(word, "lift")) { wl_proxy_marshal(pad, 5, 1); wl_proxy_marshal(pad, 6, now(), 0); }
        else if (keys && (!strcmp(word, "press") || !strcmp(word, "release"))) wl_proxy_marshal(keys, 1, now(), a, *word == 'p');
        else if (keys && !strcmp(word, "mods")) wl_proxy_marshal(keys, 2, a, 0, 0, b);
        else if (!strcmp(word, "preedit") && method) { wl_proxy_marshal(method, 1, rest, (int)strlen(rest), (int)strlen(rest)); wl_proxy_marshal(method, 3, done); }
        else if (!strcmp(word, "commit") && method) { wl_proxy_marshal(method, 0, rest); wl_proxy_marshal(method, 3, done); }
        else if (!strcmp(word, "sleep")) usleep((unsigned)a * 1000u);
        else { fprintf(stderr, "hand: what is '%s'?\n", line); continue; }
        if (!strcmp(word, "pad") || !strcmp(word, "lift")) wl_proxy_marshal(pad, 4);
        else if (!strcmp(word, "move") || !strcmp(word, "down") || !strcmp(word, "up") || !strcmp(word, "wheel")) wl_proxy_marshal(mouse, 4);
        wl_display_flush(d);
    }
    wl_display_roundtrip(d);
    return 0;
}
