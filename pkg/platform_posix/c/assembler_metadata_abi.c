// Fixed-width wire adapter for assembler metadata checks with pluggable checker fn pointer.
// Default stub returns ZR_POSIX_META_ROOT for fd < 0 and ZR_POSIX_META_UNSUPPORTED_VOLUME otherwise.
#include "assembler_metadata.h"
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>

// Wire layout matching zrowui_update_assembler_metadata_report (72 bytes).
enum {
    OFF_ENTRIES = 0,
    OFF_CLEANUP_COUNT = 4,
    OFF_SYSTEM_ERRNO = 8,
    OFF_CLEANUP_ERRNO = 12,
    OFF_ORIGINAL = 16,      // 24 bytes
    OFF_OPERATION = 40,     // 16 bytes
    OFF_CLEANUP_OP = 56,    // 16 bytes
    REPORT_LEN = 72
};

// Mirror zrowui status codes.
enum {
    ZR_ST_OK = 0,
    ZR_ST_INVALID_ARG = 1,
    ZR_ST_TOO_LARGE = 6,
    ZR_ST_PLATFORM_FAILED = 10
};

static _Atomic(ZrPosixMetaCheckerFn) g_checker = NULL;

void zr_posix_assembler_metadata_set_checker(ZrPosixMetaCheckerFn fn) {
    atomic_store_explicit(&g_checker, fn, memory_order_release);
}

static ZrPosixMetaStatus default_check(int root_fd, ZrPosixMetaReport *report, int do_sync) {
    (void)do_sync;
    memset(report, 0, sizeof(*report));
    if (root_fd < 0) {
        report->status = ZR_POSIX_META_ROOT;
        report->original = ZR_POSIX_META_ROOT;
        report->operation = ZR_POSIX_META_OP_STAT;
        return ZR_POSIX_META_ROOT;
    }
    report->status = ZR_POSIX_META_UNSUPPORTED_VOLUME;
    report->original = ZR_POSIX_META_UNSUPPORTED_VOLUME;
    report->operation = ZR_POSIX_META_OP_VOLUME;
    return ZR_POSIX_META_UNSUPPORTED_VOLUME;
}

ZrPosixMetaStatus zr_posix_assembler_metadata_check(int root_fd, ZrPosixMetaReport *report) {
    ZrPosixMetaCheckerFn fn = atomic_load_explicit(&g_checker, memory_order_acquire);
    return fn ? fn(root_fd, report, 0) : default_check(root_fd, report, 0);
}

ZrPosixMetaStatus zr_posix_assembler_metadata_check_and_sync(int root_fd, ZrPosixMetaReport *report) {
    ZrPosixMetaCheckerFn fn = atomic_load_explicit(&g_checker, memory_order_acquire);
    return fn ? fn(root_fd, report, 1) : default_check(root_fd, report, 1);
}

static void put32(uint8_t *p, uint32_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
    p[2] = (uint8_t)(value >> 16);
    p[3] = (uint8_t)(value >> 24);
}

static const char *reason_str(ZrPosixMetaStatus value) {
    switch (value) {
    case ZR_POSIX_META_OK: return "";
    case ZR_POSIX_META_ROOT: return "root";
    case ZR_POSIX_META_OWNER: return "owner";
    case ZR_POSIX_META_UNSUPPORTED_VOLUME: return "unsupported_volume";
    case ZR_POSIX_META_UNSUPPORTED_OBJECT: return "unsupported_object";
    case ZR_POSIX_META_HARDLINK: return "hardlink";
    case ZR_POSIX_META_MODE: return "mode";
    case ZR_POSIX_META_FLAGS: return "flags";
    case ZR_POSIX_META_XATTR: return "xattr";
    case ZR_POSIX_META_ACL: return "acl";
    case ZR_POSIX_META_LIMIT: return "limit";
    case ZR_POSIX_META_CHANGED: return "changed";
    case ZR_POSIX_META_IO: return "io";
    case ZR_POSIX_META_CLEANUP: return "cleanup";
    }
    return "unknown";
}

static const char *op_str(ZrPosixMetaOp value) {
    switch (value) {
    case ZR_POSIX_META_OP_NONE: return "";
    case ZR_POSIX_META_OP_STAT: return "stat";
    case ZR_POSIX_META_OP_VOLUME: return "volume";
    case ZR_POSIX_META_OP_OPEN: return "open";
    case ZR_POSIX_META_OP_XATTR: return "xattr";
    case ZR_POSIX_META_OP_ACL: return "acl";
    case ZR_POSIX_META_OP_READDIR: return "readdir";
    case ZR_POSIX_META_OP_CLOSE: return "close";
    case ZR_POSIX_META_OP_CLOSEDIR: return "closedir";
    case ZR_POSIX_META_OP_FSYNC: return "fsync";
    }
    return "unknown";
}

static void put_field(uint8_t *dst, size_t cap, const char *s) {
    size_t n = strlen(s);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, s, n);
}

int32_t zr_posix_assembler_metadata_wire(int32_t root_fd, uint8_t *out, size_t out_len, int32_t do_sync) {
    if (!out || out_len < REPORT_LEN) return ZR_ST_TOO_LARGE;
    ZrPosixMetaReport report;
    memset(&report, 0, sizeof(report));
    ZrPosixMetaStatus result = do_sync
        ? zr_posix_assembler_metadata_check_and_sync(root_fd, &report)
        : zr_posix_assembler_metadata_check(root_fd, &report);
    memset(out, 0, REPORT_LEN);
    if (report.entries > UINT32_MAX || report.cleanup_failures > UINT32_MAX ||
        report.system_errno < 0 || report.first_cleanup_errno < 0) {
        return ZR_ST_PLATFORM_FAILED;
    }
    put32(out + OFF_ENTRIES, (uint32_t)report.entries);
    put32(out + OFF_CLEANUP_COUNT, (uint32_t)report.cleanup_failures);
    put32(out + OFF_SYSTEM_ERRNO, (uint32_t)report.system_errno);
    put32(out + OFF_CLEANUP_ERRNO, (uint32_t)report.first_cleanup_errno);
    put_field(out + OFF_ORIGINAL, 24u, reason_str(report.original));
    put_field(out + OFF_OPERATION, 16u, op_str(report.operation));
    put_field(out + OFF_CLEANUP_OP, 16u, op_str(report.first_cleanup_operation));
    if (report.cleanup_failures != 0u || result == ZR_POSIX_META_CLEANUP) return ZR_ST_PLATFORM_FAILED;
    if (result == ZR_POSIX_META_OK) return ZR_ST_OK;
    if (result == ZR_POSIX_META_ROOT) return ZR_ST_INVALID_ARG;
    if (result == ZR_POSIX_META_LIMIT) return ZR_ST_TOO_LARGE;
    return ZR_ST_PLATFORM_FAILED;
}
