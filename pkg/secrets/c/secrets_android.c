// Android: the entries of `HostAsk.SecretSet`, which `HostKeys.java` seals with a key of the Keystore. The window host has the way to Java and calls it;
// a program without that host has no Java, and so no store.
#ifdef __ANDROID__
#include "secrets.h"

#include <string.h>

// Of pkg/host/android/c/host_android.c. `op`: 0 get, 1 set, 2 delete. The answer is one of `ZSEC_*`. Blocks; not for the UI thread.
extern int32_t zh_android_secret(int32_t op, const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, const uint8_t *value, size_t value_len, uint8_t *out, size_t cap,
                                 uint64_t *len, uint8_t *why, size_t why_cap) __attribute__((weak));

int32_t zsec_get(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *out, size_t cap, uint64_t *len, uint8_t *why, size_t why_cap) {
    if (!zh_android_secret) return ZSEC_UNAVAILABLE;
    return zh_android_secret(0, app, app_len, name, name_len, NULL, 0, out, cap, len, why, why_cap);
}

int32_t zsec_set(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, const uint8_t *label, size_t label_len, const uint8_t *value, size_t value_len,
                 uint8_t *why, size_t why_cap) {
    // No list of the system shows these entries, so there is nobody to read a label.
    (void)label; (void)label_len;
    uint64_t none = 0;
    if (!zh_android_secret) return ZSEC_UNAVAILABLE;
    return zh_android_secret(1, app, app_len, name, name_len, value, value_len, NULL, 0, &none, why, why_cap);
}

int32_t zsec_delete(const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, uint8_t *why, size_t why_cap) {
    uint64_t none = 0;
    if (!zh_android_secret) return ZSEC_UNAVAILABLE;
    return zh_android_secret(2, app, app_len, name, name_len, NULL, 0, NULL, 0, &none, why, why_cap);
}

int32_t zsec_available(void) { return zh_android_secret != NULL; }
// Java refuses the UI thread itself, in a release too.
int32_t zsec_on_window_thread(void) { return 0; }
#else
typedef int zsec_no_keystore;
#endif
