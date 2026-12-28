// TEST ONLY (ZR_TEST_HOOKS): bounded, opt-in key-routing trace on stderr, and the inspector's key-routing ring. Internal to the native test
// and inspector builds; not part of the zrowui C ABI and not exported from the library.
#ifndef ZROWUI_KEY_TRACE_H
#define ZROWUI_KEY_TRACE_H

#include <stdint.h>
#include "window_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ZW_KT_HIDDEN __attribute__((visibility("hidden")))

// 1 while ZROWUI_TEST_KEY_TRACE is set and the line budget is not spent.
ZW_KT_HIDDEN int zw_key_trace_enabled(void);
// Writes one line (the helper adds the sequence and flushes stderr). Ignored when disabled or over the cap.
ZW_KT_HIDDEN void zw_key_trace_line(const char *line);

// Key-routing ring (its record and values: window_abi.h). Recording happens on the main thread (where AppKit delivers keys) only while
// enabled; the ring keeps the most recent `ZW_KR_CAP` events. Enabling and disabling both clear it, so a disabled ring is empty (read it
// before disabling).

ZW_KT_HIDDEN void zw_key_ring_set(int on);
ZW_KT_HIDDEN int zw_key_ring_enabled(void);
ZW_KT_HIDDEN void zw_key_ring_record(uint8_t event, uint8_t outcome, uint8_t handler, uint8_t flags, uint16_t key_code, uint32_t modifiers, const char *chars, uint64_t window);
// Copies up to `cap` of the most recent events, oldest first; `recorded` receives the total recorded since the last enable. Returns the count.
ZW_KT_HIDDEN uint32_t zw_key_ring_read(zw_key_rec *out, uint32_t cap, uint64_t *recorded);

#ifdef __cplusplus
}
#endif

#endif
