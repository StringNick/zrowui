// WebView v1 (docs/decisions/webview.md, W2-5): C interface between platform/macos/webview.zig,
// platform/macos/webview.m (lazy dlopen WebKit engine), and platform/macos/window_webview.m (ZrView hitTest & AX).
// Hidden symbols only; never exported from the native shared library.
#pragma once
#include <stdint.h>
#include <stddef.h>

#define ZRW_WV_HIDDEN __attribute__((visibility("hidden")))

typedef struct zrw_webview_handle zrw_webview_handle;

typedef struct zrw_webview_header {
    const uint8_t *name;
    uint32_t name_len;
    const uint8_t *value;
    uint32_t value_len;
} zrw_webview_header;

typedef struct zrw_webview_callbacks {
    void (*on_event)(void *table, uint32_t index, uint32_t gen, uint32_t kind, uint32_t flags, uint32_t a, uint64_t req_id, double value, const uint8_t *bytes, uint32_t len);
    int (*check_nav)(void *table, uint32_t index, uint32_t gen, const uint8_t *url, uint32_t len, uint32_t is_main, uint32_t is_popup);
    int (*on_message)(void *table, uint32_t index, uint32_t gen, const uint8_t *origin, uint32_t origin_len, const uint8_t *json, uint32_t json_len);
    void (*on_terminated)(void *table, uint32_t index, uint32_t gen, uint32_t reason);
    void (*on_snapshot)(void *table, uint32_t index, uint32_t gen, uint32_t w, uint32_t h, const uint8_t *rgba, uint32_t len);
} zrw_webview_callbacks;

typedef struct zrw_webview_create_params {
    uint64_t window_id;
    void *table;
    zrw_webview_callbacks callbacks;
    uint32_t slot_index;
    uint32_t slot_generation;
    uint32_t source_kind;
    uint32_t profile_kind;
    uint32_t flags;
    double zoom;
    const uint8_t *source;
    uint32_t source_len;
    const uint8_t *base_url;
    uint32_t base_url_len;
    const zrw_webview_header *headers;
    uint32_t header_count;
    const uint8_t *user_agent;
    uint32_t user_agent_len;
    const uint8_t *profile_name;
    uint32_t profile_name_len;
    const uint8_t *script_after;
    uint32_t script_after_len;
    const uint8_t *script_before;
    uint32_t script_before_len;
} zrw_webview_create_params;

typedef struct zrw_webview_sync_item {
    void *handle;
    float x;
    float y;
    float w;
    float h;
    float clip_x;
    float clip_y;
    float clip_w;
    float clip_h;
    uint8_t visible;
    uint8_t frozen;
    uint8_t reserved[2];
} zrw_webview_sync_item;

// Implemented in platform/macos/webview.m.
ZRW_WV_HIDDEN int zrw_webview_create(const zrw_webview_create_params *params, zrw_webview_handle **out);
ZRW_WV_HIDDEN void zrw_webview_destroy(zrw_webview_handle *h, uint64_t window_id);
ZRW_WV_HIDDEN int zrw_webview_load(zrw_webview_handle *h, uint32_t source_kind, const uint8_t *source, uint32_t source_len, const uint8_t *base_url, uint32_t base_url_len, const zrw_webview_header *headers, uint32_t header_count);
ZRW_WV_HIDDEN int zrw_webview_command(zrw_webview_handle *h, uint32_t cmd, uint64_t request_id, double fval, const uint8_t *bytes, uint32_t len, const uint8_t *origin, uint32_t origin_len);
ZRW_WV_HIDDEN void zrw_webview_sync_window(uint64_t window_id, const zrw_webview_sync_item *items, uint32_t count);
ZRW_WV_HIDDEN void zrw_webview_window_layer_count(uint64_t window_id, uint32_t count);
ZRW_WV_HIDDEN void zrw_webview_request_snapshot(zrw_webview_handle *h, void *table, uint32_t slot_index, uint32_t slot_generation);
ZRW_WV_HIDDEN void zrw_webview_open_external_url(const uint8_t *url, uint32_t len);
ZRW_WV_HIDDEN uint32_t zrw_webview_loaded_images(void);
ZRW_WV_HIDDEN void *zrw_webview_ax_object(void *handle);
ZRW_WV_HIDDEN void zrw_webview_test_terminate(zrw_webview_handle *h);
