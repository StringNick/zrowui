#include "linux_dl_bridge.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

// Portable host stub for macOS arm64 builds/tests of zrowui_platform_linux.
// All Linux-only desktop/kernel backends honestly return UNAVAILABLE.

int32_t zr_linux_clock_monotonic_ns(uint64_t *out_ns) {
    if (out_ns == NULL) return ZR_LINUX_ERR_INVALID;
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return ZR_LINUX_ERR_UNAVAILABLE;
    *out_ns = (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
    return ZR_LINUX_OK;
}

int32_t zr_linux_clock_raw_ns(uint64_t *out_ns) {
    if (out_ns == NULL) return ZR_LINUX_ERR_INVALID;
    return ZR_LINUX_ERR_UNAVAILABLE;
}

int32_t zr_linux_getenv(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    if (out_len == NULL || name == NULL || name_len == 0) return ZR_LINUX_ERR_INVALID;
    *out_len = 0;
    (void)out;
    (void)out_cap;
    return ZR_LINUX_ERR_UNAVAILABLE;
}

int32_t zr_linux_getpid(void) { return (int32_t)getpid(); }
uint32_t zr_linux_getuid(void) { return (uint32_t)getuid(); }

int32_t zr_linux_access(const uint8_t *path, size_t path_len, int32_t mode) {
    (void)path; (void)path_len; (void)mode;
    return ZR_LINUX_ERR_UNAVAILABLE;
}

int32_t zr_linux_readlink(const uint8_t *path, size_t path_len, uint8_t *out, size_t out_cap, size_t *out_len) {
    (void)path; (void)path_len; (void)out; (void)out_cap;
    if (out_len != NULL) *out_len = 0;
    return ZR_LINUX_ERR_UNAVAILABLE;
}

int32_t zr_linux_rename_noreplace(
    int32_t old_dirfd, const uint8_t *old_name, size_t old_len,
    int32_t new_dirfd, const uint8_t *new_name, size_t new_len
) {
    (void)old_dirfd; (void)old_name; (void)old_len;
    (void)new_dirfd; (void)new_name; (void)new_len;
    return ZR_LINUX_ERR_UNAVAILABLE;
}

uint32_t zr_linux_dl_probe_mask(void) { return 0; }

// Wayland stubs.
int32_t zr_linux_wl_load(const uint8_t *soname, size_t soname_len) {
    (void)soname; (void)soname_len;
    return ZR_LINUX_ERR_UNAVAILABLE;
}
uint64_t zr_linux_wl_display_connect(const uint8_t *display_name, size_t name_len) {
    (void)display_name; (void)name_len;
    return 0;
}
void zr_linux_wl_display_disconnect(uint64_t display) { (void)display; }
int32_t zr_linux_wl_display_get_fd(uint64_t display) { (void)display; return -1; }
int32_t zr_linux_wl_display_prepare_read(uint64_t display) { (void)display; return -1; }
int32_t zr_linux_wl_display_read_events(uint64_t display) { (void)display; return -1; }
void zr_linux_wl_display_cancel_read(uint64_t display) { (void)display; }
int32_t zr_linux_wl_display_dispatch_pending(uint64_t display) { (void)display; return -1; }
int32_t zr_linux_wl_display_flush(uint64_t display) { (void)display; return -1; }
int32_t zr_linux_wl_display_get_error(uint64_t display) { (void)display; return -1; }
uint32_t zr_linux_wl_proxy_get_id(uint64_t proxy) { (void)proxy; return 0; }
uint32_t zr_linux_wl_proxy_get_version(uint64_t proxy) { (void)proxy; return 0; }
void zr_linux_wl_proxy_destroy(uint64_t proxy) { (void)proxy; }

// XKB stubs.
int32_t zr_linux_xkb_load(const uint8_t *soname, size_t soname_len) {
    (void)soname; (void)soname_len;
    return ZR_LINUX_ERR_UNAVAILABLE;
}
uint64_t zr_linux_xkb_context_new(int32_t flags) { (void)flags; return 0; }
void zr_linux_xkb_context_unref(uint64_t ctx) { (void)ctx; }
uint64_t zr_linux_xkb_keymap_from_fd(uint64_t ctx, int32_t fd, uint32_t size) {
    (void)ctx; (void)fd; (void)size; return 0;
}
void zr_linux_xkb_keymap_unref(uint64_t keymap) { (void)keymap; }
uint32_t zr_linux_xkb_keymap_mod_get_index(uint64_t keymap, const uint8_t *name, size_t name_len) {
    (void)keymap; (void)name; (void)name_len; return 0xFFFFFFFFu;
}
int32_t zr_linux_xkb_keymap_key_repeats(uint64_t keymap, uint32_t xkb_code) {
    (void)keymap; (void)xkb_code; return 0;
}
uint64_t zr_linux_xkb_state_new(uint64_t keymap) { (void)keymap; return 0; }
void zr_linux_xkb_state_unref(uint64_t state) { (void)state; }
int32_t zr_linux_xkb_state_update_mask(
    uint64_t state, uint32_t depressed, uint32_t latched, uint32_t locked,
    uint32_t dep_layout, uint32_t lat_layout, uint32_t locked_layout
) {
    (void)state; (void)depressed; (void)latched; (void)locked;
    (void)dep_layout; (void)lat_layout; (void)locked_layout;
    return 0;
}
uint32_t zr_linux_xkb_state_key_get_one_sym(uint64_t state, uint32_t xkb_code) {
    (void)state; (void)xkb_code; return 0;
}
int32_t zr_linux_xkb_state_key_get_utf8(uint64_t state, uint32_t xkb_code, uint8_t *out, size_t out_cap) {
    (void)state; (void)xkb_code; (void)out; (void)out_cap; return 0;
}
uint32_t zr_linux_xkb_state_serialize_mods(uint64_t state, int32_t components) {
    (void)state; (void)components; return 0;
}
uint32_t zr_linux_xkb_state_serialize_layout(uint64_t state, int32_t components) {
    (void)state; (void)components; return 0;
}
uint64_t zr_linux_xkb_compose_table_from_locale(uint64_t ctx, const uint8_t *locale, size_t locale_len) {
    (void)ctx; (void)locale; (void)locale_len; return 0;
}
void zr_linux_xkb_compose_table_unref(uint64_t table) { (void)table; }
uint64_t zr_linux_xkb_compose_state_new(uint64_t table) { (void)table; return 0; }
void zr_linux_xkb_compose_state_unref(uint64_t state) { (void)state; }
int32_t zr_linux_xkb_compose_state_feed(uint64_t state, uint32_t keysym) {
    (void)state; (void)keysym; return 0;
}
void zr_linux_xkb_compose_state_reset(uint64_t state) { (void)state; }
int32_t zr_linux_xkb_compose_state_get_status(uint64_t state) { (void)state; return 0; }
int32_t zr_linux_xkb_compose_state_get_utf8(uint64_t state, uint8_t *out, size_t out_cap) {
    (void)state; (void)out; (void)out_cap; return 0;
}
int32_t zr_linux_xkb_keysym_to_utf8(uint32_t keysym, uint8_t *out, size_t out_cap) {
    (void)keysym; (void)out; (void)out_cap; return 0;
}

// GIO / GDBus stubs.
int32_t zr_linux_gio_load(const uint8_t *gio_soname, size_t soname_len) {
    (void)gio_soname; (void)soname_len;
    return ZR_LINUX_ERR_UNAVAILABLE;
}
int32_t zr_linux_gio_bus_get_sync(int32_t bus_type, uint64_t *out_conn) {
    (void)bus_type;
    if (out_conn != NULL) *out_conn = 0;
    return ZR_LINUX_ERR_UNAVAILABLE;
}
void zr_linux_gio_object_unref(uint64_t obj) { (void)obj; }
int32_t zr_linux_gio_unique_name(uint64_t conn, uint8_t *out, size_t out_cap, size_t *out_len) {
    (void)conn; (void)out; (void)out_cap;
    if (out_len != NULL) *out_len = 0;
    return ZR_LINUX_ERR_UNAVAILABLE;
}
int32_t zr_linux_gio_launch_default_uri(const uint8_t *uri, size_t uri_len) {
    (void)uri; (void)uri_len;
    return ZR_LINUX_ERR_UNAVAILABLE;
}
int32_t zr_linux_gio_main_context_iteration(int32_t may_block) {
    (void)may_block;
    return 0;
}
int32_t zr_linux_gio_variant_is_object_path(const uint8_t *path, size_t path_len) {
    (void)path; (void)path_len;
    return ZR_LINUX_ERR_UNAVAILABLE;
}

// Loop / watch / lock / updater / install stubs.
int zl_is_main(void) { return 1; }
int zl_wake(void) { return -1; }
int zl_trigger(void *user, uint32_t reason, uint32_t arg) { (void)user; (void)reason; (void)arg; return -1; }
int zl_trigger_any(uint32_t reason) { (void)reason; return -1; }
void zl_arm_grace(uint32_t ms) { (void)ms; }
int zl_after(uint32_t ms) { (void)ms; return -1; }
void zl_after_cancel(void) {}
void zl_display_detach(void) {}
int zl_display_attached(void) { return 0; }
int zl_watch_fd(uint32_t slot, int32_t fd, uint32_t want_write) { (void)slot; (void)fd; (void)want_write; return -2; }
int zl_watch_proc(uint32_t slot, int32_t pid) { (void)slot; (void)pid; return -2; }
int zl_watch_arm(uint32_t slot) { (void)slot; return -2; }
int zl_watch_cancel_begin(uint32_t slot) { (void)slot; return 0; }
uint64_t zl_watch_cancel_wait(uint64_t slots) { (void)slots; return 0; }
uint64_t zl_watch_ready_mask(void) { return 0; }
int zl_watch_take(uint32_t slot) { (void)slot; return 0; }
int zl_thread_unwatch(void) { return 1; }
int zl_thread_watch_matches(const void *token) { (void)token; return 0; }

int zr_update_package_pin(void) { return 0; }
int zr_update_space_blocks(uint64_t blocks, uint64_t block_size, uint64_t *out) {
    if (out == NULL || block_size == 0) return 1;
    if (blocks > UINT64_MAX / block_size) return 2;
    *out = blocks * block_size;
    return 0;
}
int zr_update_space_available(int fd, uint64_t *out) {
    (void)fd;
    if (out != NULL) *out = 0;
    return 1;
}
int32_t zr_install_health_sender_open(const void *owner) { (void)owner; return 1; }
int32_t zr_install_health_sender_confirm(const void *owner) { (void)owner; return 1; }
int32_t zr_install_health_sender_close(const void *owner) { (void)owner; return 1; }
int zr_install_peer_cred(int sock_fd, int32_t *out_pid, uint32_t *out_uid) {
    (void)sock_fd;
    if (out_pid != NULL) *out_pid = -1;
    if (out_uid != NULL) *out_uid = 0;
    return -1;
}
