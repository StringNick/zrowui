#ifndef ZR_POSIX_ASSEMBLER_METADATA_H
#define ZR_POSIX_ASSEMBLER_METADATA_H
#include <stddef.h>
#include <stdint.h>

typedef enum {
    ZR_POSIX_META_OK = 0,
    ZR_POSIX_META_ROOT = 1,
    ZR_POSIX_META_OWNER = 2,
    ZR_POSIX_META_UNSUPPORTED_VOLUME = 3,
    ZR_POSIX_META_UNSUPPORTED_OBJECT = 4,
    ZR_POSIX_META_HARDLINK = 5,
    ZR_POSIX_META_MODE = 6,
    ZR_POSIX_META_FLAGS = 7,
    ZR_POSIX_META_XATTR = 8,
    ZR_POSIX_META_ACL = 9,
    ZR_POSIX_META_LIMIT = 10,
    ZR_POSIX_META_CHANGED = 11,
    ZR_POSIX_META_IO = 12,
    ZR_POSIX_META_CLEANUP = 13
} ZrPosixMetaStatus;

typedef enum {
    ZR_POSIX_META_OP_NONE = 0,
    ZR_POSIX_META_OP_STAT = 1,
    ZR_POSIX_META_OP_VOLUME = 2,
    ZR_POSIX_META_OP_OPEN = 3,
    ZR_POSIX_META_OP_XATTR = 4,
    ZR_POSIX_META_OP_ACL = 5,
    ZR_POSIX_META_OP_READDIR = 6,
    ZR_POSIX_META_OP_CLOSE = 7,
    ZR_POSIX_META_OP_CLOSEDIR = 8,
    ZR_POSIX_META_OP_FSYNC = 9
} ZrPosixMetaOp;

typedef struct {
    ZrPosixMetaStatus status;
    ZrPosixMetaStatus original;
    ZrPosixMetaOp operation;
    int system_errno;
    size_t entries;
    size_t cleanup_failures;
    ZrPosixMetaOp first_cleanup_operation;
    int first_cleanup_errno;
} ZrPosixMetaReport;

typedef ZrPosixMetaStatus (*ZrPosixMetaCheckerFn)(int root_fd, ZrPosixMetaReport *report, int do_sync);

void zr_posix_assembler_metadata_set_checker(ZrPosixMetaCheckerFn fn);
ZrPosixMetaStatus zr_posix_assembler_metadata_check(int root_fd, ZrPosixMetaReport *report);
ZrPosixMetaStatus zr_posix_assembler_metadata_check_and_sync(int root_fd, ZrPosixMetaReport *report);
int32_t zr_posix_assembler_metadata_wire(int32_t root_fd, uint8_t *out, size_t out_len, int32_t do_sync);
#endif
