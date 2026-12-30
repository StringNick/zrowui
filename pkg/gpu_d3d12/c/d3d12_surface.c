// D3D12 surface lifecycle, 3-slot frame ring, instanced & FX6a rendering,
// offscreen BGRA8/RGBA8 readback, DXGI flip-discard swapchain, and DirectComposition binding.
#include "d3d12_internal.h"

static inline UINT align_pitch(UINT row_bytes) {
    return (row_bytes + (D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u)) & ~(D3D12_TEXTURE_DATA_PITCH_ALIGNMENT - 1u);
}

static inline UINT64 align256(UINT64 v) {
    return (v + 255ull) & ~255ull;
}

static void register_surface(zr_d3d12 *ctx, zr_d3d12_surface *s) {
    EnterCriticalSection(&ctx->fx6a_lock);
    if (ctx->nsurfaces == ctx->capsurfaces) {
        uint32_t ncap = ctx->capsurfaces ? ctx->capsurfaces * 2u : 8u;
        zr_d3d12_surface **np = (zr_d3d12_surface **)realloc(ctx->surfaces, (size_t)ncap * sizeof(*np));
        if (np) {
            ctx->surfaces = np;
            ctx->capsurfaces = ncap;
        }
    }
    if (ctx->nsurfaces < ctx->capsurfaces) {
        ctx->surfaces[ctx->nsurfaces++] = s;
    }
    LeaveCriticalSection(&ctx->fx6a_lock);
}

static void unregister_surface(zr_d3d12 *ctx, zr_d3d12_surface *s) {
    EnterCriticalSection(&ctx->fx6a_lock);
    for (uint32_t i = 0; i < ctx->nsurfaces; i++) {
        if (ctx->surfaces[i] == s) {
            ctx->surfaces[i] = ctx->surfaces[--ctx->nsurfaces];
            break;
        }
    }
    LeaveCriticalSection(&ctx->fx6a_lock);
}

static bool create_offscreen_target(zr_d3d12_surface *s, uint32_t w, uint32_t h, DXGI_FORMAT fmt, char *err, size_t err_cap) {
    zr_d3d12 *ctx = s->ctx;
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
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

    ID3D12Resource *res = NULL;
    HRESULT hr = ID3D12Device_CreateCommittedResource(ctx->device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                      D3D12_RESOURCE_STATE_COMMON, NULL,
                                                      &IID_ID3D12Resource, (void **)&res);
    if (FAILED(hr) || !res) {
        zr_d3d12_set_err_hr(err, err_cap, "failed creating offscreen render target", hr);
        return false;
    }
    uint32_t rtv = s->target_rtv;
    if (rtv == UINT32_MAX && !zr_d3d12_desc_alloc(&ctx->rtv_pool, &rtv)) {
        ZR_RELEASE(res);
        zr_d3d12_set_err(err, err_cap, "RTV descriptor pool exhausted");
        return false;
    }
    D3D12_RENDER_TARGET_VIEW_DESC rtd;
    memset(&rtd, 0, sizeof(rtd));
    rtd.Format = fmt;
    rtd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    ID3D12Device_CreateRenderTargetView(ctx->device, res, &rtd, zr_d3d12_desc_cpu(&ctx->rtv_pool, rtv));

    ZR_RELEASE(s->target);
    s->target = res;
    s->target_fmt = fmt;
    s->target_rtv = rtv;
    s->target_state = D3D12_RESOURCE_STATE_COMMON;
    s->w = w;
    s->h = h;
    return true;
}

static bool ensure_offscreen_target(zr_d3d12_surface *s, char *err, size_t err_cap) {
    DXGI_FORMAT fmt = s->wide ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    if (s->target && s->target_fmt == fmt) return true;
    if (s->target) zr_d3d12_surface_wait_idle(s, 2000u);
    return create_offscreen_target(s, s->w, s->h, fmt, err, err_cap);
}

static bool ensure_readback_buf(zr_d3d12_surface *s, UINT64 need) {
    if (s->readback_buf && s->readback_cap >= need) return true;
    ZR_RELEASE(s->readback_buf);
    s->readback_cap = 0;
    D3D12_HEAP_PROPERTIES hp;
    memset(&hp, 0, sizeof(hp));
    hp.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = need;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *buf = NULL;
    HRESULT hr = ID3D12Device_CreateCommittedResource(s->ctx->device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                      D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                      &IID_ID3D12Resource, (void **)&buf);
    if (FAILED(hr) || !buf) return false;
    s->readback_buf = buf;
    s->readback_cap = need;
    return true;
}

static bool ensure_instance_buf(zr_d3d12_surface *s, uint32_t slot, uint32_t need_count) {
    ZrFrameSlot *fs = &s->slots[slot];
    if (fs->inst_buf && fs->inst_cap >= need_count) return true;
    uint32_t cap = fs->inst_cap ? fs->inst_cap : (s->ctx->max_instances < 128u ? s->ctx->max_instances : 128u);
    while (cap < need_count) cap *= 2u;
    if (cap > s->ctx->max_instances) cap = s->ctx->max_instances;
    if (need_count > cap) return false;

    if (fs->inst_buf) {
        ID3D12Resource_Unmap(fs->inst_buf, 0, NULL);
        fs->inst_mapped = NULL;
        ZR_RELEASE(fs->inst_buf);
        fs->inst_cap = 0;
    }
    UINT64 bytes = (UINT64)cap * (UINT64)s->ctx->stride;
    D3D12_HEAP_PROPERTIES hp;
    memset(&hp, 0, sizeof(hp));
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = bytes;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *buf = NULL;
    if (FAILED(ID3D12Device_CreateCommittedResource(s->ctx->device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                    D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                    &IID_ID3D12Resource, (void **)&buf)) || !buf) {
        return false;
    }
    D3D12_RANGE rr = { 0, 0 };
    void *mapped = NULL;
    if (FAILED(ID3D12Resource_Map(buf, 0, &rr, &mapped)) || !mapped) {
        ZR_RELEASE(buf);
        return false;
    }
    fs->inst_buf = buf;
    fs->inst_mapped = mapped;
    fs->inst_cap = cap;
    return true;
}

static bool init_effect_cb(zr_d3d12_surface *s, uint32_t slot) {
    ZrFrameSlot *fs = &s->slots[slot];
    D3D12_HEAP_PROPERTIES hp;
    memset(&hp, 0, sizeof(hp));
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;
    D3D12_RESOURCE_DESC rd;
    memset(&rd, 0, sizeof(rd));
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = ZR_D3D12_EFFECT_BLOCK_RING_BYTES;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_UNKNOWN;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    ID3D12Resource *buf = NULL;
    if (FAILED(ID3D12Device_CreateCommittedResource(s->ctx->device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                    D3D12_RESOURCE_STATE_GENERIC_READ, NULL,
                                                    &IID_ID3D12Resource, (void **)&buf)) || !buf) {
        return false;
    }
    D3D12_RANGE rr = { 0, 0 };
    void *mapped = NULL;
    if (FAILED(ID3D12Resource_Map(buf, 0, &rr, &mapped)) || !mapped) {
        ZR_RELEASE(buf);
        return false;
    }
    fs->fx_cb_buf = buf;
    fs->fx_cb_mapped = mapped;
    return true;
}

static void record_slot_completion(zr_d3d12_surface *s, uint32_t slot) {
    ZrFrameSlot *fs = &s->slots[slot];
    if (!fs->pending) return;
    fs->pending = false;
    InterlockedAnd(&s->fx6a_busy, ~(1L << slot));

    uint64_t gpu_ns = 0;
    if (s->ts_mapped && s->ctx->gpu_freq > 0) {
        uint64_t t0 = s->ts_mapped[slot * 2u];
        uint64_t t1 = s->ts_mapped[slot * 2u + 1u];
        if (t1 > t0) {
            uint64_t dt = t1 - t0;
            uint64_t f = s->ctx->gpu_freq;
            gpu_ns = (dt / f) * 1000000000ull + ((dt % f) * 1000000000ull) / f;
        }
    }
    if (fs->is_layer) {
        EnterCriticalSection(&s->stats_lock);
        s->completed++;
        s->last_gpu_ns = gpu_ns;
        uint32_t gi = s->gpu_count++;
        ZrGpuEntry *ge = &s->gpu_ring[gi % ZR_D3D12_METRIC_RING];
        ge->seq = fs->cseq;
        ge->ts = zr_d3d12_now_ns();
        ge->gpu_ns = gpu_ns;
        LeaveCriticalSection(&s->stats_lock);
    }
}

static bool wait_slot_ready(zr_d3d12_surface *s, uint32_t slot, uint32_t timeout_ms) {
    ZrFrameSlot *fs = &s->slots[slot];
    if (!fs->pending) return true;
    if (!zr_d3d12_wait_fence(s->ctx, fs->fence_value, timeout_ms)) return false;
    record_slot_completion(s, slot);
    return true;
}

static void release_swapchain_bufs(zr_d3d12_surface *s) {
    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        ZR_RELEASE(s->sc_bufs[i]);
        if (s->sc_rtvs[i] != UINT32_MAX) {
            zr_d3d12_desc_free(&s->ctx->rtv_pool, s->sc_rtvs[i]);
            s->sc_rtvs[i] = UINT32_MAX;
        }
    }
}

static bool acquire_swapchain_rtvs(zr_d3d12_surface *s, DXGI_FORMAT fmt) {
    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        ID3D12Resource *buf = NULL;
        if (FAILED(IDXGISwapChain3_GetBuffer(s->swapchain, i, &IID_ID3D12Resource, (void **)&buf)) || !buf) {
            release_swapchain_bufs(s);
            return false;
        }
        uint32_t rtv = UINT32_MAX;
        if (!zr_d3d12_desc_alloc(&s->ctx->rtv_pool, &rtv)) {
            ZR_RELEASE(buf);
            release_swapchain_bufs(s);
            return false;
        }
        D3D12_RENDER_TARGET_VIEW_DESC rtd;
        memset(&rtd, 0, sizeof(rtd));
        rtd.Format = fmt;
        rtd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        ID3D12Device_CreateRenderTargetView(s->ctx->device, buf, &rtd, zr_d3d12_desc_cpu(&s->ctx->rtv_pool, rtv));
        s->sc_bufs[i] = buf;
        s->sc_rtvs[i] = rtv;
    }
    return true;
}

// ---- Surface creation & destruction ----

int32_t zr_d3d12_surface_create_internal(zr_d3d12 *ctx, uint32_t w, uint32_t h, bool is_main,
                                         zr_d3d12_surface **out, char *err, size_t err_cap) {
    if (!ctx || !out || w == 0 || h == 0 || w > 16384 || h > 16384) return ZR_D3D12_INVALID;
    *out = NULL;
    zr_d3d12_surface *s = (zr_d3d12_surface *)calloc(1, sizeof(*s));
    if (!s) return ZR_D3D12_NO_MEMORY;
    s->ctx = ctx;
    s->is_main = is_main;
    s->w = w;
    s->h = h;
    s->target_fmt = DXGI_FORMAT_B8G8R8A8_UNORM;
    s->target_rtv = UINT32_MAX;
    s->target_state = D3D12_RESOURCE_STATE_COMMON;
    s->fx6a_idle = ZR_D3D12_FRAMES + 1u;
    InitializeCriticalSection(&s->stats_lock);
    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        s->sc_rtvs[i] = UINT32_MAX;
        for (uint32_t k = 0; k < ZR_D3D12_INDICES; k++) {
            s->slots[i].scratch[k].rtv_slot = UINT32_MAX;
            s->slots[i].scratch[k].srv_slot = UINT32_MAX;
            s->slots[i].scratch[k].uav_slot = UINT32_MAX;
        }
    }

    // Timestamp query heap & persistently mapped readback buffer.
    D3D12_QUERY_HEAP_DESC qhd;
    memset(&qhd, 0, sizeof(qhd));
    qhd.Type = D3D12_QUERY_HEAP_TYPE_TIMESTAMP;
    qhd.Count = ZR_D3D12_FRAMES * 2u;
    if (SUCCEEDED(ID3D12Device_CreateQueryHeap(ctx->device, &qhd, &IID_ID3D12QueryHeap, (void **)&s->ts_heap))) {
        D3D12_HEAP_PROPERTIES hp;
        memset(&hp, 0, sizeof(hp));
        hp.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC rd;
        memset(&rd, 0, sizeof(rd));
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = ZR_D3D12_FRAMES * 2u * sizeof(uint64_t);
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_UNKNOWN;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (SUCCEEDED(ID3D12Device_CreateCommittedResource(ctx->device, &hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                           D3D12_RESOURCE_STATE_COPY_DEST, NULL,
                                                           &IID_ID3D12Resource, (void **)&s->ts_readback)) &&
            s->ts_readback) {
            if (FAILED(ID3D12Resource_Map(s->ts_readback, 0, NULL, (void **)&s->ts_mapped)) || !s->ts_mapped) {
                s->ts_mapped = NULL;
                ZR_RELEASE(s->ts_readback);
                ZR_RELEASE(s->ts_heap);
            }
        } else {
            ZR_RELEASE(s->ts_heap);
        }
    }

    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        HRESULT hr = ID3D12Device_CreateCommandAllocator(ctx->device, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                         &IID_ID3D12CommandAllocator, (void **)&s->slots[i].alloc);
        if (FAILED(hr)) {
            zr_d3d12_set_err_hr(err, err_cap, "CreateCommandAllocator failed", hr);
            zr_d3d12_surface_destroy_internal(s, true);
            return ZR_D3D12_RESOURCE;
        }
        hr = ID3D12Device_CreateCommandList(ctx->device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, s->slots[i].alloc, NULL,
                                            &IID_ID3D12GraphicsCommandList, (void **)&s->slots[i].cmd);
        if (FAILED(hr)) {
            zr_d3d12_set_err_hr(err, err_cap, "CreateCommandList failed", hr);
            zr_d3d12_surface_destroy_internal(s, true);
            return ZR_D3D12_RESOURCE;
        }
        ID3D12GraphicsCommandList_Close(s->slots[i].cmd);
    }

    if (!is_main) InterlockedIncrement(&ctx->refs);
    register_surface(ctx, s);
    *out = s;
    return ZR_D3D12_OK;
}

void zr_d3d12_surface_destroy_internal(zr_d3d12_surface *s, bool force_main) {
    if (!s) return;
    if (s->is_main && !force_main) return;
    zr_d3d12 *ctx = s->ctx;
    zr_d3d12_surface_wait_idle(s, 2000u);
    zr_d3d12_surface_unbind(s);
    zr_d3d12_scratch_release_surface(s, false);
    unregister_surface(ctx, s);

    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        if (s->slots[i].inst_buf) {
            ID3D12Resource_Unmap(s->slots[i].inst_buf, 0, NULL);
            ZR_RELEASE(s->slots[i].inst_buf);
        }
        if (s->slots[i].fx_cb_buf) {
            ID3D12Resource_Unmap(s->slots[i].fx_cb_buf, 0, NULL);
            ZR_RELEASE(s->slots[i].fx_cb_buf);
        }
        ZR_RELEASE(s->slots[i].cmd);
        ZR_RELEASE(s->slots[i].alloc);
    }
    if (s->ts_readback && s->ts_mapped) {
        D3D12_RANGE wr = { 0, 0 };
        ID3D12Resource_Unmap(s->ts_readback, 0, &wr);
        s->ts_mapped = NULL;
    }
    ZR_RELEASE(s->ts_readback);
    ZR_RELEASE(s->ts_heap);
    ZR_RELEASE(s->readback_buf);
    ZR_RELEASE(s->target);
    if (s->target_rtv != UINT32_MAX) zr_d3d12_desc_free(&ctx->rtv_pool, s->target_rtv);
    DeleteCriticalSection(&s->stats_lock);
    bool was_main = s->is_main;
    free(s);
    if (!was_main) zr_d3d12_destroy(ctx);
}

int32_t zr_d3d12_resize_target(zr_d3d12_surface *s, uint32_t w, uint32_t h, char *err, size_t err_cap) {
    if (!s || w == 0 || h == 0 || w > 16384 || h > 16384) return ZR_D3D12_INVALID;
    DXGI_FORMAT fmt = s->wide ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    if (s->w == w && s->h == h && s->target && s->target_fmt == fmt) return ZR_D3D12_OK;
    zr_d3d12_surface_wait_idle(s, 2000u);
    if (!create_offscreen_target(s, w, h, fmt, err, err_cap)) return ZR_D3D12_RESOURCE;
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_surface_gate(zr_d3d12_surface *s, int32_t armed) {
    if (!s) return ZR_D3D12_INVALID;
    if (armed && s->gate_armed) return ZR_D3D12_INVALID;
    s->gate_armed = (armed != 0);
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_surface_wait_idle(zr_d3d12_surface *s, uint32_t timeout_ms) {
    if (!s) return ZR_D3D12_INVALID;
    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        if (!wait_slot_ready(s, i, timeout_ms)) return ZR_D3D12_BUSY;
    }
    return ZR_D3D12_OK;
}

void zr_d3d12_surface_target_bytes(zr_d3d12_surface *s, zr_d3d12_target_bytes *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s) return;
    uint64_t bpp = s->wide ? 8ull : 4ull;
    uint64_t tbpp = (s->target_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8ull : 4ull;
    out->targets = s->target ? ((uint64_t)s->w * (uint64_t)s->h * tbpp) : 0;
    out->drawables = s->swapchain ? ((uint64_t)s->sc_w * (uint64_t)s->sc_h * bpp * ZR_D3D12_FRAMES) : 0;
    uint64_t inst = 0;
    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        inst += (uint64_t)s->slots[i].inst_cap * (uint64_t)s->ctx->stride;
    }
    out->instances = inst;
}

void zr_d3d12_get_stats(zr_d3d12_surface *s, zr_d3d12_stats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!s) return;
    EnterCriticalSection(&s->stats_lock);
    out->committed = s->committed;
    out->completed = s->completed;
    out->presented = s->presented;
    out->gpu_errors = s->gpu_errors;
    out->first_present_ns = s->first_present_ns;
    out->last_gpu_ns = s->last_gpu_ns;
    out->last_present_ns = s->last_present_ns;
    LeaveCriticalSection(&s->stats_lock);
}

void zr_d3d12_slot_state(zr_d3d12_surface *s, uint32_t *next_slot, uint32_t *last_slot) {
    if (!s) return;
    if (next_slot) *next_slot = s->next_slot;
    if (last_slot) *last_slot = s->last_slot;
}

void zr_d3d12_reset_stats(zr_d3d12_surface *s, uint64_t epoch_ns) {
    if (!s) return;
    EnterCriticalSection(&s->stats_lock);
    s->committed = 0;
    s->completed = 0;
    s->presented = 0;
    s->first_present_ns = 0;
    s->last_gpu_ns = 0;
    s->last_present_ns = 0;
    s->present_timing_raw = 0;
    s->gpu_count = 0;
    s->epoch_ns = epoch_ns;
    memset(s->presented_ring, 0, sizeof(s->presented_ring));
    memset(s->metric_ring, 0, sizeof(s->metric_ring));
    memset(s->gpu_ring, 0, sizeof(s->gpu_ring));
    LeaveCriticalSection(&s->stats_lock);
}

uint64_t zr_d3d12_presented_at(zr_d3d12_surface *s, uint32_t index) {
    if (!s || index >= ZR_D3D12_PRESENT_RING) return 0;
    EnterCriticalSection(&s->stats_lock);
    uint64_t v = s->presented_ring[index];
    LeaveCriticalSection(&s->stats_lock);
    return v;
}

int32_t zr_d3d12_presented_entry(zr_d3d12_surface *s, uint32_t pidx, uint32_t *out_seq, uint64_t *out_ts, uint32_t *out_timing) {
    if (!s) return 0;
    EnterCriticalSection(&s->stats_lock);
    if (pidx >= s->presented || s->presented - pidx > ZR_D3D12_METRIC_RING) {
        LeaveCriticalSection(&s->stats_lock);
        return 0;
    }
    ZrPresentEntry e = s->metric_ring[pidx % ZR_D3D12_METRIC_RING];
    LeaveCriticalSection(&s->stats_lock);
    if (out_seq) *out_seq = e.seq;
    if (out_ts) *out_ts = e.ts;
    if (out_timing) *out_timing = e.timing;
    return 1;
}

int32_t zr_d3d12_gpu_entry(zr_d3d12_surface *s, uint32_t gidx, uint32_t *out_seq, uint64_t *out_ts, uint64_t *out_gpu_ns) {
    if (!s) return 0;
    EnterCriticalSection(&s->stats_lock);
    if (gidx >= s->gpu_count || s->gpu_count - gidx > ZR_D3D12_METRIC_RING) {
        LeaveCriticalSection(&s->stats_lock);
        return 0;
    }
    ZrGpuEntry e = s->gpu_ring[gidx % ZR_D3D12_METRIC_RING];
    LeaveCriticalSection(&s->stats_lock);
    if (out_seq) *out_seq = e.seq;
    if (out_ts) *out_ts = e.ts;
    if (out_gpu_ns) *out_gpu_ns = e.gpu_ns;
    return 1;
}

uint32_t zr_d3d12_gpu_count(zr_d3d12_surface *s) {
    if (!s) return 0;
    EnterCriticalSection(&s->stats_lock);
    uint32_t c = s->gpu_count;
    LeaveCriticalSection(&s->stats_lock);
    return c;
}

void zr_d3d12_surface_note_presented(zr_d3d12_surface *s, uint32_t seq, uint64_t ts, uint32_t timing) {
    if (!s) return;
    EnterCriticalSection(&s->stats_lock);
    if (ts > 0) {
        uint32_t idx = s->presented++;
        if (idx < ZR_D3D12_PRESENT_RING) s->presented_ring[idx] = ts;
        if (s->first_present_ns == 0) {
            s->first_present_ns = (ts >= s->epoch_ns) ? (ts - s->epoch_ns) : 0;
        }
        s->last_present_ns = ts;
        s->present_timing_raw = timing + 1u;
        ZrPresentEntry *e = &s->metric_ring[idx % ZR_D3D12_METRIC_RING];
        e->seq = seq;
        e->ts = ts;
        e->timing = timing;
    }
    LeaveCriticalSection(&s->stats_lock);
}

uint32_t zr_d3d12_surface_present_timing(zr_d3d12_surface *s) {
    if (!s) return 0;
    EnterCriticalSection(&s->stats_lock);
    uint32_t t = s->present_timing_raw;
    LeaveCriticalSection(&s->stats_lock);
    return t;
}

int32_t zr_d3d12_surface_wide(zr_d3d12_surface *s, int32_t on) {
    if (!s) return 0;
    bool want = (on != 0);
    if (s->wide != want) {
        s->wide = want;
        s->shown_state++;
    }
    return s->wide ? 1 : 0;
}

void zr_d3d12_surface_transparent(zr_d3d12_surface *s, int32_t on) {
    if (!s) return;
    bool want = (on != 0);
    if (s->transparent != want) {
        s->transparent = want;
        s->shown_state++;
    }
}

void zr_d3d12_surface_reset(zr_d3d12_surface *s) {
    if (!s) return;
    s->shown_state++;
    zr_d3d12_scratch_release_surface(s, false);
}

// ---- HWND Swapchain & DirectComposition bind / unbind ----

static bool create_swapchain(zr_d3d12_surface *s, uint32_t w, uint32_t h, DXGI_FORMAT fmt, bool transparent, char *err, size_t err_cap) {
    zr_d3d12 *ctx = s->ctx;
    DXGI_SWAP_CHAIN_DESC1 sd;
    memset(&sd, 0, sizeof(sd));
    sd.Width = w;
    sd.Height = h;
    sd.Format = fmt;
    sd.Stereo = FALSE;
    sd.SampleDesc.Count = 1;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.BufferCount = ZR_D3D12_FRAMES;
    sd.Scaling = DXGI_SCALING_STRETCH;
    sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    sd.AlphaMode = transparent ? DXGI_ALPHA_MODE_PREMULTIPLIED : DXGI_ALPHA_MODE_IGNORE;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
    if (!transparent && ctx->allow_tearing) {
        sd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    }

    IDXGISwapChain1 *sc1 = NULL;
    HRESULT hr = S_OK;
    if (transparent) {
        if (!zr_d3d12_ensure_dcomp(ctx)) {
            // Fall back to non-composition HWND swapchain if dcomp.dll is unavailable.
            transparent = false;
            sd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            if (ctx->allow_tearing) sd.Flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        }
    }
    if (transparent) {
        hr = IDXGIFactory2_CreateSwapChainForComposition((IDXGIFactory2 *)ctx->factory, (IUnknown *)ctx->queue, &sd, NULL, &sc1);
    } else {
        hr = IDXGIFactory2_CreateSwapChainForHwnd((IDXGIFactory2 *)ctx->factory, (IUnknown *)ctx->queue, s->hwnd, &sd, NULL, NULL, &sc1);
    }
    if (FAILED(hr) || !sc1) {
        zr_d3d12_set_err_hr(err, err_cap, transparent ? "CreateSwapChainForComposition failed" : "CreateSwapChainForHwnd failed", hr);
        return false;
    }
    IDXGISwapChain3 *sc3 = NULL;
    hr = IUnknown_QueryInterface((IUnknown *)sc1, &IID_IDXGISwapChain3, (void **)&sc3);
    ZR_RELEASE(sc1);
    if (FAILED(hr) || !sc3) {
        zr_d3d12_set_err_hr(err, err_cap, "QueryInterface(IDXGISwapChain3) failed", hr);
        return false;
    }
    IDXGISwapChain3_SetMaximumFrameLatency(sc3, ZR_D3D12_FRAMES);
    s->waitable_obj = IDXGISwapChain3_GetFrameLatencyWaitableObject(sc3);
    s->swapchain = sc3;
    s->sc_w = w;
    s->sc_h = h;
    s->sc_fmt = fmt;
    s->sc_transparent = transparent;

    if (!acquire_swapchain_rtvs(s, fmt)) {
        zr_d3d12_set_err(err, err_cap, "failed creating swapchain RTVs");
        if (s->waitable_obj) { CloseHandle(s->waitable_obj); s->waitable_obj = NULL; }
        ZR_RELEASE(s->swapchain);
        return false;
    }

    if (transparent) {
        ZrDCompTarget *target = NULL;
        ZrDCompVisual *visual = NULL;
        hr = ctx->dcomp->lpVtbl->CreateTargetForHwnd(ctx->dcomp, s->hwnd, TRUE, &target);
        if (SUCCEEDED(hr) && target) {
            hr = ctx->dcomp->lpVtbl->CreateVisual(ctx->dcomp, &visual);
        }
        if (SUCCEEDED(hr) && visual) {
            hr = visual->lpVtbl->SetContent(visual, (IUnknown *)sc3);
        }
        if (SUCCEEDED(hr) && target && visual) {
            hr = target->lpVtbl->SetRoot(target, visual);
        }
        if (SUCCEEDED(hr)) {
            hr = ctx->dcomp->lpVtbl->Commit(ctx->dcomp);
        }
        if (FAILED(hr)) {
            if (visual) visual->lpVtbl->Release(visual);
            if (target) target->lpVtbl->Release(target);
            release_swapchain_bufs(s);
            if (s->waitable_obj) { CloseHandle(s->waitable_obj); s->waitable_obj = NULL; }
            ZR_RELEASE(s->swapchain);
            zr_d3d12_set_err_hr(err, err_cap, "DirectComposition bind failed", hr);
            return false;
        }
        s->dcomp_target = target;
        s->dcomp_visual = visual;
    }
    return true;
}

int32_t zr_d3d12_surface_bind(zr_d3d12_surface *s, uint64_t hwnd_val, int32_t transparent,
                              zr_d3d12_commit_hook pre_commit, void *user) {
    if (!s || hwnd_val == 0) return ZR_D3D12_INVALID;
    if (s->hwnd) return ZR_D3D12_INVALID;
    HWND hwnd = (HWND)(uintptr_t)hwnd_val;
    RECT rc = { 0, 0, 1, 1 };
    GetClientRect(hwnd, &rc);
    uint32_t w = (rc.right > rc.left) ? (uint32_t)(rc.right - rc.left) : 1u;
    uint32_t h = (rc.bottom > rc.top) ? (uint32_t)(rc.bottom - rc.top) : 1u;
    s->hwnd = hwnd;
    s->transparent = (transparent != 0);
    s->pre_commit = pre_commit;
    s->pre_commit_user = user;
    DXGI_FORMAT fmt = s->wide ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    char err[256] = {0};
    if (!create_swapchain(s, w, h, fmt, s->transparent, err, sizeof(err))) {
        s->hwnd = NULL;
        s->pre_commit = NULL;
        s->pre_commit_user = NULL;
        return ZR_D3D12_RESOURCE;
    }
    s->shown_state++;
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_surface_unbind(zr_d3d12_surface *s) {
    if (!s) return 0;
    s->gate_armed = false;
    int32_t rc = zr_d3d12_surface_wait_idle(s, 2000u);
    if (s->dcomp_visual) {
        s->dcomp_visual->lpVtbl->SetContent(s->dcomp_visual, NULL);
        s->dcomp_visual->lpVtbl->Release(s->dcomp_visual);
        s->dcomp_visual = NULL;
    }
    if (s->dcomp_target) {
        s->dcomp_target->lpVtbl->SetRoot(s->dcomp_target, NULL);
        s->dcomp_target->lpVtbl->Release(s->dcomp_target);
        s->dcomp_target = NULL;
    }
    if (s->ctx && s->ctx->dcomp) {
        s->ctx->dcomp->lpVtbl->Commit(s->ctx->dcomp);
    }
    release_swapchain_bufs(s);
    if (s->waitable_obj) {
        CloseHandle(s->waitable_obj);
        s->waitable_obj = NULL;
    }
    ZR_RELEASE(s->swapchain);
    s->hwnd = NULL;
    s->pre_commit = NULL;
    s->pre_commit_user = NULL;
    s->sc_w = s->sc_h = 0;
    return (rc == ZR_D3D12_OK) ? 0 : -1;
}

void zr_d3d12_surface_effects(zr_d3d12_surface *s, const zr_d3d12_effect *effects, uint32_t count, uint32_t pad,
                              const zr_d3d12_step *steps, uint32_t nsteps, uint32_t refusal,
                              const zr_d3d12_shade *shades, uint32_t nshades) {
    if (!s) return;
    s->effect_count = count;
    s->effect_pad = pad;
    if (count > 0 && count <= ZR_D3D12_MAX_EFFECTS && effects) {
        memcpy(s->effects, effects, (size_t)count * sizeof(*effects));
    } else if (count > ZR_D3D12_MAX_EFFECTS) {
        s->effect_count = ZR_D3D12_MAX_EFFECTS + 1u;
    }
    s->steps = steps;
    s->nsteps = nsteps;
    s->plan_refusal = refusal;
    s->shades = shades;
    s->nshades = nshades;
}

// ---- Drawing helpers ----

static D3D12_GPU_DESCRIPTOR_HANDLE prepare_frame_atlas_table(zr_d3d12 *ctx, uint32_t desc_seg,
                                                             uint64_t gen, const uint32_t srv_slots[2]) {
    // Caller holds gpu_desc_seg_lock[desc_seg] and waited for gpu_desc_fence[desc_seg].
    // gen and srv_slots were snapshotted under atlas_lock alongside zr_d3d12_record_atlas_uploads.
    UINT base = ZR_D3D12_GPU_STATIC_ATLAS_BASE + desc_seg * 2u;
    if (ctx->gpu_atlas_gen[desc_seg] != gen) {
        D3D12_CPU_DESCRIPTOR_HANDLE c0 = { ctx->gpu_desc_cpu.ptr + (SIZE_T)base * (SIZE_T)ctx->gpu_desc_inc };
        D3D12_CPU_DESCRIPTOR_HANDLE c1 = { ctx->gpu_desc_cpu.ptr + (SIZE_T)(base + 1u) * (SIZE_T)ctx->gpu_desc_inc };
        ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, c0, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, srv_slots[0]),
                                           D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, c1, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, srv_slots[1]),
                                           D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        ctx->gpu_atlas_gen[desc_seg] = gen;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE g = { ctx->gpu_desc_gpu.ptr + (UINT64)base * (UINT64)ctx->gpu_desc_inc };
    return g;
}

static bool bind_image_levels_table(zr_d3d12 *ctx, uint32_t desc_seg, ID3D12GraphicsCommandList *cmd,
                                    const ZrPicSnap *pic, uint32_t single_srv_slot) {
    D3D12_CPU_DESCRIPTOR_HANDLE dst_c;
    D3D12_GPU_DESCRIPTOR_HANDLE dst_g;
    if (!zr_d3d12_gpu_ring_alloc_seg(ctx, desc_seg, ZR_D3D12_MAX_LEVELS, &dst_c, &dst_g)) return false;
    for (uint32_t k = 0; k < ZR_D3D12_MAX_LEVELS; k++) {
        uint32_t src_slot = ctx->empty_srv_slot;
        if (pic && pic->valid && pic->valid_levels > 0) {
            uint32_t lv = (k < pic->valid_levels) ? k : (pic->valid_levels - 1u);
            if (pic->srv_slots[lv] != UINT32_MAX) src_slot = pic->srv_slots[lv];
        } else if (single_srv_slot != UINT32_MAX) {
            src_slot = single_srv_slot;
        }
        D3D12_CPU_DESCRIPTOR_HANDLE dc = { dst_c.ptr + (SIZE_T)k * (SIZE_T)ctx->gpu_desc_inc };
        ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, dc, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, src_slot),
                                           D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    }
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(cmd, 3, dst_g);
    return true;
}

static void draw_batches(zr_d3d12_surface *s, ID3D12GraphicsCommandList *cmd, uint32_t slot,
                         D3D12_GPU_DESCRIPTOR_HANDLE atlas_table,
                         uint32_t tw, uint32_t th, int32_t ox, int32_t oy, DXGI_FORMAT fmt,
                         uint32_t inst_count,
                         const zr_d3d12_batch *batches, uint32_t first, uint32_t end,
                         const ZrPicSnap *pics, const uint32_t *pub_srvs, uint32_t npics) {
    zr_d3d12 *ctx = s->ctx;
    D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)tw, (float)th, 0.0f, 1.0f };
    ID3D12GraphicsCommandList_RSSetViewports(cmd, 1, &vp);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(cmd, ctx->rs_main);
    float push[4] = { (float)tw, (float)th, (float)ox, (float)oy };
    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(cmd, 0, 4, push, 0);
    if (s->slots[slot].inst_buf) {
        D3D12_GPU_VIRTUAL_ADDRESS va = ID3D12Resource_GetGPUVirtualAddress(s->slots[slot].inst_buf);
        ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(cmd, 1, va);
    }
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(cmd, 2, atlas_table);
    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(cmd, 3, ctx->gpu_empty_images_table);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(cmd, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

    ID3D12PipelineState *bound_pso = NULL;
    bool has_pclass = false;
    uint32_t last_pclass = 0;
    uint32_t bound_img = 0;
    for (uint32_t b = first; b < end; b++) {
        const zr_d3d12_batch *x = &batches[b];
        if (x->count == 0) continue;
        // Bounds-check instance slice to prevent GPU structured buffer OOB reads.
        if (x->first > inst_count || x->count > inst_count - x->first) continue;
        int64_t x0 = (int64_t)x->x - ox; if (x0 < 0) x0 = 0;
        int64_t y0 = (int64_t)x->y - oy; if (y0 < 0) y0 = 0;
        int64_t x1 = (int64_t)x->x + x->w - ox; if (x1 > (int64_t)tw) x1 = (int64_t)tw;
        int64_t y1 = (int64_t)x->y + x->h - oy; if (y1 > (int64_t)th) y1 = (int64_t)th;
        if (x1 <= x0 || y1 <= y0) continue;

        if (x->image != 0 && x->image != bound_img) {
            uint32_t pi = x->image - 1u;
            if (pi >= npics) continue;
            if (pics && pics[pi].valid) {
                if (!bind_image_levels_table(ctx, slot, cmd, &pics[pi], UINT32_MAX)) return;
            } else if (pub_srvs && pub_srvs[pi] != UINT32_MAX) {
                if (!bind_image_levels_table(ctx, slot, cmd, NULL, pub_srvs[pi])) return;
            } else {
                continue;
            }
            bound_img = x->image;
        }
        if (!has_pclass || x->pclass != last_pclass) {
            ID3D12PipelineState *pso = zr_d3d12_pipeline_for(ctx, x->pclass, fmt, s->plain);
            if (!pso) continue;
            last_pclass = x->pclass;
            has_pclass = true;
            if (pso != bound_pso) {
                ID3D12GraphicsCommandList_SetPipelineState(cmd, pso);
                bound_pso = pso;
            }
        }
        D3D12_RECT sr = { (LONG)x0, (LONG)y0, (LONG)x1, (LONG)y1 };
        ID3D12GraphicsCommandList_RSSetScissorRects(cmd, 1, &sr);
        ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(cmd, 0, 1, &x->first, 4);  // SV_InstanceID starts at 0 in every draw
        ID3D12GraphicsCommandList_DrawInstanced(cmd, 4, x->count, 0, 0);
    }
}

static bool execute_fx6a(zr_d3d12_surface *s, ID3D12GraphicsCommandList *cmd, uint32_t slot,
                         D3D12_GPU_DESCRIPTOR_HANDLE atlas_table,
                         ID3D12Resource *dst_res, uint32_t dst_rtv, D3D12_RESOURCE_STATES *dst_state,
                         uint32_t tw, uint32_t th, DXGI_FORMAT fmt, uint32_t inst_count,
                         const zr_d3d12_batch *batches, const float clear[4],
                         const ZrPicSnap *pics, uint32_t *pub_srvs, uint32_t npics) {
    zr_d3d12 *ctx = s->ctx;
    if (s->plan_refusal != ZR_D3D12_PLAN_NONE || s->effect_count > ZR_D3D12_MAX_EFFECTS || s->nshades > ZR_D3D12_MAX_SHADES) {
        return false;
    }
    uint64_t cb_off = 0;
    for (uint32_t i = 0; i < s->nsteps; i++) {
        const zr_d3d12_step *st = &s->steps[i];
        switch (st->kind) {
            case ZR_D3D12_STEP_NEED: {
                if (st->target >= ZR_D3D12_INDICES) return false;
                // The plan gives the canvas (index 0) no size: it is that of the target.
                uint32_t w = (st->target == 0) ? tw : st->w;
                uint32_t h = (st->target == 0) ? th : st->h;
                if (!zr_d3d12_scratch_ensure(s, slot, st->target, w, h, fmt)) return false;
                break;
            }
            case ZR_D3D12_STEP_DRAW: {
                if (st->target >= ZR_D3D12_INDICES) return false;
                ZrScratchTex *tgt = &s->slots[slot].scratch[st->target];
                if (!tgt->res) return false;
                zr_d3d12_barrier(cmd, tgt->res, &tgt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                D3D12_CPU_DESCRIPTOR_HANDLE rtv = zr_d3d12_desc_cpu(&ctx->rtv_pool, tgt->rtv_slot);
                ID3D12GraphicsCommandList_OMSetRenderTargets(cmd, 1, &rtv, FALSE, NULL);
                if (st->flag & 1u) {
                    const float z[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                    ID3D12GraphicsCommandList_ClearRenderTargetView(cmd, rtv, (st->target == 0) ? clear : z, 0, NULL);
                }
                draw_batches(s, cmd, slot, atlas_table, tgt->w, tgt->h, st->args.x, st->args.y, fmt, inst_count,
                             batches, st->first, st->end, pics, pub_srvs, npics);
                break;
            }
            case ZR_D3D12_STEP_KERNEL: {
                if (st->source >= ZR_D3D12_INDICES || st->target >= ZR_D3D12_INDICES || st->source == st->target) return false;
                ZrScratchTex *src = &s->slots[slot].scratch[st->source];
                ZrScratchTex *tgt = &s->slots[slot].scratch[st->target];
                if (!src->res || !tgt->res) return false;
                zr_d3d12_barrier(cmd, src->res, &src->state, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
                zr_d3d12_barrier(cmd, tgt->res, &tgt->state, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
                D3D12_CPU_DESCRIPTOR_HANDLE cs_c, cu_c;
                D3D12_GPU_DESCRIPTOR_HANDLE cs_g, cu_g;
                if (!zr_d3d12_gpu_ring_alloc_seg(ctx, slot, 1, &cs_c, &cs_g) ||
                    !zr_d3d12_gpu_ring_alloc_seg(ctx, slot, 1, &cu_c, &cu_g)) return false;
                ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, cs_c, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, src->srv_slot),
                                                   D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, cu_c, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, tgt->uav_slot),
                                                   D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                ID3D12PipelineState *pso = (st->op == ZR_D3D12_PASS_DOWN) ? ctx->pso_fx6a_down : ctx->pso_fx6a_gaussian;
                ID3D12GraphicsCommandList_SetComputeRootSignature(cmd, ctx->rs_compute);
                ID3D12GraphicsCommandList_SetPipelineState(cmd, pso);
                ID3D12GraphicsCommandList_SetComputeRoot32BitConstants(cmd, 0, 10, &st->args, 0);
                ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(cmd, 1, cs_g);
                ID3D12GraphicsCommandList_SetComputeRootDescriptorTable(cmd, 2, cu_g);
                ID3D12GraphicsCommandList_Dispatch(cmd, (st->w + 7u) / 8u, (st->h + 7u) / 8u, 1);
                {
                    D3D12_RESOURCE_BARRIER ub;
                    memset(&ub, 0, sizeof(ub));
                    ub.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
                    ub.UAV.pResource = tgt->res;
                    ID3D12GraphicsCommandList_ResourceBarrier(cmd, 1, &ub);
                }
                break;
            }
            case ZR_D3D12_STEP_PUBLISH: {
                if (st->target >= ZR_D3D12_INDICES || st->image == 0 || st->image > npics) return false;
                ZrScratchTex *src = &s->slots[slot].scratch[st->target];
                if (!src->res) return false;
                zr_d3d12_barrier(cmd, src->res, &src->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                pub_srvs[st->image - 1u] = src->srv_slot;
                break;
            }
            case ZR_D3D12_STEP_SHADE: {
                if (st->first >= s->nshades || st->target >= ZR_D3D12_INDICES || st->source >= ZR_D3D12_INDICES) return false;
                const zr_d3d12_shade *sh = &s->shades[st->first];
                ZrScratchTex *tgt = &s->slots[slot].scratch[st->target];
                ZrScratchTex *src = &s->slots[slot].scratch[st->source];
                if (!tgt->res || !src->res) return false;
                bool direct = (st->source == st->target);
                if (!direct) zr_d3d12_barrier(cmd, src->res, &src->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                zr_d3d12_barrier(cmd, tgt->res, &tgt->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                D3D12_CPU_DESCRIPTOR_HANDLE rtv = zr_d3d12_desc_cpu(&ctx->rtv_pool, tgt->rtv_slot);
                ID3D12GraphicsCommandList_OMSetRenderTargets(cmd, 1, &rtv, FALSE, NULL);
                if (!direct) {
                    const float z[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                    ID3D12GraphicsCommandList_ClearRenderTargetView(cmd, rtv, z, 0, NULL);
                }
                if (sh->pipeline != 0) {
                    ZrEffectPipe *ep = (ZrEffectPipe *)(uintptr_t)sh->pipeline;
                    ID3D12PipelineState *ep_pso = zr_d3d12_effect_pso_for(ctx, ep, fmt);
                    if (!ep_pso) return false;
                    float scale = (sh->scale > 0.0f) ? sh->scale : 1.0f;
                    float frame[2] = { (float)tgt->w / scale, (float)tgt->h / scale };
                    float size[2] = { direct ? (float)st->w / scale : frame[0], direct ? (float)st->h / scale : frame[1] };
                    float push[8] = {
                        frame[0], frame[1],
                        direct ? (float)st->args.x / scale : 0.0f, direct ? (float)st->args.y / scale : 0.0f,
                        size[0], size[1], sh->local[0], sh->local[1]
                    };
                    float builtins[12] = {
                        sh->box[0], sh->box[1], scale, sh->time,
                        (float)st->args.x, (float)st->args.y, (float)src->w, (float)src->h,
                        sh->local[0], sh->local[1], size[0], size[1]
                    };
                    D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)tgt->w, (float)tgt->h, 0.0f, 1.0f };
                    D3D12_RECT sr = { 0, 0, (LONG)tgt->w, (LONG)tgt->h };
                    ID3D12GraphicsCommandList_RSSetViewports(cmd, 1, &vp);
                    ID3D12GraphicsCommandList_RSSetScissorRects(cmd, 1, &sr);
                    ID3D12GraphicsCommandList_SetGraphicsRootSignature(cmd, ctx->rs_effect);
                    ID3D12GraphicsCommandList_SetPipelineState(cmd, ep_pso);
                    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(cmd, 0, 8, push, 0);
                    ID3D12GraphicsCommandList_SetGraphicsRoot32BitConstants(cmd, 1, 12, builtins, 0);

                    if (sh->words > 0 && sh->block != 0) {
                        if (!s->slots[slot].fx_cb_mapped && !init_effect_cb(s, slot)) return false;
                        UINT64 sz = (UINT64)sh->words * 4ull;
                        UINT64 aligned = align256(sz);
                        if (cb_off + aligned <= ZR_D3D12_EFFECT_BLOCK_RING_BYTES) {
                            memcpy((uint8_t *)s->slots[slot].fx_cb_mapped + cb_off, (const void *)(uintptr_t)sh->block, (size_t)sz);
                            D3D12_GPU_VIRTUAL_ADDRESS va = ID3D12Resource_GetGPUVirtualAddress(s->slots[slot].fx_cb_buf) + cb_off;
                            ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(cmd, 2, va);
                            cb_off += aligned;
                        }
                    }

                    uint32_t srv_slots[6];
                    for (int k = 0; k < 6; k++) srv_slots[k] = ctx->empty_srv_slot;
                    if (!direct) srv_slots[0] = src->srv_slot;
                    if (st->end && st->end < ZR_D3D12_INDICES && s->slots[slot].scratch[st->end].res) {
                        zr_d3d12_barrier(cmd, s->slots[slot].scratch[st->end].res, &s->slots[slot].scratch[st->end].state,
                                         D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                        srv_slots[1] = s->slots[slot].scratch[st->end].srv_slot;
                    }
                    if (st->image && st->image < ZR_D3D12_INDICES && s->slots[slot].scratch[st->image].res) {
                        zr_d3d12_barrier(cmd, s->slots[slot].scratch[st->image].res, &s->slots[slot].scratch[st->image].state,
                                         D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                        uint32_t bslot = (st->flag & ZR_D3D12_SHADE_CONTENT_BLUR) ? 3u : 2u;
                        srv_slots[bslot] = s->slots[slot].scratch[st->image].srv_slot;
                    }
                    for (int j = 0; j < 2; j++) {
                        if (sh->images[j] && sh->images[j] <= npics) {
                            uint32_t pi = sh->images[j] - 1u;
                            if (pics && pics[pi].valid && pics[pi].srv_slots[0] != UINT32_MAX) srv_slots[4 + j] = pics[pi].srv_slots[0];
                            else if (pub_srvs[pi] != UINT32_MAX) srv_slots[4 + j] = pub_srvs[pi];
                        }
                    }
                    D3D12_CPU_DESCRIPTOR_HANDLE dc;
                    D3D12_GPU_DESCRIPTOR_HANDLE dg;
                    if (!zr_d3d12_gpu_ring_alloc_seg(ctx, slot, 6, &dc, &dg)) return false;
                    for (int k = 0; k < 6; k++) {
                        D3D12_CPU_DESCRIPTOR_HANDLE d = { dc.ptr + (SIZE_T)k * (SIZE_T)ctx->gpu_desc_inc };
                        ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, d, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, srv_slots[k]),
                                                           D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                    }
                    ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(cmd, 3, dg);
                    ID3D12GraphicsCommandList_IASetPrimitiveTopology(cmd, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                    ID3D12GraphicsCommandList_DrawInstanced(cmd, 4, 1, 0, 0);
                }
                break;
            }
            case ZR_D3D12_STEP_PRESENT: {
                ZrScratchTex *canvas = &s->slots[slot].scratch[0];
                if (!canvas->res) return false;
                ID3D12PipelineState *copy_pso = zr_d3d12_ensure_copy_pso(ctx, fmt);
                if (!copy_pso) return false;
                zr_d3d12_barrier(cmd, canvas->res, &canvas->state, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
                zr_d3d12_barrier(cmd, dst_res, dst_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                D3D12_CPU_DESCRIPTOR_HANDLE rtv = zr_d3d12_desc_cpu(&ctx->rtv_pool, dst_rtv);
                ID3D12GraphicsCommandList_OMSetRenderTargets(cmd, 1, &rtv, FALSE, NULL);
                D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)tw, (float)th, 0.0f, 1.0f };
                D3D12_RECT sr = { 0, 0, (LONG)tw, (LONG)th };
                ID3D12GraphicsCommandList_RSSetViewports(cmd, 1, &vp);
                ID3D12GraphicsCommandList_RSSetScissorRects(cmd, 1, &sr);
                ID3D12GraphicsCommandList_SetGraphicsRootSignature(cmd, ctx->rs_copy);
                ID3D12GraphicsCommandList_SetPipelineState(cmd, copy_pso);
                D3D12_CPU_DESCRIPTOR_HANDLE dc;
                D3D12_GPU_DESCRIPTOR_HANDLE dg;
                if (!zr_d3d12_gpu_ring_alloc_seg(ctx, slot, 1, &dc, &dg)) return false;
                ID3D12Device_CopyDescriptorsSimple(ctx->device, 1, dc, zr_d3d12_desc_cpu(&ctx->cpu_srv_pool, canvas->srv_slot),
                                                   D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
                ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(cmd, 0, dg);
                ID3D12GraphicsCommandList_IASetPrimitiveTopology(cmd, D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
                ID3D12GraphicsCommandList_DrawInstanced(cmd, 4, 1, 0, 0);
                break;
            }
            default:
                return false;
        }
    }
    return true;
}

static float f16_to_f32(uint16_t h) {
    uint32_t sign = (uint32_t)(h & 0x8000u) << 16;
    uint32_t exp = (uint32_t)(h >> 10) & 0x1Fu;
    uint32_t mant = (uint32_t)(h & 0x03FFu);
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) bits = sign;
        else {
            exp = 1;
            while ((mant & 0x0400u) == 0) { mant <<= 1; exp--; }
            mant &= 0x03FFu;
            bits = sign | ((exp + 112u) << 23) | (mant << 13);
        }
    } else if (exp == 31) {
        bits = sign | 0x7F800000u | (mant << 13);
    } else {
        bits = sign | ((exp + 112u) << 23) | (mant << 13);
    }
    float f = 0.0f;
    memcpy(&f, &bits, sizeof(f));
    return f;
}

static uint8_t f32_to_u8(float v) {
    if (!(v > 0.0f)) return 0u;
    if (v >= 1.0f) return 255u;
    return (uint8_t)(v * 255.0f + 0.5f);
}

static void convert_rgba16f_to_8(uint8_t *dst, const uint8_t *src, uint32_t w, uint32_t h, UINT pitch,
                                 bool bgra_out, int32_t straight, bool *out_opaque) {
    bool all_opaque = true;
    for (uint32_t y = 0; y < h; y++) {
        const uint16_t *row_s = (const uint16_t *)(src + (size_t)y * (size_t)pitch);
        uint8_t *row_d = dst + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; x++) {
            float r = f16_to_f32(row_s[x * 4u + 0u]);
            float g = f16_to_f32(row_s[x * 4u + 1u]);
            float b = f16_to_f32(row_s[x * 4u + 2u]);
            float a = f16_to_f32(row_s[x * 4u + 3u]);
            if (straight && a > 0.0f && a < 1.0f) {
                r /= a; g /= a; b /= a;
            } else if (straight && !(a > 0.0f)) {
                r = g = b = 0.0f;
            }
            uint8_t ru = f32_to_u8(r), gu = f32_to_u8(g), bu = f32_to_u8(b), au = f32_to_u8(a);
            if (au != 255u) all_opaque = false;
            if (bgra_out) {
                row_d[x * 4u + 0u] = bu; row_d[x * 4u + 1u] = gu; row_d[x * 4u + 2u] = ru; row_d[x * 4u + 3u] = au;
            } else {
                row_d[x * 4u + 0u] = ru; row_d[x * 4u + 1u] = gu; row_d[x * 4u + 2u] = bu; row_d[x * 4u + 3u] = au;
            }
        }
    }
    if (out_opaque) *out_opaque = all_opaque;
}

static void convert_bgra_to_rgba(uint8_t *dst, const uint8_t *src, uint32_t w, uint32_t h, UINT pitch, int32_t straight, bool *out_opaque) {
    bool all_opaque = true;
    for (uint32_t y = 0; y < h; y++) {
        const uint8_t *row_s = src + (size_t)y * (size_t)pitch;
        uint8_t *row_d = dst + (size_t)y * (size_t)w * 4u;
        for (uint32_t x = 0; x < w; x++) {
            uint8_t b = row_s[x * 4u + 0u];
            uint8_t g = row_s[x * 4u + 1u];
            uint8_t r = row_s[x * 4u + 2u];
            uint8_t a = row_s[x * 4u + 3u];
            if (a != 255u) all_opaque = false;
            if (straight && a > 0u && a < 255u) {
                uint32_t half = a / 2u;
                uint32_t nr = ((uint32_t)r * 255u + half) / a;
                uint32_t ng = ((uint32_t)g * 255u + half) / a;
                uint32_t nb = ((uint32_t)b * 255u + half) / a;
                row_d[x * 4u + 0u] = (uint8_t)(nr > 255u ? 255u : nr);
                row_d[x * 4u + 1u] = (uint8_t)(ng > 255u ? 255u : ng);
                row_d[x * 4u + 2u] = (uint8_t)(nb > 255u ? 255u : nb);
                row_d[x * 4u + 3u] = a;
            } else if (straight && a == 0u) {
                row_d[x * 4u + 0u] = 0u;
                row_d[x * 4u + 1u] = 0u;
                row_d[x * 4u + 2u] = 0u;
                row_d[x * 4u + 3u] = 0u;
            } else {
                row_d[x * 4u + 0u] = r;
                row_d[x * 4u + 1u] = g;
                row_d[x * 4u + 2u] = b;
                row_d[x * 4u + 3u] = a;
            }
        }
    }
    if (out_opaque) *out_opaque = all_opaque;
}

static void record_copy_to_readback(ID3D12GraphicsCommandList *cmd, ID3D12Resource *src, D3D12_RESOURCE_STATES *src_state,
                                    ID3D12Resource *rb_buf, uint32_t w, uint32_t h, DXGI_FORMAT fmt, UINT pitch) {
    zr_d3d12_barrier(cmd, src, src_state, D3D12_RESOURCE_STATE_COPY_SOURCE);
    D3D12_TEXTURE_COPY_LOCATION dloc;
    memset(&dloc, 0, sizeof(dloc));
    dloc.pResource = rb_buf;
    dloc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dloc.PlacedFootprint.Offset = 0;
    dloc.PlacedFootprint.Footprint.Format = fmt;
    dloc.PlacedFootprint.Footprint.Width = w;
    dloc.PlacedFootprint.Footprint.Height = h;
    dloc.PlacedFootprint.Footprint.Depth = 1;
    dloc.PlacedFootprint.Footprint.RowPitch = pitch;

    D3D12_TEXTURE_COPY_LOCATION sloc;
    memset(&sloc, 0, sizeof(sloc));
    sloc.pResource = src;
    sloc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    sloc.SubresourceIndex = 0;
    ID3D12GraphicsCommandList_CopyTextureRegion(cmd, &dloc, 0, 0, 0, &sloc, NULL);
}

// Chooses the pipeline of the frame and sees that what it needs is there. A window that has shown something goes on with the turn and asks
// again (ZR_D3D12_BUSY) instead of standing still for a pipeline.
static int32_t frame_pipes(zr_d3d12_surface *s, const zr_d3d12_batch *batches, uint32_t nbatches, uint32_t nimages, bool window, char *err, size_t err_cap) {
    zr_d3d12 *ctx = s->ctx;
    bool general = false, replace = false;
    s->plain = !atomic_load_explicit(&ctx->pipes_sync, memory_order_acquire);
    for (uint32_t b = 0; b < nbatches; b++) {
        const zr_d3d12_batch *x = &batches[b];
        if (x->count == 0) continue;
        if (x->pclass & ZR_D3D12_CLASS_REPLACE) { replace = true; continue; }
        if ((x->pclass & ZR_D3D12_SPEC_FLAG) && (x->pclass & 255u) == ZR_D3D12_CLASS_OPAQUE) continue;
        general = true;
        if (!(x->pclass & ZR_D3D12_SPEC_FLAG) || !(x->pclass & ZR_D3D12_CLASS_PLAIN) || x->image != 0) s->plain = false;
    }
    if (s->plain) general = false;
    const bool effects = nimages > 0 || s->effect_count > 0 || s->nsteps > 0 || s->nshades > 0;
    const bool wait = !window || !ctx->drew;
    if ((general && !zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_GENERAL, wait)) || (replace && !zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_REPLACE, wait)) ||
        (effects && !zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_EFFECTS, wait))) return ZR_D3D12_BUSY;
    if ((general && !ctx->pso_general) || (replace && !ctx->pso_replace) ||
        (effects && !(ctx->pso_halve && ctx->pso_fx6a_down && ctx->pso_fx6a_gaussian && ctx->pso_fx6a_copy))) {
        zr_d3d12_set_err(err, err_cap, "the driver did not make a pipeline of the frame");
        return ZR_D3D12_COMPILE;
    }
    return ZR_D3D12_OK;
}

static int32_t encode_and_submit(zr_d3d12_surface *s, uint32_t slot,
                                 ID3D12Resource *dst_res, uint32_t dst_rtv, D3D12_RESOURCE_STATES *dst_state,
                                 uint32_t tw, uint32_t th, DXGI_FORMAT fmt,
                                 const void *instances, uint32_t count,
                                 const zr_d3d12_batch *batches, uint32_t nbatches,
                                 const zr_d3d12_image *images, uint32_t nimages,
                                 const float clear_rgba[4], bool is_layer, bool copy_readback,
                                 D3D12_RESOURCE_STATES final_state, bool wait_done,
                                 uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap) {
    zr_d3d12 *ctx = s->ctx;
    uint64_t t0 = zr_d3d12_now_ns();
    if (count > 0 && (!instances || count > ctx->max_instances)) return ZR_D3D12_INVALID;
    if (count > 0 && !ensure_instance_buf(s, slot, count)) {
        zr_d3d12_set_err(err, err_cap, "failed growing instance upload buffer");
        return ZR_D3D12_NO_MEMORY;
    }
    ZrFrameSlot *fs = &s->slots[slot];
    if (count > 0) {
        memcpy(fs->inst_mapped, instances, (size_t)count * (size_t)ctx->stride);
    }

    if (!zr_d3d12_gpu_ring_begin(ctx, slot, wait_done ? 5000u : 50u)) {
        return ZR_D3D12_BUSY;
    }
    UINT64 ring_fv = 0;

    ID3D12CommandAllocator_Reset(fs->alloc);
    ID3D12GraphicsCommandList_Reset(fs->cmd, fs->alloc, NULL);
    ID3D12DescriptorHeap *heaps[1] = { ctx->gpu_desc_heap };
    ID3D12GraphicsCommandList_SetDescriptorHeaps(fs->cmd, 1, heaps);

    if (s->ts_heap) {
        ID3D12GraphicsCommandList_EndQuery(fs->cmd, s->ts_heap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 2u);
    }

    zr_d3d12_pic_frame_begin(ctx);
    ZrPicSnap *pics = NULL;
    uint32_t *pub_srvs = NULL;
    if (nimages > 0) {
        pics = (ZrPicSnap *)calloc(nimages, sizeof(ZrPicSnap));
        pub_srvs = (uint32_t *)malloc(nimages * sizeof(uint32_t));
        if (!pics || !pub_srvs) {
            free(pics); free(pub_srvs);
            zr_d3d12_pic_frame_end(ctx);
            ID3D12GraphicsCommandList_Close(fs->cmd);
            zr_d3d12_gpu_ring_end(ctx, slot, 0);
            return ZR_D3D12_NO_MEMORY;
        }
        for (uint32_t i = 0; i < nimages; i++) pub_srvs[i] = UINT32_MAX;
        uint64_t frame_bytes = 0;
        for (uint32_t i = 0; i < nimages; i++) {
            uint32_t want_lvl = 1;
            for (uint32_t b = 0; b < nbatches; b++) {
                if (batches[b].image == i + 1u && batches[b].levels > want_lvl) want_lvl = batches[b].levels;
            }
            bool deferred = false;
            (void)zr_d3d12_resolve_image(ctx, fs->cmd, slot, &images[i], want_lvl, &frame_bytes, &deferred, &pics[i]);
        }
    }

    ZrAtlasUploadBatch atlas_batch;
    uint64_t atlas_gen = 0;
    uint32_t atlas_srvs[2] = { UINT32_MAX, UINT32_MAX };
    zr_d3d12_record_atlas_uploads(ctx, fs->cmd, &atlas_batch, &atlas_gen, atlas_srvs);
    D3D12_GPU_DESCRIPTOR_HANDLE atlas_table = prepare_frame_atlas_table(ctx, slot, atlas_gen, atlas_srvs);

    bool use_fx6a = (s->effect_count > 0 || s->nsteps > 0 || s->nshades > 0);
    if (use_fx6a) {
        s->fx6a_idle = 0;
        fs->had_fx6a = true;
        InterlockedOr(&s->fx6a_busy, (1L << slot));
        if (!execute_fx6a(s, fs->cmd, slot, atlas_table, dst_res, dst_rtv, dst_state, tw, th, fmt, count,
                          batches, clear_rgba, pics, pub_srvs, nimages)) {
            free(pics); free(pub_srvs);
            zr_d3d12_abort_atlas_uploads(ctx, &atlas_batch);
            zr_d3d12_pic_frame_end(ctx);
            ID3D12GraphicsCommandList_Close(fs->cmd);
            InterlockedAnd(&s->fx6a_busy, ~(1L << slot));
            zr_d3d12_gpu_ring_end(ctx, slot, 0);
            zr_d3d12_set_err(err, err_cap, "FX6a plan execution failed");
            return ZR_D3D12_FRAME;
        }
    } else {
        fs->had_fx6a = false;
        zr_d3d12_barrier(fs->cmd, dst_res, dst_state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = zr_d3d12_desc_cpu(&ctx->rtv_pool, dst_rtv);
        ID3D12GraphicsCommandList_OMSetRenderTargets(fs->cmd, 1, &rtv, FALSE, NULL);
        ID3D12GraphicsCommandList_ClearRenderTargetView(fs->cmd, rtv, clear_rgba, 0, NULL);
        if (nbatches > 0) {
            draw_batches(s, fs->cmd, slot, atlas_table, tw, th, 0, 0, fmt, count, batches, 0, nbatches, pics, pub_srvs, nimages);
        }
        zr_d3d12_fx6a_idle_frame(s);
    }

    free(pics);
    free(pub_srvs);

    if (copy_readback) {
        UINT bpp = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8u : 4u;
        UINT pitch = align_pitch(tw * bpp);
        UINT64 total = (UINT64)pitch * (UINT64)th;
        if (!ensure_readback_buf(s, total)) {
            zr_d3d12_abort_atlas_uploads(ctx, &atlas_batch);
            zr_d3d12_pic_frame_end(ctx);
            ID3D12GraphicsCommandList_Close(fs->cmd);
            zr_d3d12_gpu_ring_end(ctx, slot, 0);
            zr_d3d12_set_err(err, err_cap, "failed creating readback staging buffer");
            return ZR_D3D12_NO_MEMORY;
        }
        record_copy_to_readback(fs->cmd, dst_res, dst_state, s->readback_buf, tw, th, fmt, pitch);
    }
    zr_d3d12_barrier(fs->cmd, dst_res, dst_state, final_state);

    if (s->ts_heap) {
        ID3D12GraphicsCommandList_EndQuery(fs->cmd, s->ts_heap, D3D12_QUERY_TYPE_TIMESTAMP, slot * 2u + 1u);
        ID3D12GraphicsCommandList_ResolveQueryData(fs->cmd, s->ts_heap, D3D12_QUERY_TYPE_TIMESTAMP,
                                                   slot * 2u, 2, s->ts_readback, (UINT64)(slot * 16u));
    }
    HRESULT hr = ID3D12GraphicsCommandList_Close(fs->cmd);
    if (FAILED(hr)) {
        zr_d3d12_abort_atlas_uploads(ctx, &atlas_batch);
        zr_d3d12_pic_frame_end(ctx);
        zr_d3d12_gpu_ring_end(ctx, slot, 0);
        zr_d3d12_set_err_hr(err, err_cap, "CommandList Close failed", hr);
        return zr_d3d12_hr_status(hr, ctx);
    }

    ID3D12CommandList *lists[1] = { (ID3D12CommandList *)fs->cmd };
    ID3D12CommandQueue_ExecuteCommandLists(ctx->queue, 1, lists);
    UINT64 fv = zr_d3d12_signal_fence(ctx);
    ring_fv = fv;
    zr_d3d12_gpu_ring_end(ctx, slot, ring_fv);
    zr_d3d12_commit_atlas_uploads(ctx, &atlas_batch, fv);
    if (fv == 0) {
        zr_d3d12_pic_frame_end(ctx);
        zr_d3d12_set_err(err, err_cap, "Signal fence failed (device lost?)");
        return ZR_D3D12_FRAME;
    }
    // Stamp deferred retirements with this submission's fence, then evict/collect safely.
    zr_d3d12_retire_stamp(ctx, fv);
    zr_d3d12_pic_frame_end(ctx);
    zr_d3d12_retire_stamp(ctx, fv);
    zr_d3d12_retire_collect(ctx, false);
    fs->fence_value = fv;
    fs->pending = true;
    fs->is_layer = is_layer;
    fs->submit_ns = zr_d3d12_now_ns();
    if (is_layer) {
        EnterCriticalSection(&s->stats_lock);
        fs->cseq = s->committed++;
        LeaveCriticalSection(&s->stats_lock);
    }
    s->last_slot = slot;
    s->next_slot = (slot + 1u) % ZR_D3D12_FRAMES;
    if (encode_ns) *encode_ns = zr_d3d12_now_ns() - t0;

    if (wait_done) {
        if (!wait_slot_ready(s, slot, 5000u)) {
            zr_d3d12_set_err(err, err_cap, "GPU frame wait timed out");
            return ZR_D3D12_FRAME;
        }
        if (gpu_ns) {
            EnterCriticalSection(&s->stats_lock);
            *gpu_ns = s->last_gpu_ns;
            LeaveCriticalSection(&s->stats_lock);
        }
    }
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_render(zr_d3d12_surface *s, const void *instances, uint32_t count,
                        const zr_d3d12_batch *batches, uint32_t nbatches,
                        const zr_d3d12_image *images, uint32_t nimages,
                        const float clear_rgba[4], bool wait_done,
                        uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap) {
    if (!s || !clear_rgba) return ZR_D3D12_INVALID;
    if (!ensure_offscreen_target(s, err, err_cap)) return ZR_D3D12_RESOURCE;
    uint32_t slot = s->next_slot;
    if (!wait_slot_ready(s, slot, wait_done ? 5000u : 0u)) return ZR_D3D12_BUSY;
    int32_t pipes = frame_pipes(s, batches, nbatches, nimages, false, err, err_cap);
    if (pipes != ZR_D3D12_OK) return pipes;
    return encode_and_submit(s, slot, s->target, s->target_rtv, &s->target_state,
                             s->w, s->h, s->target_fmt,
                             instances, count, batches, nbatches, images, nimages,
                             clear_rgba, false, false, D3D12_RESOURCE_STATE_COMMON, wait_done,
                             encode_ns, gpu_ns, err, err_cap);
}

int32_t zr_d3d12_present(zr_d3d12_surface *s, const void *instances, uint32_t count,
                         const zr_d3d12_batch *batches, uint32_t nbatches,
                         const zr_d3d12_image *images, uint32_t nimages,
                         const float clear_rgba[4], uint32_t want_w, uint32_t want_h, uint32_t mode,
                         uint8_t *capture, size_t capture_cap, uint32_t *cw, uint32_t *ch,
                         uint64_t *encode_ns, char *err, size_t err_cap) {
    if (!s || !s->swapchain || !clear_rgba || want_w == 0 || want_h == 0) return ZR_D3D12_INVALID;
    bool want_cap = (mode == ZR_D3D12_PRESENT_CAPTURE);
    if (want_cap && (!capture || capture_cap < (size_t)want_w * (size_t)want_h * 4u)) return ZR_D3D12_INVALID;
    // Before the buffers get another size: they would be shown empty.
    int32_t rc = frame_pipes(s, batches, nbatches, nimages, !want_cap, err, err_cap);
    if (rc != ZR_D3D12_OK) return rc;

    DXGI_FORMAT want_fmt = s->wide ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
    if (s->sc_fmt != want_fmt || s->sc_transparent != s->transparent) {
        zr_d3d12_surface_wait_idle(s, 2000u);
        if (s->dcomp_visual) {
            s->dcomp_visual->lpVtbl->SetContent(s->dcomp_visual, NULL);
            s->dcomp_visual->lpVtbl->Release(s->dcomp_visual);
            s->dcomp_visual = NULL;
        }
        if (s->dcomp_target) {
            s->dcomp_target->lpVtbl->SetRoot(s->dcomp_target, NULL);
            s->dcomp_target->lpVtbl->Release(s->dcomp_target);
            s->dcomp_target = NULL;
        }
        release_swapchain_bufs(s);
        if (s->waitable_obj) { CloseHandle(s->waitable_obj); s->waitable_obj = NULL; }
        ZR_RELEASE(s->swapchain);
        if (!create_swapchain(s, want_w, want_h, want_fmt, s->transparent, err, err_cap)) {
            return ZR_D3D12_RESOURCE;
        }
        s->shown_state++;
    } else if (s->sc_w != want_w || s->sc_h != want_h) {
        zr_d3d12_surface_wait_idle(s, 2000u);
        release_swapchain_bufs(s);
        UINT flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        if (!s->sc_transparent && s->ctx->allow_tearing) flags |= DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
        HRESULT hr = IDXGISwapChain3_ResizeBuffers(s->swapchain, ZR_D3D12_FRAMES, want_w, want_h, s->sc_fmt, flags);
        if (FAILED(hr)) {
            zr_d3d12_set_err_hr(err, err_cap, "SwapChain ResizeBuffers failed", hr);
            return zr_d3d12_hr_status(hr, s->ctx);
        }
        if (!acquire_swapchain_rtvs(s, s->sc_fmt)) {
            zr_d3d12_set_err(err, err_cap, "failed recreating swapchain RTVs after resize");
            return ZR_D3D12_RESOURCE;
        }
        s->sc_w = want_w;
        s->sc_h = want_h;
        s->shown_state++;
    }

    uint32_t slot = s->next_slot;
    uint32_t wait_ms = (mode == ZR_D3D12_PRESENT_ASYNC) ? 0u : (want_cap ? 5000u : 50u);
    if (!wait_slot_ready(s, slot, wait_ms)) return ZR_D3D12_BUSY;

    uint64_t t_acq = zr_d3d12_now_ns();
    if (s->waitable_obj) WaitForSingleObject(s->waitable_obj, wait_ms);
    UINT bb_idx = IDXGISwapChain3_GetCurrentBackBufferIndex(s->swapchain);
    s->last_drawable_ns = zr_d3d12_now_ns() - t_acq;
    if (bb_idx >= ZR_D3D12_FRAMES || !s->sc_bufs[bb_idx]) return ZR_D3D12_BUSY;

    D3D12_RESOURCE_STATES bb_state = D3D12_RESOURCE_STATE_PRESENT;
    rc = encode_and_submit(s, slot, s->sc_bufs[bb_idx], s->sc_rtvs[bb_idx], &bb_state,
                                   s->sc_w, s->sc_h, s->sc_fmt,
                                   instances, count, batches, nbatches, images, nimages,
                                   clear_rgba, true, want_cap, D3D12_RESOURCE_STATE_PRESENT, want_cap,
                                   encode_ns, NULL, err, err_cap);
    if (rc != ZR_D3D12_OK) return rc;

    uint32_t cseq = s->slots[slot].cseq;
    if (s->pre_commit) s->pre_commit(s->pre_commit_user, cseq, ZR_D3D12_COMMIT_BEFORE, s->sc_w, s->sc_h);
    UINT sync_interval = (mode == ZR_D3D12_PRESENT_ASYNC && !s->sc_transparent && s->ctx->allow_tearing) ? 0u : 1u;
    UINT present_flags = (sync_interval == 0u) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    HRESULT phr = IDXGISwapChain3_Present(s->swapchain, sync_interval, present_flags);
    if (FAILED(phr)) {
        if (s->pre_commit) s->pre_commit(s->pre_commit_user, cseq, ZR_D3D12_COMMIT_ABORTED, s->sc_w, s->sc_h);
        EnterCriticalSection(&s->stats_lock);
        s->gpu_errors++;
        LeaveCriticalSection(&s->stats_lock);
        zr_d3d12_set_err_hr(err, err_cap, "SwapChain Present failed", phr);
        return zr_d3d12_hr_status(phr, s->ctx);
    }
    if (s->pre_commit) s->pre_commit(s->pre_commit_user, cseq, ZR_D3D12_COMMIT_COMMITTED, s->sc_w, s->sc_h);
    if (s->sc_transparent && s->ctx->dcomp) {
        s->ctx->dcomp->lpVtbl->Commit(s->ctx->dcomp);
    }
    zr_d3d12_surface_note_presented(s, cseq, zr_d3d12_now_ns(), ZR_D3D12_TIMING_ESTIMATED);
    s->ctx->drew = true;

    if (want_cap) {
        uint64_t t_rb = zr_d3d12_now_ns();
        UINT bpp = (s->sc_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8u : 4u;
        UINT pitch = align_pitch(s->sc_w * bpp);
        uint8_t *mapped = NULL;
        D3D12_RANGE rr = { 0, (SIZE_T)pitch * (SIZE_T)s->sc_h };
        if (SUCCEEDED(ID3D12Resource_Map(s->readback_buf, 0, &rr, (void **)&mapped)) && mapped) {
            if (s->sc_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
                convert_rgba16f_to_8(capture, mapped, s->sc_w, s->sc_h, pitch, true, 0, NULL);
            } else {
                for (uint32_t y = 0; y < s->sc_h; y++) {
                    memcpy(capture + (size_t)y * (size_t)s->sc_w * 4u, mapped + (size_t)y * (size_t)pitch, (size_t)s->sc_w * 4u);
                }
            }
            D3D12_RANGE wr = { 0, 0 };
            ID3D12Resource_Unmap(s->readback_buf, 0, &wr);
        }
        if (cw) *cw = s->sc_w;
        if (ch) *ch = s->sc_h;
        s->last_readback_ns = zr_d3d12_now_ns() - t_rb;
    } else {
        s->last_readback_ns = 0;
    }
    return ZR_D3D12_OK;
}

static int32_t copy_target_to_staging_sync(zr_d3d12_surface *s, UINT *out_pitch) {
    zr_d3d12 *ctx = s->ctx;
    zr_d3d12_surface_wait_idle(s, 2000u);
    UINT bpp = (s->target_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8u : 4u;
    UINT pitch = align_pitch(s->w * bpp);
    UINT64 total = (UINT64)pitch * (UINT64)s->h;
    if (!ensure_readback_buf(s, total)) return ZR_D3D12_NO_MEMORY;
    *out_pitch = pitch;

    EnterCriticalSection(&ctx->upload_lock);
    ID3D12CommandAllocator_Reset(ctx->upload_alloc);
    ID3D12GraphicsCommandList_Reset(ctx->upload_list, ctx->upload_alloc, NULL);
    record_copy_to_readback(ctx->upload_list, s->target, &s->target_state, s->readback_buf, s->w, s->h, s->target_fmt, pitch);
    zr_d3d12_barrier(ctx->upload_list, s->target, &s->target_state, D3D12_RESOURCE_STATE_COMMON);
    HRESULT hr = ID3D12GraphicsCommandList_Close(ctx->upload_list);
    bool ok = SUCCEEDED(hr);
    if (ok) {
        ID3D12CommandList *lists[1] = { (ID3D12CommandList *)ctx->upload_list };
        ID3D12CommandQueue_ExecuteCommandLists(ctx->queue, 1, lists);
        UINT64 fv = zr_d3d12_signal_fence(ctx);
        ok = (fv > 0) && zr_d3d12_wait_fence(ctx, fv, 5000u);
    }
    LeaveCriticalSection(&ctx->upload_lock);
    return ok ? ZR_D3D12_OK : ZR_D3D12_FRAME;
}

int32_t zr_d3d12_readback(zr_d3d12_surface *s, uint8_t *out, size_t out_len) {
    if (!s || !out) return ZR_D3D12_INVALID;
    size_t want = (size_t)s->w * (size_t)s->h * 4u;
    if (out_len < want) return ZR_D3D12_INVALID;
    if (!ensure_offscreen_target(s, NULL, 0)) return ZR_D3D12_RESOURCE;
    UINT pitch = 0;
    int32_t rc = copy_target_to_staging_sync(s, &pitch);
    if (rc != ZR_D3D12_OK) return rc;
    uint8_t *mapped = NULL;
    D3D12_RANGE rr = { 0, (SIZE_T)pitch * (SIZE_T)s->h };
    if (FAILED(ID3D12Resource_Map(s->readback_buf, 0, &rr, (void **)&mapped)) || !mapped) return ZR_D3D12_FRAME;
    for (uint32_t y = 0; y < s->h; y++) {
        memcpy(out + (size_t)y * (size_t)s->w * 4u, mapped + (size_t)y * (size_t)pitch, (size_t)s->w * 4u);
    }
    D3D12_RANGE wr = { 0, 0 };
    ID3D12Resource_Unmap(s->readback_buf, 0, &wr);
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_readback_rgba(zr_d3d12_surface *s, uint8_t *out, size_t out_len, int32_t straight) {
    if (!s || !out) return ZR_D3D12_INVALID;
    size_t want = (size_t)s->w * (size_t)s->h * 4u;
    if (out_len < want) return ZR_D3D12_INVALID;
    if (!ensure_offscreen_target(s, NULL, 0)) return ZR_D3D12_RESOURCE;
    UINT pitch = 0;
    int32_t rc = copy_target_to_staging_sync(s, &pitch);
    if (rc != ZR_D3D12_OK) return rc;
    uint8_t *mapped = NULL;
    D3D12_RANGE rr = { 0, (SIZE_T)pitch * (SIZE_T)s->h };
    if (FAILED(ID3D12Resource_Map(s->readback_buf, 0, &rr, (void **)&mapped)) || !mapped) return ZR_D3D12_FRAME;
    bool opaque = true;
    if (s->target_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        convert_rgba16f_to_8(out, mapped, s->w, s->h, pitch, false, straight, &opaque);
    } else {
        convert_bgra_to_rgba(out, mapped, s->w, s->h, pitch, straight, &opaque);
    }
    D3D12_RANGE wr = { 0, 0 };
    ID3D12Resource_Unmap(s->readback_buf, 0, &wr);
    return (!straight && !opaque) ? ZR_D3D12_ERR_NOT_OPAQUE : ZR_D3D12_OK;
}

int32_t zr_d3d12_render_readback_rgba(zr_d3d12_surface *s, const void *instances, uint32_t count,
                                      const zr_d3d12_batch *batches, uint32_t nbatches,
                                      const zr_d3d12_image *images, uint32_t nimages,
                                      const float clear_rgba[4], int32_t straight,
                                      uint8_t *out_rgba, size_t out_len,
                                      uint64_t *encode_ns, uint64_t *gpu_ns, char *err, size_t err_cap) {
    if (!s || !clear_rgba || !out_rgba) return ZR_D3D12_INVALID;
    size_t want = (size_t)s->w * (size_t)s->h * 4u;
    if (out_len < want) return ZR_D3D12_INVALID;
    if (!ensure_offscreen_target(s, err, err_cap)) return ZR_D3D12_RESOURCE;
    uint32_t slot = s->next_slot;
    if (!wait_slot_ready(s, slot, 5000u)) return ZR_D3D12_BUSY;
    int32_t rc = frame_pipes(s, batches, nbatches, nimages, false, err, err_cap);
    if (rc != ZR_D3D12_OK) return rc;
    rc = encode_and_submit(s, slot, s->target, s->target_rtv, &s->target_state,
                                   s->w, s->h, s->target_fmt,
                                   instances, count, batches, nbatches, images, nimages,
                                   clear_rgba, false, true, D3D12_RESOURCE_STATE_COMMON, true,
                                   encode_ns, gpu_ns, err, err_cap);
    if (rc != ZR_D3D12_OK) return rc;
    UINT bpp = (s->target_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) ? 8u : 4u;
    UINT pitch = align_pitch(s->w * bpp);
    uint8_t *mapped = NULL;
    D3D12_RANGE rr = { 0, (SIZE_T)pitch * (SIZE_T)s->h };
    if (FAILED(ID3D12Resource_Map(s->readback_buf, 0, &rr, (void **)&mapped)) || !mapped) return ZR_D3D12_FRAME;
    bool opaque = true;
    if (s->target_fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        convert_rgba16f_to_8(out_rgba, mapped, s->w, s->h, pitch, false, straight, &opaque);
    } else {
        convert_bgra_to_rgba(out_rgba, mapped, s->w, s->h, pitch, straight, &opaque);
    }
    D3D12_RANGE wr = { 0, 0 };
    ID3D12Resource_Unmap(s->readback_buf, 0, &wr);
    return (!straight && !opaque) ? ZR_D3D12_ERR_NOT_OPAQUE : ZR_D3D12_OK;
}
