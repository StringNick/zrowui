// Run by build_hdiff.sh. Decode with the upstream reference implementations.
#include "hdiff.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <libHDiffPatch/HDiff/diff.h>
#define ZSTD_STATIC_LINKING_ONLY
#include <zstd.h>

using Bytes = std::vector<uint8_t>;

static size_t roundtrip(const Bytes &old, const Bytes &fresh) {
    Bytes dst(fresh.size());
    const size_t n = zr_cli_hdiff(old.data(), old.size(), fresh.data(), fresh.size(),
                                  dst.data(), dst.size());
    assert(n && n < dst.size());
    assert(ZSTD_findFrameCompressedSize(dst.data(), n) == n);
    ZSTD_frameHeader header{};
    assert(ZSTD_getFrameHeader(&header, dst.data(), n) == 0);
    assert(header.frameType == ZSTD_frame && header.windowSize <= (1u << 23));
    assert(header.frameContentSize >= sizeof("HDIFF13&"));
    assert(header.frameContentSize <= 2 * fresh.size() + 1024);
    Bytes diff(header.frameContentSize);
    assert(ZSTD_decompress(diff.data(), diff.size(), dst.data(), n) == diff.size());
    assert(std::memcmp(diff.data(), "HDIFF13&", sizeof("HDIFF13&")) == 0);
    assert(check_compressed_diff(fresh.data(), fresh.data() + fresh.size(),
                                 old.data(), old.data() + old.size(),
                                 diff.data(), diff.data() + diff.size(), nullptr));
    std::printf("HDiff: %zu -> %zu bytes, diff %zu, frame %zu, window %llu\n",
                old.size(), fresh.size(), diff.size(), n, header.windowSize);
    return n;
}

int main() {
    Bytes old(65536);
    for (size_t i = 0; i < old.size(); ++i)
        old[i] = static_cast<uint8_t>(i);
    Bytes fresh = old;
    fresh.insert(fresh.begin() + 1000, 789, 42);
    const size_t n = roundtrip(old, fresh);
    Bytes dst(n + 1, 0x55);
    assert(!zr_cli_hdiff(old.data(), old.size(), fresh.data(), fresh.size(), dst.data(), n));
    assert(dst[n] == 0x55);
    assert(zr_cli_hdiff(old.data(), old.size(), fresh.data(), fresh.size(), dst.data(), n + 1) == n);
    assert(!zr_cli_hdiff(old.data(), old.size(), fresh.data(), fresh.size(), dst.data(), 2));
    assert(!zr_cli_hdiff(nullptr, old.size(), fresh.data(), fresh.size(), dst.data(), n));
    assert(!zr_cli_hdiff(old.data(), old.size() - 1, fresh.data(), fresh.size(), dst.data(), n));
    assert(!zr_cli_hdiff(old.data(), old.size(), fresh.data(), (64u << 20) + 1, dst.data(), n));

    // Exceed a full level-16 window with unmatched but compressible bytes.
    fresh.assign(5u << 20, 42);
    roundtrip(old, fresh);
}
