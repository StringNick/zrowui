// D3D12 dynamic DLL loader, DXGI 1.6 adapter + WARP fallback, device/queue/fence,
// descriptor pools, root signatures, DXBC disk cache, PSOs, prep thread, and effect compiler.
#include "d3d12_internal.h"

#include <stdio.h>

static INIT_ONCE g_api_once = INIT_ONCE_STATIC_INIT;
static INIT_ONCE g_compiler_once = INIT_ONCE_STATIC_INIT;
static INIT_ONCE g_dcomp_once = INIT_ONCE_STATIC_INIT;
static ZrD3D12Api g_api;

static volatile LONG g_cache_tmp_seq = 0;

static BOOL CALLBACK load_api_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    g_api.tried = true;
    g_api.mod_dxgi = LoadLibraryW(L"dxgi.dll");
    g_api.mod_d3d12 = LoadLibraryW(L"d3d12.dll");

    if (g_api.mod_dxgi) {
        g_api.create_factory2 = (PFN_ZR_CreateDXGIFactory2)(void *)GetProcAddress(g_api.mod_dxgi, "CreateDXGIFactory2");
    }
    if (g_api.mod_d3d12) {
        g_api.create_device = (PFN_ZR_D3D12CreateDevice)(void *)GetProcAddress(g_api.mod_d3d12, "D3D12CreateDevice");
        g_api.serialize_rs = (PFN_ZR_D3D12SerializeRootSignature)(void *)GetProcAddress(g_api.mod_d3d12, "D3D12SerializeRootSignature");
    }
    g_api.ok = (g_api.create_factory2 && g_api.create_device && g_api.serialize_rs);
    return TRUE;
}

static BOOL CALLBACK load_compiler_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    g_api.mod_compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    if (g_api.mod_compiler) {
        g_api.compile = (PFN_ZR_D3DCompile)(void *)GetProcAddress(g_api.mod_compiler, "D3DCompile");
        g_api.reflect = (PFN_ZR_D3DReflect)(void *)GetProcAddress(g_api.mod_compiler, "D3DReflect");
    }
    return TRUE;
}

static BOOL CALLBACK load_dcomp_cb(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    g_api.mod_dcomp = LoadLibraryW(L"dcomp.dll");
    if (g_api.mod_dcomp) {
        g_api.create_dcomp = (PFN_ZR_DCompositionCreateDevice)(void *)GetProcAddress(g_api.mod_dcomp, "DCompositionCreateDevice");
    }
    return TRUE;
}

static void ensure_compiler_api(void) {
    InitOnceExecuteOnce(&g_compiler_once, load_compiler_cb, NULL, NULL);
}

static void ensure_dcomp_api(void) {
    InitOnceExecuteOnce(&g_dcomp_once, load_dcomp_cb, NULL, NULL);
}

const ZrD3D12Api *zr_d3d12_get_api(void) {
    InitOnceExecuteOnce(&g_api_once, load_api_cb, NULL, NULL);
    return &g_api;
}

uint64_t zr_d3d12_now_ns(void) {
    static LARGE_INTEGER freq;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    if (freq.QuadPart <= 0) return 0;
    uint64_t q = (uint64_t)now.QuadPart;
    uint64_t f = (uint64_t)freq.QuadPart;
    return (q / f) * 1000000000ull + ((q % f) * 1000000000ull) / f;
}

void zr_d3d12_set_err(char *err, size_t cap, const char *msg) {
    if (!err || cap == 0) return;
    if (!msg) { err[0] = '\0'; return; }
    size_t n = strlen(msg);
    if (n >= cap) n = cap - 1;
    memcpy(err, msg, n);
    err[n] = '\0';
}

void zr_d3d12_set_err_hr(char *err, size_t cap, const char *prefix, HRESULT hr) {
    if (!err || cap == 0) return;
    snprintf(err, cap, "%s (HRESULT 0x%08lx)", prefix ? prefix : "D3D12 error", (unsigned long)hr);
}

int32_t zr_d3d12_hr_status(HRESULT hr, zr_d3d12 *ctx) {
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        if (ctx) InterlockedExchange(&ctx->device_lost, 1);
        return ZR_D3D12_FRAME;
    }
    if (hr == E_OUTOFMEMORY) return ZR_D3D12_NO_MEMORY;
    if (hr == E_INVALIDARG) return ZR_D3D12_INVALID;
    return ZR_D3D12_RESOURCE;
}

uint64_t zr_d3d12_fnv1a64(const void *data, size_t len, uint64_t seed) {
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = seed ? seed : 14695981039346656037ull;
    for (size_t i = 0; i < len; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ull;
    }
    return h;
}

void zr_d3d12_resolve_default_cache_dir(char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    DWORD n = GetEnvironmentVariableA("ZROWUI_PIPELINE_CACHE_DIR", out, (DWORD)cap);
    if (n > 0 && n < cap) return;
    if (GetLastError() != ERROR_ENVVAR_NOT_FOUND) {
        out[0] = '\0';
        return;
    }
    char local[MAX_PATH];
    DWORD ln = GetEnvironmentVariableA("LOCALAPPDATA", local, (DWORD)sizeof(local));
    if (ln == 0 || ln >= sizeof(local)) return;
    int written = snprintf(out, cap, "%s\\zrowui\\pipeline-cache", local);
    if (written <= 0 || (size_t)written >= cap) out[0] = '\0';
}

static bool utf8_to_wide(const char *src, WCHAR *dst, int cap) {
    if (!src || !dst || cap <= 0) return false;
    int n = MultiByteToWideChar(CP_UTF8, 0, src, -1, dst, cap);
    return n > 0;
}

void zr_d3d12_ensure_dir(const char *path) {
    if (!path || path[0] == '\0') return;
    WCHAR wpath[1024];
    if (!utf8_to_wide(path, wpath, 1024)) return;
    WCHAR cur[1024];
    size_t len = wcslen(wpath);
    if (len >= 1024) return;
    for (size_t i = 0; i <= len; i++) {
        WCHAR ch = wpath[i];
        if ((ch == L'\\' || ch == L'/' || ch == L'\0') && i > 0) {
            cur[i] = L'\0';
            if (!(i == 2 && cur[1] == L':')) {
                CreateDirectoryW(cur, NULL);
            }
        }
        cur[i] = ch;
    }
}

// ---- Descriptor pools ----

bool zr_d3d12_desc_pool_init(ID3D12Device *dev, ZrDescPool *p, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT capacity, bool shader_visible) {
    memset(p, 0, sizeof(*p));
    InitializeCriticalSection(&p->lock);
    D3D12_DESCRIPTOR_HEAP_DESC hd;
    memset(&hd, 0, sizeof(hd));
    hd.Type = type;
    hd.NumDescriptors = capacity;
    hd.Flags = shader_visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    HRESULT hr = ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&p->heap);
    if (FAILED(hr) || !p->heap) {
        DeleteCriticalSection(&p->lock);
        return false;
    }
    p->cpu_start = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(p->heap);
    if (shader_visible) {
        p->gpu_start = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(p->heap);
    }
    p->inc = ID3D12Device_GetDescriptorHandleIncrementSize(dev, type);
    p->capacity = capacity;
    p->next = 0;
    return true;
}

void zr_d3d12_desc_pool_destroy(ZrDescPool *p) {
    if (!p->heap) return;
    DeleteCriticalSection(&p->lock);
    free(p->free_stack);
    p->free_stack = NULL;
    p->free_count = p->free_cap = 0;
    ZR_RELEASE(p->heap);
}

bool zr_d3d12_desc_alloc(ZrDescPool *p, uint32_t *out_slot) {
    EnterCriticalSection(&p->lock);
    bool ok = false;
    if (p->free_count > 0) {
        *out_slot = p->free_stack[--p->free_count];
        ok = true;
    } else if (p->next < p->capacity) {
        *out_slot = p->next++;
        ok = true;
    }
    LeaveCriticalSection(&p->lock);
    return ok;
}

void zr_d3d12_desc_free(ZrDescPool *p, uint32_t slot) {
    if (slot == UINT32_MAX || slot >= p->capacity) return;
    EnterCriticalSection(&p->lock);
    if (p->free_count == p->free_cap) {
        uint32_t ncap = p->free_cap ? p->free_cap * 2u : 64u;
        uint32_t *np = (uint32_t *)realloc(p->free_stack, (size_t)ncap * sizeof(uint32_t));
        if (np) {
            p->free_stack = np;
            p->free_cap = ncap;
        }
    }
    if (p->free_count < p->free_cap) {
        p->free_stack[p->free_count++] = slot;
    }
    LeaveCriticalSection(&p->lock);
}

D3D12_CPU_DESCRIPTOR_HANDLE zr_d3d12_desc_cpu(const ZrDescPool *p, uint32_t slot) {
    D3D12_CPU_DESCRIPTOR_HANDLE h = p->cpu_start;
    h.ptr += (SIZE_T)slot * (SIZE_T)p->inc;
    return h;
}

bool zr_d3d12_gpu_ring_begin(zr_d3d12 *ctx, uint32_t seg, uint32_t timeout_ms) {
    if (!ctx || seg >= ZR_D3D12_FRAMES) return false;
    EnterCriticalSection(&ctx->gpu_desc_seg_lock[seg]);
    if (ctx->gpu_desc_fence[seg] > 0 && !zr_d3d12_wait_fence(ctx, ctx->gpu_desc_fence[seg], timeout_ms)) {
        LeaveCriticalSection(&ctx->gpu_desc_seg_lock[seg]);
        return false;
    }
    ctx->gpu_desc_cursor[seg] = 0;
    return true;
}

void zr_d3d12_gpu_ring_end(zr_d3d12 *ctx, uint32_t seg, UINT64 fence_val) {
    if (!ctx || seg >= ZR_D3D12_FRAMES) return;
    if (fence_val > ctx->gpu_desc_fence[seg]) ctx->gpu_desc_fence[seg] = fence_val;
    LeaveCriticalSection(&ctx->gpu_desc_seg_lock[seg]);
}

bool zr_d3d12_gpu_ring_alloc_seg(zr_d3d12 *ctx, uint32_t seg, UINT count, D3D12_CPU_DESCRIPTOR_HANDLE *out_cpu, D3D12_GPU_DESCRIPTOR_HANDLE *out_gpu) {
    if (!ctx || seg >= ZR_D3D12_FRAMES || count == 0 || count > ZR_D3D12_GPU_DESC_SLOT_SIZE) return false;
    if (ctx->gpu_desc_cursor[seg] + count > ZR_D3D12_GPU_DESC_SLOT_SIZE) {
        // Never overwrite descriptors referenced by the active unsubmitted command list.
        return false;
    }
    UINT idx = ZR_D3D12_GPU_DESC_STATIC + seg * ZR_D3D12_GPU_DESC_SLOT_SIZE + ctx->gpu_desc_cursor[seg];
    ctx->gpu_desc_cursor[seg] += count;
    out_cpu->ptr = ctx->gpu_desc_cpu.ptr + (SIZE_T)idx * (SIZE_T)ctx->gpu_desc_inc;
    out_gpu->ptr = ctx->gpu_desc_gpu.ptr + (UINT64)idx * (UINT64)ctx->gpu_desc_inc;
    return true;
}

bool zr_d3d12_gpu_ring_alloc(zr_d3d12 *ctx, UINT count, D3D12_CPU_DESCRIPTOR_HANDLE *out_cpu, D3D12_GPU_DESCRIPTOR_HANDLE *out_gpu) {
    if (!ctx) return false;
    EnterCriticalSection(&ctx->gpu_desc_lock);
    bool ok = zr_d3d12_gpu_ring_alloc_seg(ctx, 0u, count, out_cpu, out_gpu);
    LeaveCriticalSection(&ctx->gpu_desc_lock);
    return ok;
}

// ---- Deferred GPU resource retirement queue ----

void zr_d3d12_retire_res(zr_d3d12 *ctx, ID3D12Resource *res, uint32_t srv_slot, uint32_t uav_slot, uint32_t rtv_slot, UINT64 fence_val) {
    if (!ctx) return;
    if (!res && srv_slot == UINT32_MAX && uav_slot == UINT32_MAX && rtv_slot == UINT32_MAX) return;
    EnterCriticalSection(&ctx->retire_lock);
    if (ctx->retired_count >= ctx->retired_cap) {
        uint32_t ncap = ctx->retired_cap ? ctx->retired_cap * 2u : 64u;
        ZrRetiredItem *nr = (ZrRetiredItem *)realloc(ctx->retired, (size_t)ncap * sizeof(ZrRetiredItem));
        if (!nr) {
            LeaveCriticalSection(&ctx->retire_lock);
            // Fall back to waiting for GPU idle on OOM so releasing cannot cause GPU UAF.
            if (ctx->queue && ctx->fence) {
                UINT64 fv = zr_d3d12_signal_fence(ctx);
                if (fv > 0) zr_d3d12_wait_fence(ctx, fv, 5000u);
            }
            ZR_RELEASE(res);
            if (srv_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, srv_slot);
            if (uav_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, uav_slot);
            if (rtv_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->rtv_pool, rtv_slot);
            return;
        }
        ctx->retired = nr;
        ctx->retired_cap = ncap;
    }
    ZrRetiredItem *it = &ctx->retired[ctx->retired_count++];
    it->retire_fence = fence_val;
    it->res = res;
    it->srv_slot = srv_slot;
    it->uav_slot = uav_slot;
    it->rtv_slot = rtv_slot;
    LeaveCriticalSection(&ctx->retire_lock);
}

void zr_d3d12_retire_stamp(zr_d3d12 *ctx, UINT64 fence_val) {
    if (!ctx || fence_val == 0) return;
    EnterCriticalSection(&ctx->retire_lock);
    for (uint32_t i = 0; i < ctx->retired_count; i++) {
        if (ctx->retired[i].retire_fence == 0) ctx->retired[i].retire_fence = fence_val;
    }
    LeaveCriticalSection(&ctx->retire_lock);
}

void zr_d3d12_retire_collect(zr_d3d12 *ctx, bool force_all) {
    if (!ctx) return;
    UINT64 completed = (!force_all && ctx->fence) ? ID3D12Fence_GetCompletedValue(ctx->fence) : 0;
    EnterCriticalSection(&ctx->retire_lock);
    uint32_t w = 0;
    for (uint32_t i = 0; i < ctx->retired_count; i++) {
        ZrRetiredItem it = ctx->retired[i];
        if (force_all || (it.retire_fence != 0 && completed >= it.retire_fence)) {
            ZR_RELEASE(it.res);
            if (it.srv_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, it.srv_slot);
            if (it.uav_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->cpu_srv_pool, it.uav_slot);
            if (it.rtv_slot != UINT32_MAX) zr_d3d12_desc_free(&ctx->rtv_pool, it.rtv_slot);
        } else {
            ctx->retired[w++] = it;
        }
    }
    ctx->retired_count = w;
    LeaveCriticalSection(&ctx->retire_lock);
}

// ---- Fence & barrier helpers ----

bool zr_d3d12_wait_fence(zr_d3d12 *ctx, UINT64 val, uint32_t timeout_ms) {
    if (!ctx || !ctx->fence || val == 0) return true;
    if (ID3D12Fence_GetCompletedValue(ctx->fence) >= val) return true;
    if (timeout_ms == 0) return false;
    HANDLE ev = (HANDLE)InterlockedExchangePointer(&ctx->fence_event, NULL);
    if (!ev) {
        ev = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (!ev) return false;
    }
    HRESULT hr = ID3D12Fence_SetEventOnCompletion(ctx->fence, val, ev);
    if (FAILED(hr)) {
        if (InterlockedCompareExchangePointer(&ctx->fence_event, ev, NULL) != NULL) CloseHandle(ev);
        return false;
    }
    DWORD wr = WaitForSingleObject(ev, timeout_ms);
    if (wr == WAIT_OBJECT_0) {
        if (InterlockedCompareExchangePointer(&ctx->fence_event, ev, NULL) != NULL) CloseHandle(ev);
        return true;
    }
    // Timed out or failed: a completion callback may still fire on `ev`, so never recycle it.
    CloseHandle(ev);
    return false;
}

UINT64 zr_d3d12_signal_fence(zr_d3d12 *ctx) {
    EnterCriticalSection(&ctx->queue_lock);
    UINT64 val = ctx->next_fence_value++;
    HRESULT hr = ID3D12CommandQueue_Signal(ctx->queue, ctx->fence, val);
    LeaveCriticalSection(&ctx->queue_lock);
    if (FAILED(hr)) {
        if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
            InterlockedExchange(&ctx->device_lost, 1);
        }
        return 0;
    }
    return val;
}

void zr_d3d12_barrier(ID3D12GraphicsCommandList *cmd, ID3D12Resource *res, D3D12_RESOURCE_STATES *cur, D3D12_RESOURCE_STATES dst) {
    if (!res || *cur == dst) return;
    D3D12_RESOURCE_BARRIER b;
    memset(&b, 0, sizeof(b));
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Flags = D3D12_RESOURCE_BARRIER_FLAG_NONE;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = *cur;
    b.Transition.StateAfter = dst;
    ID3D12GraphicsCommandList_ResourceBarrier(cmd, 1, &b);
    *cur = dst;
}

// ---- DXBC on-disk shader cache ----

typedef struct {
    uint64_t magic;
    uint64_t key;
    uint64_t len;
    uint64_t checksum;
} ZrDxbcCacheHeader;

uint64_t zr_d3d12_shader_key(const char *hlsl, size_t hlsl_len, const char *entry,
                                   const char *profile, const D3D_SHADER_MACRO *macros) {
    uint64_t h = zr_d3d12_fnv1a64(hlsl, hlsl_len, 0);
    h = zr_d3d12_fnv1a64(entry, strlen(entry), h);
    h = zr_d3d12_fnv1a64(profile, strlen(profile), h);
    if (macros) {
        for (size_t i = 0; macros[i].Name != NULL; i++) {
            h = zr_d3d12_fnv1a64(macros[i].Name, strlen(macros[i].Name), h);
            if (macros[i].Definition) {
                h = zr_d3d12_fnv1a64(macros[i].Definition, strlen(macros[i].Definition), h);
            }
        }
    }
    return h;
}

// ---- Bytecode made ahead, d3d12_dxbc.c ----
// FXC needs half a minute for the big shader, so an app carries the result. Its source stays for a key that is not there.

typedef BOOL (WINAPI *PFN_ZR_CreateDecompressor)(DWORD algorithm, void *allocation, void **out);
typedef BOOL (WINAPI *PFN_ZR_Decompress)(void *handle, const void *in, SIZE_T in_len, void *out, SIZE_T out_len, SIZE_T *got);
typedef BOOL (WINAPI *PFN_ZR_CloseDecompressor)(void *handle);

static INIT_ONCE g_dxbc_once = INIT_ONCE_STATIC_INIT;
static uint8_t *g_dxbc = NULL;

static BOOL CALLBACK unpack_dxbc(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once; (void)param; (void)ctx;
    HMODULE cabinet = LoadLibraryW(L"cabinet.dll");
    if (!cabinet) return TRUE;
    PFN_ZR_CreateDecompressor create = (PFN_ZR_CreateDecompressor)(void *)GetProcAddress(cabinet, "CreateDecompressor");
    PFN_ZR_Decompress decompress = (PFN_ZR_Decompress)(void *)GetProcAddress(cabinet, "Decompress");
    PFN_ZR_CloseDecompressor close = (PFN_ZR_CloseDecompressor)(void *)GetProcAddress(cabinet, "CloseDecompressor");
    void *h = NULL;
    if (create && decompress && close && create(ZR_D3D12_DXBC_ALGORITHM, NULL, &h)) {
        uint8_t *all = (uint8_t *)malloc(zr_d3d12_dxbc_len);
        SIZE_T got = 0;
        if (all && decompress(h, zr_d3d12_dxbc_packed, zr_d3d12_dxbc_packed_len, all, zr_d3d12_dxbc_len, &got) && got == zr_d3d12_dxbc_len) g_dxbc = all;
        else free(all);
        close(h);
    }
    FreeLibrary(cabinet);
    return TRUE;
}

static bool dxbc_ahead(uint64_t key, ZrBytecode *out) {
    size_t at = 0;
    for (uint32_t i = 0; i < zr_d3d12_dxbc_count; at += zr_d3d12_dxbc_entries[i].len, i++) {
        if (zr_d3d12_dxbc_entries[i].key != key) continue;
        InitOnceExecuteOnce(&g_dxbc_once, unpack_dxbc, NULL, NULL);
        if (!g_dxbc) return false;
        out->bytes = g_dxbc + at;
        out->len = zr_d3d12_dxbc_entries[i].len;
        out->borrowed = true;
        return true;
    }
    return false;
}

static bool cache_read(const char *cache_dir, const char *tag, uint64_t key, ZrBytecode *out_bc, bool *out_corrupt) {
    *out_corrupt = false;
    if (!cache_dir || cache_dir[0] == '\0') return false;
    char path[1200];
    snprintf(path, sizeof(path), "%s\\%s-%016llx.dxbc", cache_dir, tag, (unsigned long long)key);
    WCHAR wpath[1200];
    if (!utf8_to_wide(path, wpath, 1200)) return false;
    HANDLE f = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fi;
    LARGE_INTEGER fsz;
    if (!GetFileInformationByHandle(f, &fi) || (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !GetFileSizeEx(f, &fsz) || fsz.QuadPart < (LONGLONG)sizeof(ZrDxbcCacheHeader) ||
        fsz.QuadPart > (LONGLONG)(sizeof(ZrDxbcCacheHeader) + (32ull << 20))) {
        CloseHandle(f);
        *out_corrupt = true;
        return false;
    }
    ZrDxbcCacheHeader hdr;
    DWORD rd = 0;
    BOOL ok = ReadFile(f, &hdr, (DWORD)sizeof(hdr), &rd, NULL);
    if (!ok || rd != sizeof(hdr) || hdr.magic != ZR_D3D12_CACHE_MAGIC || hdr.key != key ||
        hdr.len == 0 || hdr.len > (32ull << 20) ||
        (LONGLONG)(sizeof(hdr) + hdr.len) != fsz.QuadPart) {
        CloseHandle(f);
        *out_corrupt = true;
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)hdr.len);
    if (!buf) { CloseHandle(f); return false; }
    size_t got = 0;
    while (got < (size_t)hdr.len) {
        DWORD chunk = (DWORD)((hdr.len - got) > (16ull << 20) ? (16ull << 20) : (hdr.len - got));
        if (!ReadFile(f, buf + got, chunk, &rd, NULL) || rd == 0) {
            free(buf);
            CloseHandle(f);
            *out_corrupt = true;
            return false;
        }
        got += rd;
    }
    CloseHandle(f);
    if (zr_d3d12_fnv1a64(buf, (size_t)hdr.len, 0) != hdr.checksum) {
        free(buf);
        *out_corrupt = true;
        return false;
    }
    out_bc->bytes = buf;
    out_bc->len = (size_t)hdr.len;
    return true;
}

static void cache_write(const char *cache_dir, const char *tag, uint64_t key, const uint8_t *bytes, size_t len) {
    if (!cache_dir || cache_dir[0] == '\0' || !bytes || len == 0) return;
    zr_d3d12_ensure_dir(cache_dir);
    char final_path[1200], tmp_path[1280];
    snprintf(final_path, sizeof(final_path), "%s\\%s-%016llx.dxbc", cache_dir, tag, (unsigned long long)key);
    WCHAR wfinal[1200], wtmp[1280];
    if (!utf8_to_wide(final_path, wfinal, 1200)) return;
    HANDLE f = INVALID_HANDLE_VALUE;
    for (int attempt = 0; attempt < 8; attempt++) {
        LONG seq = InterlockedIncrement(&g_cache_tmp_seq);
        snprintf(tmp_path, sizeof(tmp_path), "%s.%lu.%lu.%ld.tmp", final_path,
                 (unsigned long)GetCurrentProcessId(), (unsigned long)GetCurrentThreadId(), (long)seq);
        if (!utf8_to_wide(tmp_path, wtmp, 1280)) return;
        f = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (f != INVALID_HANDLE_VALUE) break;
        if (GetLastError() != ERROR_FILE_EXISTS) return;
    }
    if (f == INVALID_HANDLE_VALUE) return;
    ZrDxbcCacheHeader hdr;
    hdr.magic = ZR_D3D12_CACHE_MAGIC;
    hdr.key = key;
    hdr.len = (uint64_t)len;
    hdr.checksum = zr_d3d12_fnv1a64(bytes, len, 0);
    DWORD wr = 0;
    BOOL ok = WriteFile(f, &hdr, (DWORD)sizeof(hdr), &wr, NULL) && wr == sizeof(hdr);
    size_t sent = 0;
    while (ok && sent < len) {
        DWORD chunk = (DWORD)((len - sent) > (16ull << 20) ? (16ull << 20) : (len - sent));
        ok = WriteFile(f, bytes + sent, chunk, &wr, NULL) && wr == chunk;
        sent += wr;
    }
    CloseHandle(f);
    if (ok) {
        MoveFileExW(wtmp, wfinal, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    } else {
        DeleteFileW(wtmp);
    }
}

static void bc_free(ZrBytecode *bc) {
    if (!bc->borrowed) free(bc->bytes);
    bc->bytes = NULL;
    bc->len = 0;
    bc->borrowed = false;
}

bool zr_d3d12_compile_cached(const char *cache_dir, const char *tag, const char *hlsl, size_t hlsl_len,
                             const char *entry, const char *profile, const D3D_SHADER_MACRO *macros,
                             ZrBytecode *out_bc, uint32_t *out_archive, char *err, size_t err_cap) {
    memset(out_bc, 0, sizeof(*out_bc));
    uint64_t key = zr_d3d12_shader_key(hlsl, hlsl_len, entry, profile, macros);
    if (dxbc_ahead(key, out_bc)) {
        if (out_archive) *out_archive = ZR_D3D12_ARCHIVE_NONE;
        return true;
    }
    bool corrupt = false;
    if (cache_read(cache_dir, tag, key, out_bc, &corrupt)) {
        if (out_archive) *out_archive = ZR_D3D12_ARCHIVE_HIT;
        return true;
    }
    if (out_archive) *out_archive = corrupt ? ZR_D3D12_ARCHIVE_CORRUPT : (cache_dir && cache_dir[0] ? ZR_D3D12_ARCHIVE_MISS : ZR_D3D12_ARCHIVE_NONE);
    const ZrD3D12Api *api = zr_d3d12_get_api();
    ensure_compiler_api();
    if (!api->compile) {
        zr_d3d12_set_err(err, err_cap, "d3dcompiler_47.dll D3DCompile unavailable");
        return false;
    }
    ID3DBlob *code = NULL;
    ID3DBlob *msgs = NULL;
    UINT flags = D3DCOMPILE_OPTIMIZATION_LEVEL3 | D3DCOMPILE_ENABLE_STRICTNESS;
    HRESULT hr = api->compile(hlsl, hlsl_len, tag, macros, NULL, entry, profile, flags, 0, &code, &msgs);
    if (FAILED(hr) || !code) {
        if (msgs) {
            const char *m = (const char *)ID3D10Blob_GetBufferPointer(msgs);
            size_t mlen = ID3D10Blob_GetBufferSize(msgs);
            if (err && err_cap > 0) {
                size_t n = mlen < err_cap - 1 ? mlen : err_cap - 1;
                memcpy(err, m, n);
                err[n] = '\0';
            }
            ZR_RELEASE(msgs);
        } else {
            zr_d3d12_set_err_hr(err, err_cap, "HLSL compile failed", hr);
        }
        ZR_RELEASE(code);
        return false;
    }
    ZR_RELEASE(msgs);
    size_t blen = ID3D10Blob_GetBufferSize(code);
    uint8_t *buf = (uint8_t *)malloc(blen);
    if (!buf) {
        ZR_RELEASE(code);
        zr_d3d12_set_err(err, err_cap, "out of memory copying DXBC bytecode");
        return false;
    }
    memcpy(buf, ID3D10Blob_GetBufferPointer(code), blen);
    ZR_RELEASE(code);
    out_bc->bytes = buf;
    out_bc->len = blen;
    cache_write(cache_dir, tag, key, buf, blen);
    return true;
}

// ---- Root signatures ----

static ID3D12RootSignature *create_rs(ID3D12Device *dev, const D3D12_ROOT_SIGNATURE_DESC *desc, char *err, size_t err_cap) {
    const ZrD3D12Api *api = zr_d3d12_get_api();
    ID3DBlob *sig = NULL;
    ID3DBlob *msgs = NULL;
    HRESULT hr = api->serialize_rs(desc, D3D_ROOT_SIGNATURE_VERSION_1_0, &sig, &msgs);
    if (FAILED(hr) || !sig) {
        if (msgs) {
            zr_d3d12_set_err(err, err_cap, (const char *)ID3D10Blob_GetBufferPointer(msgs));
            ZR_RELEASE(msgs);
        } else {
            zr_d3d12_set_err_hr(err, err_cap, "D3D12SerializeRootSignature failed", hr);
        }
        return NULL;
    }
    ZR_RELEASE(msgs);
    ID3D12RootSignature *rs = NULL;
    hr = ID3D12Device_CreateRootSignature(dev, 0, ID3D10Blob_GetBufferPointer(sig), ID3D10Blob_GetBufferSize(sig),
                                          &IID_ID3D12RootSignature, (void **)&rs);
    ZR_RELEASE(sig);
    if (FAILED(hr)) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateRootSignature failed", hr);
        return NULL;
    }
    return rs;
}

static D3D12_STATIC_SAMPLER_DESC make_linear_sampler(UINT reg, UINT space, D3D12_TEXTURE_ADDRESS_MODE mode) {
    D3D12_STATIC_SAMPLER_DESC s;
    memset(&s, 0, sizeof(s));
    s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    s.AddressU = mode;
    s.AddressV = mode;
    s.AddressW = mode;
    s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    s.BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
    s.MinLOD = 0.0f;
    s.MaxLOD = D3D12_FLOAT32_MAX;
    s.ShaderRegister = reg;
    s.RegisterSpace = space;
    s.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    return s;
}

static bool init_root_signatures(zr_d3d12 *ctx, char *err, size_t err_cap) {
    // 1. Main render: b0,s0 (4 consts and the first instance of the draw), t0,s0 (Root SRV), t1..t2,s0 (atlases), t0..t13,s1 (imageLevels), sampler s1,s1.
    D3D12_DESCRIPTOR_RANGE main_atlas;
    memset(&main_atlas, 0, sizeof(main_atlas));
    main_atlas.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    main_atlas.NumDescriptors = 2;
    main_atlas.BaseShaderRegister = 1;
    main_atlas.RegisterSpace = 0;
    main_atlas.OffsetInDescriptorsFromTableStart = 0;

    D3D12_DESCRIPTOR_RANGE main_imgs;
    memset(&main_imgs, 0, sizeof(main_imgs));
    main_imgs.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    main_imgs.NumDescriptors = ZR_D3D12_MAX_LEVELS;
    main_imgs.BaseShaderRegister = 0;
    main_imgs.RegisterSpace = 1;
    main_imgs.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER main_params[4];
    memset(main_params, 0, sizeof(main_params));
    main_params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    main_params[0].Constants.ShaderRegister = 0;
    main_params[0].Constants.RegisterSpace = 0;
    main_params[0].Constants.Num32BitValues = 5;
    main_params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    main_params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    main_params[1].Descriptor.ShaderRegister = 0;
    main_params[1].Descriptor.RegisterSpace = 0;
    main_params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    main_params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    main_params[2].DescriptorTable.NumDescriptorRanges = 1;
    main_params[2].DescriptorTable.pDescriptorRanges = &main_atlas;
    main_params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    main_params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    main_params[3].DescriptorTable.NumDescriptorRanges = 1;
    main_params[3].DescriptorTable.pDescriptorRanges = &main_imgs;
    main_params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC main_samp = make_linear_sampler(1, 1, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    D3D12_ROOT_SIGNATURE_DESC main_desc;
    memset(&main_desc, 0, sizeof(main_desc));
    main_desc.NumParameters = 4;
    main_desc.pParameters = main_params;
    main_desc.NumStaticSamplers = 1;
    main_desc.pStaticSamplers = &main_samp;
    ctx->rs_main = create_rs(ctx->device, &main_desc, err, err_cap);
    if (!ctx->rs_main) return false;

    // 2. Compute: b0,s0 (10 consts), t0,s0 (1 SRV), u1,s0 (1 UAV).
    D3D12_DESCRIPTOR_RANGE cs_srv = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
    D3D12_DESCRIPTOR_RANGE cs_uav = { D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 1, 0, 0 };
    D3D12_ROOT_PARAMETER cs_params[3];
    memset(cs_params, 0, sizeof(cs_params));
    cs_params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    cs_params[0].Constants.ShaderRegister = 0;
    cs_params[0].Constants.RegisterSpace = 0;
    cs_params[0].Constants.Num32BitValues = 10;
    cs_params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    cs_params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    cs_params[1].DescriptorTable.NumDescriptorRanges = 1;
    cs_params[1].DescriptorTable.pDescriptorRanges = &cs_srv;
    cs_params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    cs_params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    cs_params[2].DescriptorTable.NumDescriptorRanges = 1;
    cs_params[2].DescriptorTable.pDescriptorRanges = &cs_uav;
    cs_params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    D3D12_ROOT_SIGNATURE_DESC cs_desc;
    memset(&cs_desc, 0, sizeof(cs_desc));
    cs_desc.NumParameters = 3;
    cs_desc.pParameters = cs_params;
    ctx->rs_compute = create_rs(ctx->device, &cs_desc, err, err_cap);
    if (!ctx->rs_compute) return false;

    // 3. FX6a copy: t0,s0 (1 SRV), sampler s0,s0 (linear clamp-to-transparent-black).
    D3D12_DESCRIPTOR_RANGE copy_srv = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0 };
    D3D12_ROOT_PARAMETER copy_param;
    memset(&copy_param, 0, sizeof(copy_param));
    copy_param.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    copy_param.DescriptorTable.NumDescriptorRanges = 1;
    copy_param.DescriptorTable.pDescriptorRanges = &copy_srv;
    copy_param.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC copy_samp = make_linear_sampler(0, 0, D3D12_TEXTURE_ADDRESS_MODE_BORDER);
    D3D12_ROOT_SIGNATURE_DESC copy_desc;
    memset(&copy_desc, 0, sizeof(copy_desc));
    copy_desc.NumParameters = 1;
    copy_desc.pParameters = &copy_param;
    copy_desc.NumStaticSamplers = 1;
    copy_desc.pStaticSamplers = &copy_samp;
    ctx->rs_copy = create_rs(ctx->device, &copy_desc, err, err_cap);
    if (!ctx->rs_copy) return false;

    // 4. Effects: b0,s0 VS (8 consts), b0,s0 PS (12 consts), b1,s0 PS (Root CBV), t0..t5,s1 PS (6 SRVs), s0..s5,s1 PS.
    D3D12_DESCRIPTOR_RANGE fx_srvs = { D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 6, 0, 1, 0 };
    D3D12_ROOT_PARAMETER fx_params[4];
    memset(fx_params, 0, sizeof(fx_params));
    fx_params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    fx_params[0].Constants.ShaderRegister = 0;
    fx_params[0].Constants.RegisterSpace = 0;
    fx_params[0].Constants.Num32BitValues = 8;
    fx_params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    fx_params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    fx_params[1].Constants.ShaderRegister = 0;
    fx_params[1].Constants.RegisterSpace = 0;
    fx_params[1].Constants.Num32BitValues = 12;
    fx_params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    fx_params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    fx_params[2].Descriptor.ShaderRegister = 1;
    fx_params[2].Descriptor.RegisterSpace = 0;
    fx_params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    fx_params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    fx_params[3].DescriptorTable.NumDescriptorRanges = 1;
    fx_params[3].DescriptorTable.pDescriptorRanges = &fx_srvs;
    fx_params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC fx_samps[6];
    for (UINT i = 0; i < 6; i++) fx_samps[i] = make_linear_sampler(i, 1, D3D12_TEXTURE_ADDRESS_MODE_CLAMP);
    D3D12_ROOT_SIGNATURE_DESC fx_desc;
    memset(&fx_desc, 0, sizeof(fx_desc));
    fx_desc.NumParameters = 4;
    fx_desc.pParameters = fx_params;
    fx_desc.NumStaticSamplers = 6;
    fx_desc.pStaticSamplers = fx_samps;
    ctx->rs_effect = create_rs(ctx->device, &fx_desc, err, err_cap);
    return ctx->rs_effect != NULL;
}

// ---- ID3D12PipelineLibrary disk cache ----

typedef struct {
    uint64_t magic;
    uint32_t version;
    uint32_t flags; // bit 0: using_warp
    uint32_t vendor_id;
    uint32_t device_id;
    uint32_t subsys_id;
    uint32_t revision;
    uint64_t shader_digest;
    uint64_t len;
    uint64_t checksum;
} ZrPsoLibHeader;

_Static_assert(sizeof(ZrPsoLibHeader) == 56, "ZrPsoLibHeader size mismatch");

static void ascii_to_wide(const char *src, WCHAR *dst, size_t cap) {
    if (!dst || cap == 0) return;
    size_t i = 0;
    if (src) {
        for (; i + 1 < cap && src[i] != '\0'; i++) {
            dst[i] = (WCHAR)(unsigned char)src[i];
        }
    }
    dst[i] = L'\0';
}

static uint32_t rs_tag_id(const zr_d3d12 *ctx, const ID3D12RootSignature *rs) {
    if (!ctx || !rs) return 0u;
    if (rs == ctx->rs_main) return 1u;
    if (rs == ctx->rs_copy) return 2u;
    if (rs == ctx->rs_effect) return 3u;
    if (rs == ctx->rs_compute) return 4u;
    return 0u;
}

static uint64_t bc_hash(const ZrBytecode *bc) {
    static const uint8_t empty = 0;
    if (!bc || !bc->bytes || bc->len == 0) return zr_d3d12_fnv1a64(&empty, 0, 0);
    return zr_d3d12_fnv1a64(bc->bytes, bc->len, 0);
}

static void pso_lib_key_gfx(const char *tag, uint32_t rs_id, DXGI_FORMAT fmt, int blend_mode,
                            const ZrBytecode *vs, const ZrBytecode *ps,
                            WCHAR *out_wkey, size_t out_cap) {
    char ascii[128];
    snprintf(ascii, sizeof(ascii), "g-%s-%u-%u-%d-%016llx-%llx-%016llx-%llx",
             tag ? tag : "gfx",
             (unsigned)rs_id,
             (unsigned)fmt,
             blend_mode,
             (unsigned long long)bc_hash(vs),
             (unsigned long long)(vs ? vs->len : 0),
             (unsigned long long)bc_hash(ps),
             (unsigned long long)(ps ? ps->len : 0));
    ascii_to_wide(ascii, out_wkey, out_cap);
}

static void pso_lib_key_cs(const char *tag, uint32_t rs_id, const ZrBytecode *cs,
                           WCHAR *out_wkey, size_t out_cap) {
    char ascii[128];
    snprintf(ascii, sizeof(ascii), "c-%s-%u-%016llx-%llx",
             tag ? tag : "cs",
             (unsigned)rs_id,
             (unsigned long long)bc_hash(cs),
             (unsigned long long)(cs ? cs->len : 0));
    ascii_to_wide(ascii, out_wkey, out_cap);
}

static uint64_t compute_base_shader_digest(const zr_d3d12 *ctx) {
    uint64_t h = 14695981039346656037ull;
    for (int i = 0; i < ZR_D3D12_BASE_SHADERS; i++) {
        const ZrBaseShader *b = &zr_d3d12_base_shaders[i];
        const ZrBytecode *bc = (const ZrBytecode *)((const uint8_t *)ctx + b->out);
        uint64_t len = (uint64_t)bc->len;
        h = zr_d3d12_fnv1a64(b->tag, strlen(b->tag), h);
        h = zr_d3d12_fnv1a64(&len, sizeof(len), h);
        if (bc->bytes && bc->len > 0) {
            h = zr_d3d12_fnv1a64(bc->bytes, bc->len, h);
        }
    }
    return h;
}

static size_t pso_lib_filename(uint32_t vendor_id, uint32_t device_id, uint32_t subsys_id,
                               uint32_t revision, uint64_t shader_digest, char *out, size_t cap) {
    if (!out || cap == 0) return 0;
    int n = snprintf(out, cap, "zrowui-pso-v%u-%04x-%04x-%08x-%02x-%016llx.bin",
                     ZR_D3D12_PSO_LIB_VERSION,
                     (unsigned)vendor_id,
                     (unsigned)device_id,
                     (unsigned)subsys_id,
                     (unsigned)revision,
                     (unsigned long long)shader_digest);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return 0;
    }
    return (size_t)n;
}

static bool pso_lib_path(const char *cache_dir, uint32_t vendor_id, uint32_t device_id,
                         uint32_t subsys_id, uint32_t revision, uint64_t shader_digest,
                         char *out, size_t cap) {
    if (!out || cap == 0) return false;
    if (!cache_dir || cache_dir[0] == '\0') {
        out[0] = '\0';
        return false;
    }
    char fname[96];
    if (pso_lib_filename(vendor_id, device_id, subsys_id, revision, shader_digest, fname, sizeof(fname)) == 0) {
        out[0] = '\0';
        return false;
    }
    size_t dlen = strlen(cache_dir);
    bool has_sep = (dlen > 0 && (cache_dir[dlen - 1] == '\\' || cache_dir[dlen - 1] == '/'));
    int n = snprintf(out, cap, has_sep ? "%s%s" : "%s\\%s", cache_dir, fname);
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return false;
    }
    return true;
}

static bool pso_lib_read_file(const char *path, uint32_t flags, uint32_t vendor_id, uint32_t device_id,
                              uint32_t subsys_id, uint32_t revision, uint64_t shader_digest,
                              uint8_t **out_blob, size_t *out_len, bool *out_corrupt) {
    *out_blob = NULL;
    *out_len = 0;
    *out_corrupt = false;
    WCHAR wpath[1280];
    if (!utf8_to_wide(path, wpath, 1280)) return false;
    HANDLE f = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (f == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION fi;
    LARGE_INTEGER fsz;
    if (!GetFileInformationByHandle(f, &fi) || (fi.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !GetFileSizeEx(f, &fsz) || fsz.QuadPart < (LONGLONG)sizeof(ZrPsoLibHeader) ||
        fsz.QuadPart > (LONGLONG)(sizeof(ZrPsoLibHeader) + ZR_D3D12_PSO_LIB_MAX_BYTES)) {
        CloseHandle(f);
        *out_corrupt = true;
        return false;
    }
    ZrPsoLibHeader hdr;
    DWORD rd = 0;
    BOOL ok = ReadFile(f, &hdr, (DWORD)sizeof(hdr), &rd, NULL);
    if (!ok || rd != sizeof(hdr) || hdr.magic != ZR_D3D12_PSO_LIB_MAGIC ||
        hdr.version != ZR_D3D12_PSO_LIB_VERSION || hdr.flags != flags ||
        hdr.vendor_id != vendor_id || hdr.device_id != device_id ||
        hdr.subsys_id != subsys_id || hdr.revision != revision ||
        hdr.shader_digest != shader_digest ||
        hdr.len == 0 || hdr.len > ZR_D3D12_PSO_LIB_MAX_BYTES ||
        (LONGLONG)(sizeof(hdr) + hdr.len) != fsz.QuadPart) {
        CloseHandle(f);
        *out_corrupt = true;
        return false;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)hdr.len);
    if (!buf) {
        CloseHandle(f);
        return false;
    }
    size_t got = 0;
    while (got < (size_t)hdr.len) {
        DWORD chunk = (DWORD)((hdr.len - got) > (16ull << 20) ? (16ull << 20) : (hdr.len - got));
        if (!ReadFile(f, buf + got, chunk, &rd, NULL) || rd == 0) {
            free(buf);
            CloseHandle(f);
            *out_corrupt = true;
            return false;
        }
        got += rd;
    }
    CloseHandle(f);
    if (zr_d3d12_fnv1a64(buf, (size_t)hdr.len, 0) != hdr.checksum) {
        free(buf);
        *out_corrupt = true;
        return false;
    }
    *out_blob = buf;
    *out_len = (size_t)hdr.len;
    return true;
}

static void pso_lib_init(zr_d3d12 *ctx) {
    if (!ctx || !ctx->device || !ctx->adapter || ctx->cache_dir[0] == '\0') return;
    uint64_t t0 = zr_d3d12_now_ns();
    ID3D12Device1 *dev1 = NULL;
    HRESULT hr = IUnknown_QueryInterface((IUnknown *)ctx->device, &ZR_IID_ID3D12Device1, (void **)&dev1);
    if (FAILED(hr) || !dev1) {
        ctx->pso_lib_archive = ZR_D3D12_ARCHIVE_NONE;
        ctx->pso_lib_init_ns = zr_d3d12_now_ns() - t0;
        return;
    }
    DXGI_ADAPTER_DESC1 desc;
    memset(&desc, 0, sizeof(desc));
    if (FAILED(IDXGIAdapter1_GetDesc1(ctx->adapter, &desc))) {
        ZR_RELEASE(dev1);
        ctx->pso_lib_archive = ZR_D3D12_ARCHIVE_NONE;
        ctx->pso_lib_init_ns = zr_d3d12_now_ns() - t0;
        return;
    }
    uint32_t flags = ctx->using_warp ? 1u : 0u;
    uint64_t shader_digest = compute_base_shader_digest(ctx);
    ctx->pso_lib_flags = flags;
    ctx->pso_lib_vendor_id = desc.VendorId;
    ctx->pso_lib_device_id = desc.DeviceId;
    ctx->pso_lib_subsys_id = desc.SubSysId;
    ctx->pso_lib_revision = desc.Revision;
    ctx->pso_lib_shader_digest = shader_digest;

    if (!pso_lib_path(ctx->cache_dir, desc.VendorId, desc.DeviceId, desc.SubSysId,
                      desc.Revision, shader_digest, ctx->pso_lib_path, sizeof(ctx->pso_lib_path))) {
        ZR_RELEASE(dev1);
        ctx->pso_lib_archive = ZR_D3D12_ARCHIVE_NONE;
        ctx->pso_lib_init_ns = zr_d3d12_now_ns() - t0;
        return;
    }

    uint8_t *blob = NULL;
    size_t blob_len = 0;
    bool corrupt = false;
    bool have_blob = pso_lib_read_file(ctx->pso_lib_path, flags, desc.VendorId, desc.DeviceId,
                                       desc.SubSysId, desc.Revision, shader_digest,
                                       &blob, &blob_len, &corrupt);
    ID3D12PipelineLibrary *lib = NULL;
    uint32_t archive = corrupt ? ZR_D3D12_ARCHIVE_CORRUPT : ZR_D3D12_ARCHIVE_MISS;
    if (have_blob && blob && blob_len > 0) {
        hr = ID3D12Device1_CreatePipelineLibrary(dev1, blob, (SIZE_T)blob_len,
                                                 &ZR_IID_ID3D12PipelineLibrary, (void **)&lib);
        if (SUCCEEDED(hr) && lib) {
            ctx->pso_lib = lib;
            ctx->pso_lib_blob = blob;
            ctx->pso_lib_blob_len = blob_len;
            ctx->pso_lib_bytes = (uint64_t)blob_len;
            archive = ZR_D3D12_ARCHIVE_HIT;
        } else {
            free(blob);
            blob = NULL;
            blob_len = 0;
            archive = ZR_D3D12_ARCHIVE_CORRUPT;
            if (hr != D3D12_ERROR_DRIVER_VERSION_MISMATCH && hr != D3D12_ERROR_ADAPTER_NOT_FOUND) {
                ctx->pso_lib_load_errors++;
            }
        }
    }
    if (!ctx->pso_lib) {
        hr = ID3D12Device1_CreatePipelineLibrary(dev1, NULL, 0,
                                                 &ZR_IID_ID3D12PipelineLibrary, (void **)&lib);
        if (SUCCEEDED(hr) && lib) {
            ctx->pso_lib = lib;
        } else {
            ctx->pso_lib_load_errors++;
        }
    }
    ZR_RELEASE(dev1);
    ctx->pso_lib_archive = archive;
    ctx->pso_lib_init_ns = zr_d3d12_now_ns() - t0;
}

static void pso_lib_save(zr_d3d12 *ctx) {
    if (!ctx || !ctx->pso_lib || ctx->pso_lib_path[0] == '\0') return;
    EnterCriticalSection(&ctx->pso_lib_lock);
    if (!ctx->pso_lib_dirty) {
        LeaveCriticalSection(&ctx->pso_lib_lock);
        return;
    }
    uint64_t t0 = zr_d3d12_now_ns();
    SIZE_T sz = ID3D12PipelineLibrary_GetSerializedSize(ctx->pso_lib);
    if (sz == 0 || (uint64_t)sz > ZR_D3D12_PSO_LIB_MAX_BYTES) {
        ctx->pso_lib_dirty = false;
        LeaveCriticalSection(&ctx->pso_lib_lock);
        return;
    }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        LeaveCriticalSection(&ctx->pso_lib_lock);
        return;
    }
    HRESULT hr = ID3D12PipelineLibrary_Serialize(ctx->pso_lib, buf, sz);
    if (FAILED(hr)) {
        free(buf);
        ctx->pso_lib_load_errors++;
        LeaveCriticalSection(&ctx->pso_lib_lock);
        return;
    }
    ctx->pso_lib_dirty = false;
    LeaveCriticalSection(&ctx->pso_lib_lock);

    zr_d3d12_ensure_dir(ctx->cache_dir);
    char tmp_path[1360];
    WCHAR wfinal[1280], wtmp[1360];
    BOOL moved = FALSE;
    if (utf8_to_wide(ctx->pso_lib_path, wfinal, 1280)) {
        HANDLE f = INVALID_HANDLE_VALUE;
        for (int attempt = 0; attempt < 8; attempt++) {
            LONG seq = InterlockedIncrement(&g_cache_tmp_seq);
            int tn = snprintf(tmp_path, sizeof(tmp_path), "%s.%lu.%lu.%ld.tmp",
                              ctx->pso_lib_path,
                              (unsigned long)GetCurrentProcessId(),
                              (unsigned long)GetCurrentThreadId(),
                              (long)seq);
            if (tn <= 0 || (size_t)tn >= sizeof(tmp_path)) break;
            if (!utf8_to_wide(tmp_path, wtmp, 1360)) break;
            f = CreateFileW(wtmp, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            if (f != INVALID_HANDLE_VALUE) break;
            if (GetLastError() != ERROR_FILE_EXISTS) break;
        }
        if (f != INVALID_HANDLE_VALUE) {
            ZrPsoLibHeader hdr;
            hdr.magic = ZR_D3D12_PSO_LIB_MAGIC;
            hdr.version = ZR_D3D12_PSO_LIB_VERSION;
            hdr.flags = ctx->pso_lib_flags;
            hdr.vendor_id = ctx->pso_lib_vendor_id;
            hdr.device_id = ctx->pso_lib_device_id;
            hdr.subsys_id = ctx->pso_lib_subsys_id;
            hdr.revision = ctx->pso_lib_revision;
            hdr.shader_digest = ctx->pso_lib_shader_digest;
            hdr.len = (uint64_t)sz;
            hdr.checksum = zr_d3d12_fnv1a64(buf, (size_t)sz, 0);
            DWORD wr = 0;
            BOOL ok = WriteFile(f, &hdr, (DWORD)sizeof(hdr), &wr, NULL) && wr == sizeof(hdr);
            size_t sent = 0;
            while (ok && sent < (size_t)sz) {
                DWORD chunk = (DWORD)(((size_t)sz - sent) > (16ull << 20) ? (16ull << 20) : ((size_t)sz - sent));
                ok = WriteFile(f, buf + sent, chunk, &wr, NULL) && wr == chunk;
                sent += wr;
            }
            CloseHandle(f);
            if (ok) {
                moved = MoveFileExW(wtmp, wfinal, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            }
            if (!moved) {
                DeleteFileW(wtmp);
            }
        }
    }
    free(buf);
    uint64_t dt = zr_d3d12_now_ns() - t0;
    EnterCriticalSection(&ctx->pso_lib_lock);
    if (moved) {
        ctx->pso_lib_bytes = (uint64_t)sz;
    } else {
        ctx->pso_lib_dirty = true;
        ctx->pso_lib_load_errors++;
    }
    ctx->pso_lib_save_ns = dt;
    LeaveCriticalSection(&ctx->pso_lib_lock);
}

static void pso_lib_store_locked(zr_d3d12 *ctx, const WCHAR *wkey, ID3D12PipelineState *pso) {
    HRESULT shr = ID3D12PipelineLibrary_StorePipeline(ctx->pso_lib, wkey, pso);
    if (SUCCEEDED(shr)) {
        ctx->pso_lib_stores++;
        ctx->pso_lib_dirty = true;
    } else if (shr != E_INVALIDARG) {
        ctx->pso_lib_load_errors++;
    }
}

static void pso_lib_on_warmup_group_done(zr_d3d12 *ctx) {
    if (InterlockedIncrement(&ctx->pipe_groups_done) == ZR_D3D12_PIPE_GROUPS) {
        pso_lib_save(ctx);
    }
}

// ---- Graphics & Compute PSO builders ----

static ID3D12PipelineState *build_gfx_pso(zr_d3d12 *ctx, const char *tag, ID3D12RootSignature *rs,
                                          const ZrBytecode *vs, const ZrBytecode *ps,
                                          DXGI_FORMAT fmt, int blend_mode, char *err, size_t err_cap) {
    // blend_mode: 0 = opaque (disabled), 1 = premul src-over, 2 = dual-source replace
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d;
    memset(&d, 0, sizeof(d));
    d.pRootSignature = rs;
    d.VS.pShaderBytecode = vs->bytes;
    d.VS.BytecodeLength = vs->len;
    d.PS.pShaderBytecode = ps->bytes;
    d.PS.BytecodeLength = ps->len;

    d.BlendState.AlphaToCoverageEnable = FALSE;
    d.BlendState.IndependentBlendEnable = FALSE;
    D3D12_RENDER_TARGET_BLEND_DESC *rt = &d.BlendState.RenderTarget[0];
    rt->RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    if (blend_mode == 1) {
        rt->BlendEnable = TRUE;
        rt->SrcBlend = D3D12_BLEND_ONE;
        rt->DestBlend = D3D12_BLEND_INV_SRC_ALPHA;
        rt->BlendOp = D3D12_BLEND_OP_ADD;
        rt->SrcBlendAlpha = D3D12_BLEND_ONE;
        rt->DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
        rt->BlendOpAlpha = D3D12_BLEND_OP_ADD;
    } else if (blend_mode == 2) {
        rt->BlendEnable = TRUE;
        rt->SrcBlend = D3D12_BLEND_ONE;
        rt->DestBlend = D3D12_BLEND_INV_SRC1_COLOR;
        rt->BlendOp = D3D12_BLEND_OP_ADD;
        rt->SrcBlendAlpha = D3D12_BLEND_ONE;
        rt->DestBlendAlpha = D3D12_BLEND_INV_SRC1_ALPHA;
        rt->BlendOpAlpha = D3D12_BLEND_OP_ADD;
    } else {
        rt->BlendEnable = FALSE;
    }

    d.SampleMask = UINT_MAX;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.DepthStencilState.DepthEnable = FALSE;
    d.DepthStencilState.StencilEnable = FALSE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = 1;
    d.RTVFormats[0] = fmt;
    d.SampleDesc.Count = 1;

    WCHAR wkey[128];
    ID3D12PipelineState *pso = NULL;
    if (ctx->pso_lib) {
        pso_lib_key_gfx(tag, rs_tag_id(ctx, rs), fmt, blend_mode, vs, ps, wkey, 128);
        EnterCriticalSection(&ctx->pso_lib_lock);
        uint64_t t0 = zr_d3d12_now_ns();
        HRESULT lhr = ID3D12PipelineLibrary_LoadGraphicsPipeline(ctx->pso_lib, wkey, &d,
                                                                 &IID_ID3D12PipelineState, (void **)&pso);
        uint64_t load_dt = zr_d3d12_now_ns() - t0;
        ctx->pso_lib_load_ns += load_dt;
        if (SUCCEEDED(lhr) && pso) {
            ctx->pso_lib_hits++;
            LeaveCriticalSection(&ctx->pso_lib_lock);
            return pso;
        }
        pso = NULL;
        ctx->pso_lib_misses++;
        if (lhr != E_INVALIDARG) {
            ctx->pso_lib_load_errors++;
        }
        LeaveCriticalSection(&ctx->pso_lib_lock);
    }

    uint64_t tc0 = zr_d3d12_now_ns();
    HRESULT hr = ID3D12Device_CreateGraphicsPipelineState(ctx->device, &d, &IID_ID3D12PipelineState, (void **)&pso);
    uint64_t create_dt = zr_d3d12_now_ns() - tc0;
    EnterCriticalSection(&ctx->pso_lib_lock);
    ctx->pso_lib_create_ns += create_dt;
    if (SUCCEEDED(hr) && pso && ctx->pso_lib) {
        pso_lib_store_locked(ctx, wkey, pso);
    }
    LeaveCriticalSection(&ctx->pso_lib_lock);
    if (FAILED(hr) || !pso) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateGraphicsPipelineState failed", hr);
        return NULL;
    }
    return pso;
}

static ID3D12PipelineState *build_cs_pso(zr_d3d12 *ctx, const char *tag, const ZrBytecode *cs, char *err, size_t err_cap) {
    D3D12_COMPUTE_PIPELINE_STATE_DESC d;
    memset(&d, 0, sizeof(d));
    d.pRootSignature = ctx->rs_compute;
    d.CS.pShaderBytecode = cs->bytes;
    d.CS.BytecodeLength = cs->len;

    WCHAR wkey[128];
    ID3D12PipelineState *pso = NULL;
    if (ctx->pso_lib) {
        pso_lib_key_cs(tag, rs_tag_id(ctx, ctx->rs_compute), cs, wkey, 128);
        EnterCriticalSection(&ctx->pso_lib_lock);
        uint64_t t0 = zr_d3d12_now_ns();
        HRESULT lhr = ID3D12PipelineLibrary_LoadComputePipeline(ctx->pso_lib, wkey, &d,
                                                                &IID_ID3D12PipelineState, (void **)&pso);
        uint64_t load_dt = zr_d3d12_now_ns() - t0;
        ctx->pso_lib_load_ns += load_dt;
        if (SUCCEEDED(lhr) && pso) {
            ctx->pso_lib_hits++;
            LeaveCriticalSection(&ctx->pso_lib_lock);
            return pso;
        }
        pso = NULL;
        ctx->pso_lib_misses++;
        if (lhr != E_INVALIDARG) {
            ctx->pso_lib_load_errors++;
        }
        LeaveCriticalSection(&ctx->pso_lib_lock);
    }

    uint64_t tc0 = zr_d3d12_now_ns();
    HRESULT hr = ID3D12Device_CreateComputePipelineState(ctx->device, &d, &IID_ID3D12PipelineState, (void **)&pso);
    uint64_t create_dt = zr_d3d12_now_ns() - tc0;
    EnterCriticalSection(&ctx->pso_lib_lock);
    ctx->pso_lib_create_ns += create_dt;
    if (SUCCEEDED(hr) && pso && ctx->pso_lib) {
        pso_lib_store_locked(ctx, wkey, pso);
    }
    LeaveCriticalSection(&ctx->pso_lib_lock);
    if (FAILED(hr) || !pso) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateComputePipelineState failed", hr);
        return NULL;
    }
    return pso;
}

static void notify_pipe_wake(zr_d3d12 *ctx) {
    uint64_t wf = atomic_load_explicit(&ctx->pipe_wake_fn, memory_order_seq_cst);
    if (wf != 0u) {
        void (*wake_fn)(void) = (void (*)(void))(uintptr_t)wf;
        wake_fn();
    }
}

static DWORD WINAPI make_general(LPVOID p) {
    zr_d3d12 *ctx = p;
    ctx->pso_general = build_gfx_pso(ctx, "general", ctx->rs_main, &ctx->bc_render_vs, &ctx->bc_render_ps_general, DXGI_FORMAT_B8G8R8A8_UNORM, 1, NULL, 0);
    atomic_store_explicit(&ctx->pipe_ready[ZR_D3D12_PIPES_GENERAL], 1, memory_order_seq_cst);
    notify_pipe_wake(ctx);
    pso_lib_on_warmup_group_done(ctx);
    return 0;
}

static DWORD WINAPI make_replace(LPVOID p) {
    zr_d3d12 *ctx = p;
    ctx->pso_replace = build_gfx_pso(ctx, "replace", ctx->rs_main, &ctx->bc_render_vs, &ctx->bc_render_ps_replace, DXGI_FORMAT_B8G8R8A8_UNORM, 2, NULL, 0);
    atomic_store_explicit(&ctx->pipe_ready[ZR_D3D12_PIPES_REPLACE], 1, memory_order_seq_cst);
    notify_pipe_wake(ctx);
    pso_lib_on_warmup_group_done(ctx);
    return 0;
}

static DWORD WINAPI make_effects(LPVOID p) {
    zr_d3d12 *ctx = p;
    ctx->pso_halve = build_cs_pso(ctx, "halve", &ctx->bc_halve_cs, NULL, 0);
    ctx->pso_fx6a_down = build_cs_pso(ctx, "fx6a_down", &ctx->bc_fx6a_down_cs, NULL, 0);
    ctx->pso_fx6a_gaussian = build_cs_pso(ctx, "fx6a_gauss", &ctx->bc_fx6a_gaussian_cs, NULL, 0);
    ctx->pso_fx6a_copy = build_gfx_pso(ctx, "copy", ctx->rs_copy, &ctx->bc_fx6a_vs, &ctx->bc_fx6a_copy_ps, DXGI_FORMAT_B8G8R8A8_UNORM, 0, NULL, 0);
    atomic_store_explicit(&ctx->pipe_ready[ZR_D3D12_PIPES_EFFECTS], 1, memory_order_seq_cst);
    notify_pipe_wake(ctx);
    pso_lib_on_warmup_group_done(ctx);
    return 0;
}

// Whether the thread of the group has ended, waiting for it if asked to. A pipeline that could not be made is NULL then.
bool zr_d3d12_pipes_ready(zr_d3d12 *ctx, int group, bool wait) {
    if (atomic_load_explicit(&ctx->pipe_ready[group], memory_order_seq_cst) != 0) return true;
    HANDLE t = ctx->pipe_threads[group];
    if (!t) return true;
    if (WaitForSingleObject(t, wait ? INFINITE : 0) == WAIT_OBJECT_0) {
        atomic_store_explicit(&ctx->pipe_ready[group], 1, memory_order_seq_cst);
        return true;
    }
    return false;
}

int32_t zr_d3d12_pipes_ready_for(zr_d3d12 *ctx, const zr_d3d12_batch *batches, uint64_t nbatches, uint32_t has_effects, uint64_t wake_fn) {
    if (!ctx) return 0;
    if (nbatches > 0u && !batches) return 0;
    bool general = false, replace = false, has_img = false;
    bool plain = !atomic_load_explicit(&ctx->pipes_sync, memory_order_acquire);
    for (uint64_t b = 0; b < nbatches; b++) {
        const zr_d3d12_batch *x = &batches[b];
        if (x->count == 0) continue;
        if (x->image != 0) has_img = true;
        if (x->pclass & ZR_D3D12_CLASS_REPLACE) { replace = true; continue; }
        if ((x->pclass & ZR_D3D12_SPEC_FLAG) && (x->pclass & 255u) == ZR_D3D12_CLASS_OPAQUE) continue;
        general = true;
        if (!(x->pclass & ZR_D3D12_SPEC_FLAG) || !(x->pclass & ZR_D3D12_CLASS_PLAIN) || x->image != 0) plain = false;
    }
    if (plain) general = false;
    const bool effects = (has_effects != 0u) || has_img;
    if (!general && !replace && !effects) return 1;
    if (wake_fn != 0u) {
        atomic_store_explicit(&ctx->pipe_wake_fn, wake_fn, memory_order_seq_cst);
    }
    if ((general && !zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_GENERAL, false)) ||
        (replace && !zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_REPLACE, false)) ||
        (effects && !zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_EFFECTS, false))) {
        return 0;
    }
    return 1;
}

ID3D12PipelineState *zr_d3d12_ensure_replace_pso(zr_d3d12 *ctx, DXGI_FORMAT fmt) {
    bool wide = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT);
    if (!wide) zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_REPLACE, true);
    ID3D12PipelineState *cur = wide ? ctx->pso_wide_replace : ctx->pso_replace;
    if (cur) return cur;
    EnterCriticalSection(&ctx->pipe_lock);
    cur = wide ? ctx->pso_wide_replace : ctx->pso_replace;
    if (!cur && ctx->bc_render_vs.bytes && ctx->bc_render_ps_replace.bytes) {
        char err[256] = {0};
        cur = build_gfx_pso(ctx, "replace", ctx->rs_main, &ctx->bc_render_vs, &ctx->bc_render_ps_replace, fmt, 2, err, sizeof(err));
        if (wide) ctx->pso_wide_replace = cur;
        else ctx->pso_replace = cur;
    }
    LeaveCriticalSection(&ctx->pipe_lock);
    return cur;
}

ID3D12PipelineState *zr_d3d12_ensure_copy_pso(zr_d3d12 *ctx, DXGI_FORMAT fmt) {
    bool wide = (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT);
    zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_EFFECTS, true);
    ID3D12PipelineState *cur = wide ? ctx->pso_fx6a_copy_wide : ctx->pso_fx6a_copy;
    if (cur) return cur;
    EnterCriticalSection(&ctx->pipe_lock);
    cur = wide ? ctx->pso_fx6a_copy_wide : ctx->pso_fx6a_copy;
    if (!cur && ctx->bc_fx6a_vs.bytes && ctx->bc_fx6a_copy_ps.bytes) {
        char err[256] = {0};
        cur = build_gfx_pso(ctx, "copy", ctx->rs_copy, &ctx->bc_fx6a_vs, &ctx->bc_fx6a_copy_ps, fmt, 0, err, sizeof(err));
        if (wide) ctx->pso_fx6a_copy_wide = cur;
        else ctx->pso_fx6a_copy = cur;
    }
    LeaveCriticalSection(&ctx->pipe_lock);
    return cur;
}

static ID3D12PipelineState *build_variant_sync(zr_d3d12 *ctx, uint32_t m) {
    if (m == ZR_D3D12_CLASS_OPAQUE) return ctx->pso_core;
    if (m < 64u && (ctx->pipes_fail_mask & (1ull << m)) != 0) {
        InterlockedIncrement(&ctx->pipes_failed);
        return NULL;
    }
    static const char *const names[7] = {
        "SPIRV_CROSS_CONSTANT_ID_0",
        "SPIRV_CROSS_CONSTANT_ID_1",
        "SPIRV_CROSS_CONSTANT_ID_2",
        "SPIRV_CROSS_CONSTANT_ID_3",
        "SPIRV_CROSS_CONSTANT_ID_4",
        "SPIRV_CROSS_CONSTANT_ID_5",
        "SPIRV_CROSS_CONSTANT_ID_6",
    };
    const uint32_t bits[7] = { 1u, 2u, 4u, 8u, 16u, 32u, 128u };
    D3D_SHADER_MACRO macros[8];
    for (int i = 0; i < 7; i++) {
        macros[i].Name = names[i];
        macros[i].Definition = (m & bits[i]) ? "true" : "false";
    }
    macros[7].Name = NULL;
    macros[7].Definition = NULL;

    size_t len = 0;
    const char *src = zr_d3d12_hlsl_render_frag(&len);
    char tag[32];
    snprintf(tag, sizeof(tag), "ps_v%u", m);
    ZrBytecode bc;
    char err[256] = {0};
    if (!zr_d3d12_compile_cached(ctx->cache_dir, tag, src, len, "ps", "ps_5_1", macros, &bc, NULL, err, sizeof(err))) {
        InterlockedIncrement(&ctx->pipes_failed);
        return NULL;
    }
    int blend = (m & ZR_D3D12_CLASS_OPAQUE) ? 0 : 1;
    ID3D12PipelineState *pso = build_gfx_pso(ctx, tag, ctx->rs_main, &ctx->bc_render_vs, &bc, DXGI_FORMAT_B8G8R8A8_UNORM, blend, err, sizeof(err));
    bc_free(&bc);
    if (pso) InterlockedIncrement(&ctx->pipes_built);
    else InterlockedIncrement(&ctx->pipes_failed);
    return pso;
}

// `plain`: the whole frame is of CLASS_PLAIN. To change the pipeline between two batches costs more than the small shader saves.
ID3D12PipelineState *zr_d3d12_pipeline_for(zr_d3d12 *ctx, uint32_t pclass, DXGI_FORMAT fmt, bool plain) {
    if (pclass & ZR_D3D12_CLASS_REPLACE) return zr_d3d12_ensure_replace_pso(ctx, fmt);
    if (fmt == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        if (!ctx->pso_wide_general) {
            EnterCriticalSection(&ctx->pipe_lock);
            if (!ctx->pso_wide_general) {
                char err[256] = {0};
                ctx->pso_wide_general = build_gfx_pso(ctx, "general", ctx->rs_main, &ctx->bc_render_vs, &ctx->bc_render_ps_general, fmt, 1, err, sizeof(err));
            }
            LeaveCriticalSection(&ctx->pipe_lock);
        }
        return ctx->pso_wide_general;
    }
    uint32_t m = pclass & 255u;
    if ((pclass & ZR_D3D12_SPEC_FLAG) && m == ZR_D3D12_CLASS_OPAQUE) return ctx->pso_core;
    if (plain) return ctx->pso_plain;
    zr_d3d12_pipes_ready(ctx, ZR_D3D12_PIPES_GENERAL, true);
    if (!(pclass & ZR_D3D12_SPEC_FLAG)) return ctx->pso_general;
    int st = atomic_load_explicit(&ctx->variant_state[m], memory_order_acquire);
    if (st == 2) return ctx->pso_variants[m];
    if (st == 3 || !atomic_load_explicit(&ctx->pipes_sync, memory_order_acquire)) {
        InterlockedIncrement(&ctx->pipes_fallbacks);
        return ctx->pso_general;
    }
    EnterCriticalSection(&ctx->pipe_lock);
    st = atomic_load_explicit(&ctx->variant_state[m], memory_order_relaxed);
    if (st == 2) {
        ID3D12PipelineState *p = ctx->pso_variants[m];
        LeaveCriticalSection(&ctx->pipe_lock);
        return p;
    }
    if (st == 0 && atomic_load_explicit(&ctx->pipes_sync, memory_order_relaxed)) {
        ID3D12PipelineState *p = build_variant_sync(ctx, m);
        ctx->pso_variants[m] = p;
        atomic_store_explicit(&ctx->variant_state[m], p ? 2 : 3, memory_order_release);
        LeaveCriticalSection(&ctx->pipe_lock);
        if (p) return p;
    } else {
        LeaveCriticalSection(&ctx->pipe_lock);
    }
    InterlockedIncrement(&ctx->pipes_fallbacks);
    return ctx->pso_general;
}

void zr_d3d12_pipelines_configure(zr_d3d12 *ctx, int32_t sync, uint64_t fail_mask) {
    if (!ctx) return;
    EnterCriticalSection(&ctx->pipe_lock);
    atomic_store_explicit(&ctx->pipes_sync, sync != 0 ? 1 : 0, memory_order_release);
    ctx->pipes_fail_mask = fail_mask;
    LeaveCriticalSection(&ctx->pipe_lock);
}

void zr_d3d12_pipelines_wait(zr_d3d12 *ctx) {
    (void)ctx;
}

void zr_d3d12_pipeline_stats(zr_d3d12 *ctx, uint32_t *built, uint32_t *failed, uint32_t *fallbacks) {
    if (!ctx) return;
    if (built) *built = (uint32_t)InterlockedCompareExchange(&ctx->pipes_built, 0, 0);
    if (failed) *failed = (uint32_t)InterlockedCompareExchange(&ctx->pipes_failed, 0, 0);
    if (fallbacks) *fallbacks = (uint32_t)InterlockedCompareExchange(&ctx->pipes_fallbacks, 0, 0);
}

void zr_d3d12_pso_cache_stats_get(zr_d3d12 *ctx, zr_d3d12_pso_cache_stats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!ctx) return;
    EnterCriticalSection(&ctx->pso_lib_lock);
    out->enabled = ctx->pso_lib ? 1u : 0u;
    out->archive = ctx->pso_lib_archive;
    out->hits = ctx->pso_lib_hits;
    out->misses = ctx->pso_lib_misses;
    out->stores = ctx->pso_lib_stores;
    out->errors = ctx->pso_lib_load_errors;
    out->bytes = ctx->pso_lib_bytes;
    out->init_ns = ctx->pso_lib_init_ns;
    out->load_ns = ctx->pso_lib_load_ns;
    out->create_ns = ctx->pso_lib_create_ns;
    out->save_ns = ctx->pso_lib_save_ns;
    LeaveCriticalSection(&ctx->pso_lib_lock);
}

// ---- DirectComposition lazy init ----

bool zr_d3d12_ensure_dcomp(zr_d3d12 *ctx) {
    if (ctx->dcomp) return true;
    const ZrD3D12Api *api = zr_d3d12_get_api();
    ensure_dcomp_api();
    if (!api->create_dcomp) return false;
    ZrDCompDevice *dev = NULL;
    HRESULT hr = api->create_dcomp(NULL, &ZR_IID_IDCompositionDevice, (void **)&dev);
    if (FAILED(hr) || !dev) return false;
    ctx->dcomp = dev;
    return true;
}

const ZrBaseShader zr_d3d12_base_shaders[ZR_D3D12_BASE_SHADERS] = {
    { "render_vs", zr_d3d12_hlsl_render_vert, "vs", "vs_5_1", offsetof(zr_d3d12, bc_render_vs) },
    { "render_ps", zr_d3d12_hlsl_render_frag, "ps", "ps_5_1", offsetof(zr_d3d12, bc_render_ps_general) },
    { "render_core_ps", zr_d3d12_hlsl_render_core_frag, "ps_core", "ps_5_1", offsetof(zr_d3d12, bc_render_ps_core) },
    { "render_replace_ps", zr_d3d12_hlsl_render_replace_frag, "ps_replace", "ps_5_1", offsetof(zr_d3d12, bc_render_ps_replace) },
    { "render_plain_ps", zr_d3d12_hlsl_render_plain_frag, "ps_plain", "ps_5_1", offsetof(zr_d3d12, bc_render_ps_plain) },
    { "halve_cs", zr_d3d12_hlsl_halve_comp, "halve", "cs_5_1", offsetof(zr_d3d12, bc_halve_cs) },
    { "fx6a_down_cs", zr_d3d12_hlsl_fx6a_down_comp, "fx6a_down", "cs_5_1", offsetof(zr_d3d12, bc_fx6a_down_cs) },
    { "fx6a_gauss_cs", zr_d3d12_hlsl_fx6a_gaussian_comp, "fx6a_gaussian", "cs_5_1", offsetof(zr_d3d12, bc_fx6a_gaussian_cs) },
    { "fx6a_vs", zr_d3d12_hlsl_fx6a_vert, "fx6a_vs", "vs_5_1", offsetof(zr_d3d12, bc_fx6a_vs) },
    { "fx6a_copy_ps", zr_d3d12_hlsl_fx6a_copy_frag, "fx6a_copy", "ps_5_1", offsetof(zr_d3d12, bc_fx6a_copy_ps) },
    { "effect_vs", zr_d3d12_hlsl_effect_vert, "effect_vs", "vs_5_1", offsetof(zr_d3d12, bc_effect_vs) },
};

// ---- Prep background shader warm-up ----

static DWORD WINAPI prep_thread_main(LPVOID param) {
    zr_d3d12_prep *prep = (zr_d3d12_prep *)param;
    if (prep->held) {
        WaitForSingleObject(prep->unhold_event, INFINITE);
    }
    const ZrD3D12Api *api = zr_d3d12_get_api();
    if (!api->ok) {
        EnterCriticalSection(&prep->lock);
        prep->state = ZR_D3D12_PREP_FAILED;
        prep->status = ZR_D3D12_UNAVAILABLE;
        prep->ready_ns = zr_d3d12_now_ns() - prep->t_start_ns;
        zr_d3d12_set_err(prep->err, sizeof(prep->err), "D3D12/DXGI DLLs unavailable");
        LeaveCriticalSection(&prep->lock);
        SetEvent(prep->done_event);
        return 0;
    }
    uint64_t t0 = zr_d3d12_now_ns();
    uint32_t arch = ZR_D3D12_ARCHIVE_NONE;
    uint64_t total_bytes = 0;
    char err[512] = {0};
    bool ok = true;

    for (int i = 0; i < ZR_D3D12_BASE_SHADERS; i++) {
        const ZrBaseShader *b = &zr_d3d12_base_shaders[i];
        size_t len = 0;
        const char *src = b->source(&len);
        ZrBytecode bc;
        uint32_t a = ZR_D3D12_ARCHIVE_NONE;
        if (!zr_d3d12_compile_cached(prep->cache_dir, b->tag, src, len, b->entry, b->profile, NULL, &bc, &a, err, sizeof(err))) {
            ok = false;
            break;
        }
        if (i == 0 || a == ZR_D3D12_ARCHIVE_CORRUPT) arch = a;
        else if (arch == ZR_D3D12_ARCHIVE_HIT && a == ZR_D3D12_ARCHIVE_MISS) arch = a;
        total_bytes += (uint64_t)bc.len;
        bc_free(&bc);
    }
    uint64_t dt = zr_d3d12_now_ns() - t0;
    EnterCriticalSection(&prep->lock);
    prep->library_ns = dt;
    prep->pipeline_ns = 0;
    prep->archive = arch;
    prep->library = g_dxbc ? ZR_D3D12_LIBRARY_PREBUILT : ZR_D3D12_LIBRARY_SOURCE;
    prep->archive_bytes = total_bytes;
    prep->ready_ns = zr_d3d12_now_ns() - prep->t_start_ns;
    if (ok) {
        prep->state = ZR_D3D12_PREP_READY;
        prep->status = ZR_D3D12_OK;
    } else {
        prep->state = ZR_D3D12_PREP_FAILED;
        prep->status = ZR_D3D12_COMPILE;
        zr_d3d12_set_err(prep->err, sizeof(prep->err), err);
    }
    LeaveCriticalSection(&prep->lock);
    SetEvent(prep->done_event);
    return 0;
}

int32_t zr_d3d12_prepare(const char *cache_dir, int32_t held, zr_d3d12_prep **out) {
    if (!out) return ZR_D3D12_INVALID;
    *out = NULL;
    zr_d3d12_prep *prep = (zr_d3d12_prep *)calloc(1, sizeof(*prep));
    if (!prep) return ZR_D3D12_NO_MEMORY;
    prep->refs = 1;
    prep->held = (held != 0);
    prep->state = ZR_D3D12_PREP_PENDING;
    prep->t_start_ns = zr_d3d12_now_ns();
    InitializeCriticalSection(&prep->lock);
    prep->done_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    prep->unhold_event = CreateEventW(NULL, TRUE, held ? FALSE : TRUE, NULL);
    if (cache_dir) {
        prep->cache_dir_explicit = true;
        if (cache_dir[0] != '\0') {
            size_t n = strlen(cache_dir);
            if (n >= sizeof(prep->cache_dir)) n = sizeof(prep->cache_dir) - 1;
            memcpy(prep->cache_dir, cache_dir, n);
            prep->cache_dir[n] = '\0';
        }
    }
    prep->thread = CreateThread(NULL, 0, prep_thread_main, prep, 0, NULL);
    if (!prep->thread) {
        CloseHandle(prep->done_event);
        CloseHandle(prep->unhold_event);
        DeleteCriticalSection(&prep->lock);
        free(prep);
        return ZR_D3D12_RESOURCE;
    }
    *out = prep;
    return ZR_D3D12_OK;
}

void zr_d3d12_prep_unhold(zr_d3d12_prep *prep) {
    if (prep && prep->unhold_event) SetEvent(prep->unhold_event);
}

int32_t zr_d3d12_prep_wait(zr_d3d12_prep *prep, uint32_t timeout_ms) {
    if (!prep) return ZR_D3D12_PREP_FAILED;
    WaitForSingleObject(prep->done_event, timeout_ms);
    EnterCriticalSection(&prep->lock);
    uint32_t st = prep->state;
    LeaveCriticalSection(&prep->lock);
    return (int32_t)st;
}

void zr_d3d12_prep_info_get(zr_d3d12_prep *prep, zr_d3d12_prep_info *info, char *err, size_t err_cap) {
    if (info) memset(info, 0, sizeof(*info));
    if (err && err_cap > 0) err[0] = '\0';
    if (!prep) return;
    EnterCriticalSection(&prep->lock);
    if (info) {
        info->state = prep->state;
        info->status = prep->status;
        info->archive = prep->archive;
        info->library = prep->library;
        info->library_ns = prep->library_ns;
        info->pipeline_ns = prep->pipeline_ns;
        info->ready_ns = prep->ready_ns;
        info->archive_bytes = prep->archive_bytes;
    }
    if (prep->state == ZR_D3D12_PREP_FAILED) {
        zr_d3d12_set_err(err, err_cap, prep->err);
    }
    LeaveCriticalSection(&prep->lock);
}

size_t zr_d3d12_prep_function_names(zr_d3d12_prep *prep, char *out, size_t cap) {
    if (!prep || !out || cap == 0) return 0;
    EnterCriticalSection(&prep->lock);
    uint32_t st = prep->state;
    LeaveCriticalSection(&prep->lock);
    if (st != ZR_D3D12_PREP_READY) return 0;
    static const char k_names[] =
        "effect_probe\neffect_vs\nfx6a_copy\nfx6a_down\nfx6a_gaussian\nfx6a_vs\nhalve\nps\nps_core\nps_plain\nps_replace\nvs\n";
    size_t n = sizeof(k_names) - 1;
    if (n > cap) n = cap;
    memcpy(out, k_names, n);
    return n;
}

void zr_d3d12_prep_flush(zr_d3d12_prep *prep) {
    (void)prep;
}

void zr_d3d12_prep_release(zr_d3d12_prep *prep) {
    if (!prep) return;
    if (InterlockedDecrement(&prep->refs) != 0) return;
    SetEvent(prep->unhold_event);
    if (prep->thread) {
        WaitForSingleObject(prep->thread, INFINITE);
        CloseHandle(prep->thread);
    }
    CloseHandle(prep->done_event);
    CloseHandle(prep->unhold_event);
    DeleteCriticalSection(&prep->lock);
    free(prep);
}

// ---- Device creation & destruction ----

static bool pick_adapter_and_device(zr_d3d12 *ctx, char *err, size_t err_cap) {
    const ZrD3D12Api *api = zr_d3d12_get_api();
    HRESULT hr = api->create_factory2(0, &IID_IDXGIFactory4, (void **)&ctx->factory);
    if (FAILED(hr) || !ctx->factory) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateDXGIFactory2 failed", hr);
        return false;
    }

    // Check tearing support (DXGI 1.5+).
    IDXGIFactory5 *f5 = NULL;
    if (SUCCEEDED(IUnknown_QueryInterface((IUnknown *)ctx->factory, &IID_IDXGIFactory5, (void **)&f5)) && f5) {
        BOOL tearing = FALSE;
        if (SUCCEEDED(IDXGIFactory5_CheckFeatureSupport(f5, DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
            ctx->allow_tearing = (tearing != FALSE);
        }
        ZR_RELEASE(f5);
    }

    char env_warp[16] = {0};
    bool force_warp = (GetEnvironmentVariableA("ZROWUI_D3D12_WARP", env_warp, (DWORD)sizeof(env_warp)) > 0 && env_warp[0] == '1');

    if (!force_warp) {
        IDXGIFactory6 *f6 = NULL;
        bool use_f6 = SUCCEEDED(IUnknown_QueryInterface((IUnknown *)ctx->factory, &IID_IDXGIFactory6, (void **)&f6)) && f6;
        for (UINT idx = 0; ; idx++) {
            IDXGIAdapter1 *ad = NULL;
            if (use_f6) {
                hr = IDXGIFactory6_EnumAdapterByGpuPreference(f6, idx, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                                              &IID_IDXGIAdapter1, (void **)&ad);
            } else {
                hr = IDXGIFactory4_EnumAdapters1(ctx->factory, idx, &ad);
            }
            if (hr == DXGI_ERROR_NOT_FOUND) break;
            if (FAILED(hr) || !ad) continue;
            DXGI_ADAPTER_DESC1 desc;
            IDXGIAdapter1_GetDesc1(ad, &desc);
            if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) {
                ZR_RELEASE(ad);
                continue;
            }
            ID3D12Device *dev = NULL;
            if (SUCCEEDED(api->create_device((IUnknown *)ad, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev)) && dev) {
                ctx->adapter = ad;
                ctx->device = dev;
                ctx->using_warp = false;
                break;
            }
            ZR_RELEASE(ad);
        }
        ZR_RELEASE(f6);
    }

    // Automatic WARP software fallback (also used when ZROWUI_D3D12_WARP=1).
    if (!ctx->device) {
        IDXGIAdapter1 *warp = NULL;
        hr = IDXGIFactory4_EnumWarpAdapter(ctx->factory, &IID_IDXGIAdapter1, (void **)&warp);
        if (FAILED(hr) || !warp) {
            zr_d3d12_set_err_hr(err, err_cap, "no hardware D3D12 adapter and WARP adapter unavailable", hr);
            return false;
        }
        ID3D12Device *dev = NULL;
        hr = api->create_device((IUnknown *)warp, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev);
        if (FAILED(hr) || !dev) {
            ZR_RELEASE(warp);
            zr_d3d12_set_err_hr(err, err_cap, "D3D12CreateDevice failed on WARP adapter", hr);
            return false;
        }
        ctx->adapter = warp;
        ctx->device = dev;
        ctx->using_warp = true;
    }
    return true;
}

static bool load_base_shaders_and_psos(zr_d3d12 *ctx, char *err, size_t err_cap) {
    for (int i = 0; i < ZR_D3D12_BASE_SHADERS; i++) {
        const ZrBaseShader *b = &zr_d3d12_base_shaders[i];
        size_t len = 0;
        const char *src = b->source(&len);
        if (!zr_d3d12_compile_cached(ctx->cache_dir, b->tag, src, len, b->entry, b->profile, NULL, (ZrBytecode *)((uint8_t *)ctx + b->out), NULL, err, err_cap)) {
            return false;
        }
    }
    pso_lib_init(ctx);
    ctx->pso_plain = build_gfx_pso(ctx, "plain", ctx->rs_main, &ctx->bc_render_vs, &ctx->bc_render_ps_plain, DXGI_FORMAT_B8G8R8A8_UNORM, 1, err, err_cap);
    if (!ctx->pso_plain) return false;
    ctx->pso_core = build_gfx_pso(ctx, "core", ctx->rs_main, &ctx->bc_render_vs, &ctx->bc_render_ps_core, DXGI_FORMAT_B8G8R8A8_UNORM, 0, err, err_cap);
    if (!ctx->pso_core) return false;
    // Most first frames need no more than these two, so the window does not wait for the others.
    static const LPTHREAD_START_ROUTINE make[ZR_D3D12_PIPE_GROUPS] = {
        [ZR_D3D12_PIPES_GENERAL] = make_general, [ZR_D3D12_PIPES_REPLACE] = make_replace, [ZR_D3D12_PIPES_EFFECTS] = make_effects,
    };
    for (int i = 0; i < ZR_D3D12_PIPE_GROUPS; i++) {
        ctx->pipe_threads[i] = CreateThread(NULL, 0, make[i], ctx, 0, NULL);
        if (!ctx->pipe_threads[i]) make[i](ctx);
    }
    return true;
}

int32_t zr_d3d12_create_with_cache(zr_d3d12_prep *prep, const char *cache_dir, uint32_t w, uint32_t h, uint32_t stride,
                                   uint32_t max_instances, zr_d3d12 **out, char *err, size_t err_cap) {
    if (!out || w == 0 || h == 0 || w > 16384 || h > 16384 || stride == 0 || max_instances == 0) {
        return ZR_D3D12_INVALID;
    }
    *out = NULL;
    const ZrD3D12Api *api = zr_d3d12_get_api();
    if (!api->ok) {
        zr_d3d12_set_err(err, err_cap, "D3D12/DXGI DLLs unavailable");
        return ZR_D3D12_NO_DEVICE;
    }
    if (prep) {
        EnterCriticalSection(&prep->lock);
        uint32_t pst = prep->state;
        int32_t pstatus = prep->status;
        char perr[512];
        memcpy(perr, prep->err, sizeof(perr));
        LeaveCriticalSection(&prep->lock);
        if (pst == ZR_D3D12_PREP_PENDING) return ZR_D3D12_BUSY;
        if (pst == ZR_D3D12_PREP_FAILED) {
            zr_d3d12_set_err(err, err_cap, perr);
            return pstatus ? pstatus : ZR_D3D12_COMPILE;
        }
    }

    zr_d3d12 *ctx = (zr_d3d12 *)calloc(1, sizeof(*ctx));
    if (!ctx) return ZR_D3D12_NO_MEMORY;
    ctx->refs = 1;
    ctx->stride = stride;
    ctx->max_instances = max_instances;
    ctx->next_fence_value = 1;
    ctx->img_budget_bytes = ZR_D3D12_IMAGE_BUDGET;
    ctx->img_idle_frames = ZR_D3D12_IMAGE_IDLE_FRAMES;
    ctx->img_frame_budget_bytes = ZR_D3D12_IMAGE_FRAME_BUDGET;
    atomic_init(&ctx->pipe_wake_fn, 0u);
    InitializeCriticalSection(&ctx->queue_lock);
    InitializeCriticalSection(&ctx->upload_lock);
    InitializeCriticalSection(&ctx->atlas_lock);
    InitializeCriticalSection(&ctx->gpu_desc_lock);
    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        InitializeCriticalSection(&ctx->gpu_desc_seg_lock[i]);
        ctx->gpu_desc_cursor[i] = 0;
        ctx->gpu_desc_fence[i] = 0;
    }
    InitializeCriticalSection(&ctx->retire_lock);
    InitializeCriticalSection(&ctx->pipe_lock);
    InitializeCriticalSection(&ctx->pso_lib_lock);
    InitializeCriticalSection(&ctx->pic_lock);
    InitializeCriticalSection(&ctx->fx6a_lock);
    InitializeCriticalSection(&ctx->effect_lock);
    InitializeConditionVariable(&ctx->effect_cv);
    ctx->effect_inflight = 0;
    for (uint32_t i = 0; i < ZR_D3D12_MAX_EFFECTS; i++) {
        InitializeCriticalSection(&ctx->effect_slots[i].lock);
        ctx->effect_slots[i].state = 0;
    }
    if (prep && prep->cache_dir_explicit) {
        size_t n = strlen(prep->cache_dir);
        if (n >= sizeof(ctx->cache_dir)) n = sizeof(ctx->cache_dir) - 1;
        memcpy(ctx->cache_dir, prep->cache_dir, n);
        ctx->cache_dir[n] = '\0';
    } else if (cache_dir) {
        size_t n = strlen(cache_dir);
        if (n >= sizeof(ctx->cache_dir)) n = sizeof(ctx->cache_dir) - 1;
        memcpy(ctx->cache_dir, cache_dir, n);
        ctx->cache_dir[n] = '\0';
    } else {
        zr_d3d12_resolve_default_cache_dir(ctx->cache_dir, sizeof(ctx->cache_dir));
    }

    if (!pick_adapter_and_device(ctx, err, err_cap)) {
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_NO_DEVICE;
    }

    D3D12_COMMAND_QUEUE_DESC qd;
    memset(&qd, 0, sizeof(qd));
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    HRESULT hr = ID3D12Device_CreateCommandQueue(ctx->device, &qd, &IID_ID3D12CommandQueue, (void **)&ctx->queue);
    if (FAILED(hr)) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateCommandQueue failed", hr);
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }
    ID3D12CommandQueue_GetTimestampFrequency(ctx->queue, &ctx->gpu_freq);

    hr = ID3D12Device_CreateFence(ctx->device, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&ctx->fence);
    if (FAILED(hr)) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateFence failed", hr);
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }
    hr = ID3D12Device_CreateCommandAllocator(ctx->device, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&ctx->upload_alloc);
    if (FAILED(hr)) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateCommandAllocator (upload) failed", hr);
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }
    hr = ID3D12Device_CreateCommandList(ctx->device, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, ctx->upload_alloc, NULL,
                                        &IID_ID3D12GraphicsCommandList, (void **)&ctx->upload_list);
    if (FAILED(hr)) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateCommandList (upload) failed", hr);
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }
    ID3D12GraphicsCommandList_Close(ctx->upload_list);

    if (!zr_d3d12_desc_pool_init(ctx->device, &ctx->rtv_pool, D3D12_DESCRIPTOR_HEAP_TYPE_RTV, ZR_D3D12_RTV_HEAP_SIZE, false) ||
        !zr_d3d12_desc_pool_init(ctx->device, &ctx->cpu_srv_pool, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, ZR_D3D12_CPU_SRV_HEAP_SIZE, false)) {
        zr_d3d12_set_err(err, err_cap, "failed creating CPU descriptor heaps");
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }
    D3D12_DESCRIPTOR_HEAP_DESC ghd;
    memset(&ghd, 0, sizeof(ghd));
    ghd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    ghd.NumDescriptors = ZR_D3D12_GPU_DESC_HEAP_SIZE;
    ghd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    hr = ID3D12Device_CreateDescriptorHeap(ctx->device, &ghd, &IID_ID3D12DescriptorHeap, (void **)&ctx->gpu_desc_heap);
    if (FAILED(hr)) {
        zr_d3d12_set_err_hr(err, err_cap, "CreateDescriptorHeap (shader-visible) failed", hr);
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }
    ctx->gpu_desc_cpu = ID3D12DescriptorHeap_GetCPUDescriptorHandleForHeapStart(ctx->gpu_desc_heap);
    ctx->gpu_desc_gpu = ID3D12DescriptorHeap_GetGPUDescriptorHandleForHeapStart(ctx->gpu_desc_heap);
    ctx->gpu_desc_inc = ID3D12Device_GetDescriptorHandleIncrementSize(ctx->device, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

    if (!init_root_signatures(ctx, err, err_cap)) {
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }
    if (!load_base_shaders_and_psos(ctx, err, err_cap)) {
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_COMPILE;
    }
    if (!zr_d3d12_init_resources(ctx, err, err_cap)) {
        zr_d3d12_destroy(ctx);
        return ZR_D3D12_RESOURCE;
    }

    int32_t src = zr_d3d12_surface_create_internal(ctx, w, h, true, &ctx->main, err, err_cap);
    if (src != ZR_D3D12_OK) {
        zr_d3d12_destroy(ctx);
        return src;
    }

    *out = ctx;
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_create(zr_d3d12_prep *prep, uint32_t w, uint32_t h, uint32_t stride,
                        uint32_t max_instances, zr_d3d12 **out, char *err, size_t err_cap) {
    return zr_d3d12_create_with_cache(prep, NULL, w, h, stride, max_instances, out, err, err_cap);
}

// ---- Background device creation (for CPU-first boot) ----

typedef struct ZrD3D12BgPrepJob {
    HANDLE thread;
    int thread_started;
    _Atomic int32_t state; // 0 = pending, 1 = ready, -1 = failed
    int32_t status;
    zr_d3d12 *ctx;
    uint32_t w;
    uint32_t h;
    uint32_t stride;
    uint32_t max_instances;
    uint64_t wake_fn;
    bool cache_dir_explicit;
    char cache_dir[1024];
    char err[512];
} ZrD3D12BgPrepJob;

static void d3d12_bg_prep_join(ZrD3D12BgPrepJob *j) {
    if (!j->thread_started) return;
    if (j->thread) {
        WaitForSingleObject(j->thread, INFINITE);
        CloseHandle(j->thread);
        j->thread = NULL;
    }
    j->thread_started = 0;
}

static DWORD WINAPI d3d12_bg_prep_thread_main(LPVOID arg) {
    ZrD3D12BgPrepJob *j = (ZrD3D12BgPrepJob *)arg;
    zr_d3d12 *ctx = NULL;
    int32_t rc = zr_d3d12_create_with_cache(
        NULL,
        j->cache_dir_explicit ? j->cache_dir : NULL,
        j->w, j->h, j->stride, j->max_instances,
        &ctx, j->err, sizeof(j->err));
    j->status = rc;
    j->ctx = (rc == ZR_D3D12_OK) ? ctx : NULL;
    int32_t final_state = (rc == ZR_D3D12_OK && ctx != NULL) ? 1 : -1;
    atomic_store_explicit(&j->state, final_state, memory_order_release);
    if (j->wake_fn != 0u) {
        void (*wake_fn)(void) = (void (*)(void))(uintptr_t)j->wake_fn;
        wake_fn();
    }
    return 0;
}

uint64_t zr_d3d12_bg_prep_start(const char *cache_dir, uint32_t w, uint32_t h, uint32_t stride,
                                uint32_t max_instances, uint64_t wake_fn) {
    if (w == 0 || h == 0 || w > 16384 || h > 16384 || stride == 0 || max_instances == 0) return 0u;
    ZrD3D12BgPrepJob *j = (ZrD3D12BgPrepJob *)calloc(1, sizeof(*j));
    if (!j) return 0u;
    j->w = w;
    j->h = h;
    j->stride = stride;
    j->max_instances = max_instances;
    j->wake_fn = wake_fn;
    j->status = ZR_D3D12_UNAVAILABLE;
    atomic_init(&j->state, 0);
    if (cache_dir) {
        j->cache_dir_explicit = true;
        if (cache_dir[0] != '\0') {
            size_t n = strlen(cache_dir);
            if (n >= sizeof(j->cache_dir)) n = sizeof(j->cache_dir) - 1;
            memcpy(j->cache_dir, cache_dir, n);
            j->cache_dir[n] = '\0';
        }
    }
    j->thread = CreateThread(NULL, 0, d3d12_bg_prep_thread_main, j, 0, NULL);
    if (!j->thread) {
        free(j);
        return 0u;
    }
    j->thread_started = 1;
    return (uint64_t)(uintptr_t)j;
}

int32_t zr_d3d12_bg_prep_poll(uint64_t job) {
    if (!job) return -1;
    ZrD3D12BgPrepJob *j = (ZrD3D12BgPrepJob *)(uintptr_t)job;
    return (int32_t)atomic_load_explicit(&j->state, memory_order_acquire);
}

int32_t zr_d3d12_bg_prep_take(uint64_t job, zr_d3d12 **out_ctx, char *err, size_t err_cap) {
    if (out_ctx) *out_ctx = NULL;
    if (!job) return ZR_D3D12_INVALID;
    ZrD3D12BgPrepJob *j = (ZrD3D12BgPrepJob *)(uintptr_t)job;
    d3d12_bg_prep_join(j);
    int32_t st = (int32_t)atomic_load_explicit(&j->state, memory_order_acquire);
    int32_t status = j->status;
    zr_d3d12 *ctx = j->ctx;
    j->ctx = NULL;
    if (st != 1 || status != ZR_D3D12_OK || !ctx || !out_ctx) {
        zr_d3d12_set_err(err, err_cap, j->err);
        if (ctx) zr_d3d12_destroy(ctx);
        free(j);
        if (!out_ctx) return ZR_D3D12_INVALID;
        return status != ZR_D3D12_OK ? status : ZR_D3D12_NO_DEVICE;
    }
    *out_ctx = ctx;
    free(j);
    return ZR_D3D12_OK;
}

void zr_d3d12_bg_prep_cancel(uint64_t job) {
    if (!job) return;
    ZrD3D12BgPrepJob *j = (ZrD3D12BgPrepJob *)(uintptr_t)job;
    d3d12_bg_prep_join(j);
    if (j->ctx) {
        zr_d3d12_destroy(j->ctx);
        j->ctx = NULL;
    }
    free(j);
}

void zr_d3d12_destroy(zr_d3d12 *ctx) {
    if (!ctx) return;
    if (InterlockedDecrement(&ctx->refs) != 0) return;

    for (int i = 0; i < ZR_D3D12_PIPE_GROUPS; i++) {
        if (!ctx->pipe_threads[i]) continue;
        WaitForSingleObject(ctx->pipe_threads[i], INFINITE);
        CloseHandle(ctx->pipe_threads[i]);
    }
    zr_d3d12_effect_drain(ctx);
    pso_lib_save(ctx);
    for (uint32_t i = 0; i < ZR_D3D12_MAX_EFFECTS; i++) {
        if (ctx->effect_slots[i].pipeline != 0) {
            zr_d3d12_effect_pipeline_release(ctx->effect_slots[i].pipeline);
            ctx->effect_slots[i].pipeline = 0;
        }
        DeleteCriticalSection(&ctx->effect_slots[i].lock);
    }
    if (ctx->queue && ctx->fence) {
        UINT64 val = zr_d3d12_signal_fence(ctx);
        if (val > 0) zr_d3d12_wait_fence(ctx, val, 2000u);
    }
    zr_d3d12_retire_collect(ctx, true);
    free(ctx->retired);
    ctx->retired = NULL;
    ctx->retired_count = 0;
    ctx->retired_cap = 0;
    if (ctx->main) {
        zr_d3d12_surface_destroy_internal(ctx->main, true);
        ctx->main = NULL;
    }
    zr_d3d12_destroy_resources(ctx);
    zr_d3d12_retire_collect(ctx, true);

    for (uint32_t i = 0; i < ZR_D3D12_VARIANT_COUNT; i++) ZR_RELEASE(ctx->pso_variants[i]);
    ZR_RELEASE(ctx->pso_plain);
    ZR_RELEASE(ctx->pso_general);
    ZR_RELEASE(ctx->pso_core);
    ZR_RELEASE(ctx->pso_replace);
    ZR_RELEASE(ctx->pso_wide_general);
    ZR_RELEASE(ctx->pso_wide_replace);
    ZR_RELEASE(ctx->pso_halve);
    ZR_RELEASE(ctx->pso_fx6a_down);
    ZR_RELEASE(ctx->pso_fx6a_gaussian);
    ZR_RELEASE(ctx->pso_fx6a_copy);
    ZR_RELEASE(ctx->pso_fx6a_copy_wide);
    ZR_RELEASE(ctx->pso_lib);
    free(ctx->pso_lib_blob);
    ctx->pso_lib_blob = NULL;
    ctx->pso_lib_blob_len = 0;

    bc_free(&ctx->bc_render_vs);
    bc_free(&ctx->bc_render_ps_general);
    bc_free(&ctx->bc_render_ps_core);
    bc_free(&ctx->bc_render_ps_replace);
    bc_free(&ctx->bc_render_ps_plain);
    bc_free(&ctx->bc_halve_cs);
    bc_free(&ctx->bc_fx6a_down_cs);
    bc_free(&ctx->bc_fx6a_gaussian_cs);
    bc_free(&ctx->bc_fx6a_vs);
    bc_free(&ctx->bc_fx6a_copy_ps);
    bc_free(&ctx->bc_effect_vs);

    ZR_RELEASE(ctx->rs_main);
    ZR_RELEASE(ctx->rs_compute);
    ZR_RELEASE(ctx->rs_copy);
    ZR_RELEASE(ctx->rs_effect);
    ZR_RELEASE(ctx->gpu_desc_heap);
    zr_d3d12_desc_pool_destroy(&ctx->cpu_srv_pool);
    zr_d3d12_desc_pool_destroy(&ctx->rtv_pool);
    ZR_RELEASE(ctx->upload_list);
    ZR_RELEASE(ctx->upload_alloc);
    {
        HANDLE fev = (HANDLE)InterlockedExchangePointer(&ctx->fence_event, NULL);
        if (fev) CloseHandle(fev);
    }
    ZR_RELEASE(ctx->fence);
    ZR_RELEASE(ctx->queue);
    ZR_RELEASE(ctx->dcomp);
    ZR_RELEASE(ctx->device);
    ZR_RELEASE(ctx->adapter);
    ZR_RELEASE(ctx->factory);

    free(ctx->surfaces);
    DeleteCriticalSection(&ctx->effect_lock);
    DeleteCriticalSection(&ctx->fx6a_lock);
    DeleteCriticalSection(&ctx->pic_lock);
    DeleteCriticalSection(&ctx->pso_lib_lock);
    DeleteCriticalSection(&ctx->pipe_lock);
    DeleteCriticalSection(&ctx->retire_lock);
    for (uint32_t i = 0; i < ZR_D3D12_FRAMES; i++) {
        DeleteCriticalSection(&ctx->gpu_desc_seg_lock[i]);
    }
    DeleteCriticalSection(&ctx->gpu_desc_lock);
    DeleteCriticalSection(&ctx->atlas_lock);
    DeleteCriticalSection(&ctx->upload_lock);
    DeleteCriticalSection(&ctx->queue_lock);
    free(ctx);
}

// ---- Effect HLSL compile & reflection ----

static void reflect_bindings(const ZrBytecode *bc, zr_d3d12_effect_binding *out, uint32_t cap, uint32_t *out_count) {
    if (out_count) *out_count = 0;
    const ZrD3D12Api *api = zr_d3d12_get_api();
    ensure_compiler_api();
    if (!api->reflect || !bc || !bc->bytes) return;
    ID3D12ShaderReflection *refl = NULL;
    if (FAILED(api->reflect(bc->bytes, bc->len, &ZR_IID_ID3D12ShaderReflection, (void **)&refl)) || !refl) return;
    D3D12_SHADER_DESC sd;
    memset(&sd, 0, sizeof(sd));
    if (FAILED(ID3D12ShaderReflection_GetDesc(refl, &sd))) {
        ZR_RELEASE(refl);
        return;
    }
    uint32_t count = sd.BoundResources;
    if (out_count) *out_count = count;
    uint32_t n = count < cap ? count : cap;
    for (uint32_t i = 0; i < n; i++) {
        D3D12_SHADER_INPUT_BIND_DESC bd;
        memset(&bd, 0, sizeof(bd));
        if (FAILED(ID3D12ShaderReflection_GetResourceBindingDesc(refl, i, &bd))) continue;
        zr_d3d12_effect_binding *dst = &out[i];
        memset(dst, 0, sizeof(*dst));
        dst->index = bd.BindPoint;
        if (bd.Type == D3D_SIT_CBUFFER) {
            dst->type = ZR_D3D12_BINDING_BUFFER;
            ID3D12ShaderReflectionConstantBuffer *cb = ID3D12ShaderReflection_GetConstantBufferByName(refl, bd.Name);
            if (cb) {
                D3D12_SHADER_BUFFER_DESC cbd;
                memset(&cbd, 0, sizeof(cbd));
                if (SUCCEEDED(ID3D12ShaderReflectionConstantBuffer_GetDesc(cb, &cbd))) {
                    dst->size = cbd.Size;
                }
            }
        } else if (bd.Type == D3D_SIT_TEXTURE) {
            dst->type = ZR_D3D12_BINDING_TEXTURE;
        } else if (bd.Type == D3D_SIT_SAMPLER) {
            dst->type = ZR_D3D12_BINDING_SAMPLER;
        } else {
            dst->type = ZR_D3D12_BINDING_OTHER;
        }
        if (bd.Name) {
            size_t nl = strlen(bd.Name);
            if (nl >= sizeof(dst->name)) nl = sizeof(dst->name) - 1;
            memcpy(dst->name, bd.Name, nl);
        }
    }
    ZR_RELEASE(refl);
}

static int32_t effect_build_internal(zr_d3d12 *ctx, const char *hlsl, size_t len, const char *entry,
                                     zr_d3d12_effect_binding *out, uint32_t cap, uint32_t *count,
                                     uint64_t *lib_ns, uint64_t *pipe_ns, uint64_t *out_pipe,
                                     char *err, size_t err_cap) {
    if (out_pipe) *out_pipe = 0;
    if (count) *count = 0;
    if (!ctx || !hlsl || len == 0) return ZR_D3D12_INVALID;
    const char *ep = (entry && entry[0] != '\0') ? entry : "effect_main";
    uint64_t t0 = zr_d3d12_now_ns();
    ZrBytecode bc;
    if (!zr_d3d12_compile_cached(ctx->cache_dir, "fx_ps", hlsl, len, ep, "ps_5_1", NULL, &bc, NULL, err, err_cap)) {
        if (lib_ns) *lib_ns = zr_d3d12_now_ns() - t0;
        return ZR_D3D12_COMPILE;
    }
    if (lib_ns) *lib_ns = zr_d3d12_now_ns() - t0;
    uint32_t nbind = 0;
    reflect_bindings(&bc, out, cap, &nbind);
    if (count) *count = nbind;

    uint64_t t1 = zr_d3d12_now_ns();
    ID3D12PipelineState *pso = build_gfx_pso(ctx, "fx", ctx->rs_effect, &ctx->bc_effect_vs, &bc, DXGI_FORMAT_B8G8R8A8_UNORM, 1, err, err_cap);
    if (pipe_ns) *pipe_ns = zr_d3d12_now_ns() - t1;
    if (!pso) {
        bc_free(&bc);
        return ZR_D3D12_COMPILE;
    }
    if (nbind > cap) {
        ZR_RELEASE(pso);
        bc_free(&bc);
        return ZR_D3D12_LIMIT;
    }
    if (out_pipe) {
        ZrEffectPipe *wrap = (ZrEffectPipe *)calloc(1, sizeof(*wrap));
        if (!wrap) {
            ZR_RELEASE(pso);
            bc_free(&bc);
            return ZR_D3D12_NO_MEMORY;
        }
        wrap->refs = 1;
        wrap->pso = pso;
        wrap->pso_wide = NULL;
        wrap->ps_bc = bc; // kept to lazily build RGBA16F PSO if wide-gamut target is used
        wrap->format = DXGI_FORMAT_B8G8R8A8_UNORM;
        *out_pipe = (uint64_t)(uintptr_t)wrap;
    } else {
        ZR_RELEASE(pso);
        bc_free(&bc);
    }
    return ZR_D3D12_OK;
}

ID3D12PipelineState *zr_d3d12_effect_pso_for(zr_d3d12 *ctx, ZrEffectPipe *ep, DXGI_FORMAT fmt) {
    if (!ctx || !ep) return NULL;
    if (fmt != DXGI_FORMAT_R16G16B16A16_FLOAT) return ep->pso;
    EnterCriticalSection(&ctx->pipe_lock);
    if (!ep->pso_wide && ep->ps_bc.bytes) {
        char err[256] = {0};
        ep->pso_wide = build_gfx_pso(ctx, "fx", ctx->rs_effect, &ctx->bc_effect_vs, &ep->ps_bc, fmt, 1, err, sizeof(err));
    }
    ID3D12PipelineState *res = ep->pso_wide;
    LeaveCriticalSection(&ctx->pipe_lock);
    return res;
}

int32_t zr_d3d12_effect_reflect(zr_d3d12 *ctx, const char *hlsl, size_t len, const char *entry,
                                zr_d3d12_effect_binding *out, uint32_t cap, uint32_t *count,
                                uint64_t *lib_ns, uint64_t *pipe_ns, char *err, size_t err_cap) {
    return effect_build_internal(ctx, hlsl, len, entry, out, cap, count, lib_ns, pipe_ns, NULL, err, err_cap);
}

typedef struct {
    zr_d3d12 *ctx;
    uint32_t slot;
    char *hlsl;
    size_t hlsl_len;
    char entry[128];
} ZrEffectJob;

static DWORD WINAPI effect_worker_main(LPVOID param) {
    ZrEffectJob *job = (ZrEffectJob *)param;
    zr_d3d12_effect_binding binds[ZR_D3D12_EFFECT_MAX_BINDINGS];
    uint32_t count = 0;
    uint64_t lib_ns = 0, pipe_ns = 0, pipe = 0;
    char err[512] = {0};
    int32_t rc = effect_build_internal(job->ctx, job->hlsl, job->hlsl_len, job->entry,
                                       binds, ZR_D3D12_EFFECT_MAX_BINDINGS, &count,
                                       &lib_ns, &pipe_ns, &pipe, err, sizeof(err));
    ZrEffectSlot *sl = &job->ctx->effect_slots[job->slot];
    EnterCriticalSection(&sl->lock);
    sl->status = rc;
    sl->pipeline = pipe;
    sl->binding_count = count;
    memcpy(sl->bindings, binds, sizeof(binds));
    sl->lib_ns = lib_ns;
    sl->pipe_ns = pipe_ns;
    memcpy(sl->err, err, sizeof(err));
    InterlockedExchange(&sl->state, 2);
    LeaveCriticalSection(&sl->lock);

    EnterCriticalSection(&job->ctx->effect_lock);
    if (job->ctx->effect_inflight > 0) job->ctx->effect_inflight--;
    if (job->ctx->effect_inflight == 0) WakeAllConditionVariable(&job->ctx->effect_cv);
    LeaveCriticalSection(&job->ctx->effect_lock);
    free(job->hlsl);
    free(job);
    return 0;
}

int32_t zr_d3d12_effect_compile_slot(zr_d3d12 *ctx, uint32_t slot, const char *hlsl, size_t len, const char *entry) {
    if (!ctx || slot >= ZR_D3D12_MAX_EFFECTS || !hlsl || len == 0) return ZR_D3D12_INVALID;
    ZrEffectSlot *sl = &ctx->effect_slots[slot];
    if (InterlockedCompareExchange(&sl->state, 1, 0) != 0) return ZR_D3D12_BUSY;
    ZrEffectJob *job = (ZrEffectJob *)calloc(1, sizeof(*job));
    if (!job) { InterlockedExchange(&sl->state, 0); return ZR_D3D12_NO_MEMORY; }
    job->hlsl = (char *)malloc(len + 1);
    if (!job->hlsl) { free(job); InterlockedExchange(&sl->state, 0); return ZR_D3D12_NO_MEMORY; }
    memcpy(job->hlsl, hlsl, len);
    job->hlsl[len] = '\0';
    job->hlsl_len = len;
    job->ctx = ctx;
    job->slot = slot;
    if (entry && entry[0] != '\0') {
        size_t en = strlen(entry);
        if (en >= sizeof(job->entry)) en = sizeof(job->entry) - 1;
        memcpy(job->entry, entry, en);
    } else {
        strcpy(job->entry, "effect_main");
    }
    EnterCriticalSection(&ctx->effect_lock);
    ctx->effect_inflight++;
    LeaveCriticalSection(&ctx->effect_lock);
    HANDLE th = CreateThread(NULL, 0, effect_worker_main, job, 0, NULL);
    if (!th) {
        EnterCriticalSection(&ctx->effect_lock);
        if (ctx->effect_inflight > 0) ctx->effect_inflight--;
        if (ctx->effect_inflight == 0) WakeAllConditionVariable(&ctx->effect_cv);
        LeaveCriticalSection(&ctx->effect_lock);
        free(job->hlsl);
        free(job);
        InterlockedExchange(&sl->state, 0);
        return ZR_D3D12_RESOURCE;
    }
    CloseHandle(th);
    return ZR_D3D12_OK;
}

int32_t zr_d3d12_effect_take_slot(zr_d3d12 *ctx, uint32_t slot, int32_t *out_status, uint64_t *out_pipeline,
                                  zr_d3d12_effect_binding *out, uint32_t cap, uint32_t *out_count,
                                  uint64_t *out_lib_ns, uint64_t *out_pipe_ns, char *err, size_t err_cap) {
    if (!ctx || slot >= ZR_D3D12_MAX_EFFECTS) return 0;
    ZrEffectSlot *sl = &ctx->effect_slots[slot];
    if (InterlockedCompareExchange(&sl->state, 2, 2) != 2) return 0;
    EnterCriticalSection(&sl->lock);
    if (out_status) *out_status = sl->status;
    if (out_pipeline) *out_pipeline = sl->pipeline;
    if (out_count) *out_count = sl->binding_count;
    if (out && cap > 0) {
        uint32_t n = sl->binding_count < cap ? sl->binding_count : cap;
        memcpy(out, sl->bindings, (size_t)n * sizeof(*out));
    }
    if (out_lib_ns) *out_lib_ns = sl->lib_ns;
    if (out_pipe_ns) *out_pipe_ns = sl->pipe_ns;
    zr_d3d12_set_err(err, err_cap, sl->err);
    sl->pipeline = 0;
    sl->binding_count = 0;
    sl->err[0] = '\0';
    InterlockedExchange(&sl->state, 0);
    LeaveCriticalSection(&sl->lock);
    return 1;
}

void zr_d3d12_effect_pipeline_release(uint64_t pipeline) {
    if (!pipeline) return;
    ZrEffectPipe *p = (ZrEffectPipe *)(uintptr_t)pipeline;
    if (InterlockedDecrement(&p->refs) == 0) {
        ZR_RELEASE(p->pso);
        ZR_RELEASE(p->pso_wide);
        bc_free(&p->ps_bc);
        free(p);
    }
}

void zr_d3d12_effect_pipeline_retain(uint64_t pipeline) {
    if (!pipeline) return;
    ZrEffectPipe *p = (ZrEffectPipe *)(uintptr_t)pipeline;
    InterlockedIncrement(&p->refs);
}

void zr_d3d12_effect_drain(zr_d3d12 *ctx) {
    if (!ctx) return;
    EnterCriticalSection(&ctx->effect_lock);
    while (ctx->effect_inflight > 0) {
        SleepConditionVariableCS(&ctx->effect_cv, &ctx->effect_lock, INFINITE);
    }
    LeaveCriticalSection(&ctx->effect_lock);
}
