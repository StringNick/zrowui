#ifndef ZR_ASSEMBLER_METADATA_H
#define ZR_ASSEMBLER_METADATA_H

#include <stddef.h>

/* assembler-app-v1 is a pre-notary metadata policy, not a signature,
 * notarization, full metadata identity, snapshot, or install check. The
 * borrowed directory fd and all descendants must remain on a supported local
 * volume with exclusive namespace/tree ownership: no concurrent same-UID
 * writers, pre-existing writable descriptors, renames, or mount changes.
 * Reading attributes may update access times. flistxattr only sees attributes
 * visible to the caller; allowed com.apple.provenance is neither read nor
 * compared. An unobservable attribute is not proven absent. Directories,
 * including root, must be 0755; regular files must be 0644 or 0755, without
 * special bits. */
typedef enum {
    ZR_META_OK, ZR_META_ROOT, ZR_META_OWNER, ZR_META_UNSUPPORTED_VOLUME,
    ZR_META_UNSUPPORTED_OBJECT, ZR_META_HARDLINK, ZR_META_MODE, ZR_META_FLAGS, ZR_META_XATTR,
    ZR_META_ACL, ZR_META_LIMIT, ZR_META_CHANGED, ZR_META_IO, ZR_META_CLEANUP
} zr_meta_status;
typedef enum { ZR_META_OP_NONE, ZR_META_OP_STAT, ZR_META_OP_VOLUME,
    ZR_META_OP_OPEN, ZR_META_OP_XATTR, ZR_META_OP_ACL, ZR_META_OP_READDIR,
    ZR_META_OP_CLOSE, ZR_META_OP_CLOSEDIR, ZR_META_OP_FSYNC } zr_meta_operation;
typedef struct {
    zr_meta_status status;
    zr_meta_status original;
    zr_meta_operation operation;
    int system_errno;
    size_t entries;
    size_t cleanup_failures;
    zr_meta_operation first_cleanup_operation;
    int first_cleanup_errno;
} zr_meta_report;

/* Limits: 65,536 descendants, 1,024 path bytes, 64 levels and 64 KiB of
 * visible xattr names per object. Report is initialized even on failure. */
zr_meta_status zr_assembler_metadata_check(int root_fd, zr_meta_report *report);
zr_meta_status zr_assembler_metadata_check_and_sync(int root_fd, zr_meta_report *report);
#endif
