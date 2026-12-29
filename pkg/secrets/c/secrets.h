// The store of the system for secrets, one file for each system. `app` and `name` are UTF-8 without a NUL, checked by `secrets.blood`.
//
// `why` gets the code of the system when the answer is ZSEC_FAILED: never a name, never a part of a value.
#ifndef ZROWUI_SECRETS_H
#define ZROWUI_SECRETS_H

#include <stddef.h>
#include <stdint.h>

enum { ZSEC_OK = 0, ZSEC_NONE = 1, ZSEC_UNAVAILABLE = 2, ZSEC_DENIED = 3, ZSEC_TOO_LARGE = 4, ZSEC_FAILED = 5 };

int32_t zsec_get(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *out, size_t cap, uint64_t *len, uint8_t *why, size_t why_cap);
int32_t zsec_set(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, const uint8_t *label, size_t label_len, const uint8_t *value, size_t value_len,
                 uint8_t *why, size_t why_cap);
int32_t zsec_delete(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *why, size_t why_cap);
// Asks nobody and opens nothing.
int32_t zsec_available(void);
// 1 in a debug build when this thread is the one of a window, which a store that asks the person would freeze.
int32_t zsec_on_window_thread(void);

#ifdef _WIN32
// Windows has room for 2560 bytes in an entry, so `parts.blood` makes one secret of several. `mark`: the value is not a secret but says where its parts are.
int32_t zsec_entry_read(const uint8_t *target, size_t target_len, uint8_t *out, size_t cap, uint64_t *len, uint32_t *mark, uint8_t *why, size_t why_cap);
int32_t zsec_entry_write(const uint8_t *target, size_t target_len, const uint8_t *label, size_t label_len, const uint8_t *value, size_t value_len, uint32_t mark, uint8_t *why, size_t why_cap);
int32_t zsec_entry_erase(const uint8_t *target, size_t target_len, uint8_t *why, size_t why_cap);
// One at a time, over all programs of this person.
void zsec_entries_hold(void);
void zsec_entries_release(void);
#endif

#ifdef __OPTIMIZE__
#define ZSEC_DEBUG 0
#else
#define ZSEC_DEBUG 1
#endif
#define ZSEC_WINDOW_THREAD "zrowui_secrets: called on the thread of the window, which freezes it for as long as the person thinks; ask from a worker of zrowui_lane\n"

#endif
