// What the Linux desktop says of colors and motion (the settings portal, over libdbus), what an app asks of it, and its folders.
#if defined(__linux__) && !defined(__ANDROID__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "host_json.h"
#include "linux_host.h"
#include "zh.h"

#include <errno.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

extern char **environ;

// ---- Settings ----

// Of libdbus-1.so.3
typedef struct bus_iter { void *a[2]; uint32_t b; int c[8]; void *d[4]; } bus_iter;  // at least as large as DBusMessageIter
#define BUS(X) \
    X(int, dbus_threads_init_default, (void)) \
    X(void *, dbus_bus_get_private, (int type, void *error)) \
    X(void, dbus_connection_set_exit_on_disconnect, (void *c, uint32_t on)) \
    X(void, dbus_bus_add_match, (void *c, const char *rule, void *error)) \
    X(void, dbus_connection_flush, (void *c)) \
    X(void *, dbus_message_new_method_call, (const char *to, const char *path, const char *iface, const char *method)) \
    X(uint32_t, dbus_message_append_args, (void *m, int first, ...)) \
    X(void *, dbus_connection_send_with_reply_and_block, (void *c, void *m, int ms, void *error)) \
    X(uint32_t, dbus_connection_read_write, (void *c, int ms)) \
    X(void *, dbus_connection_pop_message, (void *c)) \
    X(void, dbus_message_unref, (void *m)) \
    X(uint32_t, dbus_message_is_signal, (void *m, const char *iface, const char *name)) \
    X(uint32_t, dbus_message_iter_init, (void *m, bus_iter *i)) \
    X(uint32_t, dbus_message_iter_next, (bus_iter *i)) \
    X(int, dbus_message_iter_get_arg_type, (bus_iter *i)) \
    X(void, dbus_message_iter_recurse, (bus_iter *i, bus_iter *sub)) \
    X(void, dbus_message_iter_get_basic, (bus_iter *i, void *value))
static struct { BUS(ZLX_FIELD) } bus;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_known = PTHREAD_COND_INITIALIZER;
static zlx_look g_look = { .text = 1.0f };
static bool g_started, g_answered;

static const struct setting { const char *space, *key; } SETTINGS[] = {
    { "org.freedesktop.appearance", "color-scheme" }, { "org.freedesktop.appearance", "contrast" }, { "org.freedesktop.appearance", "reduced-motion" },
    { "org.gnome.desktop.interface", "enable-animations" }, { "org.gnome.desktop.interface", "text-scaling-factor" },
};
enum { COLORS, CONTRAST, MOTION, ANIMATIONS, TEXT_SIZE, SETTING_COUNT };
static bool g_motion_said, g_animations_off;

// A value stands in one variant or in two.
static void take_value(int what, bus_iter *at) {
    bus_iter in = *at;
    while (bus.dbus_message_iter_get_arg_type(&in) == 'v') { bus_iter sub; bus.dbus_message_iter_recurse(&in, &sub); in = sub; }
    int type = bus.dbus_message_iter_get_arg_type(&in);
    uint32_t u = 0;
    double d = 0.0;
    if (type == 'u' || type == 'b') bus.dbus_message_iter_get_basic(&in, &u);
    else if (type == 'd') bus.dbus_message_iter_get_basic(&in, &d);
    else return;
    pthread_mutex_lock(&g_lock);
    if (what == COLORS) g_look.dark = u == 1u;
    if (what == CONTRAST) g_look.contrast = u == 1u;
    if (what == MOTION) { g_motion_said = u == 1u; }
    if (what == ANIMATIONS) g_animations_off = u == 0u;
    if (what == TEXT_SIZE && d >= 0.5 && d <= 4.0) g_look.text = (float)d;
    g_look.still = g_motion_said || g_animations_off;
    pthread_mutex_unlock(&g_lock);
}

static void read_all(void *c) {
    for (int i = 0; i < SETTING_COUNT; i++) {
        void *ask = bus.dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Settings", "Read");
        if (!ask) return;
        bus.dbus_message_append_args(ask, 's', &SETTINGS[i].space, 's', &SETTINGS[i].key, 0);
        // The first call may have to start the portal.
        void *reply = bus.dbus_connection_send_with_reply_and_block(c, ask, 3000, NULL);
        bus.dbus_message_unref(ask);
        bus_iter at;
        if (reply && bus.dbus_message_iter_init(reply, &at)) take_value(i, &at);
        if (reply) bus.dbus_message_unref(reply);
    }
}

static void answered(void) {
    pthread_mutex_lock(&g_lock);
    g_answered = true;
    pthread_cond_broadcast(&g_known);
    pthread_mutex_unlock(&g_lock);
    zlx_wake();
}

static void *watch_settings(void *arg) {
    (void)arg;
#define ROW(ret, name, args) { #name, (void **)&bus.name },
    static const zlx_symbol rows[] = { BUS(ROW) };
#undef ROW
    void *c = NULL;
    if (zlx_load("libdbus-1.so.3", rows, sizeof rows / sizeof rows[0]) && bus.dbus_threads_init_default()) c = bus.dbus_bus_get_private(0, NULL);
    if (!c) { answered(); return NULL; }
    bus.dbus_connection_set_exit_on_disconnect(c, 0);
    bus.dbus_bus_add_match(c, "type='signal',interface='org.freedesktop.portal.Settings',member='SettingChanged'", NULL);
    read_all(c);
    answered();
    while (bus.dbus_connection_read_write(c, -1)) {
        void *m;
        while ((m = bus.dbus_connection_pop_message(c))) {
            bus_iter at;
            const char *space = NULL, *key = NULL;
            if (bus.dbus_message_is_signal(m, "org.freedesktop.portal.Settings", "SettingChanged") && bus.dbus_message_iter_init(m, &at)
                && bus.dbus_message_iter_get_arg_type(&at) == 's') {
                bus.dbus_message_iter_get_basic(&at, &space);
                if (bus.dbus_message_iter_next(&at) && bus.dbus_message_iter_get_arg_type(&at) == 's') bus.dbus_message_iter_get_basic(&at, &key);
                if (key && bus.dbus_message_iter_next(&at)) {
                    for (int i = 0; i < SETTING_COUNT; i++) if (!strcmp(space, SETTINGS[i].space) && !strcmp(key, SETTINGS[i].key)) { take_value(i, &at); zlx_wake(); }
                }
            }
            bus.dbus_message_unref(m);
        }
    }
    return NULL;
}

void zlx_desktop_start(void) {
    if (g_started) return;
    g_started = true;
    pthread_t t;
    if (pthread_create(&t, NULL, watch_settings, NULL)) g_answered = true;
    else pthread_detach(t);
}

bool zlx_desktop_wait(uint32_t ms) {
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += (long)ms * 1000000L;
    until.tv_sec += until.tv_nsec / 1000000000L;
    until.tv_nsec %= 1000000000L;
    pthread_mutex_lock(&g_lock);
    int rc = 0;
    while (!g_answered && !rc) rc = pthread_cond_timedwait(&g_known, &g_lock, &until);
    bool known = g_answered;
    pthread_mutex_unlock(&g_lock);
    return known;
}

zlx_look zlx_desktop_look(void) {
    pthread_mutex_lock(&g_lock);
    zlx_look now = g_look;
    pthread_mutex_unlock(&g_lock);
    return now;
}

// ---- What an app asks for ----

// `xdg-open` of the desktop. It ends by itself, and a thread waits for it so that no zombie stays.
static void *reap(void *pid) { waitpid((pid_t)(intptr_t)pid, NULL, 0); return NULL; }

static bool open_url(char *url) {
    if (!*url || *url == '-') return false;
    char *argv[] = { "xdg-open", url, NULL };
    pid_t pid;
    if (posix_spawnp(&pid, "xdg-open", NULL, NULL, argv, environ)) return false;
    pthread_t t;
    if (!pthread_create(&t, NULL, reap, (void *)(intptr_t)pid)) pthread_detach(t);
    return true;
}

int32_t zlx_desktop_ask(uint64_t id, const char *json, size_t len) {
    host_ask ask = host_ask_read(json, len);
    int32_t rc = ZH_UNAVAILABLE;
    if (ask.op && !strcmp(ask.op, "Paste")) rc = zlx_input_paste(id);
    else if (ask.op && ask.text && !strcmp(ask.op, "Copy")) { rc = zlx_input_copy(ask.text, ask.text_len); if (rc == ZH_OK) zh_push_answer(id, ZH_ANSWER_OK, NULL, 0); }
    else if (ask.op && ask.text && !strcmp(ask.op, "OpenUrl")) {
        static const char why[] = "xdg-open is not installed, or this is no address";
        bool ok = open_url(ask.text);
        zh_push_answer(id, ok ? ZH_ANSWER_OK : ZH_ANSWER_FAILED, ok ? NULL : why, ok ? 0 : sizeof why - 1u);
        rc = ZH_OK;
    }
    host_ask_free(&ask);
    return rc;
}

// ---- Folders and facts ----

static void folder(char *out, size_t cap, const char *variable, const char *in_home) {
    const char *set = getenv(variable), *home = getenv("HOME");
    if (set && *set == '/') snprintf(out, cap, "%s", set);
    else snprintf(out, cap, "%s/%s", home && *home ? home : "/tmp", in_home);
    for (char *p = out + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(out, 0700); *p = '/'; }
    mkdir(out, 0700);
}

static void arguments(char *out, size_t cap) {
    FILE *f = fopen("/proc/self/cmdline", "r");
    size_t n = f ? fread(out, 1, cap - 1u, f) : 0;
    if (f) fclose(f);
    size_t skip = strnlen(out, n);
    if (skip + 1u >= n) { *out = 0; return; }
    memmove(out, out + skip + 1u, n - skip - 1u);
    n -= skip + 1u;
    for (size_t i = 0; i < n; i++) if (!out[i]) out[i] = i + 1u < n ? '\n' : 0;
    out[n] = 0;
}

int32_t zlx_desktop_info(uint32_t what, char *out, size_t cap) {
    char s[4096] = "";
    switch (what) {
        case ZH_INFO_SYSTEM: { struct utsname u; if (!uname(&u)) snprintf(s, sizeof s, "linux %s", u.release); break; }
        case ZH_INFO_DATA_DIR: folder(s, sizeof s, "XDG_DATA_HOME", ".local/share"); break;
        case ZH_INFO_CACHE_DIR: folder(s, sizeof s, "XDG_CACHE_HOME", ".cache"); break;
        case ZH_INFO_LOCALE: {
            const char *l = getenv("LC_ALL");
            if (!l || !*l) l = getenv("LC_MESSAGES");
            if (!l || !*l) l = getenv("LANG");
            if (!l || !*l || !strncmp(l, "C", 2) || !strncmp(l, "C.", 2) || !strcmp(l, "POSIX")) l = "en-US";
            snprintf(s, sizeof s, "%.*s", (int)strcspn(l, ".@"), l);
            for (char *p = s; *p; p++) if (*p == '_') *p = '-';
            break;
        }
        case ZH_INFO_LAUNCH: arguments(s, sizeof s); break;
        default: break;
    }
    size_t n = strlen(s);
    if (n > cap) n = 0;
    memcpy(out, s, n);
    return (int32_t)n;
}
#endif
