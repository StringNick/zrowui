// VM tag walk shim (vm_tags.c): internal to the library, not the C ABI.
#pragma once
#include <stdint.h>

enum { ZR_VM_TAGS = 256 };

typedef struct {
    uint64_t virtual_bytes;
    uint64_t resident_bytes;
    uint64_t dirty_bytes;
    uint64_t swapped_bytes;
} zr_vm_tag;

// Fills `out[tag]` for every VM user tag (0..255) of this task. 0 on success, -1 when the kernel refused a step (out is then partial).
int zr_vm_tags_walk(zr_vm_tag out[ZR_VM_TAGS]);
