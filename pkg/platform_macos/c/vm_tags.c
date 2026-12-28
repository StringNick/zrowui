// VM tag walk (docs/CONTRACT.md "Memory diagnostics", platform/macos/vm_tags.zig): this task's regions grouped by their VM user tag, the view
// vmmap and Activity Monitor's "App-Specific Tag" rows give. One walk per call, nothing kept. Any thread: it reads the task's own map.
#include "vm_tags.h"

#include <mach/mach.h>
#include <mach/mach_vm.h>

int zr_vm_tags_walk(zr_vm_tag out[ZR_VM_TAGS]) {
    if (!out) return -1;
    for (unsigned i = 0; i < ZR_VM_TAGS; i++) out[i] = (zr_vm_tag){0, 0, 0, 0};
    const task_t task = mach_task_self();
    vm_size_t page = 0;
    if (host_page_size(mach_host_self(), &page) != KERN_SUCCESS || page == 0) return -1;
    mach_vm_address_t addr = 0;
    natural_t depth = 0;
    for (;;) {
        mach_vm_size_t size = 0;
        vm_region_submap_info_data_64_t info;
        mach_msg_type_number_t count = VM_REGION_SUBMAP_INFO_COUNT_64;
        const kern_return_t kr = mach_vm_region_recurse(task, &addr, &size, &depth, (vm_region_recurse_info_t)&info, &count);
        if (kr == KERN_INVALID_ADDRESS) break; // past the last region
        if (kr != KERN_SUCCESS) return -1;
        if (info.is_submap) { // descend into a nested map (the shared region): its regions carry the tags
            depth++;
            continue;
        }
        zr_vm_tag *t = &out[info.user_tag & (ZR_VM_TAGS - 1)];
        t->virtual_bytes += size;
        t->resident_bytes += (uint64_t)info.pages_resident * page;
        t->dirty_bytes += (uint64_t)info.pages_dirtied * page;
        t->swapped_bytes += (uint64_t)info.pages_swapped_out * page;
        addr += size;
    }
    return 0;
}
