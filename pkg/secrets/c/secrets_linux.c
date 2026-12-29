// Linux: the Secret Service of the session (GNOME Keyring, KWallet, KeePassXC), asked over D-Bus. `app` and `name` are the attributes `service` and
// `account` of the schema that keytar and others use, so `secret-tool lookup service APP account NAME` finds an entry.
//
// libdbus is there wherever a session bus is. libsecret would say "nothing there" when the person refuses to unlock, and brings GLib.
// The session is "plain": what goes over the bus of this person can be read by this person only.
#if defined(__linux__) && !defined(__ANDROID__)
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "secrets.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#define SERVICE "org.freedesktop.secrets"
#define ROOT "/org/freedesktop/secrets"
#define IFACE "org.freedesktop.Secret."
#define BUS "org.freedesktop.DBus"

// Of libdbus-1.so.3
typedef struct { const char *name, *message; unsigned int bits; void *pad; } bus_error;
typedef struct { void *a[2]; uint32_t b; int c[8]; void *d[4]; } bus_iter;  // at least as large as DBusMessageIter
#define CALLS(X) \
    X(uint32_t, dbus_threads_init_default, (void)) \
    X(void, dbus_error_init, (bus_error *e)) \
    X(void, dbus_error_free, (bus_error *e)) \
    X(uint32_t, dbus_validate_utf8, (const char *s, bus_error *e)) \
    X(void *, dbus_bus_get_private, (int type, bus_error *e)) \
    X(void, dbus_bus_add_match, (void *c, const char *rule, bus_error *e)) \
    X(uint32_t, dbus_bus_name_has_owner, (void *c, const char *name, bus_error *e)) \
    X(void, dbus_connection_set_exit_on_disconnect, (void *c, uint32_t on)) \
    X(void *, dbus_connection_send_with_reply_and_block, (void *c, void *m, int ms, bus_error *e)) \
    X(uint32_t, dbus_connection_read_write, (void *c, int ms)) \
    X(void *, dbus_connection_pop_message, (void *c)) \
    X(void, dbus_connection_close, (void *c)) \
    X(void, dbus_connection_unref, (void *c)) \
    X(void *, dbus_message_new_method_call, (const char *to, const char *path, const char *iface, const char *method)) \
    X(void, dbus_message_unref, (void *m)) \
    X(uint32_t, dbus_message_is_signal, (void *m, const char *iface, const char *name)) \
    X(uint32_t, dbus_message_has_path, (void *m, const char *path)) \
    X(uint32_t, dbus_message_iter_init, (void *m, bus_iter *i)) \
    X(uint32_t, dbus_message_iter_next, (bus_iter *i)) \
    X(int, dbus_message_iter_get_arg_type, (bus_iter *i)) \
    X(int, dbus_message_iter_get_element_type, (bus_iter *i)) \
    X(void, dbus_message_iter_recurse, (bus_iter *i, bus_iter *sub)) \
    X(void, dbus_message_iter_get_basic, (bus_iter *i, void *value)) \
    X(void, dbus_message_iter_get_fixed_array, (bus_iter *i, void *value, int *n)) \
    X(void, dbus_message_iter_init_append, (void *m, bus_iter *i)) \
    X(uint32_t, dbus_message_iter_append_basic, (bus_iter *i, int type, const void *value)) \
    X(uint32_t, dbus_message_iter_append_fixed_array, (bus_iter *i, int type, const void *value, int n)) \
    X(uint32_t, dbus_message_iter_open_container, (bus_iter *i, int type, const char *contained, bus_iter *sub)) \
    X(uint32_t, dbus_message_iter_close_container, (bus_iter *i, bus_iter *sub))
#define FIELD(ret, name, args) ret (*name) args;
static struct { CALLS(FIELD) } bus;
static bool g_loaded;

static void load(void) {
    void *lib = dlopen("libdbus-1.so.3", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return;
#define ROW(ret, name, args) { #name, (void **)&bus.name },
    static const struct { const char *name; void **to; } rows[] = { CALLS(ROW) };
    for (size_t i = 0; i < sizeof rows / sizeof rows[0]; i++) if (!(*rows[i].to = dlsym(lib, rows[i].name))) return;
    g_loaded = bus.dbus_threads_init_default() != 0;
}

// A session ends with its connection, and each call has its own: a prompt that waits in one thread holds up nobody else.
typedef struct { void *c; char session[256]; uint8_t *why; size_t why_cap; } wire;
#ifndef ZSEC_PERSON_S
#define ZSEC_PERSON_S 300
#endif
enum { ANSWER_MS = 25000, PATH = 256 };

static int32_t failed(wire *l, const char *code) {
    if (l->why_cap) snprintf((char *)l->why, l->why_cap, "%s", code);
    return ZSEC_FAILED;
}

static bool one_of(const char *s, const char *const *all) {
    for (; *all; all++) if (!strncmp(s, *all, strlen(*all))) return true;
    return false;
}

static int32_t refused(wire *l, const bus_error *e) {
    static const char *const nobody[] = { BUS ".Error.ServiceUnknown", BUS ".Error.NameHasNoOwner", BUS ".Error.Spawn", BUS ".Error.Disconnected", NULL };
    static const char *const no[] = { IFACE "Error.IsLocked", BUS ".Error.AccessDenied", NULL };
    if (!e->name) return failed(l, "D-Bus");
    if (one_of(e->name, nobody)) return ZSEC_UNAVAILABLE;
    if (one_of(e->name, no)) return ZSEC_DENIED;
    if (!strcmp(e->name, IFACE "Error.NoSuchObject")) return ZSEC_NONE;
    return failed(l, e->name);
}

// Sends `m`, which it takes, and waits for the answer.
static int32_t ask(wire *l, void *m, void **reply) {
    if (!m) return failed(l, "no memory");
    bus_error e;
    bus.dbus_error_init(&e);
    *reply = bus.dbus_connection_send_with_reply_and_block(l->c, m, ANSWER_MS, &e);
    bus.dbus_message_unref(m);
    int32_t rc = *reply ? ZSEC_OK : refused(l, &e);
    bus.dbus_error_free(&e);
    return rc;
}

static void *call(const char *path, const char *iface, const char *method, bus_iter *args) {
    void *m = bus.dbus_message_new_method_call(SERVICE, path, iface, method);
    if (m) bus.dbus_message_iter_init_append(m, args);
    return m;
}

static bool is(bus_iter *at, int type) { return bus.dbus_message_iter_get_arg_type(at) == type; }

// The path at `at`; "" when there is none.
static void take_path(bus_iter *at, char out[PATH]) {
    const char *p = "";
    if (is(at, 'o')) bus.dbus_message_iter_get_basic(at, &p);
    snprintf(out, PATH, "%s", strlen(p) < PATH ? p : "");
}

static void leave(wire *l) {
    if (!l->c) return;
    bus.dbus_connection_close(l->c);
    bus.dbus_connection_unref(l->c);
    l->c = NULL;
}

static bool connect_bus(wire *l) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, load);
    l->c = g_loaded ? bus.dbus_bus_get_private(0, NULL) : NULL;
    if (l->c) bus.dbus_connection_set_exit_on_disconnect(l->c, 0);
    return l->c != NULL;
}

static int32_t enter(wire *l) {
    if (!connect_bus(l)) return ZSEC_UNAVAILABLE;
    bus_iter args, any;
    const char *name = "default", *plain = "plain", *empty = "";
    void *reply = NULL;
    // GNOME Keyring 50 now and then answers the first call of a connection before it has noted the caller. OpenSession then aborts the daemon, and
    // SearchItems fails. ReadAlias says "none" at worst, and what it says here is not read.
    void *m = call(ROOT, IFACE "Service", "ReadAlias", &args);
    if (m) bus.dbus_message_iter_append_basic(&args, 's', &name);
    int32_t rc = ask(l, m, &reply);
    if (!rc) bus.dbus_message_unref(reply);
    else if (rc != ZSEC_NONE) return rc;
    m = call(ROOT, IFACE "Service", "OpenSession", &args);
    if (m) {
        bus.dbus_message_iter_append_basic(&args, 's', &plain);
        bus.dbus_message_iter_open_container(&args, 'v', "s", &any);
        bus.dbus_message_iter_append_basic(&any, 's', &empty);
        bus.dbus_message_iter_close_container(&args, &any);
    }
    rc = ask(l, m, &reply);
    if (rc) return rc == ZSEC_NONE ? ZSEC_UNAVAILABLE : rc;
    if (bus.dbus_message_iter_init(reply, &args) && bus.dbus_message_iter_next(&args)) take_path(&args, l->session);
    bus.dbus_message_unref(reply);
    return *l->session ? ZSEC_OK : failed(l, "OpenSession");
}

// ---- The person ----

static time_t now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec;
}

// Shows the question of the service and waits for its end. `made` gets the path of what was made or unlocked.
static int32_t prompt(wire *l, const char *path, char made[PATH]) {
    char rule[PATH + 128];
    snprintf(rule, sizeof rule, "type='signal',interface='" IFACE "Prompt',member='Completed',path='%s'", path);
    bus.dbus_bus_add_match(l->c, rule, NULL);
    bus.dbus_bus_add_match(l->c, "type='signal',sender='" BUS "',member='NameOwnerChanged',arg0='" SERVICE "'", NULL);
    bus_iter args;
    const char *window = "";
    void *m = call(path, IFACE "Prompt", "Prompt", &args), *reply = NULL;
    if (m) bus.dbus_message_iter_append_basic(&args, 's', &window);
    int32_t rc = ask(l, m, &reply);
    if (rc) return rc;
    bus.dbus_message_unref(reply);
    time_t until = now_s() + ZSEC_PERSON_S;
    for (;;) {
        while ((m = bus.dbus_connection_pop_message(l->c))) {
            bool over = bus.dbus_message_is_signal(m, IFACE "Prompt", "Completed") && bus.dbus_message_has_path(m, path);
            bool gone = bus.dbus_message_is_signal(m, BUS, "NameOwnerChanged");
            uint32_t dismissed = 1;
            if (over && bus.dbus_message_iter_init(m, &args) && is(&args, 'b')) {
                bus.dbus_message_iter_get_basic(&args, &dismissed);
                bus_iter any, list;
                if (!dismissed && bus.dbus_message_iter_next(&args) && is(&args, 'v')) {
                    bus.dbus_message_iter_recurse(&args, &any);
                    if (is(&any, 'a')) { bus.dbus_message_iter_recurse(&any, &list); any = list; }
                    take_path(&any, made);
                }
            }
            bus.dbus_message_unref(m);
            if (over) return dismissed ? ZSEC_DENIED : ZSEC_OK;
            if (gone) return ZSEC_UNAVAILABLE;
        }
        if (now_s() >= until) {
            // Or the question would stay on the screen with nobody behind it.
            if (!ask(l, call(path, IFACE "Prompt", "Dismiss", &args), &reply)) bus.dbus_message_unref(reply);
            return ZSEC_DENIED;
        }
        if (!bus.dbus_connection_read_write(l->c, 500)) return ZSEC_UNAVAILABLE;
    }
}

// The end of an answer `(…, prompt)`: "/" means that nobody has to be asked.
static int32_t settle(wire *l, bus_iter *at, char made[PATH]) {
    char path[PATH];
    take_path(at, path);
    if (!*path) return failed(l, "no prompt");
    return strcmp(path, "/") ? prompt(l, path, made) : ZSEC_OK;
}

static int32_t unlock(wire *l, const char *path) {
    bus_iter args, list;
    void *m = call(ROOT, IFACE "Service", "Unlock", &args), *reply = NULL;
    if (m) {
        bus.dbus_message_iter_open_container(&args, 'a', "o", &list);
        bus.dbus_message_iter_append_basic(&list, 'o', &path);
        bus.dbus_message_iter_close_container(&args, &list);
    }
    int32_t rc = ask(l, m, &reply);
    if (rc) return rc;
    char made[PATH] = "";
    rc = failed(l, "Unlock");
    if (bus.dbus_message_iter_init(reply, &args) && is(&args, 'a')) {
        bus.dbus_message_iter_recurse(&args, &list);
        take_path(&list, made);
        if (bus.dbus_message_iter_next(&args)) rc = settle(l, &args, made);
        if (!rc && !*made) rc = ZSEC_DENIED;
    }
    bus.dbus_message_unref(reply);
    return rc;
}

// ---- The entries ----

typedef struct { const char *app, *name, *label; } who;

static void pair(bus_iter *dict, const char *key, const char *value) {
    bus_iter row;
    bus.dbus_message_iter_open_container(dict, 'e', NULL, &row);
    bus.dbus_message_iter_append_basic(&row, 's', &key);
    bus.dbus_message_iter_append_basic(&row, 's', &value);
    bus.dbus_message_iter_close_container(dict, &row);
}

static void attributes(bus_iter *to, const who *w) {
    bus_iter dict;
    bus.dbus_message_iter_open_container(to, 'a', "{ss}", &dict);
    pair(&dict, "xdg:schema", "org.freedesktop.Secret.Generic");
    pair(&dict, "service", w->app);
    pair(&dict, "account", w->name);
    bus.dbus_message_iter_close_container(to, &dict);
}

// An entry of ours in any collection, one that is open before one that is locked.
static int32_t search(wire *l, const who *w, char item[PATH], bool *locked) {
    bus_iter args, list;
    void *m = call(ROOT, IFACE "Service", "SearchItems", &args), *reply = NULL;
    if (m) attributes(&args, w);
    int32_t rc = ask(l, m, &reply);
    if (rc) return rc;
    *item = 0;
    bool more = bus.dbus_message_iter_init(reply, &args);
    for (int i = 0; i < 2 && more && !*item; i++) {
        *locked = i == 1;
        if (is(&args, 'a')) { bus.dbus_message_iter_recurse(&args, &list); take_path(&list, item); }
        more = bus.dbus_message_iter_next(&args);
    }
    bus.dbus_message_unref(reply);
    return *item ? ZSEC_OK : ZSEC_NONE;
}

// The collection that new entries go to; "/" when there is none.
static int32_t chosen(wire *l, char path[PATH]) {
    bus_iter args;
    const char *name = "default";
    void *m = call(ROOT, IFACE "Service", "ReadAlias", &args), *reply = NULL;
    if (m) bus.dbus_message_iter_append_basic(&args, 's', &name);
    int32_t rc = ask(l, m, &reply);
    if (rc == ZSEC_NONE) { snprintf(path, PATH, "/"); return ZSEC_OK; }
    if (rc) return rc;
    *path = 0;
    if (bus.dbus_message_iter_init(reply, &args)) take_path(&args, path);
    bus.dbus_message_unref(reply);
    return *path ? ZSEC_OK : failed(l, "ReadAlias");
}

static int32_t is_locked(wire *l, const char *collection, bool *locked) {
    bus_iter args, any;
    const char *iface = IFACE "Collection", *what = "Locked";
    void *m = call(collection, BUS ".Properties", "Get", &args), *reply = NULL;
    if (m) { bus.dbus_message_iter_append_basic(&args, 's', &iface); bus.dbus_message_iter_append_basic(&args, 's', &what); }
    int32_t rc = ask(l, m, &reply);
    if (rc) return rc;
    uint32_t yes = 0;
    if (bus.dbus_message_iter_init(reply, &args) && is(&args, 'v')) {
        bus.dbus_message_iter_recurse(&args, &any);
        if (is(&any, 'b')) bus.dbus_message_iter_get_basic(&any, &yes);
    }
    bus.dbus_message_unref(reply);
    *locked = yes != 0;
    return ZSEC_OK;
}

// An unlocked entry, or ZSEC_NONE. Not every service can look into a locked collection, so nothing found there is not "nothing there": it is opened.
// `collection` gets where a new entry goes, unlocked, or "/".
static int32_t find(wire *l, const who *w, char item[PATH], char collection[PATH]) {
    bool locked = false;
    int32_t rc = search(l, w, item, &locked);
    if (rc == ZSEC_NONE) {
        if ((rc = chosen(l, collection))) return rc;
        if (!strcmp(collection, "/")) return ZSEC_NONE;
        if ((rc = is_locked(l, collection, &locked))) return rc;
        if (!locked) return ZSEC_NONE;
        if (!(rc = unlock(l, collection))) rc = search(l, w, item, &locked);
        else return rc == ZSEC_NONE ? failed(l, "Unlock") : rc;
    }
    if (rc || !locked) return rc;
    rc = unlock(l, item);
    return rc == ZSEC_NONE ? failed(l, "Unlock") : rc;
}

// The bytes of the secret in `m`, which are wiped with `out` NULL and else copied.
static int32_t secret_in(void *m, uint8_t *out, size_t cap, uint64_t *len) {
    bus_iter at, part, bytes;
    if (!bus.dbus_message_iter_init(m, &at)) return ZSEC_FAILED;
    while (!is(&at, 'r')) if (!bus.dbus_message_iter_next(&at)) return ZSEC_FAILED;
    bus.dbus_message_iter_recurse(&at, &part);
    for (int i = 0; i < 2; i++) if (!bus.dbus_message_iter_next(&part)) return ZSEC_FAILED;
    if (!is(&part, 'a') || bus.dbus_message_iter_get_element_type(&part) != 'y') return ZSEC_FAILED;
    bus.dbus_message_iter_recurse(&part, &bytes);
    uint8_t *p = NULL;
    int n = 0;
    bus.dbus_message_iter_get_fixed_array(&bytes, &p, &n);
    if (!p || n <= 0) n = 0;
    if (!out) { if (n) explicit_bzero(p, (size_t)n); return ZSEC_OK; }
    if ((size_t)n > cap) return ZSEC_TOO_LARGE;
    if (n) memcpy(out, p, (size_t)n);
    *len = (uint64_t)n;
    return ZSEC_OK;
}

static int32_t read_item(wire *l, const char *item, uint8_t *out, size_t cap, uint64_t *len) {
    bus_iter args;
    const char *session = l->session;
    void *m = call(item, IFACE "Item", "GetSecret", &args), *reply = NULL;
    if (m) bus.dbus_message_iter_append_basic(&args, 'o', &session);
    int32_t rc = ask(l, m, &reply);
    if (rc) return rc;
    rc = secret_in(reply, out, cap, len);
    secret_in(reply, NULL, 0, NULL);
    bus.dbus_message_unref(reply);
    return rc == ZSEC_FAILED ? failed(l, "GetSecret") : rc;
}

static void put_secret(bus_iter *to, wire *l, const uint8_t *value, size_t len) {
    bus_iter parts, bytes;
    const char *session = l->session, *type = "application/octet-stream";
    static const uint8_t none[1];
    const uint8_t *p = len ? value : none;
    bus.dbus_message_iter_open_container(to, 'r', NULL, &parts);
    bus.dbus_message_iter_append_basic(&parts, 'o', &session);
    bus.dbus_message_iter_open_container(&parts, 'a', "y", &bytes);
    bus.dbus_message_iter_close_container(&parts, &bytes);
    bus.dbus_message_iter_open_container(&parts, 'a', "y", &bytes);
    bus.dbus_message_iter_append_fixed_array(&bytes, 'y', &p, (int)len);
    bus.dbus_message_iter_close_container(&parts, &bytes);
    bus.dbus_message_iter_append_basic(&parts, 's', &type);
    bus.dbus_message_iter_close_container(to, &parts);
}

// `ask` for a message with a secret in it.
static int32_t send_secret(wire *l, void *m, void **reply) {
    if (!m) return failed(l, "no memory");
    bus_error e;
    bus.dbus_error_init(&e);
    *reply = bus.dbus_connection_send_with_reply_and_block(l->c, m, ANSWER_MS, &e);
    secret_in(m, NULL, 0, NULL);
    bus.dbus_message_unref(m);
    int32_t rc = *reply ? ZSEC_OK : refused(l, &e);
    bus.dbus_error_free(&e);
    return rc;
}

static void variant(bus_iter *to, const char *type, const char *text, const who *w) {
    bus_iter any;
    bus.dbus_message_iter_open_container(to, 'v', type, &any);
    if (w) attributes(&any, w);
    else bus.dbus_message_iter_append_basic(&any, 's', &text);
    bus.dbus_message_iter_close_container(to, &any);
}

static void property(bus_iter *dict, const char *key, const char *type, const char *text, const who *w) {
    bus_iter row;
    bus.dbus_message_iter_open_container(dict, 'e', NULL, &row);
    bus.dbus_message_iter_append_basic(&row, 's', &key);
    variant(&row, type, text, w);
    bus.dbus_message_iter_close_container(dict, &row);
}

// The first collection of a person who has none. The service asks for its password.
static int32_t make_collection(wire *l, char path[PATH]) {
    bus_iter args, dict;
    const char *alias = "default";
    void *m = call(ROOT, IFACE "Service", "CreateCollection", &args), *reply = NULL;
    if (m) {
        bus.dbus_message_iter_open_container(&args, 'a', "{sv}", &dict);
        property(&dict, IFACE "Collection.Label", "s", "Default keyring", NULL);
        bus.dbus_message_iter_close_container(&args, &dict);
        bus.dbus_message_iter_append_basic(&args, 's', &alias);
    }
    int32_t rc = ask(l, m, &reply);
    if (rc) return rc;
    rc = failed(l, "CreateCollection");
    if (bus.dbus_message_iter_init(reply, &args)) {
        take_path(&args, path);
        if (bus.dbus_message_iter_next(&args)) rc = settle(l, &args, path);
        if (!rc && (!*path || !strcmp(path, "/"))) rc = ZSEC_DENIED;
    }
    bus.dbus_message_unref(reply);
    return rc;
}

static int32_t replace(wire *l, const char *item, const who *w, const uint8_t *value, size_t len) {
    bus_iter args;
    void *m = call(item, IFACE "Item", "SetSecret", &args), *reply = NULL;
    if (m) put_secret(&args, l, value, len);
    int32_t rc = send_secret(l, m, &reply);
    if (rc) return rc;
    bus.dbus_message_unref(reply);
    if (!*w->label) return ZSEC_OK;
    // The secret is kept; an old label is no reason to say otherwise.
    const char *iface = IFACE "Item", *what = "Label";
    if ((m = call(item, BUS ".Properties", "Set", &args))) {
        bus.dbus_message_iter_append_basic(&args, 's', &iface);
        bus.dbus_message_iter_append_basic(&args, 's', &what);
        variant(&args, "s", w->label, NULL);
        if (!ask(l, m, &reply)) bus.dbus_message_unref(reply);
        else if (l->why_cap) *l->why = 0;
    }
    return ZSEC_OK;
}

static int32_t create(wire *l, const char *collection, const who *w, const uint8_t *value, size_t len) {
    bus_iter args, dict;
    const uint32_t yes = 1;
    void *m = call(collection, IFACE "Collection", "CreateItem", &args), *reply = NULL;
    if (m) {
        bus.dbus_message_iter_open_container(&args, 'a', "{sv}", &dict);
        property(&dict, IFACE "Item.Label", "s", *w->label ? w->label : w->app, NULL);
        property(&dict, IFACE "Item.Attributes", "a{ss}", NULL, w);
        bus.dbus_message_iter_close_container(&args, &dict);
        put_secret(&args, l, value, len);
        bus.dbus_message_iter_append_basic(&args, 'b', &yes);
    }
    int32_t rc = send_secret(l, m, &reply);
    if (rc) return rc;
    char made[PATH] = "";
    rc = failed(l, "CreateItem");
    if (bus.dbus_message_iter_init(reply, &args)) {
        take_path(&args, made);
        if (bus.dbus_message_iter_next(&args)) rc = settle(l, &args, made);
    }
    bus.dbus_message_unref(reply);
    return rc;
}

static int32_t remove_item(wire *l, const char *item) {
    bus_iter args;
    void *reply = NULL;
    int32_t rc = ask(l, call(item, IFACE "Item", "Delete", &args), &reply);
    if (rc) return rc;
    char gone[PATH];
    rc = bus.dbus_message_iter_init(reply, &args) ? settle(l, &args, gone) : failed(l, "Delete");
    bus.dbus_message_unref(reply);
    return rc;
}

// ---- What Blood calls ----

typedef struct { wire l; who w; char app[257], name[1025], label[1025]; } visit;

static bool text(char *to, size_t cap, const uint8_t *from, size_t len) {
    if (len >= cap) return false;
    if (len) memcpy(to, from, len);
    to[len] = 0;
    // libdbus ends the program for a text that is not one.
    return strlen(to) == len && bus.dbus_validate_utf8(to, NULL);
}

static int32_t arrive(visit *v, const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, const uint8_t *label, size_t label_len, uint8_t *why, size_t why_cap) {
    v->l = (wire){ .why = why, .why_cap = why_cap };
    int32_t rc = enter(&v->l);
    if (rc) return rc;
    if (!text(v->app, sizeof v->app, app, app_len) || !text(v->name, sizeof v->name, name, name_len) || !text(v->label, sizeof v->label, label, label_len)) return failed(&v->l, "not UTF-8");
    v->w = (who){ v->app, v->name, v->label };
    return ZSEC_OK;
}

int32_t zsec_get(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *out, size_t cap, uint64_t *len, uint8_t *why, size_t why_cap) {
    visit v;
    char item[PATH], collection[PATH];
    int32_t rc = arrive(&v, app, app_len, name, name_len, NULL, 0, why, why_cap);
    if (!rc) rc = find(&v.l, &v.w, item, collection);
    if (!rc) rc = read_item(&v.l, item, out, cap, len);
    leave(&v.l);
    return rc;
}

int32_t zsec_set(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, const uint8_t *label, size_t label_len, const uint8_t *value, size_t value_len,
                 uint8_t *why, size_t why_cap) {
    visit v;
    char item[PATH], collection[PATH] = "/";
    int32_t rc = arrive(&v, app, app_len, name, name_len, label, label_len, why, why_cap);
    if (!rc) {
        rc = find(&v.l, &v.w, item, collection);
        if (!rc) rc = replace(&v.l, item, &v.w, value, value_len);
        else if (rc == ZSEC_NONE) {
            rc = strcmp(collection, "/") ? ZSEC_OK : make_collection(&v.l, collection);
            if (!rc) rc = create(&v.l, collection, &v.w, value, value_len);
        }
    }
    leave(&v.l);
    return rc == ZSEC_NONE ? failed(&v.l, "the entry went away") : rc;
}

int32_t zsec_delete(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *why, size_t why_cap) {
    visit v;
    char item[PATH], collection[PATH];
    int32_t rc = arrive(&v, app, app_len, name, name_len, NULL, 0, why, why_cap);
    bool some = false;
    // Two collections may hold one each; a service that never says "gone" ends the loop too.
    for (int i = 0; i < 16 && !rc; i++) {
        rc = find(&v.l, &v.w, item, collection);
        if (!rc) rc = remove_item(&v.l, item);
        if (!rc) some = true;
    }
    leave(&v.l);
    return rc == ZSEC_NONE && some ? ZSEC_OK : rc;
}

int32_t zsec_available(void) {
    wire l = { 0 };
    if (!connect_bus(&l)) return 0;
    bool there = bus.dbus_bus_name_has_owner(l.c, SERVICE, NULL) != 0;
    if (!there) {
        // Nobody has asked yet: the bus starts it for the first who does.
        bus_iter args, names;
        void *m = bus.dbus_message_new_method_call(BUS, "/org/freedesktop/DBus", BUS, "ListActivatableNames"), *reply = NULL;
        if (!ask(&l, m, &reply)) {
            if (bus.dbus_message_iter_init(reply, &args) && is(&args, 'a')) {
                bus.dbus_message_iter_recurse(&args, &names);
                for (; !there && is(&names, 's'); bus.dbus_message_iter_next(&names)) {
                    const char *name = "";
                    bus.dbus_message_iter_get_basic(&names, &name);
                    there = !strcmp(name, SERVICE);
                }
            }
            bus.dbus_message_unref(reply);
        }
    }
    leave(&l);
    return there;
}

int32_t zsec_on_window_thread(void) {
    if (!ZSEC_DEBUG || (pid_t)syscall(SYS_gettid) != getpid()) return 0;
    // The window host opens the library of Wayland with the first window.
    void *wayland = dlopen("libwayland-client.so.0", RTLD_LAZY | RTLD_NOLOAD);
    if (wayland) dlclose(wayland);
    if (wayland) fputs(ZSEC_WINDOW_THREAD, stderr);
    return wayland != NULL;
}
#else
typedef int zsec_no_secret_service;
#endif
