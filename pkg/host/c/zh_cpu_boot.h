// Cross-platform pixel-exact CPU boot rasterizer matching the 64-byte Instance layout
// (pkg/vulkan_gen/shader_layout.blood) and zrowui.metal shading formulas for the boot subset.
#ifndef ZH_CPU_BOOT_H
#define ZH_CPU_BOOT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct zh_cpu_inst {
    float rect[4];
    float radii[4];
    float color[4];
    float kind;
    float extra;
    uint32_t border;
    uint32_t clip;
} zh_cpu_inst;

_Static_assert(sizeof(zh_cpu_inst) == 64, "zh_cpu_inst must match 64-byte Instance layout");

enum {
    ZH_CPU_KIND_FILL = 0,
    ZH_CPU_KIND_SHADOW = 1,
    ZH_CPU_KIND_MASK = 2,
    ZH_CPU_KIND_COLOR = 3,
    ZH_CPU_KIND_CLIP = 4,
    ZH_CPU_KIND_EXT = 5,
    ZH_CPU_KIND_IMAGE = 6,
};

enum {
    ZH_CPU_EXT_FLAG = 0x80000000u,
    ZH_CPU_WORLD_FLAG = 0x40000000u,
    ZH_CPU_CLIP_MASK = 0x3fffffffu,
    ZH_CPU_CLASS_REPLACE = 256u,
    ZH_CPU_MAX_CLIP_DEPTH = 256u,
};

int32_t zh_cpu_boot_can_raster(const void *instances, uint32_t inst_count,
                               const uint32_t *batches_7, uint32_t batch_count);

int32_t zh_cpu_boot_raster(uint8_t *dst, uint32_t dst_stride, uint32_t w, uint32_t h, int32_t out_rgba,
                           float clear_r, float clear_g, float clear_b, float clear_a,
                           const void *instances, uint32_t inst_count,
                           const uint32_t *batches_7, uint32_t batch_count,
                           const uint8_t *mask_px, size_t mask_len, uint32_t mask_w, uint32_t mask_h,
                           const uint8_t *color_px, size_t color_len, uint32_t color_w, uint32_t color_h);

#ifdef __cplusplus
}
#endif

#endif
