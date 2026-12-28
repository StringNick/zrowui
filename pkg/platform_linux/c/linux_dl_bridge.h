#ifndef ZROWUI_LINUX_DL_BRIDGE_H
#define ZROWUI_LINUX_DL_BRIDGE_H

#include <stddef.h>
#include <stdint.h>

// Status codes shared between linux_dl_bridge.c, linux_host_stub.c, and Blood.
enum {
    ZR_LINUX_OK = 0,
    ZR_LINUX_ERR_UNAVAILABLE = -3,
    ZR_LINUX_ERR_FAILED = -4,
    ZR_LINUX_ERR_INVALID = -5,
    ZR_LINUX_ERR_TOO_LARGE = -6,
    ZR_LINUX_ERR_TIMEOUT = -7,
    ZR_LINUX_ERR_LOST = -8,
};

// Monotonic clocks & basic POSIX queries (no desktop link-time libraries).
int32_t zr_linux_clock_monotonic_ns(uint64_t *out_ns);
int32_t zr_linux_clock_raw_ns(uint64_t *out_ns);
int32_t zr_linux_getenv(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap, size_t *out_len);
int32_t zr_linux_getpid(void);
uint32_t zr_linux_getuid(void);
int32_t zr_linux_access(const uint8_t *path, size_t path_len, int32_t mode);
int32_t zr_linux_readlink(const uint8_t *path, size_t path_len, uint8_t *out, size_t out_cap, size_t *out_len);
int32_t zr_linux_rename_noreplace(
    int32_t old_dirfd,
    const uint8_t *old_name,
    size_t old_len,
    int32_t new_dirfd,
    const uint8_t *new_name,
    size_t new_len
);

// Dynamic loader probes (returns bitmask: 1=glib, 2=gobject, 4=gio, 8=wayland, 16=xkb).
uint32_t zr_linux_dl_probe_mask(void);

// libwayland-client.so.0 dynamic bridge (zero @indirect in Blood).
int32_t zr_linux_wl_load(const uint8_t *soname, size_t soname_len);
uint64_t zr_linux_wl_display_connect(const uint8_t *display_name, size_t name_len);
void zr_linux_wl_display_disconnect(uint64_t display);
int32_t zr_linux_wl_display_get_fd(uint64_t display);
int32_t zr_linux_wl_display_prepare_read(uint64_t display);
int32_t zr_linux_wl_display_read_events(uint64_t display);
void zr_linux_wl_display_cancel_read(uint64_t display);
int32_t zr_linux_wl_display_dispatch_pending(uint64_t display);
int32_t zr_linux_wl_display_flush(uint64_t display);
int32_t zr_linux_wl_display_get_error(uint64_t display);
uint32_t zr_linux_wl_proxy_get_id(uint64_t proxy);
uint32_t zr_linux_wl_proxy_get_version(uint64_t proxy);
void zr_linux_wl_proxy_destroy(uint64_t proxy);

// libxkbcommon.so.0 dynamic bridge.
int32_t zr_linux_xkb_load(const uint8_t *soname, size_t soname_len);
uint64_t zr_linux_xkb_context_new(int32_t flags);
void zr_linux_xkb_context_unref(uint64_t ctx);
uint64_t zr_linux_xkb_keymap_from_fd(uint64_t ctx, int32_t fd, uint32_t size);
void zr_linux_xkb_keymap_unref(uint64_t keymap);
uint32_t zr_linux_xkb_keymap_mod_get_index(uint64_t keymap, const uint8_t *name, size_t name_len);
int32_t zr_linux_xkb_keymap_key_repeats(uint64_t keymap, uint32_t xkb_code);
uint64_t zr_linux_xkb_state_new(uint64_t keymap);
void zr_linux_xkb_state_unref(uint64_t state);
int32_t zr_linux_xkb_state_update_mask(
    uint64_t state,
    uint32_t depressed,
    uint32_t latched,
    uint32_t locked,
    uint32_t dep_layout,
    uint32_t lat_layout,
    uint32_t locked_layout
);
uint32_t zr_linux_xkb_state_key_get_one_sym(uint64_t state, uint32_t xkb_code);
int32_t zr_linux_xkb_state_key_get_utf8(uint64_t state, uint32_t xkb_code, uint8_t *out, size_t out_cap);
uint32_t zr_linux_xkb_state_serialize_mods(uint64_t state, int32_t components);
uint32_t zr_linux_xkb_state_serialize_layout(uint64_t state, int32_t components);
uint64_t zr_linux_xkb_compose_table_from_locale(uint64_t ctx, const uint8_t *locale, size_t locale_len);
void zr_linux_xkb_compose_table_unref(uint64_t table);
uint64_t zr_linux_xkb_compose_state_new(uint64_t table);
void zr_linux_xkb_compose_state_unref(uint64_t state);
int32_t zr_linux_xkb_compose_state_feed(uint64_t state, uint32_t keysym);
void zr_linux_xkb_compose_state_reset(uint64_t state);
int32_t zr_linux_xkb_compose_state_get_status(uint64_t state);
int32_t zr_linux_xkb_compose_state_get_utf8(uint64_t state, uint8_t *out, size_t out_cap);
int32_t zr_linux_xkb_keysym_to_utf8(uint32_t keysym, uint8_t *out, size_t out_cap);

// GLib / GObject / GIO / GDBus dynamic bridge.
int32_t zr_linux_gio_load(const uint8_t *gio_soname, size_t soname_len);
int32_t zr_linux_gio_bus_get_sync(int32_t bus_type, uint64_t *out_conn);
void zr_linux_gio_object_unref(uint64_t obj);
int32_t zr_linux_gio_unique_name(uint64_t conn, uint8_t *out, size_t out_cap, size_t *out_len);
int32_t zr_linux_gio_launch_default_uri(const uint8_t *uri, size_t uri_len);
int32_t zr_linux_gio_main_context_iteration(int32_t may_block);
int32_t zr_linux_gio_variant_is_object_path(const uint8_t *path, size_t path_len);

#endif
