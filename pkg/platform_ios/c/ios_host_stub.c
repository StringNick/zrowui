#include "ios_host_stub.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__APPLE__)
#include <mach/mach_time.h>
#endif

static int32_t g_active = 1;
static int32_t g_visible = 1;
static int32_t g_reduced_motion = 0;
static int32_t g_paused = 1;
static int32_t g_secure = 0;
static uint32_t g_bg = 0;
static uint64_t g_user = 0;
static float g_w = 390.0f;
static float g_h = 844.0f;
static float g_scale = 3.0f;
static float g_st = 59.0f;
static float g_sr = 0.0f;
static float g_sb = 34.0f;
static float g_sl = 0.0f;
static float g_kb = 0.0f;
static uint32_t g_scheme = 0;
static uint32_t g_flags = 0;
static uint32_t g_accent = 0x007AFFu;
static int32_t g_loop_registered = 0;
static uint64_t g_next_timer = 1;
static uint32_t g_ct_epoch = 1;
static uint32_t g_ct_builds = 0;
static char g_locale[256] = "en-US";
static size_t g_locale_len = 5;

typedef struct {
    int alive;
    int64_t change;
    uint8_t *data;
    size_t len;
} zr_pb_slot;

#define ZR_MAX_PB 16
static zr_pb_slot g_pbs[ZR_MAX_PB];
static zr_pb_slot g_general_pb = { 1, 0, NULL, 0 };

uint64_t zr_ios_clock_uptime_ns(void) {
#if defined(__APPLE__)
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

size_t zr_ios_locale_preferred(uint8_t *out, size_t out_len) {
    if (!out || out_len == 0 || g_locale_len == 0) return 0;
    size_t n = g_locale_len < out_len ? g_locale_len : out_len;
    memcpy(out, g_locale, n);
    return n;
}

int32_t zr_ios_locale_is_rtl(void) {
    if (g_locale_len >= 2) {
        if ((g_locale[0] == 'a' && g_locale[1] == 'r') ||
            (g_locale[0] == 'h' && g_locale[1] == 'e') ||
            (g_locale[0] == 'f' && g_locale[1] == 'a') ||
            (g_locale[0] == 'u' && g_locale[1] == 'r')) {
            return 1;
        }
    }
    return 0;
}

int32_t zr_ios_loop_register_main(uint64_t wake_tag) {
    (void)wake_tag;
    g_loop_registered = 1;
    return 1;
}

int32_t zr_ios_loop_wake(void) {
    return g_loop_registered ? 1 : 0;
}

int32_t zr_ios_loop_after(uint32_t ms) {
    (void)ms;
    return g_loop_registered ? 1 : 0;
}

void zr_ios_loop_after_cancel(void) {}
void zr_ios_loop_deadline_arm(uint32_t ms) { (void)ms; }
void zr_ios_loop_deadline_cancel(void) {}
void zr_ios_loop_pump_once(double seconds) { (void)seconds; }

uint64_t zr_ios_timer_start(uint32_t interval_ms, uint64_t user_tag) {
    (void)user_tag;
    if (interval_ms == 0) return 0;
    return g_next_timer++;
}

void zr_ios_timer_stop(uint64_t handle) { (void)handle; }

static zr_pb_slot *pb_slot_of(uint64_t h) {
    if (h == 1) return &g_general_pb;
    if (h >= 2 && h < 2 + ZR_MAX_PB && g_pbs[h - 2].alive) return &g_pbs[h - 2];
    return NULL;
}

int32_t zr_ios_pb_open_stub(uint32_t kind, uint64_t *out_handle) {
    if (!out_handle) return -1;
    if (kind == 1) {
        *out_handle = 1;
        return 0;
    }
    for (int i = 0; i < ZR_MAX_PB; i++) {
        if (!g_pbs[i].alive) {
            g_pbs[i].alive = 1;
            g_pbs[i].change = 0;
            g_pbs[i].data = NULL;
            g_pbs[i].len = 0;
            *out_handle = (uint64_t)(i + 2);
            return 0;
        }
    }
    return -1;
}

void zr_ios_pb_close_stub(uint64_t handle) {
    if (handle >= 2 && handle < 2 + ZR_MAX_PB) {
        zr_pb_slot *s = &g_pbs[handle - 2];
        free(s->data);
        s->data = NULL;
        s->len = 0;
        s->alive = 0;
    }
}

int32_t zr_ios_pb_change_count_stub(uint64_t handle, int64_t *out_change) {
    zr_pb_slot *s = pb_slot_of(handle);
    if (!s || !out_change) return -1;
    *out_change = s->change;
    return 0;
}

int32_t zr_ios_pb_read_text_stub(uint64_t handle, uint8_t *out_buf, size_t out_cap, uint32_t *out_len) {
    zr_pb_slot *s = pb_slot_of(handle);
    if (!s || !out_len) return -1;
    if (!s->data || s->len == 0) {
        *out_len = 0;
        return -5;
    }
    if (!out_buf || s->len > out_cap) {
        *out_len = (uint32_t)s->len;
        return -1;
    }
    memcpy(out_buf, s->data, s->len);
    *out_len = (uint32_t)s->len;
    return 0;
}

int32_t zr_ios_pb_write_text_stub(uint64_t handle, const uint8_t *data, size_t data_len, int64_t expect_change, int64_t *out_change) {
    zr_pb_slot *s = pb_slot_of(handle);
    if (!s || (!data && data_len > 0)) return -1;
    if (data_len > (16u << 20)) return -1;
    if (expect_change >= 0 && s->change != expect_change) {
        if (out_change) *out_change = s->change;
        return -4;
    }
    uint8_t *copy = NULL;
    if (data_len > 0) {
        copy = (uint8_t *)malloc(data_len);
        if (!copy) return -1;
        memcpy(copy, data, data_len);
    }
    free(s->data);
    s->data = copy;
    s->len = data_len;
    s->change++;
    if (out_change) *out_change = s->change;
    return 0;
}

uint64_t zr_ios_metal_layer_stub(void) { return 0xC0A11A7EULL; }

void zr_ios_layer_configure_stub(uint64_t mtl_device, uint32_t *out_w, uint32_t *out_h, float *out_scale) {
    (void)mtl_device;
    if (out_w) *out_w = (uint32_t)(g_w * g_scale + 0.5f);
    if (out_h) *out_h = (uint32_t)(g_h * g_scale + 0.5f);
    if (out_scale) *out_scale = g_scale;
}

void zr_ios_set_user_stub(uint64_t user) { g_user = user; }
void zr_ios_set_paused_stub(int32_t paused) { g_paused = paused; }
void zr_ios_set_bg_stub(uint32_t rgb) { g_bg = rgb; }

void zr_ios_metrics_stub(float *out_w, float *out_h, float *out_scale, float *out_st, float *out_sr, float *out_sb, float *out_sl, float *out_kb) {
    if (out_w) *out_w = g_w;
    if (out_h) *out_h = g_h;
    if (out_scale) *out_scale = g_scale;
    if (out_st) *out_st = g_st;
    if (out_sr) *out_sr = g_sr;
    if (out_sb) *out_sb = g_sb;
    if (out_sl) *out_sl = g_sl;
    if (out_kb) *out_kb = g_kb;
}

int32_t zr_ios_display_info_stub(float *out_x, float *out_y, float *out_w, float *out_h, float *out_scale) {
    if (out_x) *out_x = 0.0f;
    if (out_y) *out_y = 0.0f;
    if (out_w) *out_w = g_w;
    if (out_h) *out_h = g_h;
    if (out_scale) *out_scale = g_scale;
    return 1;
}

void zr_ios_appearance_sample_stub(uint32_t *out_scheme, uint32_t *out_flags, uint32_t *out_accent) {
    if (out_scheme) *out_scheme = g_scheme;
    if (out_flags) *out_flags = g_flags;
    if (out_accent) *out_accent = g_accent;
}

int32_t zr_ios_reduced_motion_stub(void) { return g_reduced_motion; }
int32_t zr_ios_set_first_responder_stub(int32_t focused) { (void)focused; return 1; }
void zr_ios_set_secure_entry_stub(int32_t on) { g_secure = on; }
static uint32_t g_badge;
int32_t zr_ios_set_badge_stub(uint32_t count) { g_badge = count; return 0; }
uint32_t zr_ios_stub_badge(void) { return g_badge; }
void zr_ios_discard_marked_stub(void) {}
int32_t zr_ios_is_active_stub(void) { return g_active; }
int32_t zr_ios_is_visible_stub(void) { return g_visible; }
void zr_ios_main_async_stub(uint64_t ctx, uint64_t work_id) { (void)ctx; (void)work_id; }
void zr_ios_main_after_stub(uint64_t delay_ns, uint64_t ctx, uint64_t work_id) { (void)delay_ns; (void)ctx; (void)work_id; }

void zr_ios_stub_set_metrics(float w, float h, float scale, float st, float sr, float sb, float sl, float kb) {
    g_w = w; g_h = h; g_scale = scale; g_st = st; g_sr = sr; g_sb = sb; g_sl = sl; g_kb = kb;
}

void zr_ios_stub_set_appearance(uint32_t scheme, uint32_t flags, uint32_t accent) {
    g_scheme = scheme; g_flags = flags; g_accent = accent;
}

void zr_ios_stub_set_locale(const uint8_t *tags, size_t len) {
    if (!tags || len == 0) { g_locale_len = 0; return; }
    size_t n = len < sizeof(g_locale) ? len : sizeof(g_locale);
    memcpy(g_locale, tags, n);
    g_locale_len = n;
}

void zr_ios_stub_set_state(int32_t active, int32_t visible, int32_t reduced_motion) {
    g_active = active; g_visible = visible; g_reduced_motion = reduced_motion;
}

uint32_t zr_ios_ct_font_epoch(void) { return g_ct_epoch; }
uint32_t zr_ios_ct_families_builds(void) { return g_ct_builds; }
void zr_ios_ct_font_changed_for_test(void) { g_ct_epoch++; }

int32_t zr_ios_ct_list_families(uint32_t cap, uint8_t *out_buf, size_t out_cap, uint32_t *out_len) {
    if (!out_len) return 1;
    // Empty fonts_wire header: version=1, epoch, count=0, skipped=0 (16 bytes LE).
    if (cap < 16 || out_cap < 16 || !out_buf) {
        *out_len = 0;
        return 3;
    }
    memset(out_buf, 0, 16);
    out_buf[0] = 1;
    out_buf[4] = (uint8_t)(g_ct_epoch & 0xFFu);
    out_buf[5] = (uint8_t)((g_ct_epoch >> 8) & 0xFFu);
    out_buf[6] = (uint8_t)((g_ct_epoch >> 16) & 0xFFu);
    out_buf[7] = (uint8_t)((g_ct_epoch >> 24) & 0xFFu);
    *out_len = 16;
    g_ct_builds++;
    return 0;
}

uint32_t zr_ios_img_formats_stub(void) {
    // PNG (1), JPEG (2), GIF (3), BMP (4), WebP (5), HEIC (6)
    return 0x3Fu;
}

int32_t zr_ios_img_probe_stub(const uint8_t *bytes, size_t len, uint32_t format, uint32_t *out_w, uint32_t *out_h, uint32_t *out_frames, uint32_t *out_loops, uint32_t *out_orientation) {
    (void)bytes;
    if (len == 0 || format == 0 || format > 6) return 2;
    if (out_w) *out_w = 1;
    if (out_h) *out_h = 1;
    if (out_frames) *out_frames = 1;
    if (out_loops) *out_loops = 0;
    if (out_orientation) *out_orientation = 1;
    return 0;
}
