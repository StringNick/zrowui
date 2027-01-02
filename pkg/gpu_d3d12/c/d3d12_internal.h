// Internal structures, dynamic DLL table, minimal DirectComposition COM vtables,
// and helper prototypes shared across pkg/gpu_d3d12/c/*.c.
// Strictly C11, ZERO #include <dcomp.h> (mingw-w64 dcomp.h fails in pure C mode).
#ifndef ZROW_D3D12_INTERNAL_H
#define ZROW_D3D12_INTERNAL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#ifndef WIDL_C_INLINE_WRAPPERS
#define WIDL_C_INLINE_WRAPPERS
#endif

#include "d3d12_bridge.h"
#include "d3d12_shaders_embed.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <d3d12shader.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// Verify shared wire struct sizes match gpu_core/render_types.blood and metal_offscreen.h.
_Static_assert(sizeof(zr_d3d12_batch) == 36, "zr_d3d12_batch size mismatch");
_Static_assert(sizeof(zr_d3d12_image) == 32, "zr_d3d12_image size mismatch");
_Static_assert(sizeof(zr_d3d12_effect) == 52, "zr_d3d12_effect size mismatch");
_Static_assert(sizeof(zr_d3d12_args) == 40, "zr_d3d12_args size mismatch");
_Static_assert(sizeof(zr_d3d12_step) == 80, "zr_d3d12_step size mismatch");
_Static_assert(sizeof(zr_d3d12_shade) == 56, "zr_d3d12_shade size mismatch");
_Static_assert(sizeof(zr_d3d12_image_stats) == 120, "zr_d3d12_image_stats size mismatch");
_Static_assert(sizeof(zr_d3d12_fx6a_stats) == 104, "zr_d3d12_fx6a_stats size mismatch");
_Static_assert(sizeof(zr_d3d12_surface_fx6a_stats) == 48, "zr_d3d12_surface_fx6a_stats size mismatch");
_Static_assert(sizeof(zr_d3d12_target_bytes) == 24, "zr_d3d12_target_bytes size mismatch");
_Static_assert(sizeof(zr_d3d12_stats) == 40, "zr_d3d12_stats size mismatch");
_Static_assert(sizeof(zr_d3d12_pso_cache_stats) == 64, "zr_d3d12_pso_cache_stats size mismatch");

#define ZR_D3D12_MAX_LEVELS 14u
#define ZR_D3D12_INSTANCE_STRIDE_DEFAULT 64u
// Room for four windows whose frames in flight all have the most layers: a layer takes one view to draw into it and two to read and write it.
// 32 bytes each, in the memory of the CPU.
#define ZR_D3D12_RTV_HEAP_SIZE (4u * ZR_D3D12_FRAMES * ZR_D3D12_INDICES + 256u)
#define ZR_D3D12_CPU_SRV_HEAP_SIZE (2u * ZR_D3D12_RTV_HEAP_SIZE + 4096u)
#define ZR_D3D12_GPU_DESC_STATIC 64u
#define ZR_D3D12_GPU_STATIC_EMPTY_IMAGES 0u
#define ZR_D3D12_GPU_STATIC_ATLAS_BASE 16u
_Static_assert(ZR_D3D12_GPU_STATIC_EMPTY_IMAGES + ZR_D3D12_MAX_LEVELS <= ZR_D3D12_GPU_STATIC_ATLAS_BASE,
               "static empty image descriptors overlap atlas descriptors");
_Static_assert(ZR_D3D12_GPU_STATIC_ATLAS_BASE + 2u * ZR_D3D12_FRAMES <= ZR_D3D12_GPU_DESC_STATIC,
               "static GPU descriptors exceed reserved static region");
#define ZR_D3D12_GPU_DESC_SLOT_SIZE 4096u
#define ZR_D3D12_GPU_DESC_HEAP_SIZE (ZR_D3D12_GPU_DESC_STATIC + ZR_D3D12_FRAMES * ZR_D3D12_GPU_DESC_SLOT_SIZE)
#define ZR_D3D12_EFFECT_BLOCK_RING_BYTES (256u * 1024u)
#define ZR_D3D12_VARIANT_COUNT 256u
#define ZR_D3D12_CACHE_MAGIC 0x3143425844525A00ull // "\0ZRDXBC1"
#define ZR_D3D12_PSO_LIB_MAGIC 0x3142494C4F53505Aull // "ZPSOLIB1"
#define ZR_D3D12_PSO_LIB_VERSION 1u
#define ZR_D3D12_PSO_LIB_MAX_BYTES (64ull << 20)

#ifndef DXGI_PRESENT_ALLOW_TEARING
#define DXGI_PRESENT_ALLOW_TEARING 0x00000200UL
#endif
#ifndef DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING
#define DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING 2048
#endif
#ifndef DXGI_ERROR_DEVICE_REMOVED
#define DXGI_ERROR_DEVICE_REMOVED ((HRESULT)0x887A0005L)
#endif
#ifndef DXGI_ERROR_DEVICE_RESET
#define DXGI_ERROR_DEVICE_RESET ((HRESULT)0x887A0007L)
#endif
#ifndef D3D12_ERROR_ADAPTER_NOT_FOUND
#define D3D12_ERROR_ADAPTER_NOT_FOUND ((HRESULT)0x887E0001L)
#endif
#ifndef D3D12_ERROR_DRIVER_VERSION_MISMATCH
#define D3D12_ERROR_DRIVER_VERSION_MISMATCH ((HRESULT)0x887E0002L)
#endif

// ---- Minimal pure-C11 DirectComposition COM vtables (exact Windows SDK slot order) ----

typedef struct ZrDCompVisual ZrDCompVisual;
typedef struct ZrDCompTarget ZrDCompTarget;
typedef struct ZrDCompDevice ZrDCompDevice;

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDCompVisual *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDCompVisual *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDCompVisual *self);
    HRESULT (STDMETHODCALLTYPE *SetOffsetXAnim)(ZrDCompVisual *self, void *anim);
    HRESULT (STDMETHODCALLTYPE *SetOffsetX)(ZrDCompVisual *self, float x);
    HRESULT (STDMETHODCALLTYPE *SetOffsetYAnim)(ZrDCompVisual *self, void *anim);
    HRESULT (STDMETHODCALLTYPE *SetOffsetY)(ZrDCompVisual *self, float y);
    HRESULT (STDMETHODCALLTYPE *SetTransformObj)(ZrDCompVisual *self, void *xform);
    HRESULT (STDMETHODCALLTYPE *SetTransformMat)(ZrDCompVisual *self, const void *mat);
    HRESULT (STDMETHODCALLTYPE *SetTransformParent)(ZrDCompVisual *self, ZrDCompVisual *parent);
    HRESULT (STDMETHODCALLTYPE *SetEffect)(ZrDCompVisual *self, void *effect);
    HRESULT (STDMETHODCALLTYPE *SetBitmapInterpolationMode)(ZrDCompVisual *self, int mode);
    HRESULT (STDMETHODCALLTYPE *SetBorderMode)(ZrDCompVisual *self, int mode);
    HRESULT (STDMETHODCALLTYPE *SetClipObj)(ZrDCompVisual *self, void *clip);
    HRESULT (STDMETHODCALLTYPE *SetClipRect)(ZrDCompVisual *self, const void *rect);
    HRESULT (STDMETHODCALLTYPE *SetContent)(ZrDCompVisual *self, IUnknown *content);
    HRESULT (STDMETHODCALLTYPE *AddVisual)(ZrDCompVisual *self, ZrDCompVisual *visual, BOOL above, ZrDCompVisual *ref);
    HRESULT (STDMETHODCALLTYPE *RemoveVisual)(ZrDCompVisual *self, ZrDCompVisual *visual);
    HRESULT (STDMETHODCALLTYPE *RemoveAllVisuals)(ZrDCompVisual *self);
    HRESULT (STDMETHODCALLTYPE *SetCompositeMode)(ZrDCompVisual *self, int mode);
} ZrDCompVisualVtbl;

struct ZrDCompVisual {
    const ZrDCompVisualVtbl *lpVtbl;
};

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDCompTarget *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDCompTarget *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDCompTarget *self);
    HRESULT (STDMETHODCALLTYPE *SetRoot)(ZrDCompTarget *self, ZrDCompVisual *visual);
} ZrDCompTargetVtbl;

struct ZrDCompTarget {
    const ZrDCompTargetVtbl *lpVtbl;
};

typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDCompDevice *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDCompDevice *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDCompDevice *self);
    HRESULT (STDMETHODCALLTYPE *Commit)(ZrDCompDevice *self);
    HRESULT (STDMETHODCALLTYPE *WaitForCommitCompletion)(ZrDCompDevice *self);
    HRESULT (STDMETHODCALLTYPE *GetFrameStatistics)(ZrDCompDevice *self, void *stats);
    HRESULT (STDMETHODCALLTYPE *CreateTargetForHwnd)(ZrDCompDevice *self, HWND hwnd, BOOL topmost, ZrDCompTarget **target);
    HRESULT (STDMETHODCALLTYPE *CreateVisual)(ZrDCompDevice *self, ZrDCompVisual **visual);
} ZrDCompDeviceVtbl;

struct ZrDCompDevice {
    const ZrDCompDeviceVtbl *lpVtbl;
};

static const GUID ZR_IID_IDCompositionDevice = {
    0xc37ea93a, 0xe7aa, 0x450d, { 0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3 }
};
static const GUID ZR_IID_ID3D12ShaderReflection = {
    0x5a58797d, 0xa72c, 0x478d, { 0x8b, 0xa2, 0xef, 0xc6, 0xb0, 0xef, 0xe8, 0x8e }
};
// Matches IID_ID3D12Device1 and IID_ID3D12PipelineLibrary in d3d12.h (avoids dxguid dependency on MinGW).
static const GUID ZR_IID_ID3D12Device1 = {
    0x77acce80, 0x638e, 0x4e65, { 0x88, 0x95, 0xc1, 0xf2, 0x33, 0x86, 0x86, 0x3e }
};
static const GUID ZR_IID_ID3D12PipelineLibrary = {
    0xc64226a8, 0x9201, 0x46af, { 0xb4, 0xcc, 0x53, 0xfb, 0x9f, 0xf7, 0x41, 0x4f }
};

// MSVC Windows SDK COBJMACROS returns structs via an out-pointer parameter; MinGW returns by value.
static inline D3D12_CPU_DESCRIPTOR_HANDLE zr_d3d12_cpu_start(ID3D12DescriptorHeap *heap) {
#if defined(_MSC_VER) && !defined(__MINGW32__)
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    h.ptr = 0;
    ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap, &h);
    return h;
#else
    return ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(heap);
#endif
}

static inline D3D12_GPU_DESCRIPTOR_HANDLE zr_d3d12_gpu_start(ID3D12DescriptorHeap *heap) {
#if defined(_MSC_VER) && !defined(__MINGW32__)
    D3D12_GPU_DESCRIPTOR_HANDLE h;
    h.ptr = 0;
    ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap, &h);
    return h;
#else
    return ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(heap);
#endif
}

void zr_d3d12_reflect_bindings_impl(void *refl_raw, zr_d3d12_effect_binding *out, uint32_t cap, uint32_t *out_count);

// ---- Dynamic DLL entry points ----

typedef HRESULT (WINAPI *PFN_ZR_D3D12CreateDevice)(IUnknown *adapter, D3D_FEATURE_LEVEL min_level, REFIID riid, void **pp_device);
typedef HRESULT (WINAPI *PFN_ZR_D3D12SerializeRootSignature)(const D3D12_ROOT_SIGNATURE_DESC *desc, D3D_ROOT_SIGNATURE_VERSION version, ID3DBlob **blob, ID3DBlob **err_blob);
typedef HRESULT (WINAPI *PFN_ZR_CreateDXGIFactory2)(UINT flags, REFIID riid, void **pp_factory);
typedef HRESULT (WINAPI *PFN_ZR_DCompositionCreateDevice)(IUnknown *dxgi_device, REFIID iid, void **dcomp_device);
typedef HRESULT (WINAPI *PFN_ZR_D3DCompile)(LPCVOID src_data, SIZE_T src_size, LPCSTR src_name,
                                            const D3D_SHADER_MACRO *defines, ID3DInclude *include,
                                            LPCSTR entry_point, LPCSTR target,
                                            UINT flags1, UINT flags2,
                                            ID3DBlob **code, ID3DBlob **err_msgs);
typedef HRESULT (WINAPI *PFN_ZR_D3DReflect)(LPCVOID src_data, SIZE_T src_size, REFIID iid, void **reflector);

typedef struct {
    bool tried;
    bool ok;
    HMODULE mod_d3d12;
    HMODULE mod_dxgi;
    HMODULE mod_dcomp;
    HMODULE mod_compiler;
    PFN_ZR_D3D12CreateDevice create_device;
    PFN_ZR_D3D12SerializeRootSignature serialize_rs;
    PFN_ZR_CreateDXGIFactory2 create_factory2;
    PFN_ZR_DCompositionCreateDevice create_dcomp;
    PFN_ZR_D3DCompile compile;
    PFN_ZR_D3DReflect reflect;
} ZrD3D12Api;

// ---- Safe COM release ----

#define ZR_RELEASE(p) do { if (p) { IUnknown_Release((IUnknown *)(p)); (p) = NULL; } } while (0)

// ---- Descriptor slot free-list ----

typedef struct {
    ID3D12DescriptorHeap *heap;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu_start;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_start;
    UINT inc;
    UINT capacity;
    UINT next;
    uint32_t *free_stack;
    uint32_t free_count;
    uint32_t free_cap;
    CRITICAL_SECTION lock;
} ZrDescPool;

// ---- Compiled shader blob cache (DXBC) ----

typedef struct {
    uint8_t *bytes;
    size_t len;
    bool borrowed;
} ZrBytecode;

// ---- Effect PSO wrapper (refcounted) ----

typedef struct {
    volatile LONG refs;
    ID3D12PipelineState *pso;
    ID3D12PipelineState *pso_wide;
    ZrBytecode ps_bc;
    DXGI_FORMAT format;
} ZrEffectPipe;

// The pipelines that a driver without them in its cache needs up to a second for. Each group is made on a thread of its own.
enum { ZR_D3D12_PIPES_GENERAL, ZR_D3D12_PIPES_REPLACE, ZR_D3D12_PIPES_EFFECTS, ZR_D3D12_PIPE_GROUPS };

// ---- Shared prep state ----

typedef struct zr_d3d12_prep {
    volatile LONG refs;
    CRITICAL_SECTION lock;
    HANDLE done_event;
    HANDLE unhold_event;
    HANDLE thread;
    bool held;
    uint32_t state;
    int32_t status;
    uint32_t archive;
    uint32_t library;
    uint64_t t_start_ns;
    uint64_t library_ns;
    uint64_t pipeline_ns;
    uint64_t ready_ns;
    uint64_t archive_bytes;
    bool cache_dir_explicit;
    char cache_dir[1024];
    char err[512];
} zr_d3d12_prep;

// ---- Atlas pair ----

#define ZR_D3D12_ATLAS_STAGE_POOL_CAP 8u
#define ZR_D3D12_ATLAS_STAGE_MIN_BYTES (64u * 1024u)
#define ZR_D3D12_ATLAS_STAGE_KEEP_MAX (2u * 1024u * 1024u)
#define ZR_D3D12_ATLAS_BATCH_INLINE 8u

typedef struct {
    ID3D12Resource *tex;
    uint32_t w;
    uint32_t h;
    uint32_t srv_slot; // in ctx->cpu_srv_pool
    D3D12_RESOURCE_STATES state;
} ZrAtlasTex;

typedef struct {
    ID3D12Resource *buf;
    uint8_t *mapped;
    UINT64 cap;
    UINT64 fence_val; // 0 = idle, UINT64_MAX = queued pending submit, >0 = in-flight until fence_val
} ZrAtlasStageChunk;

typedef struct {
    ID3D12Resource *dst_tex; // AddRef'd while queued/recorded
    uint32_t which;          // 0 = mask, 1 = color
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
    DXGI_FORMAT fmt;
    UINT pitch;
    ID3D12Resource *src_buf; // borrowed from atlas_stage_pool if chunk_idx != UINT32_MAX; owned otherwise
    uint32_t chunk_idx;      // pool index or UINT32_MAX for one-off upload buffer
} ZrPendingAtlasCopy;

typedef struct {
    ZrPendingAtlasCopy *items;
    ZrPendingAtlasCopy inline_items[ZR_D3D12_ATLAS_BATCH_INLINE];
    uint32_t count;
    uint32_t cap;
    bool heap_owned;
    ID3D12Resource *tex_before[2];
    D3D12_RESOURCE_STATES state_before[2];
} ZrAtlasUploadBatch;

typedef struct zr_d3d12_atlas_set {
    ZrAtlasTex tex[2]; // 0 = mask R8_UNORM, 1 = color RGBA8_UNORM
} zr_d3d12_atlas_set;

// ---- Cached picture texture ----

typedef struct {
    bool used;
    bool tombstone;
    uint64_t key;
    uint32_t w;
    uint32_t h;
    uint32_t format; // ZR_D3D12_IMAGE_RGBA8 / R8
    uint32_t valid_levels;
    uint64_t bytes;
    uint64_t level_bytes[ZR_D3D12_MAX_LEVELS];
    uint64_t last_frame;
    ID3D12Resource *levels[ZR_D3D12_MAX_LEVELS];
    D3D12_RESOURCE_STATES states[ZR_D3D12_MAX_LEVELS];
    uint32_t srv_slots[ZR_D3D12_MAX_LEVELS];
    uint32_t uav_slots[ZR_D3D12_MAX_LEVELS];
} ZrPicEntry;

// Snapshot of a resolved picture entry (safe across pic_cap rehash & concurrent forget).
typedef struct {
    bool valid;
    uint32_t valid_levels;
    uint32_t srv_slots[ZR_D3D12_MAX_LEVELS];
} ZrPicSnap;

// Deferred GPU resource retirement entry gated by completed fence value.
typedef struct {
    UINT64 retire_fence; // 0 = stamp on next ExecuteCommandLists + Signal
    ID3D12Resource *res;
    uint32_t srv_slot;
    uint32_t uav_slot;
    uint32_t rtv_slot;
} ZrRetiredItem;

// ---- FX6a scratch texture ----

typedef struct {
    ID3D12Resource *res;
    uint32_t w;
    uint32_t h;
    DXGI_FORMAT fmt;
    uint64_t bytes;
    D3D12_RESOURCE_STATES state;
    uint32_t rtv_slot;
    uint32_t srv_slot;
    uint32_t uav_slot;
} ZrScratchTex;

// ---- Async effect slot ----

typedef struct {
    CRITICAL_SECTION lock;
    volatile LONG state; // 0 = idle, 1 = pending, 2 = done
    int32_t status;
    uint64_t pipeline;
    zr_d3d12_effect_binding bindings[ZR_D3D12_EFFECT_MAX_BINDINGS];
    uint32_t binding_count;
    uint64_t lib_ns;
    uint64_t pipe_ns;
    char err[512];
} ZrEffectSlot;

typedef struct zr_d3d12 zr_d3d12;
typedef struct zr_d3d12_surface zr_d3d12_surface;

// ---- Presented metric ring entry ----

typedef struct {
    uint32_t seq;
    uint64_t ts;
    uint32_t timing;
} ZrPresentEntry;

typedef struct {
    uint32_t seq;
    uint64_t ts;
    uint64_t gpu_ns;
} ZrGpuEntry;

// ---- Main D3D12 context ----

struct zr_d3d12 {
    volatile LONG refs;
    volatile LONG device_lost;
    bool using_warp;
    bool allow_tearing;
    uint32_t stride;
    uint32_t max_instances;
    char cache_dir[1024];

    IDXGIFactory4 *factory;
    IDXGIAdapter1 *adapter;
    ID3D12Device *device;
    ID3D12CommandQueue *queue;
    ID3D12Fence *fence;
    void *volatile fence_event;
    CRITICAL_SECTION queue_lock;
    UINT64 next_fence_value;
    uint64_t gpu_freq;

    // Immediate upload command list (synchronized with upload_lock).
    CRITICAL_SECTION upload_lock;
    ID3D12CommandAllocator *upload_alloc;
    ID3D12GraphicsCommandList *upload_list;

    // Descriptor pools (shader-visible heap partitioned per in-flight frame slot).
    ZrDescPool rtv_pool;
    ZrDescPool cpu_srv_pool; // holds persistent SRVs & UAVs (CPU-only, copied to gpu_desc_heap at draw time)
    ID3D12DescriptorHeap *gpu_desc_heap;
    D3D12_CPU_DESCRIPTOR_HANDLE gpu_desc_cpu;
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_desc_gpu;
    UINT gpu_desc_inc;
    CRITICAL_SECTION gpu_desc_lock;
    CRITICAL_SECTION gpu_desc_seg_lock[ZR_D3D12_FRAMES];
    UINT gpu_desc_cursor[ZR_D3D12_FRAMES];
    UINT64 gpu_desc_fence[ZR_D3D12_FRAMES];
    D3D12_GPU_DESCRIPTOR_HANDLE gpu_empty_images_table;
    _Atomic uint64_t atlas_gen;
    uint64_t gpu_atlas_gen[ZR_D3D12_FRAMES];

    // Deferred GPU resource retirement queue
    CRITICAL_SECTION retire_lock;
    ZrRetiredItem *retired;
    uint32_t retired_count;
    uint32_t retired_cap;

    // Root signatures
    ID3D12RootSignature *rs_main;
    ID3D12RootSignature *rs_compute;
    ID3D12RootSignature *rs_copy;
    ID3D12RootSignature *rs_effect;

    // Bytecode cache of base shaders
    ZrBytecode bc_render_vs;
    ZrBytecode bc_render_ps_general;
    ZrBytecode bc_render_ps_core;
    ZrBytecode bc_render_ps_replace;
    ZrBytecode bc_render_ps_plain;
    ZrBytecode bc_halve_cs;
    ZrBytecode bc_fx6a_down_cs;
    ZrBytecode bc_fx6a_gaussian_cs;
    ZrBytecode bc_fx6a_vs;
    ZrBytecode bc_fx6a_copy_ps;
    ZrBytecode bc_effect_vs;

    // Base PSOs
    CRITICAL_SECTION pipe_lock;
    HANDLE pipe_threads[ZR_D3D12_PIPE_GROUPS];  // the pipelines of a group may be read when its thread has ended, see zr_d3d12_pipes_ready
    volatile LONG pipe_groups_done;
    _Atomic int pipe_ready[ZR_D3D12_PIPE_GROUPS];
    _Atomic uint64_t pipe_wake_fn;
    bool drew;                               // a frame has gone to a window
    ID3D12PipelineState *pso_plain;          // BGRA8, for a frame with nothing but CLASS_PLAIN
    ID3D12PipelineState *pso_general;        // BGRA8
    ID3D12PipelineState *pso_core;           // BGRA8 opaque
    ID3D12PipelineState *pso_replace;        // BGRA8 dual-source
    ID3D12PipelineState *pso_wide_general;   // RGBA16F
    ID3D12PipelineState *pso_wide_replace;   // RGBA16F dual-source
    ID3D12PipelineState *pso_halve;
    ID3D12PipelineState *pso_fx6a_down;
    ID3D12PipelineState *pso_fx6a_gaussian;
    ID3D12PipelineState *pso_fx6a_copy;
    ID3D12PipelineState *pso_fx6a_copy_wide;
    ID3D12PipelineState *pso_variants[ZR_D3D12_VARIANT_COUNT];
    _Atomic int variant_state[ZR_D3D12_VARIANT_COUNT]; // 0 = empty, 1 = building, 2 = ready, 3 = failed
    _Atomic int pipes_sync;
    uint64_t pipes_fail_mask;
    volatile LONG pipes_built;
    volatile LONG pipes_failed;
    volatile LONG pipes_fallbacks;

    // Disk-persisted ID3D12PipelineLibrary (Windows 10+ / ID3D12Device1).
    // Lock order: pipe_lock -> pso_lib_lock (never reverse).
    CRITICAL_SECTION pso_lib_lock;
    ID3D12PipelineLibrary *pso_lib;
    uint8_t *pso_lib_blob;       // must stay alive for the lifetime of pso_lib
    size_t pso_lib_blob_len;
    char pso_lib_path[1280];
    uint32_t pso_lib_flags;
    uint32_t pso_lib_vendor_id;
    uint32_t pso_lib_device_id;
    uint32_t pso_lib_subsys_id;
    uint32_t pso_lib_revision;
    uint64_t pso_lib_shader_digest;
    bool pso_lib_dirty;
    uint32_t pso_lib_archive;
    uint32_t pso_lib_hits;
    uint32_t pso_lib_misses;
    uint32_t pso_lib_stores;
    uint32_t pso_lib_load_errors;
    uint64_t pso_lib_bytes;
    uint64_t pso_lib_init_ns;
    uint64_t pso_lib_load_ns;
    uint64_t pso_lib_create_ns;
    uint64_t pso_lib_save_ns;

    // Atlases, staged in-command-list atlas uploads, & empty placeholder texture
    CRITICAL_SECTION atlas_lock;
    ZrAtlasTex atlas[2];
    ZrAtlasStageChunk atlas_stage_pool[ZR_D3D12_ATLAS_STAGE_POOL_CAP];
    ZrPendingAtlasCopy *pending_atlas_copies;
    uint32_t pending_atlas_count;
    uint32_t pending_atlas_cap;
    ID3D12Resource *empty_tex;
    uint32_t empty_srv_slot;

    // Picture texture cache
    CRITICAL_SECTION pic_lock;
    ZrPicEntry *pics;
    uint32_t pic_cap;
    uint32_t pic_count;
    uint64_t img_budget_bytes;
    uint32_t img_idle_frames;
    uint64_t img_frame_budget_bytes;
    zr_d3d12_image_stats img_stats;

    // FX6a context accounting
    CRITICAL_SECTION fx6a_lock;
    uint64_t fx6a_bytes;
    uint64_t fx6a_peak;
    uint64_t fx6a_evictions;
    uint64_t fx6a_busy_frames;
    uint64_t fx6a_allocations;
    uint64_t fx6a_taken;
    uint64_t fx6a_released;
    uint64_t fx6a_released_idle;
    uint64_t fx6a_kept;
    zr_d3d12_surface **surfaces;
    uint32_t nsurfaces;
    uint32_t capsurfaces;

    // Async effect worker tracking (per-context so destroy reclaims unclaimed PSOs)
    CRITICAL_SECTION effect_lock;
    CONDITION_VARIABLE effect_cv;
    uint32_t effect_inflight;
    ZrEffectSlot effect_slots[ZR_D3D12_MAX_EFFECTS];

    // DirectComposition device (lazily created for transparent windows)
    ZrDCompDevice *dcomp;

    // Main borrowed surface
    zr_d3d12_surface *main;
};

// ---- Per-surface state ----

typedef struct {
    ID3D12CommandAllocator *alloc;
    ID3D12GraphicsCommandList *cmd;
    ID3D12Resource *inst_buf;
    void *inst_mapped;
    uint32_t inst_cap;
    ID3D12Resource *fx_cb_buf;
    void *fx_cb_mapped;
    UINT64 fence_value;
    bool pending;
    uint32_t cseq;
    bool is_layer;
    bool had_fx6a;
    uint64_t submit_ns;
    ZrScratchTex scratch[ZR_D3D12_INDICES];
    uint64_t scratch_bytes;
} ZrFrameSlot;

struct zr_d3d12_surface {
    zr_d3d12 *ctx;
    bool is_main;
    uint32_t w;
    uint32_t h;
    bool wide;
    bool transparent;
    bool gate_armed;
    bool plain;  // the frame is drawn with `pso_plain`
    uint32_t next_slot;
    uint32_t last_slot;
    uint64_t shown_state;
    uint64_t epoch_ns;
    uint64_t last_drawable_ns;
    uint64_t last_readback_ns;

    // Offscreen render target + readback staging buffer
    ID3D12Resource *target;
    DXGI_FORMAT target_fmt;
    uint32_t target_rtv;
    D3D12_RESOURCE_STATES target_state;
    ID3D12Resource *readback_buf;
    uint64_t readback_cap;

    // Timestamp queries (2 per slot = 6 total)
    ID3D12QueryHeap *ts_heap;
    ID3D12Resource *ts_readback;
    uint64_t *ts_mapped;

    // Frame ring
    ZrFrameSlot slots[ZR_D3D12_FRAMES];

    // Native HWND swapchain & DirectComposition
    HWND hwnd;
    IDXGISwapChain3 *swapchain;
    HANDLE waitable_obj;
    ID3D12Resource *sc_bufs[ZR_D3D12_FRAMES];
    uint32_t sc_rtvs[ZR_D3D12_FRAMES];
    uint32_t sc_w;
    uint32_t sc_h;
    DXGI_FORMAT sc_fmt;
    bool sc_transparent;
    ZrDCompTarget *dcomp_target;
    ZrDCompVisual *dcomp_visual;
    zr_d3d12_commit_hook pre_commit;
    void *pre_commit_user;

    // Borrowed FX6a state for current frame
    zr_d3d12_effect effects[ZR_D3D12_MAX_EFFECTS];
    uint32_t effect_count;
    uint32_t effect_pad;
    const zr_d3d12_step *steps;
    uint32_t nsteps;
    uint32_t plan_refusal;
    const zr_d3d12_shade *shades;
    uint32_t nshades;
    uint32_t fx6a_idle;
    volatile LONG fx6a_busy;
    volatile LONG fx6a_allocations;
    volatile LONG fx6a_released;
    volatile LONG fx6a_released_idle;

    // Counters & metric rings
    CRITICAL_SECTION stats_lock;
    uint32_t committed;
    uint32_t completed;
    uint32_t presented;
    uint32_t gpu_errors;
    uint64_t first_present_ns;
    uint64_t last_gpu_ns;
    uint64_t last_present_ns;
    uint32_t present_timing_raw;
    uint64_t presented_ring[ZR_D3D12_PRESENT_RING];
    ZrPresentEntry metric_ring[ZR_D3D12_METRIC_RING];
    ZrGpuEntry gpu_ring[ZR_D3D12_METRIC_RING];
    uint32_t gpu_count;
};

// ---- Utility helpers (d3d12_device.c) ----

const ZrD3D12Api *zr_d3d12_get_api(void);
uint64_t zr_d3d12_now_ns(void);
void zr_d3d12_set_err(char *err, size_t cap, const char *msg);
void zr_d3d12_set_err_hr(char *err, size_t cap, const char *prefix, HRESULT hr);
int32_t zr_d3d12_hr_status(HRESULT hr, zr_d3d12 *ctx);
uint64_t zr_d3d12_fnv1a64(const void *data, size_t len, uint64_t seed);
uint64_t zr_d3d12_shader_key(const char *hlsl, size_t hlsl_len, const char *entry, const char *profile, const D3D_SHADER_MACRO *macros);

// The shaders every context has. `out` is the place of the bytecode in zr_d3d12.
#define ZR_D3D12_BASE_SHADERS 11
typedef struct { const char *tag; const char *(*source)(size_t *len); const char *entry; const char *profile; size_t out; } ZrBaseShader;
extern const ZrBaseShader zr_d3d12_base_shaders[ZR_D3D12_BASE_SHADERS];

// d3d12_dxbc.c, made by tools/windows/dxbc.c: the bytecode of these and of the effects that come with zrowui, one after the other in one packed piece.
#define ZR_D3D12_DXBC_ALGORITHM 5u  // COMPRESS_ALGORITHM_LZMS
typedef struct { uint64_t key; uint32_t len; } ZrDxbcEntry;
extern const uint32_t zr_d3d12_dxbc_count;
extern const ZrDxbcEntry zr_d3d12_dxbc_entries[];
extern const size_t zr_d3d12_dxbc_len, zr_d3d12_dxbc_packed_len;
extern const unsigned char zr_d3d12_dxbc_packed[];
void zr_d3d12_resolve_default_cache_dir(char *out, size_t cap);
void zr_d3d12_ensure_dir(const char *path);

// Descriptor pool helpers
bool zr_d3d12_desc_pool_init(ID3D12Device *dev, ZrDescPool *p, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT capacity, bool shader_visible);
void zr_d3d12_desc_pool_destroy(ZrDescPool *p);
bool zr_d3d12_desc_alloc(ZrDescPool *p, uint32_t *out_slot);
void zr_d3d12_desc_free(ZrDescPool *p, uint32_t slot);
D3D12_CPU_DESCRIPTOR_HANDLE zr_d3d12_desc_cpu(const ZrDescPool *p, uint32_t slot);
bool zr_d3d12_gpu_ring_begin(zr_d3d12 *ctx, uint32_t seg, uint32_t timeout_ms);
void zr_d3d12_gpu_ring_end(zr_d3d12 *ctx, uint32_t seg, UINT64 fence_val);
bool zr_d3d12_gpu_ring_alloc_seg(zr_d3d12 *ctx, uint32_t seg, UINT count, D3D12_CPU_DESCRIPTOR_HANDLE *out_cpu, D3D12_GPU_DESCRIPTOR_HANDLE *out_gpu);
bool zr_d3d12_gpu_ring_alloc(zr_d3d12 *ctx, UINT count, D3D12_CPU_DESCRIPTOR_HANDLE *out_cpu, D3D12_GPU_DESCRIPTOR_HANDLE *out_gpu);

// Deferred GPU retirement queue helpers
void zr_d3d12_retire_res(zr_d3d12 *ctx, ID3D12Resource *res, uint32_t srv_slot, uint32_t uav_slot, uint32_t rtv_slot, UINT64 fence_val);
void zr_d3d12_retire_stamp(zr_d3d12 *ctx, UINT64 fence_val);
void zr_d3d12_retire_collect(zr_d3d12 *ctx, bool force_all);

// Fence helpers
bool zr_d3d12_wait_fence(zr_d3d12 *ctx, UINT64 val, uint32_t timeout_ms);
UINT64 zr_d3d12_signal_fence(zr_d3d12 *ctx);
void zr_d3d12_barrier(ID3D12GraphicsCommandList *cmd, ID3D12Resource *res, D3D12_RESOURCE_STATES *cur, D3D12_RESOURCE_STATES dst);

// Shader & PSO helpers
bool zr_d3d12_compile_cached(const char *cache_dir, const char *tag, const char *hlsl, size_t hlsl_len,
                             const char *entry, const char *profile, const D3D_SHADER_MACRO *macros,
                             ZrBytecode *out_bc, uint32_t *out_archive, char *err, size_t err_cap);
ID3D12PipelineState *zr_d3d12_pipeline_for(zr_d3d12 *ctx, uint32_t pclass, DXGI_FORMAT fmt, bool plain);
bool zr_d3d12_pipes_ready(zr_d3d12 *ctx, int group, bool wait);
int32_t zr_d3d12_pipes_ready_for(zr_d3d12 *ctx, const zr_d3d12_batch *batches, uint64_t nbatches, uint32_t has_effects, uint64_t wake_fn);
ID3D12PipelineState *zr_d3d12_ensure_replace_pso(zr_d3d12 *ctx, DXGI_FORMAT fmt);
ID3D12PipelineState *zr_d3d12_ensure_copy_pso(zr_d3d12 *ctx, DXGI_FORMAT fmt);
bool zr_d3d12_ensure_dcomp(zr_d3d12 *ctx);

// Prep / Context / Effect public internals (called by d3d12_bridge.c)
int32_t zr_d3d12_prepare(const char *cache_dir, int32_t held, zr_d3d12_prep **out);
void zr_d3d12_prep_unhold(zr_d3d12_prep *prep);
int32_t zr_d3d12_prep_wait(zr_d3d12_prep *prep, uint32_t timeout_ms);
void zr_d3d12_prep_info_get(zr_d3d12_prep *prep, zr_d3d12_prep_info *info, char *err, size_t err_cap);
size_t zr_d3d12_prep_function_names(zr_d3d12_prep *prep, char *out, size_t cap);
void zr_d3d12_prep_flush(zr_d3d12_prep *prep);
void zr_d3d12_prep_release(zr_d3d12_prep *prep);

int32_t zr_d3d12_create(zr_d3d12_prep *prep, uint32_t w, uint32_t h, uint32_t stride,
                        uint32_t max_instances, zr_d3d12 **out, char *err, size_t err_cap);
int32_t zr_d3d12_create_with_cache(zr_d3d12_prep *prep, const char *cache_dir, uint32_t w, uint32_t h, uint32_t stride,
                                   uint32_t max_instances, zr_d3d12 **out, char *err, size_t err_cap);
uint64_t zr_d3d12_bg_prep_start(const char *cache_dir, uint32_t w, uint32_t h, uint32_t stride,
                                uint32_t max_instances, uint64_t wake_fn);
int32_t zr_d3d12_bg_prep_poll(uint64_t job);
int32_t zr_d3d12_bg_prep_take(uint64_t job, zr_d3d12 **out_ctx, char *err, size_t err_cap);
void zr_d3d12_bg_prep_cancel(uint64_t job);
void zr_d3d12_destroy(zr_d3d12 *ctx);
void zr_d3d12_pipelines_configure(zr_d3d12 *ctx, int32_t sync, uint64_t fail_mask);
void zr_d3d12_pipelines_wait(zr_d3d12 *ctx);
void zr_d3d12_pipeline_stats(zr_d3d12 *ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks);
void zr_d3d12_pso_cache_stats_get(zr_d3d12 *ctx, zr_d3d12_pso_cache_stats *out);

ID3D12PipelineState *zr_d3d12_effect_pso_for(zr_d3d12 *ctx, ZrEffectPipe *ep, DXGI_FORMAT fmt);
int32_t zr_d3d12_effect_reflect(zr_d3d12 *ctx, const char *hlsl, size_t len, const char *entry,
                                zr_d3d12_effect_binding *out, uint32_t cap, uint32_t *count,
                                uint64_t *lib_ns, uint64_t *pipe_ns, char *err, size_t err_cap);
int32_t zr_d3d12_effect_compile_slot(zr_d3d12 *ctx, uint32_t slot, const char *hlsl, size_t len, const char *entry);
int32_t zr_d3d12_effect_take_slot(zr_d3d12 *ctx, uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                  zr_d3d12_effect_binding *out, uint32_t cap, uint32_t *out_count,
                                  uint64_t *out_lib_ns, uint64_t *out_pipe_ns, char *err, size_t err_cap);
void zr_d3d12_effect_pipeline_release(uint64_t pipeline);
void zr_d3d12_effect_pipeline_retain(uint64_t pipeline);
void zr_d3d12_effect_drain(zr_d3d12 *ctx);

// Resources (d3d12_resources.c)
bool zr_d3d12_init_resources(zr_d3d12 *ctx, char *err, size_t err_cap);
void zr_d3d12_destroy_resources(zr_d3d12 *ctx);
int32_t zr_d3d12_set_atlas(zr_d3d12 *ctx, uint32_t which, uint32_t w, uint32_t h,
                           const uint8_t *pixels, size_t len, char *err, size_t err_cap);
int32_t zr_d3d12_update_atlas(zr_d3d12 *ctx, uint32_t which, uint32_t full_w, uint32_t full_h,
                              uint32_t x, uint32_t y, uint32_t w, uint32_t h, int32_t replace,
                              const uint8_t *pixels, size_t len, char *err, size_t err_cap);
void zr_d3d12_record_atlas_uploads(zr_d3d12 *ctx, ID3D12GraphicsCommandList *cmd,
                                   ZrAtlasUploadBatch *batch, uint64_t *out_gen,
                                   uint32_t out_srv_slots[2]);
void zr_d3d12_commit_atlas_uploads(zr_d3d12 *ctx, ZrAtlasUploadBatch *batch, UINT64 fence_val);
void zr_d3d12_abort_atlas_uploads(zr_d3d12 *ctx, ZrAtlasUploadBatch *batch);
int32_t zr_d3d12_atlas_set_create(zr_d3d12 *ctx, zr_d3d12_atlas_set **out, char *err, size_t err_cap);
void zr_d3d12_atlas_set_swap(zr_d3d12 *ctx, zr_d3d12_atlas_set *set);
void zr_d3d12_atlas_set_destroy(zr_d3d12 *ctx, zr_d3d12_atlas_set *set);
void zr_d3d12_image_stats_get(zr_d3d12 *ctx, zr_d3d12_image_stats *out);
void zr_d3d12_fx6a_stats_get(zr_d3d12 *ctx, zr_d3d12_fx6a_stats *out);
void zr_d3d12_image_limits(zr_d3d12 *ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes);
void zr_d3d12_image_forget(zr_d3d12 *ctx, const uint64_t *keys, uint32_t n);
void zr_d3d12_image_retain_only(zr_d3d12 *ctx, const uint64_t *keys, uint32_t n);
int32_t zr_d3d12_image_update(zr_d3d12 *ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format,
                              const uint8_t *pixels, size_t len);
bool zr_d3d12_resolve_image(zr_d3d12 *ctx, ID3D12GraphicsCommandList *cmd, uint32_t desc_seg,
                            const zr_d3d12_image *img, uint32_t want_levels,
                            uint64_t *frame_bytes, bool *out_deferred, ZrPicSnap *out_snap);
void zr_d3d12_pic_frame_begin(zr_d3d12 *ctx);
void zr_d3d12_pic_frame_end(zr_d3d12 *ctx);

bool zr_d3d12_scratch_ensure(zr_d3d12_surface *s, uint32_t slot, uint32_t index, uint32_t w, uint32_t h, DXGI_FORMAT fmt);
void zr_d3d12_scratch_release_surface(zr_d3d12_surface *s, bool count_idle);
void zr_d3d12_fx6a_idle_frame(zr_d3d12_surface *s);
int32_t zr_d3d12_surface_fx6a_idle(zr_d3d12_surface *s);
void zr_d3d12_surface_fx6a_stats_get(zr_d3d12_surface *s, zr_d3d12_surface_fx6a_stats *out);

// Surface (d3d12_surface.c)
int32_t zr_d3d12_surface_create_internal(zr_d3d12 *ctx, uint32_t w, uint32_t h, bool is_main,
                                         zr_d3d12_surface **out, char *err, size_t err_cap);
void zr_d3d12_surface_destroy_internal(zr_d3d12_surface *s, bool force_main);
int32_t zr_d3d12_resize_target(zr_d3d12_surface *s, uint32_t w, uint32_t h, char *err, size_t err_cap);
int32_t zr_d3d12_surface_gate(zr_d3d12_surface *s, int32_t armed);
int32_t zr_d3d12_surface_wait_idle(zr_d3d12_surface *s, uint32_t timeout_ms);
void zr_d3d12_surface_target_bytes(zr_d3d12_surface *s, zr_d3d12_target_bytes *out);
void zr_d3d12_get_stats(zr_d3d12_surface *s, zr_d3d12_stats *out);
void zr_d3d12_slot_state(zr_d3d12_surface *s, uint32_t *next_slot, uint32_t *last_slot);
void zr_d3d12_reset_stats(zr_d3d12_surface *s, uint64_t epoch_ns);
uint64_t zr_d3d12_presented_at(zr_d3d12_surface *s, uint32_t index);
int32_t zr_d3d12_presented_entry(zr_d3d12_surface *s, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing);
int32_t zr_d3d12_gpu_entry(zr_d3d12_surface *s, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns);
uint32_t zr_d3d12_gpu_count(zr_d3d12_surface *s);
void zr_d3d12_surface_note_presented(zr_d3d12_surface *s, uint32_t seq, uint64_t ts, uint32_t timing);
uint32_t zr_d3d12_surface_present_timing(zr_d3d12_surface *s);
int32_t zr_d3d12_surface_wide(zr_d3d12_surface *s, int32_t on);
void zr_d3d12_surface_transparent(zr_d3d12_surface *s, int32_t on);
void zr_d3d12_surface_reset(zr_d3d12_surface *s);
int32_t zr_d3d12_surface_bind(zr_d3d12_surface *s, uint64_t hwnd, int32_t transparent,
                              zr_d3d12_commit_hook pre_commit, void *user);
int32_t zr_d3d12_surface_unbind(zr_d3d12_surface *s);
void zr_d3d12_surface_effects(zr_d3d12_surface *s, const zr_d3d12_effect *effects, uint32_t count, uint32_t pad,
                              const zr_d3d12_step *steps, uint32_t nsteps, uint32_t refusal,
                              const zr_d3d12_shade *shades, uint32_t nshades);
int32_t zr_d3d12_render(zr_d3d12_surface *s, const void *instances, uint32_t count,
                        const zr_d3d12_batch *batches, uint32_t nbatches,
                        const zr_d3d12_image *images, uint32_t nimages,
                        const float clear_rgba[4], bool wait_done,
                        uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap);
int32_t zr_d3d12_present(zr_d3d12_surface *s, const void *instances, uint32_t count,
                         const zr_d3d12_batch *batches, uint32_t nbatches,
                         const zr_d3d12_image *images, uint32_t nimages,
                         const float clear_rgba[4], uint32_t want_w, uint32_t want_h, uint32_t mode,
                         uint8_t *capture, size_t capture_cap, uint32_t *cw, uint32_t *ch,
                         uint64_t *encode_ns, char *err, size_t err_cap);
int32_t zr_d3d12_readback(zr_d3d12_surface *s, uint8_t *out, size_t out_len);
int32_t zr_d3d12_readback_rgba(zr_d3d12_surface *s, uint8_t *out, size_t out_len, int32_t straight);
int32_t zr_d3d12_render_readback_rgba(zr_d3d12_surface *s, const void *instances, uint32_t count,
                                      const zr_d3d12_batch *batches, uint32_t nbatches,
                                      const zr_d3d12_image *images, uint32_t nimages,
                                      const float clear_rgba[4], int32_t straight,
                                      uint8_t *out_rgba, size_t out_len,
                                      uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap);

#endif
