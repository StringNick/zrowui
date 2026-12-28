#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Android NDK bridge for pkg/platform_android (arm64 ONLY).
// Under __ANDROID__, implements real ALooper/eventfd/timerfd/AChoreographer/ANativeWindow/
// AAudio/AAssetManager/ASystemFontIterator/__android_log_write calls.
// Outside __ANDROID__, provides deterministic host-testable stubs for macOS/Linux CI.

uint64_t zr_and_clock_monotonic_ns(void);
uint64_t zr_and_clock_monotonic_raw_ns(void);

int32_t zr_and_log_write(int32_t prio, const uint8_t *tag, size_t tag_len, const uint8_t *msg, size_t msg_len);
void zr_and_stdio_install_once(void);

int32_t zr_and_setenv(const uint8_t *name, size_t name_len, const uint8_t *val, size_t val_len);
size_t zr_and_getenv(const uint8_t *name, size_t name_len, uint8_t *out, size_t out_cap);

int32_t zr_and_looper_prepare(void);
int32_t zr_and_looper_wake(void);
int32_t zr_and_looper_poll_once(int32_t timeout_ms);
uint64_t zr_and_eventfd_create(void);
void zr_and_eventfd_signal(uint64_t fd);
void zr_and_eventfd_consume(uint64_t fd);
void zr_and_fd_close(uint64_t fd);

uint64_t zr_and_timer_create(uint32_t interval_ms, int32_t repeating);
int32_t zr_and_timer_arm(uint64_t handle, uint32_t ms, int32_t immediate);
void zr_and_timer_disarm(uint64_t handle);
void zr_and_timer_destroy(uint64_t handle);

void zr_and_native_window_release(uint64_t win);
int32_t zr_and_choreographer_post(uint64_t tag);

int32_t zr_and_audio_open_stream(uint32_t *out_rate, uint32_t *out_channels, uint64_t *out_stream);
void zr_and_audio_close_stream(uint64_t stream);

int32_t zr_and_asset_exists(const uint8_t *key, size_t key_len, uint64_t *out_size);
int32_t zr_and_asset_read(const uint8_t *key, size_t key_len, uint8_t *out_buf, size_t out_cap, uint32_t *out_len);

uint64_t zr_and_mutex_create(void);
void zr_and_mutex_lock(uint64_t m);
void zr_and_mutex_unlock(uint64_t m);
void zr_and_mutex_destroy(uint64_t m);

int32_t zr_and_mkdir_p_cache_subdir(const uint8_t *base, size_t base_len, const uint8_t *path, size_t path_len);
int32_t zr_and_file_write_atomic(const uint8_t *path, size_t path_len, const uint8_t *data, size_t data_len);
int32_t zr_and_file_read_size(const uint8_t *path, size_t path_len, uint64_t *out_size);

uint64_t zr_and_fonts_count_system(void);

void zr_and_activity_set_back(int32_t enabled);
void zr_and_activity_set_editor(int32_t active);
void zr_and_activity_finish(void);

#ifdef __cplusplus
}
#endif
