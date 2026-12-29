#include "hdiff.h"

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

// Blood selects Link by OS. Only the arm64 macOS CLI uses the archive.
uint64_t zr_cli_hdiff(const uint8_t *old, size_t old_len, const uint8_t *fresh,
                      size_t fresh_len, uint8_t *dst, size_t dst_len) {
#if defined(__arm64__) && TARGET_OS_OSX
    return zr_cli_hdiff_encode(old, old_len, fresh, fresh_len, dst, dst_len);
#else
    (void)old;
    (void)old_len;
    (void)fresh;
    (void)fresh_len;
    (void)dst;
    (void)dst_len;
    return 0;
#endif
}
