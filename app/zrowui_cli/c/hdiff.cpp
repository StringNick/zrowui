// Built into libzrowui_hdiff.a by tools/build_hdiff.sh, not by Blood.
#include "hdiff.h"
#include <cstring>
#include <memory>
#include <libHDiffPatch/HDiff/diff.h>
#include <zstd.h>

extern "C" uint64_t zr_cli_hdiff_encode(const uint8_t *old, size_t old_len,
                                       const uint8_t *fresh, size_t fresh_len,
                                       uint8_t *dst, size_t dst_len) {
    constexpr size_t min_size = 64 * 1024;
    constexpr size_t max_size = 64 * 1024 * 1024;
    if (!old || !fresh || !dst || old_len < min_size || old_len > max_size ||
        fresh_len < min_size || fresh_len > max_size || dst_len < 2 || dst_len > fresh_len)
        return 0;

    try {
        std::vector<uint8_t> diff;
        create_compressed_diff(fresh, fresh + fresh_len, old, old + old_len,
                               diff, nullptr, 4, false, 4);
        constexpr char magic[] = "HDIFF13&"; // includes the empty compressor's NUL
        if (diff.size() > 2 * fresh_len + 1024 || diff.size() < sizeof(magic) ||
            std::memcmp(diff.data(), magic, sizeof(magic)) != 0)
            return 0;

        // One-shot compression records the content size. Zstd 1.5.7 level 16
        // uses at most windowLog 22 (also checked by the rebuild smoke test).
        // Even a frame that fits can need temporary space beyond its end.
        // Use the Blood slice directly whenever it meets Zstd's bound.
        const size_t bound = ZSTD_compressBound(diff.size());
        std::unique_ptr<uint8_t[]> scratch;
        if (bound > dst_len)
            scratch.reset(new uint8_t[bound]);
        const size_t n = ZSTD_compress(scratch ? scratch.get() : dst, bound,
                                       diff.data(), diff.size(), 16);
        if (ZSTD_isError(n) || n >= dst_len)
            return 0;
        if (scratch)
            std::memcpy(dst, scratch.get(), n);
        return n;
    } catch (...) {
        return 0;
    }
}
