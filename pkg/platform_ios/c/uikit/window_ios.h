#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void (*on_frame)(void *user, double timestamp, double target_timestamp, double duration, uint64_t enter_ns);
    void (*on_resize)(void *user, uint32_t width_px, uint32_t height_px, float scale, float safe_top, float safe_right, float safe_bottom, float safe_left, float kb_height);
    void (*on_touch)(void *user, uint32_t kind, float x, float y, uint64_t timestamp_ns, uint32_t modifiers);
    void (*on_key)(void *user, uint32_t kind, uint32_t hid, uint32_t modifiers, const char *chars, uint32_t chars_len, const char *plain, uint32_t plain_len, uint64_t timestamp_ns);
    void (*on_text_insert)(void *user, const char *utf8, uint32_t len);
    void (*on_text_delete_backward)(void *user);
    void (*on_text_mark)(void *user, const char *utf8, uint32_t len, uint32_t sel_loc, uint32_t sel_len);
    void (*on_text_unmark)(void *user);
    void (*on_appearance)(void *user, uint32_t scheme, uint32_t flags, uint32_t accent);
    void (*on_lifecycle)(void *user, uint32_t active, uint32_t visible);
    void (*on_main_init)(void);
} zr_ios_callbacks;

// Registers the Zig callback table. Called before or during launch on the main thread.
void zr_ios_set_callbacks(const zr_ios_callbacks *cbs);
// Returns the CAMetalLayer* (void*) of the root ZrowuiMetalView, or NULL if not yet mounted.
void *zr_ios_metal_layer(void);
// Configures the CAMetalLayer with the Metal device and queries drawable metrics.
void zr_ios_layer_configure(void *mtl_device, uint32_t *out_w, uint32_t *out_h, float *out_scale);
// Attaches or detaches the user pointer passed to callbacks.
void zr_ios_set_user(void *user);
// Controls CADisplayLink pause state.
void zr_ios_set_paused(int paused);
// Updates background color (r | g<<8 | b<<16, matching core/windows.zig background_rgb).
void zr_ios_set_bg(uint32_t rgb);
// Queries current metrics: frame size (pt), scale, safe area insets (pt), keyboard height (pt).
void zr_ios_metrics(float *out_w, float *out_h, float *out_scale, float *out_st, float *out_sr, float *out_sb, float *out_sl, float *out_kb);
// Queries display bounds & scale (display 0 = main screen).
int zr_ios_display_info(float *out_x, float *out_y, float *out_w, float *out_h, float *out_scale);
// Queries current system appearance (scheme 0=light/1=dark, flags, accent 0xRRGGBB).
void zr_ios_appearance_sample(uint32_t *out_scheme, uint32_t *out_flags, uint32_t *out_accent);
// Queries UIAccessibilityIsReduceMotionEnabled().
int zr_ios_reduced_motion(void);
// Focuses/blurs the ZrowuiMetalView as first responder for UITextInput/keyboard.
int zr_ios_set_first_responder(int focused);
// Configures secureTextEntry on the ZrowuiMetalView.
void zr_ios_set_secure_entry(int on);
// The number on the icon of the application, 0 for none. iOS shows it once the person has allowed badges with the notifications.
int zr_ios_set_badge(uint32_t count);
// Discards any marked text composition on the ZrowuiMetalView.
void zr_ios_discard_marked(void);
// Updates window active/visible flags.
int zr_ios_is_active(void);
int zr_ios_is_visible(void);
// Entry point for the iOS stub executable.
int zrowui_ios_main(int argc, char *argv[]);

#ifdef __cplusplus
}
#endif
