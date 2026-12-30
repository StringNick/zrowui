// D3D12 glyph atlases (R8_UNORM + RGBA8_UNORM), atlas_set swap, LRU picture texture cache
// with GPU halve.comp mip chains, and per-surface FX6a scratch pool accounting.
#include "d3d12_internal.h"

static inline UINT align_pitch(UINT row_bytes) {
    return (row_bytes + (D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u)) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
}

static ID3D12Resource *create_tex2d(ID3D12Device *dev, uint32_t w, uint32_t h, DXGI_FORMAT fmt,
                                    D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES init_state) {
    D3D12_HEAP_PROPERTIES hp;
    memset(&hp, 0, sizeof(hp));
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = w;
    rd.Height = h;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = fmt;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
    rd.Flags = flags;

    ID3D12Resource *res = NULL;
    if (FAILED(ID3D12Device_CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &rd, init_state,
                                                    NULL, &IID_ID3D12Resource, (void **)&res))) {
        return NULL;
    }
    return res;
}

static ID3D12Resource *create_upload_buf(ID3D12Device *dev, UINT64 size) {
    D3D12_HEAP_PROPERTIES hp;
    memset(&hp, 0, sizeof(hp));
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = size;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *buf = NULL;
    if (FAILED(ID3D12Device_CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                    D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                    &IID_ID3D12Resource, (void **)&buf))) {
        return NULL;
    }
    return buf;
}

static void create_srv_2d(zr_d3d12 *ctx, ID3D12Resource *res, DXGI_FORMAT fmt, uint32_t slot) {
    D3D12_SHADER_RESOURCE_VIEW_DESC sd;
    memset(&sd, 0, sizeof(sd));
    sd.Format = fmt;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2D.MipLevels = 1;
    ID3D12Device_CreateShaderResourceView(ctx->device, res, &sd, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, slot));
}

static void create_uav_2d(zr_d3d12 *ctx, ID3D12Resource *res, DXGI_FORMAT fmt, uint32_t slot) {
    D3D12_UNORDERED_ACCESS_VIEW_DESC ud;
    memset(&ud, 0, sizeof(ud));
    ud.Format = fmt;
    ud.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
    ud.Texture2D.MipSlice = 0;
    ID3D12Device_CreateUnorderedAccessView(ctx->device, res, NULL, &ud, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, slot));
}

static bool upload_subrect_sync(zr_d3d12 *ctx, ID3D12Resource *dst, D3D12_RESOURCE_STATES *state,
                                DXGI_FORMAT fmt, uint32_t bpp, uint32_t full_w,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h,
                                const uint8_t *pixels) {
    UINT row_bytes = w * bpp;
    UINT pitch = align_pitch(row_bytes);
    UINT64 total = (UINT64)pitch * (UINT64)h;
    ID3D12Resource *up = create_upload_buf(ctx->device, total);
    if (!up) return false;
    uint8_t *mapped = NULL;
    D3D12_RANGE rr = { 0, 0 };
    if (FAILED(ID3D12Resource_Map(up, 0, &rr, (void **)&mapped)) || !mapped) {
        ZR_RELEASE(up);
        return false;
    }
    size_t src_stride = (size_t)full_w * (size_t)bpp;
    for (uint32_t row = 0; row < h; row++) {
        const uint8_t *src = pixels + ((size_t)(y + row) * src_stride) + ((size_t)x * bpp);
        memcpy(mapped + ((size_t)row * pitch), src, row_bytes);
    }
    ID3D12Resource_Unmap(up, 0, NULL);

    EnterCriticalSection(&ctx->upload_lock);
    ID3D12CommandAllocator_Reset(ctx->upload_alloc);
    ID3D12GraphicsCommandList_Reset(ctx->upload_list, ctx->upload_alloc, NULL);
    zr_d3d12_barrier(ctx->upload_list, dst, state, D3D12_RESOURCE_STATE_COPY_DEST);

    D3D12_TEXTURE_COPY_LOCATION dloc;
    memset(&dloc, 0, sizeof(dloc));
    dloc.pResource = dst;
    dloc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dloc.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION sloc;
    memset(&sloc, 0, sizeof(sloc));
    sloc.pResource = up;
    sloc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    sloc.PlacedFootprint.Offset = 0;
    sloc.PlacedFootprint.Footprint.Format = fmt;
    sloc.PlacedFootprint.Footprint.Width = w;
    sloc.PlacedFootprint.Footprint.Height = h;
    sloc.PlacedFootprint.Footprint.Depth = 1;
    sloc.PlacedFootprint.Footprint.RowPitch = pitch;

    D3D12_BOX box = { 0, 0, 0, w, h, 1 };
    ID3D12GraphicsCommandList_CopyTextureRegion(ctx->upload_list, &dloc, x, y, 0, &sloc, &box);
    zr_d3d12_barrier(ctx->upload_list, dst, state,
                     D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    HRESULT hr = ID3D12GraphicsCommandList_Close(ctx->upload_list);
    bool ok = SUCCEEDED(hr);
    if (ok) {
        ID3D12CommandList *lists[1] = { (ID3D12CommandList *)ctx->upload_list };
        ID3D12CommandQueue_ExecuteCommandLists(ctx->queue, 1, lists);
        UINT64 fv = zr_d3d12_signal_fence(ctx);
        ok = (fv > 0) && zr_d3d12_wait_fence(ctx, fv, 5000u);
    }
    LeaveCriticalSection(&ctx->upload_lock);
    ZR_RELEASE(up);
    return ok;
}

static bool init_atlas_tex(zr_d3d12 *ctx, ZrAtlasTex *a, DXGI_FORMAT fmt, uint32_t bpp, uint32_t w, uint32_t h, const uint8_t *px) {
    a->srv_slot = UINT32_MAX;
    ID3D12Resource *tex = create_tex2d(ctx->device, w, h, fmt, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!tex) return false;
    uint32_t slot = UINT32_MAX;
    if (!zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &slot)) {
        ZR_RELEASE(tex);
        return false;
    }
    D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
    if (!upload_subrect_sync(ctx, tex, &st, fmt, bpp, w, 0, 0, w, h, px)) {
        zr_d3d12_desc_free(&ctx->cpu_srv_pool, slot);
        ZR_RELEASE(tex);
        return false;
    }
    create_srv_2d(ctx, tex, fmt, slot);
    a->tex = tex;
    a->w = w;
    a->h = h;
    a->srv_slot = slot;
    a->state = st;
    return true;
}

static void free_atlas_tex(zr_d3d12 *ctx, ZrAtlasTex *a) {
    if (a->tex) ZR_RELEASE(a->tex);
    if (a->srv_slot != UINT32_MAX) {
        zr_d3d12_desc_free(&ctx->cpu_srv_pool, a->srv_slot);
        a->srv_slot = UINT32_MAX;
    }
    a->w = a->h = 0;
}

static bool upload_zero_1x1_batch(zr_d3d12 *ctx, ID3D12Resource **dsts, const DXGI_FORMAT *fmts, uint32_t count) {
    UINT pitch = align_pitch(4u);
    ID3D12Resource *up = create_upload_buf(ctx->device, pitch);
    if (!up) return false;
    uint8_t *mapped = NULL;
    D3D12_RANGE rr = { 0, 0 };
    if (FAILED(ID3D12Resource_Map(up, 0, &rr, (void **)&mapped)) || !mapped) {
        ZR_RELEASE(up);
        return false;
    }
    memset(mapped, 0, pitch);
    ID3D12Resource_Unmap(up, 0, NULL);

    EnterCriticalSection(&ctx->upload_lock);
    ID3D12CommandAllocator_Reset(ctx->upload_alloc);
    ID3D12GraphicsCommandList_Reset(ctx->upload_list, ctx->upload_alloc, NULL);
    D3D12_RESOURCE_BARRIER barriers[4];
    D3D12_BOX box = { 0, 0, 0, 1, 1, 1 };
    for (uint32_t i = 0; i < count; i++) {
        D3D12_TEXTURE_COPY_LOCATION dloc;
        memset(&dloc, 0, sizeof(dloc));
        dloc.pResource = dsts[i];
        dloc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dloc.SubresourceIndex = 0;

        D3D12_TEXTURE_COPY_LOCATION sloc;
        memset(&sloc, 0, sizeof(sloc));
        sloc.pResource = up;
        sloc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        sloc.PlacedFootprint.Offset = 0;
        sloc.PlacedFootprint.Footprint.Format = fmts[i];
        sloc.PlacedFootprint.Footprint.Width = 1;
        sloc.PlacedFootprint.Footprint.Height = 1;
        sloc.PlacedFootprint.Footprint.Depth = 1;
        sloc.PlacedFootprint.Footprint.RowPitch = pitch;

        ID3D12GraphicsCommandList_CopyTextureRegion(ctx->upload_list, &dloc, 0, 0, 0, &sloc, &box);

        memset(&barriers[i], 0, sizeof(barriers[i]));
        barriers[i].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barriers[i].Transition.pResource = dsts[i];
        barriers[i].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barriers[i].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
        barriers[i].Transition.StateAfter =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    }
    ID3D12GraphicsCommandList_ResourceBarrier(ctx->upload_list, count, barriers);
    HRESULT hr = ID3D12GraphicsCommandList_Close(ctx->upload_list);
    bool ok = SUCCEEDED(hr);
    if (ok) {
        ID3D12CommandList *lists[1] = { (ID3D12CommandList *)ctx->upload_list };
        ID3D12CommandQueue_ExecuteCommandLists(ctx->queue, 1, lists);
        UINT64 fv = zr_d3d12_signal_fence(ctx);
        ok = (fv > 0) && zr_d3d12_wait_fence(ctx, fv, 5000u);
    }
    LeaveCriticalSection(&ctx->upload_lock);
    ZR_RELEASE(up);
    return ok;
}

bool zr_d3d12_init_resources(zr_d3d12 *ctx, char *err, size_t err_cap) {
    ctx->empty_srv_slot = UINT32_MAX;
    ctx->atlas[0].srv_slot = UINT32_MAX;
    ctx->atlas[1].srv_slot = UINT32_MAX;

    ctx->empty_tex = create_tex2d(ctx->device, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    ctx->atlas[0].tex = create_tex2d(ctx->device, 1, 1, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    ctx->atlas[1].tex = create_tex2d(ctx->device, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!ctx->empty_tex || !ctx->atlas[0].tex || !ctx->atlas[1].tex ||
        !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &ctx->empty_srv_slot) ||
        !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &ctx->atlas[0].srv_slot) ||
        !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &ctx->atlas[1].srv_slot)) {
        zr_d3d12_set_err(err, err_cap, "failed creating initial placeholder and glyph atlas textures");
        return false;
    }

    ID3D12Resource *init_tex[3] = { ctx->empty_tex, ctx->atlas[0].tex, ctx->atlas[1].tex };
    const DXGI_FORMAT init_fmt[3] = { DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM };
    if (!upload_zero_1x1_batch(ctx, init_tex, init_fmt, 3u)) {
        zr_d3d12_set_err(err, err_cap, "failed initializing placeholder and glyph atlas textures");
        return false;
    }

    create_srv_2d(ctx, ctx->empty_tex, DXGI_FORMAT_R8G8B8A8_UNORM, ctx->empty_srv_slot);
    create_srv_2d(ctx, ctx->atlas[0].tex, DXGI_FORMAT_R8_UNORM, ctx->atlas[0].srv_slot);
    create_srv_2d(ctx, ctx->atlas[1].tex, DXGI_FORMAT_R8G8B8A8_UNORM, ctx->atlas[1].srv_slot);
    D3D12_RESOURCE_STATES srv_st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    ctx->atlas[0].w = ctx->atlas[0].h = 1;
    ctx->atlas[0].state = srv_st;
    ctx->atlas[1].w = ctx->atlas[1].h = 1;
    ctx->atlas[1].state = srv_st;

    // Populate immutable 14-slot empty image descriptor table in the static region of gpu_desc_heap.
    D3D12_CPU_DESCRIPTOR_HANDLE empty_src = zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, ctx->empty_srv_slot);
    for (uint32_t k = 0; k < ZR_D3D12_MAX_LEVELS; k++) {
        D3D12_CPU_DESCRIPTOR_HANDLE dst = {
            ctx->gpu_desc_cpu.ptr + (SIZE_T)(ZR_D3D12_GPU_STATIC_EMPTY_IMAGES + k) * (SIZE_T)ctx->gpu_desc_inc
        };
        ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, dst, empty_src, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    ctx->gpu_empty_images_table.ptr =
        ctx->gpu_desc_gpu.ptr + (UINT64)ZR_D3D12_GPU_STATIC_EMPTY_IMAGES * (UINT64)ctx->gpu_desc_inc;
    atomic_store_explicit(&ctx->atlas_gen, 1ull, memory_order_release);

    ctx->pic_cap = 256u;
    ctx->pics = (ZrPicEntry *)calloc(ctx->pic_cap, sizeof(ZrPicEntry));
    if (!ctx->pics) {
        zr_d3d12_set_err(err, err_cap, "out of memory allocating picture cache");
        return false;
    }
    for (uint32_t i = 0; i < ctx->pic_cap; i++) {
        for (uint32_t k = 0; k < ZR_D3D12_MAX_LEVELS; k++) {
            ctx->pics[i].srv_slots[k] = UINT32_MAX;
            ctx->pics[i].uav_slots[k] = UINT32_MAX;
        }
    }
    return true;
}

static void free_pic_entry(zr_d3d12 *ctx, ZrPicEntry *e, bool defer) {
    for (uint32_t k = 0; k < ZR_D3D12_MAX_LEVELS; k++) {
        if (defer) {
            zr_d3d12_retire_res(ctx, e->levels[k], e->srv_slots[k], e->uav_slots[k], UINT32_MAX, 0);
            e->levels[k] = NULL;
            e->srv_slots[k] = UINT32_MAX;
            e->uav_slots[k] = UINT32_MAX;
        } else {
            ZR_RELEASE(e->levels[k]);
            if (e->srv_slots[k] != UINT32_MAX) {
                zr_d3d12_desc_free(&ctx->cpu_srv_pool, e->srv_slots[k]);
                e->srv_slots[k] = UINT32_MAX;
            }
            if (e->uav_slots[k] != UINT32_MAX) {
                zr_d3d12_desc_free(&ctx->cpu_srv_pool, e->uav_slots[k]);
                e->uav_slots[k] = UINT32_MAX;
            }
        }
        e->level_bytes[k] = 0;
    }
    if (e->used && !e->tombstone) {
        if (ctx->img_stats.bytes >= e->bytes) ctx->img_stats.bytes -= e->bytes;
        else ctx->img_stats.bytes = 0;
        if (ctx->img_stats.textures > 0) ctx->img_stats.textures--;
        if (ctx->pic_count > 0) ctx->pic_count--;
    }
    e->used = false;
    e->tombstone = true;
    e->bytes = 0;
    e->valid_levels = 0;
}

void zr_d3d12_destroy_resources(zr_d3d12 *ctx) {
    if (ctx->pics) {
        for (uint32_t i = 0; i < ctx->pic_cap; i++) {
            if (ctx->pics[i].used) free_pic_entry(ctx, &ctx->pics[i], false);
        }
        free(ctx->pics);
        ctx->pics = NULL;
        ctx->pic_cap = 0;
        ctx->pic_count = 0;
    }
    free_atlas_tex(ctx, &ctx->atlas[0]);
    free_atlas_tex(ctx, &ctx->atlas[1]);
    ZR_RELEASE(ctx->empty_tex);
    if (ctx->empty_srv_slot != UINT32_MAX) {
        zr_d3d12_desc_free(&ctx->cpu_srv_pool, ctx->empty_srv_slot);
        ctx->empty_srv_slot = UINT32_MAX;
    }
}

// ---- Atlas operations ----

int32_t zr_d3d12_set_atlas(zr_d3d12 *ctx, uint32_t which, uint32_t w, uint32_t h,
                           const uint8_t *pixels, size_t len, char *err, size_t err_cap) {
    if (!ctx || which > 1 || w == 0 || h == 0 || w > 16384 || h > 16384 || !pixels) return ZR_D3D12_INVALID;
    uint32_t bpp = (which == 1) ? 4u : 1u;
    if (len < (size_t)w * (size_t)h * bpp) return ZR_D3D12_INVALID;
    DXGI_FORMAT fmt = (which == 1) ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8_UNORM;

    // Wait for prior frames so releasing the old atlas is hazard-free.
    if (ctx->next_fence_value > 1) zr_d3d12_wait_fence(ctx, ctx->next_fence_value - 1, 2000u);

    ZrAtlasTex next;
    memset(&next, 0, sizeof(next));
    if (!init_atlas_tex(ctx, &next, fmt, bpp, w, h, pixels)) {
        zr_d3d12_set_err(err, err_cap, "failed uploading glyph atlas");
        return ZR_D3D12_RESOURCE;
    }
    free_atlas_tex(ctx, &ctx->atlas[which]);
    ctx->atlas[which] = next;
    atomic_fetch_add_explicit(&ctx->atlas_gen, 1ull, memory_order_release);
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_update_atlas(zr_d3d12 *ctx, uint32_t which, uint32_t full_w, uint32_t full_h,
                              uint32_t x, uint32_t y, uint32_t w, uint32_t h, int32_t replace,
                              const uint8_t *pixels, size_t len, char *err, size_t err_cap) {
    if (!ctx || which > 1 || !pixels || full_w == 0 || full_h == 0) return ZR_D3D12_INVALID;
    if (replace == 1 || ctx->atlas[which].w != full_w || ctx->atlas[which].h != full_h || !ctx->atlas[which].tex) {
        return zr_d3d12_set_atlas(ctx, which, full_w, full_h, pixels, len, err, err_cap);
    }
    if (w == 0 || h == 0) return ZR_D3D12_OK;
    if (x + w > full_w || y + h > full_h) return ZR_D3D12_INVALID;
    uint32_t bpp = (which == 1) ? 4u : 1u;
    if (len < (size_t)full_w * (size_t)full_h * bpp) return ZR_D3D12_INVALID;
    DXGI_FORMAT fmt = (which == 1) ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8_UNORM;
    if (!upload_subrect_sync(ctx, ctx->atlas[which].tex, &ctx->atlas[which].state, fmt, bpp, full_w, x, y, w, h, pixels)) {
        zr_d3d12_set_err(err, err_cap, "failed updating glyph atlas dirty rect");
        return ZR_D3D12_RESOURCE;
    }
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_atlas_set_create(zr_d3d12 *ctx, zr_d3d12_atlas_set **out, char *err, size_t err_cap) {
    if (!ctx || !out) return ZR_D3D12_INVALID;
    *out = NULL;
    zr_d3d12_atlas_set *set = (zr_d3d12_atlas_set *)calloc(1, sizeof(*set));
    if (!set) return ZR_D3D12_NO_MEMORY;
    set->tex[0].srv_slot = UINT32_MAX;
    set->tex[1].srv_slot = UINT32_MAX;
    set->tex[0].tex = create_tex2d(ctx->device, 1, 1, DXGI_FORMAT_R8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    set->tex[1].tex = create_tex2d(ctx->device, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    ID3D12Resource *texs[2] = { set->tex[0].tex, set->tex[1].tex };
    const DXGI_FORMAT fmts[2] = { DXGI_FORMAT_R8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM };
    if (!set->tex[0].tex || !set->tex[1].tex ||
        !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &set->tex[0].srv_slot) ||
        !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &set->tex[1].srv_slot) ||
        !upload_zero_1x1_batch(ctx, texs, fmts, 2u)) {
        free_atlas_tex(ctx, &set->tex[0]);
        free_atlas_tex(ctx, &set->tex[1]);
        free(set);
        zr_d3d12_set_err(err, err_cap, "failed creating atlas set");
        return ZR_D3D12_RESOURCE;
    }
    create_srv_2d(ctx, set->tex[0].tex, DXGI_FORMAT_R8_UNORM, set->tex[0].srv_slot);
    create_srv_2d(ctx, set->tex[1].tex, DXGI_FORMAT_R8G8B8A8_UNORM, set->tex[1].srv_slot);
    D3D12_RESOURCE_STATES srv_st = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    set->tex[0].w = set->tex[0].h = 1;
    set->tex[0].state = srv_st;
    set->tex[1].w = set->tex[1].h = 1;
    set->tex[1].state = srv_st;
    *out = set;
    return ZR_D3D12_OK;
}

void zr_d3d12_atlas_set_swap(zr_d3d12 *ctx, zr_d3d12_atlas_set *set) {
    if (!ctx || !set) return;
    for (int i = 0; i < 2; i++) {
        ZrAtlasTex tmp = ctx->atlas[i];
        ctx->atlas[i] = set->tex[i];
        set->tex[i] = tmp;
    }
    atomic_fetch_add_explicit(&ctx->atlas_gen, 1ull, memory_order_release);
}

void zr_d3d12_atlas_set_destroy(zr_d3d12 *ctx, zr_d3d12_atlas_set *set) {
    if (!ctx || !set) return;
    if (ctx->next_fence_value > 1) zr_d3d12_wait_fence(ctx, ctx->next_fence_value - 1, 2000u);
    free_atlas_tex(ctx, &set->tex[0]);
    free_atlas_tex(ctx, &set->tex[1]);
    free(set);
}

// ---- Picture texture cache ----

static uint32_t pic_find_slot(zr_d3d12 *ctx, uint64_t key, bool *found) {
    uint64_t h = zr_d3d12_fnv1a64(&key, sizeof(key), 0);
    uint32_t mask = ctx->pic_cap - 1u;
    uint32_t first_free = UINT32_MAX;
    for (uint32_t step = 0; step < ctx->pic_cap; step++) {
        uint32_t i = ((uint32_t)h + step) & mask;
        ZrPicEntry *e = &ctx->pics[i];
        if (!e->used) {
            if (!e->tombstone) {
                *found = false;
                return first_free != UINT32_MAX ? first_free : i;
            }
            if (first_free == UINT32_MAX) first_free = i;
        } else if (e->key == key) {
            *found = true;
            return i;
        }
    }
    *found = false;
    return first_free;
}

static bool pic_rehash_locked(zr_d3d12 *ctx) {
    if (ctx->pic_cap >= 16384u) return false;
    uint32_t ncap = ctx->pic_cap * 2u;
    ZrPicEntry *nt = (ZrPicEntry *)calloc(ncap, sizeof(ZrPicEntry));
    if (!nt) return false;
    for (uint32_t i = 0; i < ncap; i++) {
        for (uint32_t k = 0; k < ZR_D3D12_MAX_LEVELS; k++) {
            nt[i].srv_slots[k] = UINT32_MAX;
            nt[i].uav_slots[k] = UINT32_MAX;
        }
    }
    uint32_t mask = ncap - 1u;
    uint32_t live = 0;
    for (uint32_t i = 0; i < ctx->pic_cap; i++) {
        if (!ctx->pics[i].used) continue;
        uint64_t h = zr_d3d12_fnv1a64(&ctx->pics[i].key, sizeof(uint64_t), 0);
        for (uint32_t step = 0; step < ncap; step++) {
            uint32_t j = ((uint32_t)h + step) & mask;
            if (!nt[j].used) {
                nt[j] = ctx->pics[i];
                nt[j].tombstone = false;
                live++;
                break;
            }
        }
    }
    free(ctx->pics);
    ctx->pics = nt;
    ctx->pic_cap = ncap;
    ctx->pic_count = live;
    return true;
}

static void pic_evict_locked(zr_d3d12 *ctx) {
    uint64_t frame = ctx->img_stats.frames;
    for (uint32_t i = 0; i < ctx->pic_cap; i++) {
        ZrPicEntry *e = &ctx->pics[i];
        // Never evict entries used by the current frame.
        if (e->used && e->last_frame < frame && frame > e->last_frame + ctx->img_idle_frames) {
            free_pic_entry(ctx, e, true);
            ctx->img_stats.evictions++;
        }
    }
    while (ctx->img_stats.bytes > ctx->img_budget_bytes) {
        uint32_t victim = UINT32_MAX;
        uint64_t oldest = UINT64_MAX;
        for (uint32_t i = 0; i < ctx->pic_cap; i++) {
            ZrPicEntry *e = &ctx->pics[i];
            if (e->used && e->last_frame < frame && e->last_frame < oldest) {
                oldest = e->last_frame;
                victim = i;
            }
        }
        if (victim == UINT32_MAX) break;
        free_pic_entry(ctx, &ctx->pics[victim], true);
        ctx->img_stats.evictions++;
    }
}

void zr_d3d12_pic_frame_begin(zr_d3d12 *ctx) {
    EnterCriticalSection(&ctx->pic_lock);
    ctx->img_stats.frames++;
    ctx->img_stats.last_deferred = 0;
    LeaveCriticalSection(&ctx->pic_lock);
}

void zr_d3d12_pic_frame_end(zr_d3d12 *ctx) {
    EnterCriticalSection(&ctx->pic_lock);
    pic_evict_locked(ctx);
    LeaveCriticalSection(&ctx->pic_lock);
}

static bool pic_ensure_mip(zr_d3d12 *ctx, ID3D12GraphicsCommandList *cmd, uint32_t desc_seg, ZrPicEntry *e, uint32_t lvl) {
    if (e->levels[lvl]) return true;
    uint32_t pw = e->w >> (lvl - 1u);
    uint32_t ph = e->h >> (lvl - 1u);
    if (pw == 0) pw = 1;
    if (ph == 0) ph = 1;
    uint32_t dw = (pw + 1u) / 2u;
    uint32_t dh = (ph + 1u) / 2u;
    DXGI_FORMAT fmt = (e->format == ZR_D3D12_IMAGE_R8) ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    uint32_t bpp = (e->format == ZR_D3D12_IMAGE_R8) ? 1u : 4u;

    ID3D12Resource *tex = create_tex2d(ctx->device, dw, dh, fmt, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS, D3D12_RESOURCE_STATE_COMMON);
    if (!tex) return false;
    uint32_t srv = UINT32_MAX, uav = UINT32_MAX;
    if (!zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &srv) || !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &uav)) {
        if (srv != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, srv);
        ZR_RELEASE(tex);
        return false;
    }
    create_srv_2d(ctx, tex, fmt, srv);
    create_uav_2d(ctx, tex, fmt, uav);

    D3D12_CPU_DESCRIPTOR_HANDLE c_srv, c_uav;
    D3D12_GPU_DESCRIPTOR_HANDLE g_srv, g_uav;
    if (!zr_d3d12_gpu_ring_alloc_seg(ctx, desc_seg, 1, &c_srv, &g_srv) ||
        !zr_d3d12_gpu_ring_alloc_seg(ctx, desc_seg, 1, &c_uav, &g_uav)) {
        zr_d3d12_desc_free(&ctx->cpu_srv_pool, srv);
        zr_d3d12_desc_free(&ctx->cpu_srv_pool, uav);
        ZR_RELEASE(tex);
        return false;
    }

    D3D12_RESOURCE_STATES dst_st = D3D12_RESOURCE_STATE_COMMON;
    zr_d3d12_barrier(cmd, e->levels[lvl - 1u], &e->states[lvl - 1u], D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    zr_d3d12_barrier(cmd, tex, &dst_st, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

    ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, c_srv, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, e->srv_slots[lvl - 1u]),
                                       D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, c_uav, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, uav),
                                       D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    ID3D12GraphicsCommandList_SetComputeRootSignature(cmd, ctx->rs_compute);
    ID3D12GraphicsCommandList_SetPipelineState(cmd, ctx->pso_halve);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(cmd, 1, g_srv);
    ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(cmd, 2, g_uav);
    ID3D12GraphicsCommandList_Dispatch(cmd, (dw + 7u) / 8u, (dh + 7u) / 8u, 1);

    zr_d3d12_barrier(cmd, tex, &dst_st,
                     D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    zr_d3d12_barrier(cmd, e->levels[lvl - 1u], &e->states[lvl - 1u],
                     D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);

    e->levels[lvl] = tex;
    e->states[lvl] = dst_st;
    e->srv_slots[lvl] = srv;
    e->uav_slots[lvl] = uav;
    uint64_t lbytes = (uint64_t)dw * (uint64_t)dh * bpp;
    e->level_bytes[lvl] = lbytes;
    e->bytes += lbytes;
    ctx->img_stats.bytes += lbytes;
    ctx->img_stats.levels++;
    if (lvl + 1u > e->valid_levels) e->valid_levels = lvl + 1u;
    return true;
}

static void fill_pic_snap(const ZrPicEntry *e, ZrPicSnap *out) {
    out->valid = true;
    out->valid_levels = e->valid_levels;
    for (uint32_t k = 0; k < ZR_D3D12_MAX_LEVELS; k++) {
        out->srv_slots[k] = e->srv_slots[k];
    }
}

bool zr_d3d12_resolve_image(zr_d3d12 *ctx, ID3D12GraphicsCommandList *cmd, uint32_t desc_seg,
                            const zr_d3d12_image *img, uint32_t want_levels,
                            uint64_t *frame_bytes, bool *out_deferred, ZrPicSnap *out_snap) {
    *out_deferred = false;
    if (out_snap) memset(out_snap, 0, sizeof(*out_snap));
    if (!ctx || !img || img->key == 0 || img->w == 0 || img->h == 0 ||
        img->w > ZR_D3D12_IMAGE_MAX_SIDE || img->h > ZR_D3D12_IMAGE_MAX_SIDE ||
        img->format > ZR_D3D12_IMAGE_R8) {
        return false;
    }
    uint32_t bpp = (img->format == ZR_D3D12_IMAGE_R8) ? 1u : 4u;
    uint64_t lvl0_bytes = (uint64_t)img->w * (uint64_t)img->h * bpp;
    if (want_levels == 0) want_levels = 1;
    if (want_levels > ZR_D3D12_MAX_LEVELS) want_levels = ZR_D3D12_MAX_LEVELS;

    EnterCriticalSection(&ctx->pic_lock);
    bool found = false;
    uint32_t slot = pic_find_slot(ctx, img->key, &found);
    if (found) {
        ZrPicEntry *e = &ctx->pics[slot];
        e->last_frame = ctx->img_stats.frames;
        ctx->img_stats.hits++;
        for (uint32_t l = e->valid_levels; l < want_levels; l++) {
            if (!pic_ensure_mip(ctx, cmd, desc_seg, e, l)) break;
        }
        if (out_snap) fill_pic_snap(e, out_snap);
        LeaveCriticalSection(&ctx->pic_lock);
        return true;
    }
    if (*frame_bytes > 0 && *frame_bytes >= ctx->img_frame_budget_bytes) {
        ctx->img_stats.deferred++;
        ctx->img_stats.last_deferred++;
        *out_deferred = true;
        LeaveCriticalSection(&ctx->pic_lock);
        return false;
    }
    if (((ctx->pic_count + 1u) * 4u >= ctx->pic_cap * 3u || slot == UINT32_MAX) && pic_rehash_locked(ctx)) {
        slot = pic_find_slot(ctx, img->key, &found);
    }
    const uint8_t *px = (const uint8_t *)(uintptr_t)img->pixels;
    if (!px || slot == UINT32_MAX) {
        LeaveCriticalSection(&ctx->pic_lock);
        return false;
    }
    DXGI_FORMAT fmt = (img->format == ZR_D3D12_IMAGE_R8) ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    ID3D12Resource *tex = create_tex2d(ctx->device, img->w, img->h, fmt, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST);
    uint32_t srv = UINT32_MAX;
    if (!tex || !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &srv)) {
        ZR_RELEASE(tex);
        LeaveCriticalSection(&ctx->pic_lock);
        return false;
    }
    D3D12_RESOURCE_STATES st = D3D12_RESOURCE_STATE_COPY_DEST;
    if (!upload_subrect_sync(ctx, tex, &st, fmt, bpp, img->w, 0, 0, img->w, img->h, px)) {
        zr_d3d12_desc_free(&ctx->cpu_srv_pool, srv);
        ZR_RELEASE(tex);
        LeaveCriticalSection(&ctx->pic_lock);
        return false;
    }
    create_srv_2d(ctx, tex, fmt, srv);

    ZrPicEntry *e = &ctx->pics[slot];
    memset(e, 0, sizeof(*e));
    for (uint32_t k = 0; k < ZR_D3D12_MAX_LEVELS; k++) {
        e->srv_slots[k] = UINT32_MAX;
        e->uav_slots[k] = UINT32_MAX;
    }
    e->used = true;
    e->tombstone = false;
    e->key = img->key;
    e->w = img->w;
    e->h = img->h;
    e->format = img->format;
    e->levels[0] = tex;
    e->states[0] = st;
    e->srv_slots[0] = srv;
    e->valid_levels = 1;
    e->level_bytes[0] = lvl0_bytes;
    e->bytes = lvl0_bytes;
    e->last_frame = ctx->img_stats.frames;
    ctx->pic_count++;
    ctx->img_stats.textures++;
    ctx->img_stats.bytes += lvl0_bytes;
    ctx->img_stats.uploads++;
    ctx->img_stats.upload_bytes += lvl0_bytes;
    *frame_bytes += lvl0_bytes;

    for (uint32_t l = 1; l < want_levels; l++) {
        if (!pic_ensure_mip(ctx, cmd, desc_seg, e, l)) break;
    }
    if (out_snap) fill_pic_snap(e, out_snap);
    LeaveCriticalSection(&ctx->pic_lock);
    return true;
}

void zr_d3d12_image_stats_get(zr_d3d12 *ctx, zr_d3d12_image_stats *out) {
    if (!ctx || !out) return;
    EnterCriticalSection(&ctx->pic_lock);
    *out = ctx->img_stats;
    LeaveCriticalSection(&ctx->pic_lock);
}

void zr_d3d12_image_limits(zr_d3d12 *ctx, uint64_t budget_bytes, uint32_t idle_frames, uint64_t frame_budget_bytes) {
    if (!ctx) return;
    EnterCriticalSection(&ctx->pic_lock);
    if (budget_bytes > 0) ctx->img_budget_bytes = budget_bytes;
    if (idle_frames > 0) ctx->img_idle_frames = idle_frames;
    if (frame_budget_bytes > 0) ctx->img_frame_budget_bytes = frame_budget_bytes;
    LeaveCriticalSection(&ctx->pic_lock);
}

void zr_d3d12_image_forget(zr_d3d12 *ctx, const uint64_t *keys, uint32_t n) {
    if (!ctx || !keys || n == 0) return;
    EnterCriticalSection(&ctx->pic_lock);
    for (uint32_t i = 0; i < n; i++) {
        bool found = false;
        uint32_t slot = pic_find_slot(ctx, keys[i], &found);
        if (found) {
            free_pic_entry(ctx, &ctx->pics[slot], true);
            ctx->img_stats.forgotten++;
        }
    }
    LeaveCriticalSection(&ctx->pic_lock);
}

void zr_d3d12_image_retain_only(zr_d3d12 *ctx, const uint64_t *keys, uint32_t n) {
    if (!ctx) return;
    EnterCriticalSection(&ctx->pic_lock);
    for (uint32_t i = 0; i < ctx->pic_cap; i++) {
        ZrPicEntry *e = &ctx->pics[i];
        if (!e->used) continue;
        bool keep = false;
        for (uint32_t j = 0; j < n; j++) {
            if (keys[j] == e->key) { keep = true; break; }
        }
        if (!keep) {
            free_pic_entry(ctx, e, true);
            ctx->img_stats.forgotten++;
        }
    }
    LeaveCriticalSection(&ctx->pic_lock);
}

int32_t zr_d3d12_image_update(zr_d3d12 *ctx, uint64_t key, uint32_t w, uint32_t h, uint32_t format,
                              const uint8_t *pixels, size_t len) {
    if (!ctx || !pixels || format > ZR_D3D12_IMAGE_R8) return 0;
    uint32_t bpp = (format == ZR_D3D12_IMAGE_R8) ? 1u : 4u;
    if (len < (size_t)w * (size_t)h * bpp) return 0;
    EnterCriticalSection(&ctx->pic_lock);
    bool found = false;
    uint32_t slot = pic_find_slot(ctx, key, &found);
    if (!found) {
        LeaveCriticalSection(&ctx->pic_lock);
        return 0;
    }
    ZrPicEntry *e = &ctx->pics[slot];
    if (e->w != w || e->h != h || e->format != format) {
        free_pic_entry(ctx, e, true);
        LeaveCriticalSection(&ctx->pic_lock);
        return 0;
    }
    DXGI_FORMAT fmt = (format == ZR_D3D12_IMAGE_R8) ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    // Defer release of mip levels 1.. and subtract their bytes from entry & global cache accounting.
    for (uint32_t k = 1; k < ZR_D3D12_MAX_LEVELS; k++) {
        if (e->levels[k] || e->srv_slots[k] != UINT32_MAX || e->uav_slots[k] != UINT32_MAX) {
            zr_d3d12_retire_res(ctx, e->levels[k], e->srv_slots[k], e->uav_slots[k], UINT32_MAX, 0);
            e->levels[k] = NULL;
            e->srv_slots[k] = UINT32_MAX;
            e->uav_slots[k] = UINT32_MAX;
        }
        if (e->level_bytes[k] > 0) {
            uint64_t lb = e->level_bytes[k];
            e->bytes = e->bytes >= lb ? e->bytes - lb : 0;
            ctx->img_stats.bytes = ctx->img_stats.bytes >= lb ? ctx->img_stats.bytes - lb : 0;
            e->level_bytes[k] = 0;
        }
    }
    e->valid_levels = 1;
    bool ok = upload_subrect_sync(ctx, e->levels[0], &e->states[0], fmt, bpp, w, 0, 0, w, h, pixels);
    LeaveCriticalSection(&ctx->pic_lock);
    return ok ? 1 : 0;
}

// ---- FX6a scratch pool ----

static void free_scratch_tex(zr_d3d12_surface *s, uint32_t slot, uint32_t index, bool defer) {
    ZrScratchTex *t = &s->slots[slot].scratch[index];
    if (!t->res) return;
    zr_d3d12 *ctx = s->ctx;
    if (defer) {
        zr_d3d12_retire_res(ctx, t->res, t->srv_slot, t->uav_slot, t->rtv_slot, 0);
    } else {
        ZR_RELEASE(t->res);
        if (t->rtv_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->rtv_pool, t->rtv_slot);
        if (t->srv_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, t->srv_slot);
        if (t->uav_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, t->uav_slot);
    }
    if (index != 0) {
        if (s->slots[slot].scratch_bytes >= t->bytes) s->slots[slot].scratch_bytes -= t->bytes;
        else s->slots[slot].scratch_bytes = 0;
        EnterCriticalSection(&ctx->fx6a_lock);
        if (ctx->fx6a_bytes >= t->bytes) ctx->fx6a_bytes -= t->bytes;
        else ctx->fx6a_bytes = 0;
        LeaveCriticalSection(&ctx->fx6a_lock);
    }
    memset(t, 0, sizeof(*t));
    t->rtv_slot = UINT32_MAX;
    t->srv_slot = UINT32_MAX;
    t->uav_slot = UINT32_MAX;
}

bool zr_d3d12_scratch_ensure(zr_d3d12_surface *s, uint32_t slot, uint32_t index, uint32_t w, uint32_t h, DXGI_FORMAT fmt) {
    if (!s || slot >= ZR_D3D12_FRAMES || index >= ZR_D3D12_INDICES || w == 0 || h == 0) return false;
    ZrScratchTex *t = &s->slots[slot].scratch[index];
    if (t->res && t->w == w && t->h == h && t->fmt == fmt) return true;
    free_scratch_tex(s, slot, index, true);

    zr_d3d12 *ctx = s->ctx;
    D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
    ID3D12Resource *res = create_tex2d(ctx->device, w, h, fmt, flags, D3D12_RESOURCE_STATE_COMMON);
    if (!res) return false;
    uint32_t rtv = UINT32_MAX, srv = UINT32_MAX, uav = UINT32_MAX;
    if (!zr_d3d12_desc_alloc(&ctx->rtv_pool, &rtv) ||
        !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &srv) ||
        !zr_d3d12_desc_alloc(&ctx->cpu_srv_pool, &uav)) {
        if (rtv != UINT32_MAX) zr_d3d12_desc_free(&ctx->rtv_pool, rtv);
        if (srv != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, srv);
        if (uav != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, uav);
        ZR_RELEASE(res);
        return false;
    }
    D3D12_RENDER_TARGET_VIEW_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Format = fmt;
    rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    ID3D12Device_CreateRenderTargetView(ctx->device, res, &rd, zr_d3d12_desc_cpu(&ctx->rtv_pool, rtv));
    create_srv_2d(ctx, res, fmt, srv);
    create_uav_2d(ctx, res, fmt, uav);

    uint64_t bpp = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8ull : 4ull;
    uint64_t bytes = (uint64_t)w * (uint64_t)h * bpp;
    t->res = res;
    t->w = w;
    t->h = h;
    t->fmt = fmt;
    t->bytes = bytes;
    t->state = D3D12_RESOURCE_STATE_COMMON;
    t->rtv_slot = rtv;
    t->srv_slot = srv;
    t->uav_slot = uav;
    InterlockedIncrement(&s->fx6a_allocations);
    EnterCriticalSection(&ctx->fx6a_lock);
    ctx->fx6a_allocations++;
    if (index != 0) {
        s->slots[slot].scratch_bytes += bytes;
        ctx->fx6a_bytes += bytes;
        if (ctx->fx6a_bytes > ctx->fx6a_peak) ctx->fx6a_peak = ctx->fx6a_bytes;
    }
    LeaveCriticalSection(&ctx->fx6a_lock);
    return true;
}

void zr_d3d12_scratch_release_surface(zr_d3d12_surface *s, bool count_idle) {
    if (!s) return;
    bool had = false;
    for (uint32_t j = 0; j < ZR_D3D12_FRAMES; j++) {
        for (uint32_t k = 0; k < ZR_D3D12_INDICES; k++) {
            if (s->slots[j].scratch[k].res) {
                had = true;
                free_scratch_tex(s, j, k, true);
            }
        }
    }
    if (had && count_idle) {
        InterlockedIncrement(&s->fx6a_released_idle);
        EnterCriticalSection(&s->ctx->fx6a_lock);
        s->ctx->fx6a_released_idle++;
        LeaveCriticalSection(&s->ctx->fx6a_lock);
    }
    s->fx6a_idle = ZR_D3D12_FRAMES + 1u;
}

void zr_d3d12_fx6a_idle_frame(zr_d3d12_surface *s) {
    if (s->fx6a_idle > ZR_D3D12_FRAMES) return;
    if (s->fx6a_idle < ZR_D3D12_FRAMES) s->fx6a_idle++;
    if (s->fx6a_idle < ZR_D3D12_FRAMES) return;
    if (InterlockedCompareExchange(&s->fx6a_busy, 0, 0) != 0) return;
    bool had = false;
    for (uint32_t j = 0; j < ZR_D3D12_FRAMES && !had; j++) {
        for (uint32_t k = 0; k < ZR_D3D12_INDICES && !had; k++) {
            had = (s->slots[j].scratch[k].res != NULL);
        }
    }
    if (!had) { s->fx6a_idle = ZR_D3D12_FRAMES + 1u; return; }
    zr_d3d12_scratch_release_surface(s, false);
    InterlockedIncrement(&s->fx6a_released);
    EnterCriticalSection(&s->ctx->fx6a_lock);
    s->ctx->fx6a_released++;
    LeaveCriticalSection(&s->ctx->fx6a_lock);
}

int32_t zr_d3d12_surface_fx6a_idle(zr_d3d12_surface *s) {
    if (!s) return ZR_D3D12_INVALID;
    if (s->fx6a_idle == 0 || s->fx6a_idle > ZR_D3D12_FRAMES) return ZR_D3D12_OK;
    if (InterlockedCompareExchange(&s->fx6a_busy, 0, 0) != 0) return ZR_D3D12_BUSY;
    zr_d3d12_scratch_release_surface(s, true);
    return ZR_D3D12_OK;
}

void zr_d3d12_surface_fx6a_stats_get(zr_d3d12_surface *s, zr_d3d12_surface_fx6a_stats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s) return;
    uint64_t bytes = 0, canvas = 0, textures = 0;
    for (uint32_t j = 0; j < ZR_D3D12_FRAMES; j++) {
        for (uint32_t k = 0; k < ZR_D3D12_INDICES; k++) {
            const ZrScratchTex *t = &s->slots[j].scratch[k];
            if (t->res) {
                bytes += t->bytes;
                if (k == 0) canvas += t->bytes;
                textures++;
            }
        }
    }
    out->bytes = bytes;
    out->canvas = canvas;
    out->textures = textures;
    out->allocations = (uint64_t)InterlockedCompareExchange(&s->fx6a_allocations, 0, 0);
    out->released = (uint64_t)InterlockedCompareExchange(&s->fx6a_released, 0, 0);
    out->released_idle = (uint64_t)InterlockedCompareExchange(&s->fx6a_released_idle, 0, 0);
}

void zr_d3d12_fx6a_stats_get(zr_d3d12 *ctx, zr_d3d12_fx6a_stats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!ctx) return;
    EnterCriticalSection(&ctx->fx6a_lock);
    out->bytes = ctx->fx6a_bytes;
    out->cap = ZR_D3D12_FX6A_CONTEXT_BYTES;
    out->peak = ctx->fx6a_peak;
    out->allocated = ctx->fx6a_bytes;
    out->evictions = ctx->fx6a_evictions;
    out->busy_frames = ctx->fx6a_busy_frames;
    out->allocations = ctx->fx6a_allocations;
    out->taken = ctx->fx6a_taken;
    out->released = ctx->fx6a_released;
    out->released_idle = ctx->fx6a_released_idle;
    out->kept = ctx->fx6a_kept;
    uint64_t canvas = 0;
    for (uint32_t i = 0; i < ctx->nsurfaces; i++) {
        zr_d3d12_surface *s = ctx->surfaces[i];
        for (uint32_t j = 0; j < ZR_D3D12_FRAMES; j++) {
            if (s->slots[j].scratch[0].res) canvas += s->slots[j].scratch[0].bytes;
        }
    }
    out->canvas = canvas;
    out->device_allocated = ctx->fx6a_bytes + canvas;
    LeaveCriticalSection(&ctx->fx6a_lock);
}
