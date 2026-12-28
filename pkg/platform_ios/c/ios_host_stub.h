#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Host-testable C shim boundary for pkg/platform_ios.
// On macOS/Linux host tests, c/ios_host_stub.c provides deterministic in-memory stubs
// so `blood check` and `blood test` run without UIKit headers.
// On iOS device/simulator builds, link c/uikit/{window_ios,loop_ios,clipboard_ios}.m
// via tools/build_ios_staticlib.sh.

uint64_t zr_ios_clock_uptime_ns(void);
size_t zr_ios_locale_preferred(uint8_t *out, size_t out_len);
int32_t zr_ios_locale_is_rtl(void);

int32_t zr_ios_loop_register_main(uint64_t wake_tag);
int32_t zr_ios_loop_wake(void);
int32_t zr_ios_loop_after(uint32_t ms);
void zr_ios_loop_after_cancel(void);
void zr_ios_loop_deadline_arm(uint32_t ms);
void zr_ios_loop_deadline_cancel(void);
void zr_ios_loop_pump_once(double seconds);

uint64_t zr_ios_timer_start(uint32_t interval_ms, uint64_t user_tag);
void zr_ios_timer_stop(uint64_t handle);

int32_t zr_ios_pb_open_stub(uint32_t kind, uint64_t *out_handle);
void zr_ios_pb_close_stub(uint64_t handle);
int32_t zr_ios_pb_change_count_stub(uint64_t handle, int64_t *out_change);
int32_t zr_ios_pb_read_text_stub(uint64_t handle, uint8_t *out_buf, size_t out_cap, uint32_t *out_len);
int32_t zr_ios_pb_write_text_stub(uint64_t handle, const uint8_t *data, size_t data_len, int64_t expect_change, int64_t *out_change);

uint64_t zr_ios_metal_layer_stub(void);
void zr_ios_layer_configure_stub(uint64_t mtl_device, uint32_t *out_w, uint32_t *out_h, float *out_scale);
void zr_ios_set_user_stub(uint64_t user);
void zr_ios_set_paused_stub(int32_t paused);
void zr_ios_set_bg_stub(uint32_t rgb);
void zr_ios_metrics_stub(float *out_w, float *out_h, float *out_scale, float *out_st, float *out_sr, float *out_sb, float *out_sl, float *out_kb);
int32_t zr_ios_display_info_stub(float *out_x, float *out_y, float *out_w, float *out_h, float *out_scale);
void zr_ios_appearance_sample_stub(uint32_t *out_scheme, uint32_t *out_flags, uint32_t *out_accent);
int32_t zr_ios_reduced_motion_stub(void);
int32_t zr_ios_set_first_responder_stub(int32_t focused);
void zr_ios_set_secure_entry_stub(int32_t on);
int32_t zr_ios_set_badge_stub(uint32_t count);
uint32_t zr_ios_stub_badge(void);
void zr_ios_discard_marked_stub(void);
int32_t zr_ios_is_active_stub(void);
int32_t zr_ios_is_visible_stub(void);
void zr_ios_main_async_stub(uint64_t ctx, uint64_t work_id);
void zr_ios_main_after_stub(uint64_t delay_ns, uint64_t ctx, uint64_t work_id);
void zr_ios_stub_set_metrics(float w, float h, float scale, float st, float sr, float sb, float sl, float kb);
void zr_ios_stub_set_appearance(uint32_t scheme, uint32_t flags, uint32_t accent);
void zr_ios_stub_set_locale(const uint8_t *tags, size_t len);
void zr_ios_stub_set_state(int32_t active, int32_t visible, int32_t reduced_motion);

uint32_t zr_ios_ct_font_epoch(void);
uint32_t zr_ios_ct_families_builds(void);
int32_t zr_ios_ct_list_families(uint32_t cap, uint8_t *out_buf, size_t out_cap, uint32_t *out_len);
void zr_ios_ct_font_changed_for_test(void);

uint32_t zr_ios_img_formats_stub(void);
int32_t zr_ios_img_probe_stub(const uint8_t *bytes, size_t len, uint32_t format, uint32_t *out_w, uint32_t *out_h, uint32_t *out_frames, uint32_t *out_loops, uint32_t *out_orientation);

#ifdef __cplusplus
}
#endif
