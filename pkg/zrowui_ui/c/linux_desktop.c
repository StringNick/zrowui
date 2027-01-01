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
    X(const char *, dbus_message_get_path, (void *m)) \
    X(uint32_t, dbus_message_iter_init, (void *m, bus_iter *i)) \
    X(uint32_t, dbus_message_iter_next, (bus_iter *i)) \
    X(int, dbus_message_iter_get_arg_type, (bus_iter *i)) \
    X(void, dbus_message_iter_recurse, (bus_iter *i, bus_iter *sub)) \
    X(void, dbus_message_iter_get_basic, (bus_iter *i, void *value)) \
    X(void, dbus_message_iter_init_append, (void *m, bus_iter *i)) \
    X(uint32_t, dbus_message_iter_append_basic, (bus_iter *i, int type, const void *value)) \
    X(uint32_t, dbus_message_iter_open_container, (bus_iter *i, int type, const char *contained, bus_iter *sub)) \
    X(uint32_t, dbus_message_iter_close_container, (bus_iter *i, bus_iter *sub)) \
    X(void, dbus_message_iter_abandon_container, (bus_iter *i, bus_iter *sub)) \
    X(void, dbus_connection_close, (void *c)) \
    X(void, dbus_connection_unref, (void *c))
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

static bool g_bus_there;

static void load_bus(void) {
#define ROW(ret, name, args) { #name, (void **)&bus.name },
    static const zlx_symbol rows[] = { BUS(ROW) };
#undef ROW
    g_bus_there = zlx_load("libdbus-1.so.3", rows, sizeof rows / sizeof rows[0]) && bus.dbus_threads_init_default();
}

// A connection of its own to the bus of the session, NULL when there is none.
static void *bus_connect(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, load_bus);
    void *c = g_bus_there ? bus.dbus_bus_get_private(0, NULL) : NULL;
    if (c) bus.dbus_connection_set_exit_on_disconnect(c, 0);
    return c;
}

static void bus_leave(void *c) { bus.dbus_connection_close(c); bus.dbus_connection_unref(c); }

static void *watch_settings(void *arg) {
    (void)arg;
    void *c = bus_connect();
    if (!c) { answered(); return NULL; }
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

static void folder(char *out, size_t cap, const char *variable, const char *in_home) {
    const char *set = getenv(variable), *home = getenv("HOME");
    if (set && *set == '/') snprintf(out, cap, "%s", set);
    else snprintf(out, cap, "%s/%s", home && *home ? home : "/tmp", in_home);
    for (char *p = out + 1; *p; p++) if (*p == '/') { *p = 0; mkdir(out, 0700); *p = '/'; }
    mkdir(out, 0700);
}

// `xdg-open` of the desktop. It ends by itself, and a thread waits for it so that no zombie stays.
static void *reap(void *pid) { waitpid((pid_t)(intptr_t)pid, NULL, 0); return NULL; }

static bool open_with(char *program, char *what) {
    if (!*what || *what == '-') return false;
    char *argv[] = { program, what, NULL };
    pid_t pid;
    if (posix_spawnp(&pid, program, NULL, NULL, argv, environ)) return false;
    pthread_t t;
    if (!pthread_create(&t, NULL, reap, (void *)(intptr_t)pid)) pthread_detach(t);
    return true;
}

// `rc` of these, as `zos_map_status` of Blood reads them.
enum { OS_OK = 0, OS_INVALID = 1, OS_NO_MEMORY = 3, OS_UNAVAILABLE = 5, OS_NOT_FOUND = 7, OS_DENIED = 9, OS_FAILED = 10 };

int32_t zui_lx_reveal(const char *path, size_t len);

typedef struct lx_chooser_job {
    uint64_t id;
    int kind;  // 0: PickFile, 1: PickFolder, 2: SaveFile
    bool many;
    char *start;
    char *name;
    char *prompt;
    char *message;
    char **types;
    size_t types_count;
} lx_chooser_job;

static void chooser_free(lx_chooser_job *job) {
    free(job->start);
    free(job->name);
    free(job->prompt);
    free(job->message);
    for (size_t i = 0; i < job->types_count; i++) free(job->types[i]);
    free(job->types);
    free(job);
}

// Closes an opened container on success, or abandons it on failure. Never call after close_container returned false.
static bool bus_close(bus_iter *parent, bus_iter *sub, bool ok) {
    if (ok) return bus.dbus_message_iter_close_container(parent, sub) != 0;
    bus.dbus_message_iter_abandon_container(parent, sub);
    return false;
}

static bool bus_opt_bool(bus_iter *dict, const char *key, bool val) {
    bus_iter ent, var;
    uint32_t b = val ? 1u : 0u;
    if (!bus.dbus_message_iter_open_container(dict, 'e', NULL, &ent)) return false;
    bool ok = bus.dbus_message_iter_append_basic(&ent, 's', &key) != 0;
    if (ok && bus.dbus_message_iter_open_container(&ent, 'v', "b", &var)) {
        ok = bus.dbus_message_iter_append_basic(&var, 'b', &b) != 0;
        ok = bus_close(&ent, &var, ok);
    } else ok = false;
    return bus_close(dict, &ent, ok);
}

static bool bus_opt_str(bus_iter *dict, const char *key, const char *val) {
    bus_iter ent, var;
    if (!bus.dbus_message_iter_open_container(dict, 'e', NULL, &ent)) return false;
    bool ok = bus.dbus_message_iter_append_basic(&ent, 's', &key) != 0;
    if (ok && bus.dbus_message_iter_open_container(&ent, 'v', "s", &var)) {
        ok = bus.dbus_message_iter_append_basic(&var, 's', &val) != 0;
        ok = bus_close(&ent, &var, ok);
    } else ok = false;
    return bus_close(dict, &ent, ok);
}

static bool bus_opt_bytes(bus_iter *dict, const char *key, const char *val) {
    bus_iter ent, var, arr;
    if (!bus.dbus_message_iter_open_container(dict, 'e', NULL, &ent)) return false;
    bool ok = bus.dbus_message_iter_append_basic(&ent, 's', &key) != 0;
    if (ok && bus.dbus_message_iter_open_container(&ent, 'v', "ay", &var)) {
        if (bus.dbus_message_iter_open_container(&var, 'a', "y", &arr)) {
            for (size_t i = 0; ok; i++) {
                uint8_t byte = (uint8_t)val[i];
                ok = bus.dbus_message_iter_append_basic(&arr, 'y', &byte) != 0;
                if (!byte) break;
            }
            ok = bus_close(&var, &arr, ok);
        } else ok = false;
        ok = bus_close(&ent, &var, ok);
    } else ok = false;
    return bus_close(dict, &ent, ok);
}

static bool is_alnum(unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static bool is_mime_char(unsigned char c) {
    return is_alnum(c) || c == '!' || c == '#' || c == '$' || c == '&' || c == '^' || c == '_' || c == '.' || c == '+' || c == '-';
}

static bool is_mime(const char *t) {
    const char *slash = strchr(t, '/');
    if (!slash || slash == t || !slash[1] || strchr(slash + 1, '/')) return false;
    size_t type_len = (size_t)(slash - t), sub_len = strlen(slash + 1);
    if (type_len > 127u || sub_len > 127u) return false;
    if (!is_alnum((unsigned char)t[0])) return false;
    for (const char *p = t + 1; p < slash; p++) if (!is_mime_char((unsigned char)*p)) return false;
    if (slash[1] == '*' && !slash[2]) return true;
    if (!is_alnum((unsigned char)slash[1])) return false;
    for (const char *p = slash + 2; *p; p++) if (!is_mime_char((unsigned char)*p)) return false;
    return true;
}

static bool is_ext(const char *t) {
    if (t[0] != '.' || !t[1] || t[1] == '.') return false;
    for (const char *p = t + 1; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c <= 0x20u || c == 0x7Fu || c == '/' || c == '\\' || c == '*' || c == '?' || c == '[' || c == ']') return false;
    }
    return true;
}

// An ending as `.json`, or a MIME type as `video/mp4` or `image/*`. Anything else is no type: one bad rule makes the portal refuse the whole ask.
static bool is_type(const char *t) { return *t == '.' ? is_ext(t) : is_mime(t); }

// One filter with all the types, named after them: `*.json, video/mp4`. None when there is no type, or when one of them is any file.
static bool bus_opt_filters(bus_iter *dict, char *const *types, size_t count) {
    size_t good = 0, longest = 0, all = 1;
    for (size_t i = 0; i < count; i++) {
        if (!strcmp(types[i], "*/*")) return true;
        if (!is_type(types[i])) continue;
        size_t n = strlen(types[i]);
        if (n > SIZE_MAX - 3u || all > SIZE_MAX - (n + 3u) || n > (SIZE_MAX - 2u) / 4u) return false;
        good++;
        all += n + 3u;
        if (n > longest) longest = n;
    }
    if (!good) return true;
    char *label = (char *)malloc(all), *glob = (char *)malloc(longest * 4u + 2u), *to = label;
    if (!label || !glob) { free(label); free(glob); return false; }
    for (size_t i = 0; i < count; i++) {
        if (is_type(types[i])) to += sprintf(to, "%s%s%s", to == label ? "" : ", ", *types[i] == '.' ? "*" : "", types[i]);
    }
    const char *key = "filters";
    bus_iter ent, var, list, filter, rules, rule;
    bool ok = false;
    if (bus.dbus_message_iter_open_container(dict, 'e', NULL, &ent)) {
        ok = bus.dbus_message_iter_append_basic(&ent, 's', &key) != 0;
        if (ok && bus.dbus_message_iter_open_container(&ent, 'v', "a(sa(us))", &var)) {
            if (bus.dbus_message_iter_open_container(&var, 'a', "(sa(us))", &list)) {
                if (bus.dbus_message_iter_open_container(&list, 'r', NULL, &filter)) {
                    ok = bus.dbus_message_iter_append_basic(&filter, 's', &label) != 0;
                    if (ok && bus.dbus_message_iter_open_container(&filter, 'a', "(us)", &rules)) {
                        for (size_t i = 0; ok && i < count; i++) {
                            if (!is_type(types[i])) continue;
                            uint32_t kind = *types[i] == '.' ? 0u : 1u;  // a glob, or a MIME type
                            const char *value = types[i];
                            if (kind == 0u) {
                                // The portal tells `.MP4` from `.mp4`, so a letter stands for both.
                                char *g = glob;
                                *g++ = '*';
                                for (const char *c = types[i]; *c; c++) {
                                    char low = (char)(*c | 32);
                                    if (low >= 'a' && low <= 'z') { *g++ = '['; *g++ = low; *g++ = (char)(low - 32); *g++ = ']'; }
                                    else *g++ = *c;
                                }
                                *g = 0;
                                value = glob;
                            }
                            if (!bus.dbus_message_iter_open_container(&rules, 'r', NULL, &rule)) { ok = false; break; }
                            ok = bus.dbus_message_iter_append_basic(&rule, 'u', &kind) != 0
                                && bus.dbus_message_iter_append_basic(&rule, 's', &value) != 0;
                            ok = bus_close(&rules, &rule, ok);
                        }
                        ok = bus_close(&filter, &rules, ok);
                    } else ok = false;
                    ok = bus_close(&list, &filter, ok);
                } else ok = false;
                ok = bus_close(&var, &list, ok);
            } else ok = false;
            ok = bus_close(&ent, &var, ok);
        } else ok = false;
        ok = bus_close(dict, &ent, ok);
    }
    free(label);
    free(glob);
    return ok;
}

static char *decode_file_uri(const char *uri) {
    if (strncmp(uri, "file://", 7) != 0) return NULL;
    const char *s = uri + 7;
    if (*s != '/') { while (*s && *s != '/') s++; }
    if (*s != '/') return NULL;
    char *out = (char *)malloc(strlen(s) + 1u), *o = out;
    if (!out) return NULL;
    while (*s) {
        if (*s == '%' && s[1] && s[2]) {
            char hex[3] = { s[1], s[2], 0 };
            *o++ = (char)strtol(hex, NULL, 16);
            s += 3;
        } else *o++ = *s++;
    }
    *o = 0;
    return out;
}

static void *run_file_chooser(void *arg) {
    lx_chooser_job *job = (lx_chooser_job *)arg;
    void *c = bus_connect();
    if (!c) {
        zh_push_answer(job->id, ZH_ANSWER_UNAVAILABLE, NULL, 0);
        zlx_wake();
        chooser_free(job);
        return NULL;
    }
    bus.dbus_bus_add_match(c, "type='signal',interface='org.freedesktop.portal.Request',member='Response'", NULL);
    bus.dbus_connection_flush(c);
    const char *method = job->kind == 2 ? "SaveFile" : "OpenFile";
    const char *title = job->message && *job->message ? job->message : (job->kind == 1 ? "Choose Folder" : job->kind == 2 ? "Save File" : "Choose File");
    const char *parent = "";
    void *m = bus.dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.FileChooser", method);
    if (!m) {
        bus_leave(c);
        zh_push_answer(job->id, ZH_ANSWER_FAILED, NULL, 0);
        zlx_wake();
        chooser_free(job);
        return NULL;
    }
    bus_iter at, opts;
    bus.dbus_message_iter_init_append(m, &at);
    bool built = bus.dbus_message_iter_append_basic(&at, 's', &parent) != 0
        && bus.dbus_message_iter_append_basic(&at, 's', &title) != 0;
    if (built && bus.dbus_message_iter_open_container(&at, 'a', "{sv}", &opts)) {
        built = bus_opt_bool(&opts, "modal", true);
        if (built && job->kind == 0) built = bus_opt_bool(&opts, "multiple", job->many);
        if (built && job->kind == 1) built = bus_opt_bool(&opts, "directory", true);
        if (built && job->prompt && *job->prompt) built = bus_opt_str(&opts, "accept_label", job->prompt);
        if (built && job->kind == 2 && job->name && *job->name) built = bus_opt_str(&opts, "current_name", job->name);
        if (built && job->start && *job->start) built = bus_opt_bytes(&opts, "current_folder", job->start);
        if (built) built = bus_opt_filters(&opts, job->types, job->types_count);
        built = bus_close(&at, &opts, built);
    } else {
        built = false;
    }
    if (!built) {
        bus.dbus_message_unref(m);
        bus_leave(c);
        zh_push_answer(job->id, ZH_ANSWER_FAILED, NULL, 0);
        zlx_wake();
        chooser_free(job);
        return NULL;
    }
    void *reply = bus.dbus_connection_send_with_reply_and_block(c, m, 5000, NULL);
    bus.dbus_message_unref(m);
    char *handle_path = NULL;
    if (reply) {
        bus_iter ri;
        if (bus.dbus_message_iter_init(reply, &ri) && bus.dbus_message_iter_get_arg_type(&ri) == 'o') {
            const char *p = NULL;
            bus.dbus_message_iter_get_basic(&ri, &p);
            if (p) handle_path = strdup(p);
        }
        bus.dbus_message_unref(reply);
    }
    if (!handle_path) {
        bus_leave(c);
        zh_push_answer(job->id, ZH_ANSWER_UNAVAILABLE, NULL, 0);
        zlx_wake();
        chooser_free(job);
        return NULL;
    }
    bool answered = false;
    while (!answered && bus.dbus_connection_read_write(c, 5000)) {
        void *sig;
        while ((sig = bus.dbus_connection_pop_message(c))) {
            const char *sp = bus.dbus_message_get_path(sig);
            if (bus.dbus_message_is_signal(sig, "org.freedesktop.portal.Request", "Response") && sp && !strcmp(sp, handle_path)) {
                bus_iter si;
                uint32_t resp = 2u;
                char **paths = NULL;
                size_t got = 0, cap = 0;
                if (bus.dbus_message_iter_init(sig, &si) && bus.dbus_message_iter_get_arg_type(&si) == 'u') {
                    bus.dbus_message_iter_get_basic(&si, &resp);
                    if (resp == 0u && bus.dbus_message_iter_next(&si) && bus.dbus_message_iter_get_arg_type(&si) == 'a') {
                        bus_iter dict;
                        bus.dbus_message_iter_recurse(&si, &dict);
                        while (bus.dbus_message_iter_get_arg_type(&dict) == 'e') {
                            bus_iter ent;
                            bus.dbus_message_iter_recurse(&dict, &ent);
                            const char *k = NULL;
                            if (bus.dbus_message_iter_get_arg_type(&ent) == 's') bus.dbus_message_iter_get_basic(&ent, &k);
                            if (k && !strcmp(k, "uris") && bus.dbus_message_iter_next(&ent) && bus.dbus_message_iter_get_arg_type(&ent) == 'v') {
                                bus_iter var, arr;
                                bus.dbus_message_iter_recurse(&ent, &var);
                                if (bus.dbus_message_iter_get_arg_type(&var) == 'a') {
                                    bus.dbus_message_iter_recurse(&var, &arr);
                                    while (bus.dbus_message_iter_get_arg_type(&arr) == 's') {
                                        const char *u = NULL;
                                        bus.dbus_message_iter_get_basic(&arr, &u);
                                        char *dp = u ? decode_file_uri(u) : NULL;
                                        if (dp) {
                                            if (got == cap) { cap = cap ? cap * 2u : 4u; char **np = (char **)realloc(paths, cap * sizeof(char *)); if (!np) { free(dp); break; } paths = np; }
                                            paths[got++] = dp;
                                        }
                                        bus.dbus_message_iter_next(&arr);
                                    }
                                }
                            }
                            bus.dbus_message_iter_next(&dict);
                        }
                    }
                }
                if (resp == 0u) host_answer_files(job->id, (const char *const *)paths, got, job->kind == 1);
                else zh_push_answer(job->id, ZH_ANSWER_CANCELLED, NULL, 0);
                for (size_t i = 0; i < got; i++) free(paths[i]);
                free(paths);
                answered = true;
            }
            bus.dbus_message_unref(sig);
        }
    }
    if (!answered) zh_push_answer(job->id, ZH_ANSWER_CANCELLED, NULL, 0);
    zlx_wake();
    free(handle_path);
    bus_leave(c);
    chooser_free(job);
    return NULL;
}

// Takes the types out of `ask`.
static int32_t spawn_chooser(uint64_t id, int kind, bool many, const char *start, const char *name, const char *prompt, const char *message, host_ask *ask) {
    lx_chooser_job *job = (lx_chooser_job *)calloc(1, sizeof *job);
    if (!job) return ZH_UNAVAILABLE;
    job->id = id;
    job->kind = kind;
    job->many = many;
    if (start && *start) job->start = strdup(start);
    if (name && *name) job->name = strdup(name);
    if (prompt && *prompt) job->prompt = strdup(prompt);
    if (message && *message) job->message = strdup(message);
    if (kind != 1) {
        job->types = ask->types;
        job->types_count = ask->types_count;
        ask->types = NULL;
        ask->types_count = 0;
        ask->types_cap = 0;
    }
    pthread_t t;
    if (pthread_create(&t, NULL, run_file_chooser, job)) {
        chooser_free(job);
        return ZH_UNAVAILABLE;
    }
    pthread_detach(t);
    return ZH_OK;
}

int32_t zlx_desktop_ask(uint64_t id, const char *json, size_t len) {
    host_ask ask = host_ask_read(json, len);
    int32_t rc = ZH_UNAVAILABLE;
    if (ask.op && !strcmp(ask.op, "Paste")) rc = zlx_input_paste(id);
    else if (ask.op && ask.text && !strcmp(ask.op, "Copy")) { rc = zlx_input_copy(ask.text, ask.text_len); if (rc == ZH_OK) zh_push_answer(id, ZH_ANSWER_OK, NULL, 0); }
    else if (ask.op && ask.text && !strcmp(ask.op, "OpenUrl")) {
        static const char why[] = "xdg-open is not installed, or this is no address";
        bool ok = open_with("xdg-open", ask.text);
        zh_push_answer(id, ok ? ZH_ANSWER_OK : ZH_ANSWER_FAILED, ok ? NULL : why, ok ? 0 : sizeof why - 1u);
        rc = ZH_OK;
    } else if (ask.op && !strcmp(ask.op, "PickFile")) {
        rc = spawn_chooser(id, 0, ask.many, ask.start, NULL, ask.prompt, ask.message, &ask);
    } else if (ask.op && !strcmp(ask.op, "PickFolder")) {
        rc = spawn_chooser(id, 1, false, ask.start, NULL, ask.prompt, ask.message, &ask);
    } else if (ask.op && !strcmp(ask.op, "SaveFile")) {
        rc = spawn_chooser(id, 2, false, ask.start, ask.name, NULL, NULL, &ask);
    } else if (ask.op && ask.path && !strcmp(ask.op, "RevealFile")) {
        int32_t s = zui_lx_reveal(ask.path, ask.path_len);
        if (s == OS_OK) zh_push_answer(id, ZH_ANSWER_OK, NULL, 0);
        else if (s == OS_NOT_FOUND) host_answer_missing(id);
        else zh_push_answer(id, ZH_ANSWER_FAILED, NULL, 0);
        rc = ZH_OK;
    }
    host_ask_free(&ask);
    return rc;
}

// Opens a file or an address, with the program `with` or the one the desktop has for it.
int32_t zui_lx_open(const char *what, size_t len, const char *with, size_t with_len) {
    char *w = strndup(what, len), *p = strndup(with, with_len);
    bool ok = w && p && open_with(*p ? p : "xdg-open", w);
    free(w);
    free(p);
    return ok ? OS_OK : OS_UNAVAILABLE;
}

// The address `file://` of a path.
static char *file_url(const char *path, size_t len) {
    static const char HEX[] = "0123456789ABCDEF";
    char *url = malloc(len * 3u + 8u), *to = url;
    if (!url) return NULL;
    memcpy(to, "file://", 7);
    to += 7;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)path[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("/-_.~", c)) *to++ = (char)c;
        else { *to++ = '%'; *to++ = HEX[c >> 4]; *to++ = HEX[c & 15]; }
    }
    *to = 0;
    return url;
}

// Sends `m` and waits for the answer: false when nobody is there to answer.
static bool bus_ask(void *c, void *m, int ms) {
    void *reply = bus.dbus_connection_send_with_reply_and_block(c, m, ms, NULL);
    bus.dbus_message_unref(m);
    if (reply) bus.dbus_message_unref(reply);
    return reply != NULL;
}

// Shows a file selected in the file manager; where none answers, its folder is opened.
int32_t zui_lx_reveal(const char *path, size_t len) {
    char *file = strndup(path, len), *url = file ? file_url(file, len) : NULL;
    int32_t rc = OS_NO_MEMORY;
    if (url && access(file, F_OK)) rc = OS_NOT_FOUND;
    else if (url) {
        void *c = bus_connect();
        void *m = c ? bus.dbus_message_new_method_call("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems") : NULL;
        bool shown = false;
        if (m) {
            const char *none = "", *one = url;
            bus_iter at, in;
            bus.dbus_message_iter_init_append(m, &at);
            bus.dbus_message_iter_open_container(&at, 'a', "s", &in);
            bus.dbus_message_iter_append_basic(&in, 's', &one);
            bus.dbus_message_iter_close_container(&at, &in);
            bus.dbus_message_iter_append_basic(&at, 's', &none);
            shown = bus_ask(c, m, 1500);
        }
        if (c) bus_leave(c);
        char *slash = strrchr(file, '/');
        if (!shown && slash) { slash[slash == file] = 0; shown = open_with("xdg-open", file); }
        rc = shown ? OS_OK : OS_UNAVAILABLE;
    }
    free(url);
    free(file);
    return rc;
}

static void *notifier(const char *method) {
    return bus.dbus_message_new_method_call("org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", method);
}

int32_t zui_lx_notifies(void) {
    void *c = bus_connect();
    void *m = c ? notifier("GetServerInformation") : NULL;
    bool there = m && bus_ask(c, m, 500);
    if (c) bus_leave(c);
    return there;
}

// A desktop on Linux asks nobody for a permission: whether there is a service that shows notifications is the whole answer. It comes as an event
// of the next turn, as where a person is asked. Of several questions before that turn the last one is answered.
static struct { bool waits; uint32_t token, answer; } g_asked;  // of the main thread

int32_t zui_lx_notify_ask(uint32_t token) {
    enum { DENIED = 1, GRANTED = 2 };
    g_asked.token = token;
    g_asked.answer = zui_lx_notifies() ? GRANTED : DENIED;
    g_asked.waits = true;
    zlx_wake();
    return 0;
}

int32_t zui_lx_notify_answer(uint32_t *token, uint32_t *answer) {
    if (!g_asked.waits) return 0;
    g_asked.waits = false;
    *token = g_asked.token;
    *answer = g_asked.answer;
    return 1;
}

int32_t zui_lx_notify(const char *title, size_t title_len, const char *body, size_t body_len) {
    void *c = bus_connect();
    void *m = c ? notifier("Notify") : NULL;
    bool said = false;
    char *t = strndup(title, title_len), *b = strndup(body, body_len);
    if (m && t && b) {
        const char *name = program_invocation_short_name, *icon = "", *words = t, *more = b;
        uint32_t replaces = 0;
        int32_t stays = -1;  // as long as the desktop thinks right
        bus_iter at, in;
        bus.dbus_message_iter_init_append(m, &at);
        bus.dbus_message_iter_append_basic(&at, 's', &name);
        bus.dbus_message_iter_append_basic(&at, 'u', &replaces);
        bus.dbus_message_iter_append_basic(&at, 's', &icon);
        bus.dbus_message_iter_append_basic(&at, 's', &words);
        bus.dbus_message_iter_append_basic(&at, 's', &more);
        bus.dbus_message_iter_open_container(&at, 'a', "s", &in);
        bus.dbus_message_iter_close_container(&at, &in);
        bus.dbus_message_iter_open_container(&at, 'a', "{sv}", &in);
        bus.dbus_message_iter_close_container(&at, &in);
        bus.dbus_message_iter_append_basic(&at, 'i', &stays);
        said = bus_ask(c, m, 1000);
    } else if (m) bus.dbus_message_unref(m);
    free(t);
    free(b);
    if (c) bus_leave(c);
    return said ? 0 : -2;
}

uint32_t zui_lx_look(void) {
    zlx_desktop_start();
    zlx_desktop_wait(120);
    zlx_look l = zlx_desktop_look();
    return (l.dark ? 1u : 0u) | (l.contrast ? 2u : 0u) | (l.still ? 4u : 0u);
}

// ---- Trash (the specification of freedesktop.org) ----

// The bin a file of this volume belongs to: of the home folder, or `.Trash-UID` at the top of another volume.
static bool find_bin(const char *file, char *bin, size_t cap, const char **listed) {
    struct stat of_file, of_bin;
    char parent[4096];
    snprintf(parent, sizeof parent, "%s", file);
    char *slash = strrchr(parent, '/');
    slash[slash == parent] = 0;
    if (lstat(file, &of_file)) return false;
    char data[4096];
    folder(data, sizeof data, "XDG_DATA_HOME", ".local/share");
    snprintf(bin, cap, "%s/Trash", data);
    mkdir(bin, 0700);
    *listed = file;
    if (!stat(bin, &of_bin) && of_bin.st_dev == of_file.st_dev) return true;
    // The top is the last folder upward that is still on the volume.
    char top[4096];
    snprintf(top, sizeof top, "%s", parent);
    while (top[1]) {
        char up[4096];
        struct stat s;
        snprintf(up, sizeof up, "%s", top);
        char *cut = strrchr(up, '/');
        cut[cut == up] = 0;
        if (stat(up, &s) || s.st_dev != of_file.st_dev) break;
        memcpy(top, up, strlen(up) + 1u);
    }
    if ((size_t)snprintf(bin, cap, "%s/.Trash-%u", top[1] ? top : "", (unsigned)getuid()) >= cap) return false;
    mkdir(bin, 0700);
    // In the bin of a volume a place is told from the top of the volume.
    *listed = file + (top[1] ? strlen(top) + 1u : 1u);
    return !lstat(bin, &of_bin) && S_ISDIR(of_bin.st_mode) && of_bin.st_uid == getuid() && of_bin.st_dev == of_file.st_dev;
}

int32_t zui_lx_trash(const char *path, size_t len, char *out, size_t cap, uint64_t *out_len) {
    *out_len = 0;
    char file[4096], bin[4400], to[5000], note[5000];
    if (len < 2u || len >= sizeof file || *path != '/') return OS_INVALID;
    memcpy(file, path, len);
    file[len] = 0;
    while (len > 1u && file[len - 1u] == '/') file[--len] = 0;
    struct stat s;
    if (lstat(file, &s)) return errno == ENOENT || errno == ENOTDIR ? OS_NOT_FOUND : OS_DENIED;
    const char *listed;
    if (!find_bin(file, bin, sizeof bin, &listed)) return OS_UNAVAILABLE;
    snprintf(to, sizeof to, "%s/files", bin);
    mkdir(to, 0700);
    snprintf(to, sizeof to, "%s/info", bin);
    mkdir(to, 0700);
    const char *name = strrchr(file, '/') + 1;
    char *place = file_url(listed, strlen(listed));
    if (!place) return OS_NO_MEMORY;
    int32_t rc = OS_FAILED;
    for (int n = 1; n < 10000; n++) {
        char number[16] = "";
        if (n > 1) snprintf(number, sizeof number, ".%d", n);
        // Who makes the note has the name.
        snprintf(note, sizeof note, "%s/info/%.200s%s.trashinfo", bin, name, number);
        snprintf(to, sizeof to, "%s/files/%.200s%s", bin, name, number);
        FILE *f = fopen(note, "wx");
        if (!f && errno == EEXIST) continue;
        if (!f) { rc = OS_DENIED; break; }
        time_t now = time(NULL);
        struct tm local;
        char when[32];
        strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", localtime_r(&now, &local));
        fprintf(f, "[Trash Info]\nPath=%s\nDeletionDate=%s\n", place + 7, when);
        bool written = !fclose(f);
        if (written && !access(to, F_OK)) { unlink(note); continue; }  // a file without a note has it
        if (written && !rename(file, to)) { rc = OS_OK; break; }
        rc = errno == EACCES || errno == EPERM ? OS_DENIED : OS_FAILED;
        unlink(note);
        break;
    }
    free(place);
    size_t n = strlen(to);
    if (rc == OS_OK && n <= cap) { memcpy(out, to, n); *out_len = n; }
    return rc;
}

// ---- Folders and facts ----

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
        case ZH_INFO_APP_ID: zlx_app_id(s, sizeof s); break;
        case ZH_INFO_LAUNCH: arguments(s, sizeof s); break;
        default: break;
    }
    size_t n = strlen(s);
    if (n > cap) n = 0;
    memcpy(out, s, n);
    return (int32_t)n;
}
#endif
