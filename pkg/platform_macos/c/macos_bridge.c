#include "macos_bridge.h"

#include <CoreFoundation/CoreFoundation.h>
#include <dispatch/dispatch.h>
#include <mach-o/dyld.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include "assembler_metadata.h"
#include "coretext.h"
#include "imageio.h"
#include "install_app_parent.h"
#include "loop.h"
#include "media.h"
#include "os_internal.h"
#include "pdfio.h"
#include "prewarm.h"
#include "scalar_metric.h"
#include "services.h"
#include "stall.h"
#include "thread_watch.h"
#include "update_http.h"
#include "update_signature.h"
#include "vm_tags.h"
#include "webview.h"
#include "window.h"

// External shim entry points without dedicated headers.
typedef struct {
    uint32_t dark, high_contrast, reduce_transparency, reduce_motion;
    uint32_t accent_valid, accent_rgb, color_mask;
    uint32_t colors[21];
} zap_state;
extern int zap_read(zap_state *out);
extern int zap_locale_observe(void (*cb)(void *), void *user);
extern void zap_locale_unobserve(void *user);
extern int zap_observe(void (*cb)(void *), void *user);
extern void zap_unobserve(void *user);
extern int zap_observed(void);

extern uint32_t zs_screens_list(void *out, uint32_t cap);
extern int zs_screens_observe(void (*changed)(void *), void *user);
extern void zs_screens_unobserve(void);

extern int za_new(const uint8_t *bytes, uint32_t len, void **out);
extern int za_play(void *player, uint64_t handle, uint64_t gen,
                   void (*sink)(void *, uint64_t, uint64_t, uint32_t), void *user);
extern void za_pause(void *player);
extern void za_stop(void *player);
extern void za_set(void *player, uint32_t op, float value);
extern void za_free(void *player);

extern int zs_hotkeys_install(void (*fire)(void *, uint32_t, uint32_t, uint64_t), void *user);
extern void zs_hotkeys_uninstall(void);
extern int zs_hotkey_register(uint32_t slot, uint32_t keycode, uint32_t mods);
extern void zs_hotkey_unregister(uint32_t slot);
extern int zs_hotkey_layout_code(uint32_t ch);
extern uint32_t zs_hotkey_count(void);

extern int zs_login_item_status(void);
extern int zs_login_item_set(int on);

extern int zs_color_sampler_start(uint64_t token,
                                  void (*done)(void *, uint64_t, int32_t, uint32_t, float, float, float),
                                  void *user);
extern void zs_color_sampler_cancel(uint64_t token);
extern void zs_color_sampler_stop(void);

extern void zs_drag_out_settle_promise(uint64_t ticket, int ok);
extern void zs_drag_out_stop(void);

extern int zr_update_package_pin(void);
extern int zr_update_space_available(int fd, uint64_t *out);

static char *dup_cstr(const uint8_t *s, size_t len) {
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    if (len > 0 && s) memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

static size_t copy_bytes_clamp(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap) {
    if (!src || src_len == 0 || !dst || dst_cap == 0) return 0;
    size_t n = src_len < dst_cap ? src_len : dst_cap;
    memcpy(dst, src, n);
    return n;
}

// ---- Clock / Prewarm / VM tags ----
uint64_t zmb_clock_uptime_raw_ns(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

int32_t zmb_prewarm_step(uint32_t *remaining) {
    uint32_t r = 0;
    int rc = zp_prewarm_step(&r);
    if (remaining) *remaining = r;
    return rc;
}

int32_t zmb_vm_tags_walk(void *out_256_tags, size_t out_len) {
    if (!out_256_tags || out_len < ZR_VM_TAGS) return -1;
    return zr_vm_tags_walk((zr_vm_tag *)out_256_tags);
}

// ---- Locale ----
uint64_t zmb_locale_preferred(uint8_t *out, size_t out_len) {
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    if (!langs) return 0;
    CFIndex count = CFArrayGetCount(langs);
    size_t written = 0;
    for (CFIndex i = 0; i < count; i++) {
        CFStringRef tag = (CFStringRef)CFArrayGetValueAtIndex(langs, i);
        if (!tag) continue;
        char buf[64];
        if (!CFStringGetCString(tag, buf, (CFIndex)sizeof(buf), kCFStringEncodingUTF8)) continue;
        size_t n = strnlen(buf, sizeof(buf));
        if (n == 0) continue;
        size_t need = n + (written != 0 ? 1 : 0);
        if (written + need > out_len) break;
        if (written != 0 && out) out[written++] = '\n';
        if (out) memcpy(out + written, buf, n);
        written += n;
    }
    CFRelease(langs);
    return (uint64_t)written;
}

uint64_t zmb_locale_first(uint8_t *out, size_t out_len) {
    CFArrayRef langs = CFLocaleCopyPreferredLanguages();
    if (!langs) return 0;
    size_t written = 0;
    if (CFArrayGetCount(langs) > 0) {
        CFStringRef first = (CFStringRef)CFArrayGetValueAtIndex(langs, 0);
        if (first) {
            char buf[64];
            if (CFStringGetCString(first, buf, (CFIndex)sizeof(buf), kCFStringEncodingUTF8)) {
                size_t n = strnlen(buf, sizeof(buf));
                written = copy_bytes_clamp((const uint8_t *)buf, n, out, out_len);
            }
        }
    }
    CFRelease(langs);
    return (uint64_t)written;
}

int32_t zmb_locale_observe(uint64_t cb_fn, uint64_t user) {
    return zap_locale_observe((void (*)(void *))(uintptr_t)cb_fn, (void *)(uintptr_t)user);
}

void zmb_locale_unobserve(uint64_t user) {
    zap_locale_unobserve((void *)(uintptr_t)user);
}

// ---- Appearance & Screens ----
int32_t zmb_appearance_read(void *out_raw) {
    if (!out_raw) return -1;
    return zap_read((zap_state *)out_raw);
}

int32_t zmb_appearance_observe(uint64_t cb_fn, uint64_t user) {
    return zap_observe((void (*)(void *))(uintptr_t)cb_fn, (void *)(uintptr_t)user);
}

void zmb_appearance_unobserve(uint64_t user) {
    zap_unobserve((void *)(uintptr_t)user);
}

int32_t zmb_appearance_observed(void) {
    return zap_observed();
}

uint32_t zmb_screens_list(void *out_raw, size_t out_len, uint32_t cap) {
    size_t max_len = out_len < (size_t)UINT32_MAX ? out_len : (size_t)UINT32_MAX;
    uint32_t eff_cap = (cap < (uint32_t)max_len) ? cap : (uint32_t)max_len;
    return zs_screens_list(out_raw, eff_cap);
}

int32_t zmb_screens_observe(uint64_t cb_fn, uint64_t user) {
    return zs_screens_observe((void (*)(void *))(uintptr_t)cb_fn, (void *)(uintptr_t)user);
}

void zmb_screens_unobserve(void) {
    zs_screens_unobserve();
}

// ---- CFRunLoopTimer / Main queue ----
typedef struct {
    void (*fn)(uint64_t);
    uint64_t user;
} zmb_timer_ctx;

static void timer_fire(CFRunLoopTimerRef timer, void *info) {
    (void)timer;
    zmb_timer_ctx *c = (zmb_timer_ctx *)info;
    if (c && c->fn) c->fn(c->user);
}

static void timer_release_info(const void *info) {
    free((void *)info);
}

uint64_t zmb_timer_start(uint64_t cb_fn, uint64_t user, uint32_t interval_ms) {
    zmb_timer_ctx *info = (zmb_timer_ctx *)malloc(sizeof(*info));
    if (!info) return 0;
    info->fn = (void (*)(uint64_t))(uintptr_t)cb_fn;
    info->user = user;
    CFRunLoopTimerContext ctx = {0, info, NULL, timer_release_info, NULL};
    double interval = (double)interval_ms / 1000.0;
    CFRunLoopTimerRef t = CFRunLoopTimerCreate(NULL, CFAbsoluteTimeGetCurrent() + interval, interval, 0, 0, timer_fire, &ctx);
    if (!t) {
        free(info);
        return 0;
    }
    CFRunLoopAddTimer(CFRunLoopGetMain(), t, kCFRunLoopCommonModes);
    return (uint64_t)(uintptr_t)t;
}

void zmb_timer_stop(uint64_t timer) {
    if (!timer) return;
    CFRunLoopTimerRef t = (CFRunLoopTimerRef)(uintptr_t)timer;
    CFRunLoopTimerInvalidate(t);
    CFRelease(t);
}

int32_t zmb_run_on_main(uint64_t cb_fn, uint64_t user) {
    return zw_run_on_main((void (*)(void *))(uintptr_t)cb_fn, (void *)(uintptr_t)user);
}

void zmb_main_wait_ms(uint32_t ms) {
#ifdef ZR_TEST_HOOKS
    zw_main_wait_ms(ms);
#else
    (void)ms;
#endif
}

int32_t zmb_dispatch_async_main(uint64_t cb_fn, uint64_t user) {
    if (!cb_fn) return -1;
    dispatch_async_f(dispatch_get_main_queue(), (void *)(uintptr_t)user, (dispatch_function_t)(uintptr_t)cb_fn);
    return 0;
}

// ---- Loop / Stall / Thread watch ----
int32_t zmb_loop_run(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake,
                     uint64_t on_trigger, uint32_t handle_signals, uint32_t deadline_ms,
                     uint32_t *out_wake_signals, uint32_t *out_wake_runs,
                     uint32_t *out_off_main, uint32_t *out_teardown_failed) {
    zl_host host = {
        .user = (void *)(uintptr_t)user,
        .on_ready = (int (*)(void *))(uintptr_t)on_ready,
        .on_stopped = (void (*)(void *))(uintptr_t)on_stopped,
        .on_wake = (void (*)(void *))(uintptr_t)on_wake,
        .on_trigger = (int (*)(void *, uint32_t, uint32_t))(uintptr_t)on_trigger,
        .handle_signals = handle_signals,
        .deadline_ms = deadline_ms,
    };
    zl_counters c = {0};
    int rc = zl_run(&host, &c);
    if (out_wake_signals) *out_wake_signals = c.wake_signals;
    if (out_wake_runs) *out_wake_runs = c.wake_runs;
    if (out_off_main) *out_off_main = c.off_main_calls;
    if (out_teardown_failed) *out_teardown_failed = c.teardown_failed;
    return rc;
}

int32_t zmb_loop_pump_begin(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake,
                            uint64_t on_trigger, uint32_t handle_signals, uint32_t deadline_ms) {
    zl_host host = {
        .user = (void *)(uintptr_t)user,
        .on_ready = (int (*)(void *))(uintptr_t)on_ready,
        .on_stopped = (void (*)(void *))(uintptr_t)on_stopped,
        .on_wake = (void (*)(void *))(uintptr_t)on_wake,
        .on_trigger = (int (*)(void *, uint32_t, uint32_t))(uintptr_t)on_trigger,
        .handle_signals = handle_signals,
        .deadline_ms = deadline_ms,
    };
    return zl_pump_begin(&host);
}

int32_t zmb_loop_pump_begin_deferred(uint64_t user, uint64_t on_ready, uint64_t on_stopped, uint64_t on_wake,
                                     uint64_t on_trigger, uint32_t handle_signals, uint32_t deadline_ms) {
    zl_host host = {
        .user = (void *)(uintptr_t)user,
        .on_ready = (int (*)(void *))(uintptr_t)on_ready,
        .on_stopped = (void (*)(void *))(uintptr_t)on_stopped,
        .on_wake = (void (*)(void *))(uintptr_t)on_wake,
        .on_trigger = (int (*)(void *, uint32_t, uint32_t))(uintptr_t)on_trigger,
        .handle_signals = handle_signals,
        .deadline_ms = deadline_ms,
    };
    return zl_pump_begin_deferred_launch(&host);
}

void zmb_loop_ensure_launched(void) { zl_ensure_launched(); }
void zmb_register_launch_defaults(void) { zl_register_launch_defaults(); }

int32_t zmb_loop_pump_step(uint32_t timeout_ms, uint32_t *out_events, uint32_t *out_woke) {
    return zl_pump_step(timeout_ms, out_events, out_woke);
}

int32_t zmb_loop_pump_end(uint32_t *out_wake_signals, uint32_t *out_wake_runs,
                          uint32_t *out_off_main, uint32_t *out_teardown_failed) {
    zl_counters c = {0};
    int rc = zl_pump_end(&c);
    if (out_wake_signals) *out_wake_signals = c.wake_signals;
    if (out_wake_runs) *out_wake_runs = c.wake_runs;
    if (out_off_main) *out_off_main = c.off_main_calls;
    if (out_teardown_failed) *out_teardown_failed = c.teardown_failed;
    return rc;
}

int32_t zmb_loop_wake(void) { return zl_wake(); }
void zmb_promote_foreground(void) { zl_promote_foreground(); }
uint32_t zmb_thread_qos(void) { return (uint32_t)qos_class_self(); }
int32_t zmb_loop_trigger(uint64_t user, uint32_t reason, uint32_t arg) { return zl_trigger((void *)(uintptr_t)user, reason, arg); }
int32_t zmb_loop_trigger_any(uint32_t reason) { return zl_trigger_any(reason); }
void zmb_loop_arm_grace(uint32_t ms) { zl_arm_grace(ms); }
int32_t zmb_loop_after(uint32_t ms) { return zl_after(ms); }
void zmb_loop_after_cancel(void) { zl_after_cancel(); }
void zmb_loop_inspect_activity(int32_t active) { zl_inspect_activity(active); }
int32_t zmb_loop_inspect_activity_active(void) { return zl_inspect_activity_active(); }
int32_t zmb_loop_watch_fd(uint32_t slot, int32_t fd, uint32_t want_write) { return zl_watch_fd(slot, fd, want_write); }
int32_t zmb_loop_watch_proc(uint32_t slot, int32_t pid) { return zl_watch_proc(slot, pid); }
int32_t zmb_loop_watch_arm(uint32_t slot) { return zl_watch_arm(slot); }
int32_t zmb_loop_watch_cancel_begin(uint32_t slot) { return zl_watch_cancel_begin(slot); }
uint64_t zmb_loop_watch_cancel_wait(uint64_t slots) { return zl_watch_cancel_wait(slots); }
uint64_t zmb_loop_watch_ready_mask(void) { return zl_watch_ready_mask(); }
int32_t zmb_loop_watch_take(uint32_t slot) { return zl_watch_take(slot); }
int32_t zmb_thread_watch(uint64_t token, uint64_t cb_fn) {
    return zl_thread_watch((void *)(uintptr_t)token, (zl_thread_exit_fn)(uintptr_t)cb_fn);
}
int32_t zmb_thread_watch_matches(uint64_t token) { return zl_thread_watch_matches((const void *)(uintptr_t)token); }
int32_t zmb_thread_unwatch(void) { return zl_thread_unwatch(); }
void zmb_loop_trace(uint32_t kind) { zl_trace(kind); }

int32_t zmb_stall_start(uint64_t user, uint64_t on_busy, uint64_t on_idle,
                        uint64_t on_tick, uint64_t on_stale, uint32_t period_ms) {
    zs_hooks h = {
        .user = (void *)(uintptr_t)user,
        .on_busy = (void (*)(void *))(uintptr_t)on_busy,
        .on_idle = (void (*)(void *))(uintptr_t)on_idle,
        .on_tick = (void (*)(void *))(uintptr_t)on_tick,
        .on_stale = (void (*)(void *))(uintptr_t)on_stale,
        .period_ms = period_ms,
        .rest_after = 0,
    };
    return zs_start(&h);
}
int32_t zmb_stall_stop(void) { return zs_stop(); }
void zmb_stall_signal_stale(void) { zs_signal_stale(); }

// ---- Modals & Pasteboard ----
uint64_t zmb_modals_json(uint8_t *out, size_t out_len, int32_t *out_status) {
    uint8_t *buf = NULL;
    uint32_t len = 0;
    int rc = zs_modals_json(&buf, &len);
    if (out_status) *out_status = rc;
    if (rc != 0 || !buf) return 0;
    size_t n = copy_bytes_clamp(buf, len, out, out_len);
    zs_free(buf);
    return (uint64_t)n;
}

int32_t zmb_modal_answer(uint64_t token, uint32_t action, uint32_t value,
                         const uint8_t *paths_packed, size_t paths_len, uint32_t path_count,
                         uint8_t *why, size_t why_len) {
    if (path_count > ZS_PANEL_MAX_PATHS) return ZS_INVALID;
    zs_span *spans = NULL;
    if (path_count > 0) {
        spans = (zs_span *)calloc(path_count, sizeof(zs_span));
        if (!spans) return ZS_FAILED;
        size_t pos = 0;
        for (uint32_t i = 0; i < path_count; i++) {
            if (pos + 4 > paths_len || !paths_packed) {
                free(spans);
                return ZS_INVALID;
            }
            uint32_t plen = 0;
            memcpy(&plen, paths_packed + pos, 4);
            pos += 4;
            if (pos + plen > paths_len) {
                free(spans);
                return ZS_INVALID;
            }
            spans[i].ptr = plen > 0 ? paths_packed + pos : NULL;
            spans[i].len = plen;
            pos += plen;
        }
    }
    int rc = zs_modal_answer(token, action, value, spans, path_count, (char *)why, (uint32_t)why_len);
    free(spans);
    return rc;
}

uint64_t zmb_modal_only_token(void) { return zs_modal_only_token(); }

int32_t zmb_pb_open(uint32_t kind, const uint8_t *name, size_t name_len, uint64_t *out_pb) {
    zs_pb *pb = NULL;
    zs_span sp = {name_len > 0 ? name : NULL, (uint32_t)name_len};
    int rc = zs_pb_open(kind, sp, &pb);
    if (out_pb) *out_pb = (uint64_t)(uintptr_t)pb;
    return rc;
}

void zmb_pb_close(uint64_t pb) {
    if (pb) zs_pb_close((zs_pb *)(uintptr_t)pb);
}

int32_t zmb_pb_change_count(uint64_t pb, int64_t *out_change) {
    return zs_pb_change_count((zs_pb *)(uintptr_t)pb, out_change);
}

int32_t zmb_pb_types(uint64_t pb, uint32_t *out_mask, int64_t *out_change) {
    return zs_pb_types((zs_pb *)(uintptr_t)pb, out_mask, out_change);
}

int32_t zmb_pb_clear(uint64_t pb, int64_t expect_change, int64_t *out_change) {
    return zs_pb_clear((zs_pb *)(uintptr_t)pb, expect_change, out_change);
}

uint64_t zmb_pb_name(uint64_t pb, uint8_t *out, size_t out_len, int32_t *out_status) {
    uint32_t need = 0;
    int rc = zs_pb_name((zs_pb *)(uintptr_t)pb, (char *)out, (uint32_t)out_len, &need);
    if (out_status) *out_status = rc;
    return (uint64_t)need;
}

int32_t zmb_pb_write_text(uint64_t pb, const uint8_t *text, size_t text_len,
                          int64_t expect_change, int64_t *out_change) {
    return zmb_pb_write_rep(pb, ZS_REP_TEXT, NULL, 0, text, text_len, expect_change, out_change);
}

uint64_t zmb_pb_read_text(uint64_t pb, uint8_t *out, size_t out_len,
                          int64_t *out_change, int32_t *out_status) {
    zs_rep order = {.kind = ZS_REP_TEXT, .reserved = 0, .uti = {NULL, 0}, .data = {NULL, 0}};
    uint32_t index = 0, len = 0;
    uint8_t *data = NULL;
    int64_t chg = 0;
    int rc = zs_pb_read((zs_pb *)(uintptr_t)pb, &order, 1, &index, &data, &len, &chg);
    if (out_change) *out_change = chg;
    if (out_status) *out_status = rc;
    if (rc != ZS_OK || !data) return 0;
    if (len > out_len) {
        zs_free(data);
        if (out_status) *out_status = ZS_LIMIT;
        return (uint64_t)len;
    }
    if (len > 0 && out) memcpy(out, data, len);
    zs_free(data);
    return (uint64_t)len;
}

int32_t zmb_pb_write_rep(uint64_t pb, uint32_t kind, const uint8_t *uti, size_t uti_len,
                         const uint8_t *data, size_t data_len, int64_t expect_change, int64_t *out_change) {
    zs_rep rep = {
        .kind = kind,
        .reserved = 0,
        .uti = {uti_len > 0 ? uti : NULL, (uint32_t)uti_len},
        .data = {data_len > 0 ? data : NULL, (uint32_t)data_len},
    };
    return zs_pb_write((zs_pb *)(uintptr_t)pb, &rep, 1, expect_change, out_change);
}

int32_t zmb_pb_drain(uint32_t timeout_ms) { return zs_pb_drain(timeout_ms); }
uint32_t zmb_pb_outstanding(void) { return zs_pb_outstanding(); }
void zmb_image_png_drain(void) { zs_image_png_drain(); }

// ---- Window backend ----
uint32_t zmb_win_displays(void *out_displays, size_t out_len, uint32_t cap) {
    uint32_t eff_cap = (cap < (uint32_t)out_len) ? cap : (uint32_t)out_len;
    return zw_displays((zw_display *)out_displays, eff_cap);
}
int32_t zmb_win_slot_acquire(uint64_t *out_id) { return zw_slot_acquire((zw_id *)out_id); }
void zmb_win_slot_release(uint64_t id) { zw_slot_release((zw_id)id); }
int32_t zmb_win_slot_live(uint64_t id) { return zw_slot_live((zw_id)id); }

int32_t zmb_win_open(const void *params_raw, const uint8_t *title, size_t title_len,
                     uint64_t host_ptr, uint64_t mtl_device,
                     uint64_t *out_id, uint64_t *out_layer) {
    if (!params_raw || !host_ptr) return ZW_FAILED;
    zw_params p;
    memcpy(&p, params_raw, sizeof(p));
    char *t = dup_cstr(title, title_len);
    if (!t) return ZW_FAILED;
    p.title = t;
    zw_id id = 0;
    void *layer = NULL;
    int rc = zw_open(&p, (const zw_host *)(uintptr_t)host_ptr, (void *)(uintptr_t)mtl_device, &id, &layer);
    free(t);
    if (out_id) *out_id = (uint64_t)id;
    if (out_layer) *out_layer = (uint64_t)(uintptr_t)layer;
    return rc;
}

// The usual window of an app: titled, closable, resizable, in the middle of the screen. Or a panel without a frame, which `zmb_win_set_place` places.
int32_t zmb_win_open_plain(const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t capture, uint32_t panel, void *host, void *mtl_device,
                           uint64_t *out_id, void **out_layer) {
    const uint32_t style = panel ? ZW_STYLE_PANEL | ZW_STYLE_FOCUSABLE | ZW_STYLE_SHADOW | ZW_STYLE_TRANSPARENT : 15u;
    zw_params p = { .width = (float)w, .height = (float)h, .style = style, .bg_rgb = bg_rgb, .capture = capture, .title = title };
    zw_id id = 0;
    int rc = zw_open(&p, (const zw_host *)host, mtl_device, &id, out_layer);
    *out_id = (uint64_t)id;
    return rc;
}

// What the host contract asks of such a window (pkg/host/c/zh.h). A place is [x, y, w, h] of its content.
void zmb_win_set_title(uint64_t id, const char *title) { zw_params p = { .title = title }; zw_apply(id, &p, ZW_CHG_TITLE); }

void zmb_win_set_place(uint64_t id, const float place[4]) {
    zw_params p = { .x = place[0], .y = place[1], .width = place[2], .height = place[3] };
    zw_apply(id, &p, ZW_CHG_SIZE | ZW_CHG_POSITION);
}

// 1: it can be seen. 2: it fills the screen or lies in the Dock.
uint32_t zmb_win_stand(uint64_t id, float place[4]) {
    zw_state s;
    zw_frame_state(id, &s);
    place[0] = s.x; place[1] = s.y; place[2] = s.w; place[3] = s.h;
    const uint32_t aside = ZROWUI_WINDOW_EV_FULLSCREEN | ZROWUI_WINDOW_EV_FULLSCREEN_ENTERING | ZROWUI_WINDOW_EV_FULLSCREEN_DEFERRED | ZROWUI_WINDOW_EV_MINIMIZED;
    return (zw_window_visible(id) ? 1u : 0u) | (s.flags & aside ? 2u : 0u);
}

uint32_t zmb_displays_room(float *rows, uint32_t cap) {
    zw_display all[16];
    const uint32_t n = zw_displays(all, 16);
    for (uint32_t i = 0; i < n && i < cap && i < 16; i++) memcpy(&rows[i * 4u], &all[i].x, 4u * sizeof *rows);
    return n;
}

void zmb_win_show(uint64_t id) { zw_show(id); }
void zmb_win_hide(uint64_t id) { zw_hide(id); }
extern int32_t zw_can_compose(uint64_t id);
int32_t zmb_win_can_compose(uint64_t id) { return zw_can_compose(id); }
static const zw_host g_null_host = {0};
uint64_t zmb_win_null_host(void) { return (uint64_t)(uintptr_t)&g_null_host; }
int32_t zmb_win_focus(uint64_t id) { return zw_focus(id); }
int32_t zmb_win_focus_in_app(uint64_t id) { return zw_focus_in_app(id); }
int32_t zmb_win_command(uint64_t id, uint32_t cmd, uint32_t arg, float rx, float ry, float rw, float rh) {
    float rect[4] = {rx, ry, rw, rh};
    return zw_command(id, cmd, arg, rect);
}
void zmb_win_apply(uint64_t id, const void *params_raw, const uint8_t *title, size_t title_len, uint32_t mask) {
    if (!params_raw) return;
    zw_params p;
    memcpy(&p, params_raw, sizeof(p));
    char *t = NULL;
    if (mask & ZW_CHG_TITLE) {
        t = dup_cstr(title, title_len);
        p.title = t ? t : "";
    }
    zw_apply(id, &p, mask);
    free(t);
}
void zmb_win_frame_state(uint64_t id, void *out_state) { zw_frame_state(id, (zw_state *)out_state); }
int32_t zmb_win_is_key(uint64_t id) { return zw_is_key(id); }
void zmb_win_chrome_state(uint64_t id, void *out_chrome) { zw_chrome_state(id, (zw_chrome *)out_chrome); }
float zmb_win_corner_radius(uint64_t id, uint32_t as_os) { return zw_corner_radius(id, as_os); }
int32_t zmb_win_request_state(uint64_t id) { return zw_request_state(id); }
void zmb_win_destroy(uint64_t id) { zw_destroy(id); }
void zmb_win_size(uint64_t id, uint32_t *w_px, uint32_t *h_px, float *scale) { zw_size(id, w_px, h_px, scale); }
int32_t zmb_win_wide_capable(uint64_t id) { return zw_wide_capable(id); }
void zmb_win_state(uint64_t id, int32_t *visible, int32_t *active_space) { zw_window_state(id, visible, active_space); }
void zmb_win_order_front(uint64_t id) { zw_order_front(id); }
void zmb_win_links_changed(uint64_t id) { zw_links_changed(id); }
void zmb_win_ax_changed(uint64_t id, int32_t layout, uint32_t focus_index, uint32_t focus_gen) {
    zw_ax_changed(id, layout, focus_index, focus_gen);
}
int32_t zmb_win_ax_announce(uint64_t id, const uint8_t *text, size_t text_len, int32_t assertive) {
    return zw_ax_announce(id, (const char *)text, (uint32_t)text_len, assertive);
}
void zmb_win_set_paused(uint64_t id, int32_t paused) { zw_set_paused(id, paused); }
void zmb_win_note_gpu_ns(uint64_t id, uint64_t gpu_ns) { zw_note_gpu_ns(id, gpu_ns); }
void zmb_win_set_keep_drawing(uint64_t id, int32_t on) { zw_set_keep_drawing(id, on); }
int32_t zmb_win_request_resize(uint64_t id, float w, float h) { return zw_request_resize(id, w, h); }
int32_t zmb_win_request_close(uint64_t id) { return zw_request_close(id); }
int32_t zmb_win_request_close_now(uint64_t id) { return zw_request_close_now(id); }
uint64_t zmb_win_test_hear(uint64_t id) {
#ifdef ZR_AUTOMATION_SYNTH
    extern zw_id zw_test_hear(zw_id id);
    return zw_test_hear(id);
#else
    (void)id;
    return 0;
#endif
}
uint32_t zmb_win_inspect_key_flags(uint64_t id) { return zw_inspect_key_flags(id); }
int32_t zmb_win_inspect_app_key(uint64_t *out_id, int32_t *out_active) {
    return zw_inspect_app_key((zw_id *)out_id, out_active);
}
void zmb_win_tick_times(uint64_t id, double *ts, double *target, double *dur) { zw_tick_times(id, ts, target, dur); }
uint64_t zmb_win_tick_target_ns(uint64_t id) { return zw_tick_target_ns(id); }
uint64_t zmb_win_tick_enter_ns(uint64_t id) { return zw_tick_enter_ns(id); }
uint64_t zmb_win_tick_period_ns(uint64_t id) { return zw_tick_period_ns(id); }
int32_t zmb_win_tick_is_timer(uint64_t id) { return zw_tick_is_timer(id); }
int32_t zmb_win_visible(uint64_t id) { return zw_window_visible(id); }
void zmb_win_handle_wake(void) { zw_handle_system_wake(); }
int32_t zmb_win_wake_observers_active(void) { return zw_wake_observers_active(); }
int32_t zmb_win_reduced_motion(void) { return zw_reduced_motion(); }
int32_t zmb_win_scrollbars_always(void) { return zw_scrollbars_always(); }
void zmb_win_set_automation(uint64_t id, int32_t on) { zw_set_automation(id, on); }
void zmb_win_set_cursor(uint64_t id, int32_t kind) { zw_set_cursor(id, kind); }
int32_t zmb_win_text_secure(uint64_t id, int32_t on) { return zw_text_secure(id, on); }
void zmb_win_text_discard_marked(uint64_t id) { zw_text_discard_marked(id); }
int32_t zmb_win_input_responder(uint64_t id, int32_t focused) { return zw_input_responder(id, focused); }
void zmb_win_input_ax_changed(uint64_t id, int32_t focus_changed) { zw_input_ax_changed(id, focus_changed); }
int32_t zmb_win_any_shown(void) { return zw_any_shown(); }
void zmb_win_pointer_cancel(uint64_t id) { zw_pointer_cancel(id); }
int32_t zmb_win_drop_available(void) { return zw_drop_available(); }
uint64_t zmb_win_native_window(uint64_t id) { return (uint64_t)(uintptr_t)zw_native_window(id); }
uint64_t zmb_win_content_view(uint64_t id) { return (uint64_t)(uintptr_t)zw_content_view(id); }
uint64_t zmb_win_drag_event(uint64_t id) { return (uint64_t)(uintptr_t)zw_drag_event_for_window(id); }
uint32_t zmb_win_drag_start(uint64_t id) { return zw_drag_start(id); }
int32_t zmb_win_pointer_now(float *x, float *y, uint32_t *buttons, uint32_t *modifiers) { return zw_pointer_now(x, y, buttons, modifiers); }
uint64_t zmb_win_under(float x, float y, uint64_t below) { return zw_window_under(x, y, below); }
int32_t zmb_win_set_alpha(uint64_t id, float alpha, uint32_t ms) { return zw_set_alpha(id, alpha, ms); }
int32_t zmb_win_request_synth(uint64_t id, const void *synth_raw) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    return zw_request_synth(id, (const zw_synth *)synth_raw);
#else
    (void)id; (void)synth_raw;
    return ZW_UNAVAILABLE;
#endif
}
int32_t zmb_win_synth_now(uint64_t id, const void *synth_raw) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    return zw_synth_now(id, (const zw_synth *)synth_raw);
#else
    (void)id; (void)synth_raw;
    return ZW_UNAVAILABLE;
#endif
}
int32_t zmb_win_text_synth(uint64_t id, uint32_t kind, const uint8_t *utf8, size_t len,
                           uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    return zw_text_synth(id, kind, (const char *)utf8, (uint32_t)len, a, b, c, d);
#else
    (void)id; (void)kind; (void)utf8; (void)len; (void)a; (void)b; (void)c; (void)d;
    return ZW_UNAVAILABLE;
#endif
}
int32_t zmb_win_text_query(uint64_t id, uint32_t kind, uint32_t a, uint32_t b,
                           uint32_t *out8, size_t out8_len, uint8_t *text, size_t text_cap, uint32_t *out_len) {
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
    if (!out8 || out8_len < 8) return ZW_FAILED;
    return zw_text_query(id, kind, a, b, out8, (char *)text, (uint32_t)text_cap, out_len);
#else
    (void)id; (void)kind; (void)a; (void)b; (void)out8; (void)out8_len; (void)text; (void)text_cap; (void)out_len;
    return ZW_UNAVAILABLE;
#endif
}

// ---- CoreText & scalar metric ----
static void make_simple_font(zr_ct_font *out, zr_ct_name *name_slot,
                             float size, float scale, uint32_t weight, uint32_t family,
                             uint32_t italic, uint32_t thicken,
                             const uint8_t *primary_name, size_t primary_len) {
    memset(out, 0, sizeof(*out));
    out->size = size;
    out->scale = scale > 0.0f ? scale : 1.0f;
    out->weight = weight;
    out->family = family;
    out->italic = italic;
    out->thicken = thicken;
    if (primary_name && primary_len > 0) {
        name_slot->utf8 = primary_name;
        name_slot->len = primary_len;
        out->names = name_slot;
        out->nnames = 1;
    }
}

int32_t zmb_ct_create(uint64_t *out_ctx) {
    zr_ct *ctx = NULL;
    int rc = zr_ct_create(&ctx);
    if (out_ctx) *out_ctx = (uint64_t)(uintptr_t)ctx;
    return rc;
}
void zmb_ct_destroy(uint64_t ctx) {
    if (ctx) zr_ct_destroy((zr_ct *)(uintptr_t)ctx);
}
int32_t zmb_ct_family_installed(const uint8_t *name, size_t name_len) {
    return zr_ct_family_installed(name, name_len);
}
uint32_t zmb_ct_font_epoch(void) { return zr_ct_font_epoch(); }
void zmb_ct_font_watch_start(void) { zr_ct_font_watch_start(); }
uint32_t zmb_ct_families_builds(void) { return zr_ct_families_builds(); }
int32_t zmb_ct_font_listen(uint64_t cb_fn, uint64_t user) {
    return zr_ct_font_listen((zr_ct_font_listener)(uintptr_t)cb_fn, (void *)(uintptr_t)user);
}
void zmb_ct_font_unlisten(int32_t slot) { zr_ct_font_unlisten(slot); }

int32_t zmb_ct_list_families(uint32_t max_bytes, uint8_t *out, size_t out_cap, uint64_t *out_len) {
    volatile int cancel = 0;
    uint8_t *blob = NULL;
    size_t len = 0;
    int rc = zr_ct_list_families(&cancel, (size_t)max_bytes, &blob, &len);
    if (out_len) *out_len = (uint64_t)len;
    if (rc != ZR_CT_OK || !blob) return rc;
    if (len > out_cap) {
        zr_ct_free_blob(blob);
        return ZR_CT_TOO_BIG;
    }
    if (len > 0 && out) memcpy(out, blob, len);
    zr_ct_free_blob(blob);
    return ZR_CT_OK;
}

int32_t zmb_ct_face_make(const uint8_t *bytes, size_t len, uint32_t wmin, uint32_t wmax,
                         int32_t italic, uint64_t *out_face) {
    const void *face = NULL;
    int rc = zr_ct_face_make(bytes, len, wmin, wmax, italic, &face);
    if (out_face) *out_face = (uint64_t)(uintptr_t)face;
    return rc;
}
void zmb_ct_face_free(uint64_t face) {
    if (face) zr_ct_face_free((const void *)(uintptr_t)face);
}
uint32_t zmb_ct_font_count(uint64_t ctx) { return zr_ct_font_count((const zr_ct *)(uintptr_t)ctx); }
void zmb_ct_reset_fonts(uint64_t ctx) { zr_ct_reset_fonts((zr_ct *)(uintptr_t)ctx); }
uint32_t zmb_ct_font_cache_count(uint64_t ctx) { return zr_ct_font_cache_count((const zr_ct *)(uintptr_t)ctx); }
void zmb_ct_invalidate_fonts(uint64_t ctx) { zr_ct_invalidate_fonts((zr_ct *)(uintptr_t)ctx); }

int32_t zmb_ct_cell_metrics(uint64_t ctx, float size, float scale, uint32_t weight, uint32_t family,
                            uint32_t italic, uint32_t thicken, const uint8_t *primary_name, size_t primary_len,
                            void *out_cell) {
    zr_ct_name slot = {0};
    zr_ct_font f;
    make_simple_font(&f, &slot, size, scale, weight, family, italic, thicken, primary_name, primary_len);
    return zr_ct_cell_metrics((zr_ct *)(uintptr_t)ctx, &f, (zr_ct_cell *)out_cell);
}

int32_t zmb_ct_shape_plain(uint64_t ctx, const uint8_t *utf8, size_t len,
                           float size, float scale, uint32_t weight, uint32_t family, uint32_t italic,
                           float max_width, float line_height, uint32_t max_lines, uint32_t glyph_limit,
                           int32_t ellipsis, const uint8_t *primary_name, size_t primary_len,
                           void *out_glyphs, size_t glyphs_cap, uint64_t *out_nglyphs,
                           void *out_lines, size_t lines_cap, uint64_t *out_nlines,
                           float *out_w, float *out_h, uint32_t *out_fallback) {
    zr_ct_name slot = {0};
    zr_ct_font f;
    make_simple_font(&f, &slot, size, scale, weight, family, italic, 0, primary_name, primary_len);
    const zr_ct_glyph *glyphs = NULL;
    size_t ng = 0;
    const zr_ct_line *lines = NULL;
    size_t nl = 0;
    float w = 0, h = 0;
    uint32_t fb = 0;
    int rc = zr_ct_shape((zr_ct *)(uintptr_t)ctx, (const char *)utf8, len, &f,
                         max_width, line_height, max_lines, glyph_limit, ellipsis,
                         NULL, 0, NULL, 0, NULL, 1.0f, 0,
                         &glyphs, &ng, &lines, &nl, &w, &h, &fb);
    if (out_nglyphs) *out_nglyphs = (uint64_t)ng;
    if (out_nlines) *out_nlines = (uint64_t)nl;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    if (out_fallback) *out_fallback = fb;
    if (rc != ZR_CT_OK) return rc;
    if (ng > glyphs_cap || nl > lines_cap) return ZR_CT_TOO_BIG;
    if (ng > 0 && out_glyphs) memcpy(out_glyphs, glyphs, ng * sizeof(zr_ct_glyph));
    if (nl > 0 && out_lines) memcpy(out_lines, lines, nl * sizeof(zr_ct_line));
    return ZR_CT_OK;
}

int32_t zmb_ct_shape_begin(uint64_t ctx, const uint8_t *utf8, size_t len,
                           float size, float scale, uint32_t weight, uint32_t family, uint32_t italic,
                           float max_width, float line_height, uint32_t max_lines, uint32_t glyph_limit,
                           int32_t ellipsis, const uint8_t *primary_name, size_t primary_len,
                           uint64_t *out_nglyphs, uint64_t *out_nlines,
                           float *out_w, float *out_h, uint32_t *out_fallback) {
    zr_ct_name slot = {0};
    zr_ct_font f;
    make_simple_font(&f, &slot, size, scale, weight, family, italic, 0, primary_name, primary_len);
    const zr_ct_glyph *glyphs = NULL;
    size_t ng = 0;
    const zr_ct_line *lines = NULL;
    size_t nl = 0;
    float w = 0, h = 0;
    uint32_t fb = 0;
    int rc = zr_ct_shape((zr_ct *)(uintptr_t)ctx, (const char *)utf8, len, &f,
                         max_width, line_height, max_lines, glyph_limit, ellipsis,
                         NULL, 0, NULL, 0, NULL, 1.0f, 0,
                         &glyphs, &ng, &lines, &nl, &w, &h, &fb);
    if (out_nglyphs) *out_nglyphs = (uint64_t)ng;
    if (out_nlines) *out_nlines = (uint64_t)nl;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    if (out_fallback) *out_fallback = fb;
    return rc;
}

void zmb_ct_shape_copy(uint64_t ctx, void *out_glyphs, size_t glyphs_cap,
                       void *out_lines, size_t lines_cap) {
    zr_ct_last_shape_copy((const zr_ct *)(uintptr_t)ctx,
                          (zr_ct_glyph *)out_glyphs, glyphs_cap,
                          (zr_ct_line *)out_lines, lines_cap);
}

int32_t zmb_ct_measure_plain(uint64_t ctx, const uint8_t *utf8, size_t len,
                             float size, float scale, uint32_t weight, uint32_t family, uint32_t italic,
                             float max_width, float line_height, uint32_t max_lines,
                             const uint8_t *primary_name, size_t primary_len,
                             int32_t base_rtl, float *out_w, float *out_h, float *out_first, float *out_last) {
    zr_ct_name slot = {0};
    zr_ct_font f;
    make_simple_font(&f, &slot, size, scale, weight, family, italic, 0, primary_name, primary_len);
    zr_ct_para para = {.utf16 = 0, .rtl = base_rtl ? 1u : 0u};
    return zr_ct_measure((zr_ct *)(uintptr_t)ctx, (const char *)utf8, len, &f,
                         max_width, line_height, max_lines, &para, 1, 1,
                         out_w, out_h, out_first, out_last);
}

int32_t zmb_ct_word_breaks(uint64_t ctx, const uint8_t *utf8, size_t len,
                           uint32_t *out_offsets, size_t out_cap, uint64_t *out_n) {
    const uint32_t *res = NULL;
    size_t n = 0;
    int rc = zr_ct_word_breaks((zr_ct *)(uintptr_t)ctx, (const char *)utf8, len, &res, &n);
    if (out_n) *out_n = (uint64_t)n;
    if (rc != ZR_CT_OK) return rc;
    if (n > out_cap) return ZR_CT_TOO_BIG;
    if (n > 0 && out_offsets && res) memcpy(out_offsets, res, n * sizeof(uint32_t));
    return ZR_CT_OK;
}

int32_t zmb_ct_font_info(uint64_t ctx, uint32_t font_id, uint32_t *out_traits,
                         uint8_t *name, size_t cap, uint64_t *out_len) {
    size_t n = 0;
    int rc = zr_ct_font_info((zr_ct *)(uintptr_t)ctx, font_id, out_traits, name, cap, &n);
    if (out_len) *out_len = (uint64_t)n;
    return rc;
}

int32_t zmb_ct_plain_mask(uint64_t ctx, uint32_t font_id) {
    return zr_ct_plain_mask((zr_ct *)(uintptr_t)ctx, font_id);
}

int32_t zmb_ct_raster(uint64_t ctx, uint32_t font_id, uint32_t glyph, float dx, uint32_t shade,
                      uint32_t mode, uint8_t *buf, size_t cap, void *out_bitmap) {
    return zr_ct_raster((zr_ct *)(uintptr_t)ctx, font_id, glyph, dx, shade, mode, buf, cap, (zr_ct_bitmap *)out_bitmap);
}

int32_t zmb_scalar_metric(const uint8_t *bytes, size_t len, float *out_w, float *out_h) {
    if (len > UINT32_MAX) return 1;
    return zr_scalar_metric(bytes, (uint32_t)len, out_w, out_h);
}

int32_t zmb_scalar_metric_one_line(const uint8_t *bytes, size_t len, float wrap_w, int32_t *out_one_line) {
    if (len > UINT32_MAX) return 1;
    return zr_scalar_metric_one_line(bytes, (uint32_t)len, wrap_w, out_one_line);
}

// ---- ImageIO ----
uint32_t zmb_img_formats(void) { return zr_img_formats(); }

int32_t zmb_img_source_open(const uint8_t *bytes, size_t len, uint32_t format, uint64_t *out_src) {
    zr_img_source *src = NULL;
    int rc = zr_img_source_open(bytes, len, format, &src);
    if (out_src) *out_src = (uint64_t)(uintptr_t)src;
    return rc;
}

int32_t zmb_img_source_header(uint64_t src, uint64_t *out_w, uint64_t *out_h,
                              uint32_t *out_orient, uint32_t *out_index,
                              uint32_t *out_frames, uint32_t *out_loops) {
    zr_img_header h = {0};
    int rc = zr_img_source_header((zr_img_source *)(uintptr_t)src, &h);
    if (rc == ZR_IMG_OK) {
        if (out_w) *out_w = h.width;
        if (out_h) *out_h = h.height;
        if (out_orient) *out_orient = h.orientation;
        if (out_index) *out_index = h.index;
        if (out_frames) *out_frames = h.frames;
        if (out_loops) *out_loops = h.loops;
    }
    return rc;
}

int32_t zmb_img_source_decode(uint64_t src, uint32_t index, uint32_t side,
                              uint64_t *out_img, uint32_t *out_w, uint32_t *out_h) {
    zr_img *img = NULL;
    int rc = zr_img_source_decode((zr_img_source *)(uintptr_t)src, index, side, &img, out_w, out_h);
    if (out_img) *out_img = (uint64_t)(uintptr_t)img;
    return rc;
}

double zmb_img_source_delay(uint64_t src, uint32_t index) {
    return zr_img_source_delay((zr_img_source *)(uintptr_t)src, index);
}
void zmb_img_source_close(uint64_t src) {
    if (src) zr_img_source_close((zr_img_source *)(uintptr_t)src);
}
int32_t zmb_img_read(uint64_t img, uint8_t *pixels, size_t len) {
    return zr_img_read((zr_img *)(uintptr_t)img, pixels, len);
}
void zmb_img_close(uint64_t img) {
    if (img) zr_img_close((zr_img *)(uintptr_t)img);
}
int32_t zmb_img_encode_png(const uint8_t *rgba, size_t rgba_len, uint32_t w, uint32_t h,
                           uint64_t *out_buf, uint64_t *out_len) {
    if (rgba_len != (size_t)w * (size_t)h * 4u) return ZR_IMG_FAILED;
    uint8_t *png = NULL;
    size_t len = 0;
    int rc = zr_img_encode_png(rgba, w, h, NULL, &png, &len);
    if (out_buf) *out_buf = (uint64_t)(uintptr_t)png;
    if (out_len) *out_len = (uint64_t)len;
    return rc;
}
uint64_t zmb_img_copy_and_free(uint64_t buf, uint64_t src_len, uint8_t *out, size_t out_cap) {
    if (!buf) return 0;
    uint8_t *p = (uint8_t *)(uintptr_t)buf;
    size_t n = copy_bytes_clamp(p, (size_t)src_len, out, out_cap);
    zr_img_free(p);
    return (uint64_t)n;
}
void zmb_img_free(uint64_t buf) {
    if (buf) zr_img_free((uint8_t *)(uintptr_t)buf);
}
uint64_t zmb_img_group_create(void) { return (uint64_t)(uintptr_t)zr_img_group_create(); }
void zmb_img_group_destroy(uint64_t group) {
    if (group) zr_img_group_destroy((zr_img_group *)(uintptr_t)group);
}
int32_t zmb_img_group_wait(uint64_t group, uint32_t timeout_ms) {
    return zr_img_group_wait((zr_img_group *)(uintptr_t)group, timeout_ms);
}

// ---- PDFIO ----
int32_t zmb_pdf_open(const uint8_t *bytes, size_t len, uint32_t max_pages,
                     uint64_t *out_doc, uint32_t *out_pages, double *out_sizes, size_t sizes_cap) {
    if (sizes_cap < (size_t)max_pages * 2u) return ZR_PDF_NO_MEMORY;
    uint8_t *copy = (uint8_t *)malloc(len > 0 ? len : 1);
    if (!copy) return ZR_PDF_NO_MEMORY;
    if (len > 0 && bytes) memcpy(copy, bytes, len);
    zr_pdf *doc = NULL;
    uint32_t pages = 0;
    int rc = zr_pdf_open(copy, len, max_pages, &doc, &pages, out_sizes);
    if (out_doc) *out_doc = (uint64_t)(uintptr_t)doc;
    if (out_pages) *out_pages = pages;
    return rc;
}
int32_t zmb_pdf_render(uint64_t doc, uint32_t index, uint32_t w, uint32_t h, uint8_t *pixels, size_t len) {
    volatile int cancel = 0;
    return zr_pdf_render((zr_pdf *)(uintptr_t)doc, index, w, h, pixels, len, &cancel);
}
void zmb_pdf_close(uint64_t doc) {
    if (doc) zr_pdf_close((zr_pdf *)(uintptr_t)doc);
}

// ---- Audio / Media / WebView / Desktop / OS / Shell / Menu / App ----
int32_t zmb_audio_new(const uint8_t *bytes, size_t len, uint64_t *out_player) {
    void *p = NULL;
    int rc = za_new(bytes, (uint32_t)len, &p);
    if (out_player) *out_player = (uint64_t)(uintptr_t)p;
    return rc;
}
int32_t zmb_audio_play(uint64_t player, uint64_t handle, uint64_t gen, uint64_t sink_fn, uint64_t user) {
    return za_play((void *)(uintptr_t)player, handle, gen,
                   (void (*)(void *, uint64_t, uint64_t, uint32_t))(uintptr_t)sink_fn,
                   (void *)(uintptr_t)user);
}
void zmb_audio_pause(uint64_t player) { za_pause((void *)(uintptr_t)player); }
void zmb_audio_stop(uint64_t player) { za_stop((void *)(uintptr_t)player); }
void zmb_audio_set(uint64_t player, uint32_t op, float value) { za_set((void *)(uintptr_t)player, op, value); }
void zmb_audio_free(uint64_t player) { if (player) za_free((void *)(uintptr_t)player); }

int32_t zmb_media_player_open(const uint8_t *uri, size_t uri_len, const uint8_t *headers, size_t headers_len,
                              uint32_t header_count, int32_t video, uint64_t *out_player) {
    zrm_player *p = NULL;
    int rc = zrm_player_open(uri, (uint32_t)uri_len, headers_len > 0 ? headers : NULL,
                             (uint32_t)headers_len, header_count, video, &p);
    if (out_player) *out_player = (uint64_t)(uintptr_t)p;
    return rc;
}
void zmb_media_player_release(uint64_t p) { if (p) zrm_player_release((zrm_player *)(uintptr_t)p); }
void zmb_media_player_play(uint64_t p, float rate) { zrm_player_play((zrm_player *)(uintptr_t)p, rate); }
void zmb_media_player_pause(uint64_t p) { zrm_player_pause((zrm_player *)(uintptr_t)p); }
void zmb_media_player_seek(uint64_t p, double seconds, int32_t exact) { zrm_player_seek((zrm_player *)(uintptr_t)p, seconds, exact); }
void zmb_media_player_set_volume(uint64_t p, float v) { zrm_player_set_volume((zrm_player *)(uintptr_t)p, v); }
void zmb_media_player_set_muted(uint64_t p, int32_t m) { zrm_player_set_muted((zrm_player *)(uintptr_t)p, m); }
void zmb_media_player_set_rate(uint64_t p, float r) { zrm_player_set_rate((zrm_player *)(uintptr_t)p, r); }
void zmb_media_player_set_preserves_pitch(uint64_t p, int32_t on) { zrm_player_set_preserves_pitch((zrm_player *)(uintptr_t)p, on); }
void zmb_media_player_poll(uint64_t p, void *out_poll) { zrm_player_poll((zrm_player *)(uintptr_t)p, (zrm_poll *)out_poll); }
int32_t zmb_media_player_frame(uint64_t p, uint8_t *out, size_t cap, uint32_t *w, uint32_t *h) {
    return zrm_player_frame((zrm_player *)(uintptr_t)p, cap > 0 ? out : NULL, (uint32_t)cap, w, h);
}
int32_t zmb_media_stream_open(uint32_t rate, uint32_t channels, uint64_t *out_stream) {
    zrm_stream *s = NULL;
    int rc = zrm_stream_open(rate, channels, &s);
    if (out_stream) *out_stream = (uint64_t)(uintptr_t)s;
    return rc;
}
void zmb_media_stream_release(uint64_t s) { if (s) zrm_stream_release((zrm_stream *)(uintptr_t)s); }
int32_t zmb_media_stream_write(uint64_t s, const float *interleaved, size_t float_len, uint32_t frames) {
    return zrm_stream_write((zrm_stream *)(uintptr_t)s, interleaved, float_len, frames);
}
uint64_t zmb_media_stream_played_frames(uint64_t s) { return zrm_stream_played_frames((zrm_stream *)(uintptr_t)s); }
void zmb_media_stream_set_volume(uint64_t s, float v) { zrm_stream_set_volume((zrm_stream *)(uintptr_t)s, v); }
int32_t zmb_media_now_playing_set(const uint8_t *title, size_t tlen, const uint8_t *artist, size_t alen,
                                  const uint8_t *album, size_t blen, double dur, double pos, float rate, uint32_t cmds) {
    return zrm_now_playing_set(tlen > 0 ? title : NULL, (uint32_t)tlen,
                               alen > 0 ? artist : NULL, (uint32_t)alen,
                               blen > 0 ? album : NULL, (uint32_t)blen, dur, pos, rate, cmds);
}
int32_t zmb_media_now_playing_clear(void) { return zrm_now_playing_clear(); }
int32_t zmb_media_now_playing_take(uint32_t *out_cmd, double *out_pos) { return zrm_now_playing_take(out_cmd, out_pos); }
uint32_t zmb_media_loaded_images(void) { return zrm_loaded_images(); }

uint32_t zmb_webview_loaded_images(void) { return zrw_webview_loaded_images(); }
void zmb_webview_open_external_url(const uint8_t *url, size_t len) { zrw_webview_open_external_url(url, (uint32_t)len); }
void zmb_webview_window_layer_count(uint64_t window_id, uint32_t count) { zrw_webview_window_layer_count(window_id, count); }
void zmb_webview_destroy(uint64_t handle, uint64_t window_id) {
    if (handle) zrw_webview_destroy((zrw_webview_handle *)(uintptr_t)handle, window_id);
}
void zmb_webview_test_terminate(uint64_t handle) {
    if (handle) zrw_webview_test_terminate((zrw_webview_handle *)(uintptr_t)handle);
}
int32_t zmb_webview_command(uint64_t handle, uint32_t cmd, uint64_t req_id, double fval,
                            const uint8_t *bytes, size_t len, const uint8_t *origin, size_t origin_len) {
    return zrw_webview_command((zrw_webview_handle *)(uintptr_t)handle, cmd, req_id, fval,
                               len > 0 ? bytes : NULL, (uint32_t)len,
                               origin_len > 0 ? origin : NULL, (uint32_t)origin_len);
}
void zmb_webview_sync_window(uint64_t window_id, const void *items, size_t items_len, uint32_t count) {
    if (!items || items_len == 0 || count == 0) return;
    size_t max_len = items_len < (size_t)UINT32_MAX ? items_len : (size_t)UINT32_MAX;
    uint32_t eff_count = (count < (uint32_t)max_len) ? count : (uint32_t)max_len;
    zrw_webview_sync_window(window_id, (const zrw_webview_sync_item *)items, eff_count);
}

int32_t zmb_dock_set_badge(const uint8_t *label, size_t len) {
    zs_span sp = {len > 0 ? label : NULL, (uint32_t)len};
    return zs_dock_set_badge(sp);
}
int32_t zmb_dock_bounce(uint32_t kind, uint32_t *out_token) { return zs_dock_bounce(kind, out_token); }
int32_t zmb_dock_cancel_bounce(uint32_t token) { return zs_dock_cancel_bounce(token); }

int32_t zmb_login_item_status(void) { return zs_login_item_status(); }
int32_t zmb_login_item_set(int32_t on) { return zs_login_item_set(on); }

int32_t zmb_hotkeys_install(uint64_t fire_fn, uint64_t user) {
    return zs_hotkeys_install((void (*)(void *, uint32_t, uint32_t, uint64_t))(uintptr_t)fire_fn, (void *)(uintptr_t)user);
}
void zmb_hotkeys_uninstall(void) { zs_hotkeys_uninstall(); }
int32_t zmb_hotkey_register(uint32_t slot, uint32_t keycode, uint32_t mods) { return zs_hotkey_register(slot, keycode, mods); }
void zmb_hotkey_unregister(uint32_t slot) { zs_hotkey_unregister(slot); }
int32_t zmb_hotkey_layout_code(uint32_t ch) { return zs_hotkey_layout_code(ch); }
uint32_t zmb_hotkey_count(void) { return zs_hotkey_count(); }

int32_t zmb_color_sampler_start(uint64_t token, uint64_t done_fn, uint64_t user) {
    return zs_color_sampler_start(token,
                                  (void (*)(void *, uint64_t, int32_t, uint32_t, float, float, float))(uintptr_t)done_fn,
                                  (void *)(uintptr_t)user);
}
void zmb_color_sampler_cancel(uint64_t token) { zs_color_sampler_cancel(token); }
void zmb_color_sampler_stop(void) { zs_color_sampler_stop(); }

int32_t zmb_notifications_attach(void) { return zs_notifications_attach(); }
int32_t zmb_notifications_available(void) { return zs_notifications_available(); }
void zmb_notifications_cancel(uint64_t token) { zs_notifications_cancel(token); }
void zmb_notifications_stop(void) { zs_notifications_stop(); }
int32_t zmb_notifications_begin(uint32_t op, const uint8_t *title, size_t tlen,
                                const uint8_t *body, size_t blen, uint64_t token,
                                uint64_t done_fn, uint64_t user) {
    zs_span ts = {tlen > 0 ? title : NULL, (uint32_t)tlen};
    zs_span bs = {blen > 0 ? body : NULL, (uint32_t)blen};
    return zs_notifications_begin(op, ts, bs, token,
                                  (zs_notification_done)(uintptr_t)done_fn,
                                  (void *)(uintptr_t)user);
}

int32_t zmb_url_check(const uint8_t *url, size_t len) {
    zs_span sp = {len > 0 ? url : NULL, (uint32_t)len};
    return zs_url_check(sp);
}
int32_t zmb_url_open(const uint8_t *url, size_t len, uint64_t token) {
    zs_span sp = {len > 0 ? url : NULL, (uint32_t)len};
    return zs_url_open(sp, token);
}
int32_t zmb_url_reveal(const uint8_t *path, size_t len) {
    zs_span sp = {len > 0 ? path : NULL, (uint32_t)len};
    return zs_url_reveal(sp);
}

int32_t zmb_os_keychain_get(const uint8_t *svc, size_t slen, const uint8_t *acct, size_t alen,
                            uint8_t *out, size_t out_cap, uint64_t *out_len) {
    uint8_t *ptr = NULL;
    uint32_t len = 0;
    int32_t rc = zos_keychain_get(svc, (uint32_t)slen, acct, (uint32_t)alen, &ptr, &len);
    if (out_len) *out_len = (uint64_t)len;
    if (rc != ZOS_OK) {
        if (ptr) zos_secure_free(ptr, len);
        return rc;
    }
    if (len > out_cap) {
        if (ptr) zos_secure_free(ptr, len);
        return ZOS_TOO_LARGE;
    }
    if (len > 0 && ptr && out) memcpy(out, ptr, len);
    if (ptr) zos_secure_free(ptr, len);
    return ZOS_OK;
}
int32_t zmb_os_keychain_set(const uint8_t *svc, size_t slen, const uint8_t *acct, size_t alen,
                            const uint8_t *label, size_t llen, const uint8_t *secret, size_t seclen,
                            uint32_t accessible) {
    return zos_keychain_set(svc, (uint32_t)slen, acct, (uint32_t)alen,
                            llen > 0 ? label : NULL, (uint32_t)llen,
                            seclen > 0 ? secret : NULL, (uint32_t)seclen, accessible);
}
int32_t zmb_os_keychain_delete(const uint8_t *svc, size_t slen, const uint8_t *acct, size_t alen) {
    return zos_keychain_delete(svc, (uint32_t)slen, acct, (uint32_t)alen);
}
int32_t zmb_os_trash_move(const uint8_t *path, size_t plen, uint8_t *out, size_t out_cap, uint64_t *out_len) {
    uint8_t *ptr = NULL;
    uint32_t len = 0;
    int32_t rc = zos_trash_move_one(path, (uint32_t)plen, &ptr, &len);
    if (out_len) *out_len = (uint64_t)len;
    if (rc == ZOS_OK && len > 0 && ptr) {
        if (len <= out_cap && out) memcpy(out, ptr, len);
        else rc = ZOS_TOO_LARGE;
    }
    if (ptr) zos_secure_free(ptr, len);
    return rc;
}
int32_t zmb_os_file_rename_exclusive(const uint8_t *from, size_t flen, const uint8_t *to, size_t tlen) {
    return zos_file_rename_exclusive(from, (uint32_t)flen, to, (uint32_t)tlen);
}
int32_t zmb_os_file_open(const uint8_t *target, size_t tlen, int32_t is_path, const uint8_t *app, size_t alen) {
    return zos_file_open(target, (uint32_t)tlen, is_path != 0, alen > 0 ? app : NULL, (uint32_t)alen);
}
int32_t zmb_os_file_reveal(const uint8_t *path, size_t plen) {
    return zos_file_reveal(path, (uint32_t)plen);
}

int32_t zmb_menu_new(uint64_t *out_menu) {
    zs_menu *m = NULL;
    int rc = zs_menu_new(&m);
    if (out_menu) *out_menu = (uint64_t)(uintptr_t)m;
    return rc;
}
int32_t zmb_menu_install_bar(uint64_t menu) { return zs_menu_install_bar((zs_menu *)(uintptr_t)menu); }
void zmb_menu_free(uint64_t menu) { if (menu) zs_menu_free((zs_menu *)(uintptr_t)menu); }
void zmb_menu_set_handler(uint64_t cb_fn, uint64_t user) {
    zs_menu_set_handler((void (*)(void *, uint32_t, uint32_t))(uintptr_t)cb_fn, (void *)(uintptr_t)user);
}
void zmb_menu_set_ime_block(int32_t on) { zs_menu_set_ime_block(on); }
void zmb_menu_cancel_tracking(void) { zs_menu_cancel_tracking(); }
int32_t zmb_menu_popup(uint64_t menu, uint64_t view, float x, float y, uint32_t flags, uint64_t token) {
    return zs_menu_popup((zs_menu *)(uintptr_t)menu, (void *)(uintptr_t)view, x, y, flags, token);
}
int32_t zmb_popup_cancel(uint64_t token) { return zs_popup_cancel(token); }
void zmb_tray_free(uint64_t tray) { if (tray) zs_tray_free((zs_tray *)(uintptr_t)tray); }
int32_t zmb_tray_text(uint64_t tray, const uint8_t *text, size_t len, uint32_t tooltip) {
    zs_span sp = {len > 0 ? text : NULL, (uint32_t)len};
    return zs_tray_text((zs_tray *)(uintptr_t)tray, sp, tooltip);
}
int32_t zmb_tray_popup(uint64_t tray, uint64_t token) { return zs_tray_popup((zs_tray *)(uintptr_t)tray, token); }

int32_t zmb_app_deeplink_available(void) { return zs_app_deeplink_available(); }
int32_t zmb_app_reply_terminate(int32_t accept) { return zs_app_reply_terminate(accept); }
int32_t zmb_app_finalize_termination(void) { return zs_app_finalize_termination(); }
int32_t zmb_app_termination_pending(void) { return zs_app_termination_pending(); }
int32_t zmb_app_quit_is_repeat(void) { return zs_app_quit_is_repeat(); }
void zmb_app_activate_front(void) { zs_app_activate_front(); }
void zmb_app_detach(void) { zs_app_detach(); }
void zmb_app_uninstall(void) { zs_app_uninstall(); }
int32_t zmb_app_set_activation(uint32_t policy) { return zs_app_set_activation(policy); }
int32_t zmb_app_install(uint64_t user, uint64_t on_quit, uint64_t on_active,
                        uint64_t on_reopen, uint64_t on_open_urls) {
    zs_app_host h = {
        .user = (void *)(uintptr_t)user,
        .on_quit_request = (void (*)(void *, uint32_t, uint32_t))(uintptr_t)on_quit,
        .on_active = (void (*)(void *, uint32_t))(uintptr_t)on_active,
        .on_reopen = (void (*)(void *, uint32_t))(uintptr_t)on_reopen,
        .on_open_urls = (void (*)(void *, const uint8_t *, uint32_t))(uintptr_t)on_open_urls,
    };
    return zs_app_install(&h);
}
// zmb_services_start, zmb_services_stop and the panels an app opens: panel_host.m.
void zmb_drag_out_stop(void) { zs_drag_out_stop(); }
void zmb_drag_out_settle_promise(uint64_t ticket, int32_t ok) { zs_drag_out_settle_promise(ticket, ok); }
void zmb_alerts_cancel_all(void) { zs_alerts_cancel_all(); }
int32_t zmb_alert_cancel_token(uint64_t token) { return zs_alert_cancel_token(token); }
void zmb_panels_cancel_all(void) { zs_panels_cancel_all(); }
int32_t zmb_panel_cancel_token(uint64_t token) { return zs_panel_cancel_token(token); }

// ---- Update / Signature / Install / ExtLoad ----
int32_t zmb_http_start(const uint8_t *url, size_t url_len, uint64_t expected_size,
                       uint32_t deadline_seconds, uint64_t *out_src) {
    zr_http_source *src = NULL;
    int rc = zr_http_start(url, url_len, expected_size, deadline_seconds, &src);
    if (out_src) *out_src = (uint64_t)(uintptr_t)src;
    return rc;
}
int32_t zmb_http_start_range(const uint8_t *url, size_t url_len, uint64_t expected_size,
                             uint32_t deadline_seconds, uint64_t offset,
                             const uint8_t *val, size_t val_len, uint64_t *out_src) {
    zr_http_source *src = NULL;
    int rc = zr_http_start_range(url, url_len, expected_size, deadline_seconds, offset, val, val_len, &src);
    if (out_src) *out_src = (uint64_t)(uintptr_t)src;
    return rc;
}
int32_t zmb_http_read(uint64_t src, uint8_t *out, size_t cap, uint64_t *out_count) {
    size_t n = 0;
    int rc = zr_http_read((zr_http_source *)(uintptr_t)src, out, cap, &n);
    if (out_count) *out_count = (uint64_t)n;
    return rc;
}
int32_t zmb_http_validator(uint64_t src, uint8_t *out, size_t cap, uint64_t *out_len) {
    size_t n = 0;
    int rc = zr_http_validator((zr_http_source *)(uintptr_t)src, out, cap, &n);
    if (out_len) *out_len = (uint64_t)n;
    return rc;
}
int32_t zmb_http_failure(uint64_t src, uint32_t *out_reason, uint32_t *out_status) {
    return zr_http_failure((zr_http_source *)(uintptr_t)src, out_reason, out_status);
}
int32_t zmb_http_wake_fd(uint64_t src) { return zr_http_wake_fd((zr_http_source *)(uintptr_t)src); }
void zmb_http_cancel(uint64_t src) { if (src) zr_http_cancel((zr_http_source *)(uintptr_t)src); }
int32_t zmb_http_destroy(uint64_t src) {
    if (!src) return ZR_HTTP_EOF;
    return zr_http_destroy((zr_http_source *)(uintptr_t)src);
}
int32_t zmb_update_package_pin(void) { return zr_update_package_pin(); }
int32_t zmb_update_space_available(int32_t fd, uint64_t *out_bytes) {
    return zr_update_space_available(fd, out_bytes);
}
int32_t zmb_signature_stage_status(int32_t stage_fd, uint64_t expected_build) {
    return zr_signature_stage_status(stage_fd, expected_build);
}
int32_t zmb_assembler_metadata_check(int32_t root_fd, int32_t do_sync,
                                     uint32_t *out_status, uint32_t *out_op,
                                     int32_t *out_errno, uint64_t *out_entries) {
    zr_meta_report r = {0};
    zr_meta_status st = do_sync ? zr_assembler_metadata_check_and_sync(root_fd, &r)
                                : zr_assembler_metadata_check(root_fd, &r);
    if (out_status) *out_status = (uint32_t)r.status;
    if (out_op) *out_op = (uint32_t)r.operation;
    if (out_errno) *out_errno = r.system_errno;
    if (out_entries) *out_entries = (uint64_t)r.entries;
    return (int32_t)st;
}

int32_t zmb_ext_path_kind(const uint8_t *path, size_t len) {
    char *c = dup_cstr(path, len);
    if (!c) return 3; // missing
    struct stat st;
    int rc = lstat(c, &st);
    free(c);
    if (rc != 0) return 3;
    if (S_ISREG(st.st_mode)) return 0;
    if (S_ISLNK(st.st_mode)) return 1;
    return 2;
}

uint64_t zmb_ext_canonical(const uint8_t *path, size_t len, uint8_t *out, size_t out_cap) {
    char *c = dup_cstr(path, len);
    if (!c) return 0;
    char buf[4097];
    char *res = realpath(c, buf);
    free(c);
    if (!res) return 0;
    size_t n = strlen(res);
    return (uint64_t)copy_bytes_clamp((const uint8_t *)res, n, out, out_cap);
}

uint64_t zmb_ext_executable_path(uint8_t *out, size_t out_cap) {
    uint32_t size = 0;
    (void)_NSGetExecutablePath(NULL, &size);
    if (size == 0) return 0;
    char *buf = (char *)malloc(size);
    if (!buf) return 0;
    uint64_t n = 0;
    if (_NSGetExecutablePath(buf, &size) == 0) {
        n = (uint64_t)copy_bytes_clamp((const uint8_t *)buf, strlen(buf), out, out_cap);
    }
    free(buf);
    return n;
}

uint64_t zmb_ext_frameworks_dir(uint8_t *out, size_t out_cap) {
    CFBundleRef bundle = CFBundleGetMainBundle();
    if (!bundle) return 0;
    CFURLRef url = CFBundleCopyPrivateFrameworksURL(bundle);
    if (!url) return 0;
    char buf[4097];
    uint64_t n = 0;
    if (CFURLGetFileSystemRepresentation(url, true, (UInt8 *)buf, (CFIndex)sizeof(buf))) {
        n = (uint64_t)copy_bytes_clamp((const uint8_t *)buf, strlen(buf), out, out_cap);
    }
    CFRelease(url);
    return n;
}

int32_t zmb_ext_app_parent_allowed(uint32_t mode, uint32_t uid, uint32_t gid) {
    return zr_app_parent_allowed_fields(mode, uid, gid) ? 1 : 0;
}
