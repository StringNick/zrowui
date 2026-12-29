#ifndef __wasm__
#define _GNU_SOURCE
#include "dl_shim.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#ifdef __APPLE__
#include <mach-o/fat.h>
#include <mach-o/loader.h>
#elif defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
#include <link.h>
#endif

#ifndef RTLD_NODELETE
#define RTLD_NODELETE 0
#endif

#ifndef RTLD_NOLOAD
#define RTLD_NOLOAD 0
#endif

#ifndef RTLD_FIRST
#define RTLD_FIRST 0
#endif

#define ZROWUI_MAX_LOAD_CMDS (256u * 1024u)
#define ZROWUI_MAX_FAT_ARCHES 64u
#define ZROWUI_MAX_BUILD_ID 32u

typedef struct ZrowuiDlHandle {
#ifdef _WIN32
    HMODULE dl;
#else
    void *dl;
#endif
    uint32_t flags;
} ZrowuiDlHandle;

static _Thread_local char g_dl_err[512];
static _Thread_local size_t g_dl_err_len = 0;
static atomic_int g_self_pinned = 0;

static void zrowui_dl_anchor(void) {}

static void set_dl_err(const char *msg) {
    if (msg == NULL) {
        g_dl_err[0] = '\0';
        g_dl_err_len = 0;
        return;
    }
    size_t n = strlen(msg);
    if (n >= sizeof(g_dl_err)) {
        n = sizeof(g_dl_err) - 1u;
    }
    memcpy(g_dl_err, msg, n);
    g_dl_err[n] = '\0';
    g_dl_err_len = n;
}

static char *dup_cstr(const uint8_t *s, size_t len, char *stack_buf, size_t stack_cap) {
    if (len == 0) {
        stack_buf[0] = '\0';
        return stack_buf;
    }
    if (memchr(s, 0, len) != NULL) {
        return NULL;
    }
    char *dst = (len + 1u <= stack_cap) ? stack_buf : (char *)malloc(len + 1u);
    if (dst == NULL) {
        return NULL;
    }
    memcpy(dst, s, len);
    dst[len] = '\0';
    return dst;
}

static uint16_t read_u16_le(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_u32_le(const uint8_t *p) {
    return (uint32_t)p[0]
        | ((uint32_t)p[1] << 8)
        | ((uint32_t)p[2] << 16)
        | ((uint32_t)p[3] << 24);
}

#ifdef _WIN32
static void set_win32_err(DWORD err) {
    char msg[384];
    DWORD n = FormatMessageA(
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        NULL,
        err,
        0,
        msg,
        (DWORD)(sizeof(msg) - 1u),
        NULL
    );
    if (n == 0) {
        snprintf(msg, sizeof(msg), "Win32 error %lu", (unsigned long)err);
    } else {
        while (n > 0 && (msg[n - 1] == '\r' || msg[n - 1] == '\n' || msg[n - 1] == ' ')) {
            msg[--n] = '\0';
        }
    }
    set_dl_err(msg);
}

static wchar_t *utf8_to_wide(const uint8_t *s, size_t len, wchar_t *stack_buf, size_t stack_cap) {
    if (len == 0 || memchr(s, 0, len) != NULL || len > (size_t)INT_MAX) {
        return NULL;
    }
    int need = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, NULL, 0);
    if (need <= 0) {
        return NULL;
    }
    size_t wlen = (size_t)need + 1u;
    wchar_t *dst = (wlen <= stack_cap) ? stack_buf : (wchar_t *)malloc(wlen * sizeof(wchar_t));
    if (dst == NULL) {
        return NULL;
    }
    int got = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)len, dst, need);
    if (got != need) {
        if (dst != stack_buf) {
            free(dst);
        }
        return NULL;
    }
    dst[need] = L'\0';
    return dst;
}

static int pread_exact_win(HANDLE fh, uint8_t *buf, size_t len, uint64_t offset) {
    LARGE_INTEGER pos;
    pos.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(fh, pos, NULL, FILE_BEGIN)) {
        return 0;
    }
    size_t done = 0;
    while (done < len) {
        DWORD chunk = (len - done > 0x10000000u) ? 0x10000000u : (DWORD)(len - done);
        DWORD got = 0;
        if (!ReadFile(fh, buf + done, chunk, &got, NULL) || got == 0) {
            return 0;
        }
        done += (size_t)got;
    }
    return 1;
}

static uint32_t pe_rva_to_file_offset(const uint8_t *sec_hdrs, uint16_t num_sec, uint32_t rva, uint32_t want_sz) {
    for (uint16_t i = 0; i < num_sec; ++i) {
        const uint8_t *sh = sec_hdrs + (size_t)i * 40u;
        uint32_t vsize = read_u32_le(sh + 8u);
        uint32_t vaddr = read_u32_le(sh + 12u);
        uint32_t raw_sz = read_u32_le(sh + 16u);
        uint32_t raw_ptr = read_u32_le(sh + 20u);
        uint32_t span = (vsize > 0 && vsize < raw_sz) ? vsize : raw_sz;
        if (rva >= vaddr && rva - vaddr < span && want_sz <= raw_sz - (rva - vaddr)) {
            uint64_t off = (uint64_t)raw_ptr + (uint64_t)(rva - vaddr);
            if (off <= (uint64_t)UINT32_MAX) {
                return (uint32_t)off;
            }
        }
    }
    return 0;
}

static int32_t write_pe_fallback_id(uint32_t timestamp, uint32_t size_of_image, uint8_t *out, size_t out_cap, uint32_t *out_len) {
    if (out_cap < 8u) {
        return -6;
    }
    memcpy(out, &timestamp, 4u);
    memcpy(out + 4u, &size_of_image, 4u);
    *out_len = 8u;
    return 0;
}

static int32_t parse_pe_id_from_memory(const uint8_t *base, uint8_t *out, size_t out_cap, uint32_t *out_len) {
    MEMORY_BASIC_INFORMATION mbi;
    if (VirtualQuery(base, &mbi, sizeof(mbi)) == 0 || mbi.RegionSize < 0x40u) {
        return -5;
    }
    uint64_t hdr_limit = (uint64_t)mbi.RegionSize;
    if (read_u16_le(base) != 0x5a4du) {
        return -5;
    }
    uint32_t pe_off = read_u32_le(base + 0x3cu);
    if (pe_off < 0x40u || pe_off > 0x100000u || (uint64_t)pe_off > hdr_limit || 24ull > hdr_limit - (uint64_t)pe_off) {
        return -5;
    }
    const uint8_t *pe = base + pe_off;
    if (read_u32_le(pe) != 0x00004550u) {
        return -5;
    }
    uint32_t timestamp = read_u32_le(pe + 8u);
    uint16_t opt_sz = read_u16_le(pe + 20u);
    uint64_t opt_off = (uint64_t)pe_off + 24ull;
    if (opt_sz < 96u || opt_off > hdr_limit || (uint64_t)opt_sz > hdr_limit - opt_off) {
        return -5;
    }
    const uint8_t *opt = pe + 24u;
    uint16_t magic = read_u16_le(opt);
    uint32_t size_of_image = read_u32_le(opt + 56u);
    uint64_t img_sz = (uint64_t)size_of_image;
    if (img_sz < opt_off + (uint64_t)opt_sz) {
        return -5;
    }
    size_t dd_off = (magic == 0x20bu) ? 112u : (magic == 0x10bu ? 96u : 0u);
    if (dd_off != 0u && (size_t)opt_sz >= dd_off + (7u * 8u)) {
        uint32_t dbg_rva = read_u32_le(opt + dd_off + 6u * 8u);
        uint32_t dbg_sz = read_u32_le(opt + dd_off + 6u * 8u + 4u);
        if (dbg_rva != 0u && dbg_sz >= 28u && (uint64_t)dbg_rva <= img_sz && (uint64_t)dbg_sz <= img_sz - (uint64_t)dbg_rva) {
            uint32_t count = dbg_sz / 28u;
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t *dir = base + (size_t)dbg_rva + (size_t)i * 28u;
                uint32_t dtype = read_u32_le(dir + 12u);
                uint32_t dsize = read_u32_le(dir + 16u);
                uint32_t drva = read_u32_le(dir + 20u);
                if (dtype == 2u && dsize >= 24u && drva != 0u && (uint64_t)drva <= img_sz && 20ull <= img_sz - (uint64_t)drva) {
                    const uint8_t *cv = base + (size_t)drva;
                    if (memcmp(cv, "RSDS", 4) == 0) {
                        if (out_cap < 16u) {
                            return -6;
                        }
                        memcpy(out, cv + 4u, 16u);
                        *out_len = 16u;
                        return 0;
                    }
                }
            }
        }
    }
    return write_pe_fallback_id(timestamp, size_of_image, out, out_cap, out_len);
}

static int32_t parse_pe_id_from_file(HANDLE fh, uint8_t *out, size_t out_cap, uint32_t *out_len) {
    uint8_t dos[64];
    if (!pread_exact_win(fh, dos, sizeof(dos), 0u) || read_u16_le(dos) != 0x5a4du) {
        return -5;
    }
    uint32_t pe_off = read_u32_le(dos + 0x3cu);
    uint8_t pe_hdr[24];
    if (pe_off < 0x40u || !pread_exact_win(fh, pe_hdr, sizeof(pe_hdr), pe_off) || read_u32_le(pe_hdr) != 0x00004550u) {
        return -5;
    }
    uint16_t num_sec = read_u16_le(pe_hdr + 6u);
    uint32_t timestamp = read_u32_le(pe_hdr + 8u);
    uint16_t opt_sz = read_u16_le(pe_hdr + 20u);
    if (opt_sz < 96u || opt_sz > 4096u || num_sec == 0u || num_sec > 256u) {
        return -5;
    }
    uint8_t *opt = (uint8_t *)malloc(opt_sz);
    uint8_t *secs = (uint8_t *)malloc((size_t)num_sec * 40u);
    if (opt == NULL || secs == NULL) {
        free(opt);
        free(secs);
        return -5;
    }
    if (!pread_exact_win(fh, opt, opt_sz, (uint64_t)pe_off + 24u) ||
        !pread_exact_win(fh, secs, (size_t)num_sec * 40u, (uint64_t)pe_off + 24u + opt_sz)) {
        free(opt);
        free(secs);
        return -5;
    }
    uint16_t magic = read_u16_le(opt);
    uint32_t size_of_image = read_u32_le(opt + 56u);
    size_t dd_off = (magic == 0x20bu) ? 112u : (magic == 0x10bu ? 96u : 0u);
    if (dd_off != 0u && opt_sz >= dd_off + (7u * 8u)) {
        uint32_t dbg_rva = read_u32_le(opt + dd_off + 6u * 8u);
        uint32_t dbg_sz = read_u32_le(opt + dd_off + 6u * 8u + 4u);
        if (dbg_rva != 0u && dbg_sz >= 28u && dbg_sz <= 65536u) {
            uint32_t dbg_off = pe_rva_to_file_offset(secs, num_sec, dbg_rva, dbg_sz);
            if (dbg_off != 0u) {
                uint32_t count = dbg_sz / 28u;
                for (uint32_t i = 0; i < count; ++i) {
                    uint8_t dir[28];
                    if (!pread_exact_win(fh, dir, sizeof(dir), (uint64_t)dbg_off + (uint64_t)i * 28u)) {
                        break;
                    }
                    uint32_t dtype = read_u32_le(dir + 12u);
                    uint32_t dsize = read_u32_le(dir + 16u);
                    uint32_t dptr = read_u32_le(dir + 24u);
                    if (dtype == 2u && dsize >= 24u && dptr != 0u) {
                        uint8_t cv[20];
                        if (pread_exact_win(fh, cv, sizeof(cv), dptr) && memcmp(cv, "RSDS", 4) == 0) {
                            free(opt);
                            free(secs);
                            if (out_cap < 16u) {
                                return -6;
                            }
                            memcpy(out, cv + 4u, 16u);
                            *out_len = 16u;
                            return 0;
                        }
                    }
                }
            }
        }
    }
    free(opt);
    free(secs);
    return write_pe_fallback_id(timestamp, size_of_image, out, out_cap, out_len);
}

int32_t zrowui_shim_dl_open(const uint8_t *path, size_t path_len, uint32_t flags, uint64_t *out_handle) {
    if (out_handle == NULL || path == NULL || path_len == 0) {
        set_dl_err("invalid dlopen path");
        return -4;
    }
    *out_handle = 0;

    wchar_t stack_wpath[512];
    wchar_t *wpath = utf8_to_wide(path, path_len, stack_wpath, sizeof(stack_wpath) / sizeof(stack_wpath[0]));
    if (wpath == NULL) {
        set_dl_err("invalid UTF-8 path or contains NUL");
        return -4;
    }

    HMODULE mod = NULL;
    if (flags & ZROWUI_DL_FLAG_NOLOAD) {
        DWORD gflags = (flags & ZROWUI_DL_FLAG_NODELETE) ? GET_MODULE_HANDLE_EX_FLAG_PIN : 0u;
        if (!GetModuleHandleExW(gflags, wpath, &mod)) {
            set_win32_err(GetLastError());
            if (wpath != stack_wpath) free(wpath);
            return -1;
        }
    } else {
        mod = LoadLibraryExW(wpath, NULL, 0u);
        if (mod == NULL) {
            set_win32_err(GetLastError());
            if (wpath != stack_wpath) free(wpath);
            return -1;
        }
        if (flags & ZROWUI_DL_FLAG_NODELETE) {
            HMODULE pinned = NULL;
            GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                (LPCWSTR)mod,
                &pinned
            );
        }
    }
    if (wpath != stack_wpath) free(wpath);

    ZrowuiDlHandle *h = (ZrowuiDlHandle *)calloc(1, sizeof(ZrowuiDlHandle));
    if (h == NULL) {
        set_dl_err("out of memory allocating ZrowuiDlHandle");
        if ((flags & ZROWUI_DL_FLAG_NODELETE) == 0) {
            FreeLibrary(mod);
        }
        return -5;
    }
    h->dl = mod;
    h->flags = flags;
    set_dl_err(NULL);
    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

int32_t zrowui_shim_dl_open_self(uint32_t flags, uint64_t *out_handle) {
    if (out_handle == NULL) {
        set_dl_err("invalid out_handle");
        return -4;
    }
    *out_handle = 0;

    DWORD gflags = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS;
    if (flags & ZROWUI_DL_FLAG_NODELETE) {
        gflags |= GET_MODULE_HANDLE_EX_FLAG_PIN;
    }
    HMODULE mod = NULL;
    if (!GetModuleHandleExW(gflags, (LPCWSTR)&zrowui_dl_anchor, &mod) || mod == NULL) {
        set_win32_err(GetLastError());
        return -1;
    }

    ZrowuiDlHandle *h = (ZrowuiDlHandle *)calloc(1, sizeof(ZrowuiDlHandle));
    if (h == NULL) {
        set_dl_err("out of memory allocating ZrowuiDlHandle");
        if ((flags & ZROWUI_DL_FLAG_NODELETE) == 0) {
            FreeLibrary(mod);
        }
        return -5;
    }
    h->dl = mod;
    h->flags = flags;
    set_dl_err(NULL);
    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

void zrowui_shim_dl_close(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    ZrowuiDlHandle *h = (ZrowuiDlHandle *)(uintptr_t)handle;
    if (h->dl != NULL && (h->flags & ZROWUI_DL_FLAG_NODELETE) == 0) {
        FreeLibrary(h->dl);
    }
    free(h);
}

uint64_t zrowui_shim_dl_sym(uint64_t handle, const uint8_t *name, size_t name_len) {
    if (handle == 0 || name == NULL || name_len == 0) {
        set_dl_err("invalid dlsym argument");
        return 0;
    }
    ZrowuiDlHandle *h = (ZrowuiDlHandle *)(uintptr_t)handle;
    if (h->dl == NULL) {
        set_dl_err("closed dl handle");
        return 0;
    }
    char stack_name[256];
    char *name_z = dup_cstr(name, name_len, stack_name, sizeof(stack_name));
    if (name_z == NULL) {
        set_dl_err("symbol contains NUL or allocation failed");
        return 0;
    }
    FARPROC sym = GetProcAddress(h->dl, name_z);
    if (name_z != stack_name) {
        free(name_z);
    }
    if (sym == NULL) {
        set_win32_err(GetLastError());
        return 0;
    }
    set_dl_err(NULL);
    return (uint64_t)(uintptr_t)sym;
}

uint64_t zrowui_shim_dl_sym_default(const uint8_t *name, size_t name_len) {
    if (name == NULL || name_len == 0) {
        set_dl_err("invalid dlsym argument");
        return 0;
    }
    char stack_name[256];
    char *name_z = dup_cstr(name, name_len, stack_name, sizeof(stack_name));
    if (name_z == NULL) {
        set_dl_err("symbol contains NUL or allocation failed");
        return 0;
    }
    FARPROC sym = NULL;
    HMODULE exe = GetModuleHandleW(NULL);
    if (exe != NULL) {
        sym = GetProcAddress(exe, name_z);
    }
    if (sym == NULL) {
        HMODULE self = NULL;
        if (GetModuleHandleExW(
                GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                (LPCWSTR)&zrowui_dl_anchor,
                &self) && self != NULL && self != exe) {
            sym = GetProcAddress(self, name_z);
        }
    }
    if (name_z != stack_name) {
        free(name_z);
    }
    if (sym == NULL) {
        set_win32_err(GetLastError());
        return 0;
    }
    set_dl_err(NULL);
    return (uint64_t)(uintptr_t)sym;
}

int32_t zrowui_shim_dl_pin_self(void) {
    if (atomic_load_explicit(&g_self_pinned, memory_order_acquire) != 0) {
        return 1;
    }
    HMODULE mod = NULL;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            (LPCWSTR)&zrowui_dl_anchor,
            &mod) || mod == NULL) {
        return 0;
    }
    atomic_store_explicit(&g_self_pinned, 1, memory_order_release);
    return 1;
}

int32_t zrowui_shim_dl_image_id_of_addr(uint64_t addr, uint8_t *out, size_t out_cap, uint32_t *out_len) {
    if (addr == 0 || out == NULL || out_len == NULL) {
        return -4;
    }
    *out_len = 0;
    HMODULE mod = NULL;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            (LPCWSTR)(uintptr_t)addr,
            &mod) || mod == NULL) {
        return -2;
    }
    return parse_pe_id_from_memory((const uint8_t *)mod, out, out_cap, out_len);
}

int32_t zrowui_shim_dl_file_id(const uint8_t *path, size_t path_len, uint8_t *out, size_t out_cap, uint32_t *out_len) {
    if (path == NULL || path_len == 0 || out == NULL || out_len == NULL) {
        return -4;
    }
    *out_len = 0;
    wchar_t stack_wpath[512];
    wchar_t *wpath = utf8_to_wide(path, path_len, stack_wpath, sizeof(stack_wpath) / sizeof(stack_wpath[0]));
    if (wpath == NULL) {
        return -4;
    }
    HANDLE fh = CreateFileW(wpath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (wpath != stack_wpath) free(wpath);
    if (fh == INVALID_HANDLE_VALUE) {
        return -1;
    }
    int32_t rc = parse_pe_id_from_file(fh, out, out_cap, out_len);
    CloseHandle(fh);
    return rc;
}

#else

static int translate_flags(uint32_t flags) {
    int mode = (flags & ZROWUI_DL_FLAG_LAZY) ? RTLD_LAZY : RTLD_NOW;
    mode |= (flags & ZROWUI_DL_FLAG_GLOBAL) ? RTLD_GLOBAL : RTLD_LOCAL;
    if (flags & ZROWUI_DL_FLAG_NODELETE) {
        mode |= RTLD_NODELETE;
    }
    if (flags & ZROWUI_DL_FLAG_NOLOAD) {
        mode |= RTLD_NOLOAD;
    }
    if (flags & ZROWUI_DL_FLAG_FIRST) {
        mode |= RTLD_FIRST;
    }
    return mode;
}

static uint32_t read_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24)
        | ((uint32_t)p[1] << 16)
        | ((uint32_t)p[2] << 8)
        | (uint32_t)p[3];
}

static uint64_t read_u64_le(const uint8_t *p) {
    return (uint64_t)read_u32_le(p) | ((uint64_t)read_u32_le(p + 4) << 32);
}

static uint64_t read_u64_be(const uint8_t *p) {
    return ((uint64_t)read_u32_be(p) << 32) | (uint64_t)read_u32_be(p + 4);
}

static int32_t read_i32_be(const uint8_t *p) {
    return (int32_t)read_u32_be(p);
}

static int32_t read_i32_le(const uint8_t *p) {
    return (int32_t)read_u32_le(p);
}

static int pread_exact(int fd, uint8_t *buf, size_t len, uint64_t offset) {
    size_t done = 0;
    while (done < len) {
        if (offset > (uint64_t)INT64_MAX - done) {
            return 0;
        }
        ssize_t n = pread(fd, buf + done, len - done, (off_t)(offset + done));
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return 0;
        }
        done += (size_t)n;
    }
    return 1;
}

static int32_t expected_macho_cpu(void) {
#if defined(__aarch64__) || defined(__arm64__)
    return 0x0100000c;
#elif defined(__x86_64__)
    return 0x01000007;
#else
    return -1;
#endif
}

static uint16_t expected_elf_machine(void) {
#if defined(__aarch64__) || defined(__arm64__)
    return 183u;
#elif defined(__x86_64__)
    return 62u;
#else
    return 0u;
#endif
}

static size_t align_up(size_t v, size_t a) {
    size_t rem = v % a;
    if (rem == 0) {
        return v;
    }
    size_t add = a - rem;
    if (v > SIZE_MAX - add) {
        return 0;
    }
    return v + add;
}

static int32_t parse_elf_notes(
    const uint8_t *buf,
    size_t len,
    size_t note_align,
    uint8_t *out,
    size_t out_cap,
    uint32_t *out_len
) {
    size_t at = 0;
    while (at < len) {
        if (len - at < 12u) {
            return -5;
        }
        uint32_t namesz = read_u32_le(buf + at);
        uint32_t descsz = read_u32_le(buf + at + 4);
        uint32_t ntype = read_u32_le(buf + at + 8);
        at += 12u;

        size_t name_a = align_up(namesz, note_align);
        if ((namesz > 0 && name_a == 0) || len - at < name_a) {
            return -5;
        }
        const uint8_t *name = buf + at;
        at += name_a;

        size_t desc_a = align_up(descsz, note_align);
        if ((descsz > 0 && desc_a == 0) || len - at < desc_a) {
            return -5;
        }
        const uint8_t *desc = buf + at;
        at += desc_a;

        if (ntype == 3u && namesz == 4u && memcmp(name, "GNU\0", 4) == 0) {
            if (descsz == 0u || descsz > ZROWUI_MAX_BUILD_ID) {
                return -5;
            }
            if (out_cap < descsz) {
                return -6;
            }
            memcpy(out, desc, descsz);
            *out_len = descsz;
            return 0;
        }
    }
    return -3;
}

static int32_t parse_macho_uuid_from_cmds(
    const uint8_t *cmds,
    size_t cmds_len,
    uint32_t ncmds,
    uint8_t *out,
    size_t out_cap,
    uint32_t *out_len
) {
    size_t at = 0;
    for (uint32_t i = 0; i < ncmds; ++i) {
        if (cmds_len - at < 8u) {
            return -5;
        }
        uint32_t cmd = read_u32_le(cmds + at);
        uint32_t cmdsize = read_u32_le(cmds + at + 4);
        if (cmdsize < 8u || cmds_len - at < cmdsize) {
            return -5;
        }
        if (cmd == 0x1bu && cmdsize >= 24u) {
            if (out_cap < 16u) {
                return -6;
            }
            memcpy(out, cmds + at + 8u, 16u);
            *out_len = 16u;
            return 0;
        }
        at += cmdsize;
    }
    return -3;
}

int32_t zrowui_shim_dl_open(const uint8_t *path, size_t path_len, uint32_t flags, uint64_t *out_handle) {
    if (out_handle == NULL || path == NULL || path_len == 0) {
        set_dl_err("invalid dlopen path");
        return -4;
    }
    *out_handle = 0;

    char stack_path[512];
    char *path_z = dup_cstr(path, path_len, stack_path, sizeof(stack_path));
    if (path_z == NULL) {
        set_dl_err("path contains NUL or allocation failed");
        return -4;
    }

    (void)dlerror();
    void *dl = dlopen(path_z, translate_flags(flags));
    if (path_z != stack_path) {
        free(path_z);
    }
    if (dl == NULL) {
        const char *err = dlerror();
        set_dl_err(err != NULL ? err : "dlopen failed");
        return -1;
    }

    ZrowuiDlHandle *h = (ZrowuiDlHandle *)calloc(1, sizeof(ZrowuiDlHandle));
    if (h == NULL) {
        set_dl_err("out of memory allocating ZrowuiDlHandle");
        if ((flags & ZROWUI_DL_FLAG_NODELETE) == 0) {
            dlclose(dl);
        }
        return -5;
    }
    h->dl = dl;
    h->flags = flags;
    set_dl_err(NULL);
    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

#if defined(__linux__)
// The first image of dl_iterate_phdr is the main program: is the anchor in it?
static int anchor_in_first_image(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    uintptr_t at = (uintptr_t)&zrowui_dl_anchor;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        uintptr_t start = (uintptr_t)info->dlpi_addr + (uintptr_t)ph->p_vaddr;
        if (ph->p_type == PT_LOAD && at >= start && at - start < (uintptr_t)ph->p_memsz) {
            *(int *)data = 1;
            break;
        }
    }
    return 1;
}
#endif

// Opens the image this code is in. glibc refuses to open a program by its path, so when the engine is
// linked into the program the handle is that of the program itself.
static void *open_self_image(int mode) {
#if defined(__linux__)
    int in_program = 0;
    (void)dl_iterate_phdr(anchor_in_first_image, &in_program);
    if (in_program) {
        return dlopen(NULL, mode);
    }
#endif
    Dl_info info;
    memset(&info, 0, sizeof(info));
    if (dladdr((const void *)&zrowui_dl_anchor, &info) == 0 || info.dli_fname == NULL) {
        return NULL;
    }
    return dlopen(info.dli_fname, mode);
}

int32_t zrowui_shim_dl_open_self(uint32_t flags, uint64_t *out_handle) {
    if (out_handle == NULL) {
        set_dl_err("invalid out_handle");
        return -4;
    }
    *out_handle = 0;

    (void)dlerror();
    void *dl = open_self_image(translate_flags(flags));
    if (dl == NULL) {
        const char *err = dlerror();
        set_dl_err(err != NULL ? err : "dlopen self failed");
        return -1;
    }

    ZrowuiDlHandle *h = (ZrowuiDlHandle *)calloc(1, sizeof(ZrowuiDlHandle));
    if (h == NULL) {
        set_dl_err("out of memory allocating ZrowuiDlHandle");
        if ((flags & ZROWUI_DL_FLAG_NODELETE) == 0) {
            dlclose(dl);
        }
        return -5;
    }
    h->dl = dl;
    h->flags = flags;
    set_dl_err(NULL);
    *out_handle = (uint64_t)(uintptr_t)h;
    return 0;
}

void zrowui_shim_dl_close(uint64_t handle) {
    if (handle == 0) {
        return;
    }
    ZrowuiDlHandle *h = (ZrowuiDlHandle *)(uintptr_t)handle;
    if (h->dl != NULL && (h->flags & ZROWUI_DL_FLAG_NODELETE) == 0) {
        dlclose(h->dl);
    }
    free(h);
}

uint64_t zrowui_shim_dl_sym(uint64_t handle, const uint8_t *name, size_t name_len) {
    if (handle == 0 || name == NULL || name_len == 0) {
        set_dl_err("invalid dlsym argument");
        return 0;
    }
    ZrowuiDlHandle *h = (ZrowuiDlHandle *)(uintptr_t)handle;
    if (h->dl == NULL) {
        set_dl_err("closed dl handle");
        return 0;
    }
    char stack_name[256];
    char *name_z = dup_cstr(name, name_len, stack_name, sizeof(stack_name));
    if (name_z == NULL) {
        set_dl_err("symbol contains NUL or allocation failed");
        return 0;
    }
    (void)dlerror();
    void *sym = dlsym(h->dl, name_z);
    if (name_z != stack_name) {
        free(name_z);
    }
    if (sym == NULL) {
        const char *err = dlerror();
        set_dl_err(err != NULL ? err : "symbol not found");
        return 0;
    }
    set_dl_err(NULL);
    return (uint64_t)(uintptr_t)sym;
}

uint64_t zrowui_shim_dl_sym_default(const uint8_t *name, size_t name_len) {
    if (name == NULL || name_len == 0) {
        set_dl_err("invalid dlsym argument");
        return 0;
    }
    char stack_name[256];
    char *name_z = dup_cstr(name, name_len, stack_name, sizeof(stack_name));
    if (name_z == NULL) {
        set_dl_err("symbol contains NUL or allocation failed");
        return 0;
    }
    (void)dlerror();
    void *sym = dlsym(RTLD_DEFAULT, name_z);
    if (name_z != stack_name) {
        free(name_z);
    }
    if (sym == NULL) {
        const char *err = dlerror();
        set_dl_err(err != NULL ? err : "symbol not found");
        return 0;
    }
    set_dl_err(NULL);
    return (uint64_t)(uintptr_t)sym;
}

int32_t zrowui_shim_dl_pin_self(void) {
    if (atomic_load_explicit(&g_self_pinned, memory_order_acquire) != 0) {
        return 1;
    }
    void *h = open_self_image(RTLD_LAZY | RTLD_NOLOAD | RTLD_NODELETE);
    if (h == NULL) {
        return 0;
    }
    atomic_store_explicit(&g_self_pinned, 1, memory_order_release);
    return 1;
}
#endif

uint64_t zrowui_shim_dl_self_anchor(void) {
    return (uint64_t)(uintptr_t)&zrowui_dl_anchor;
}

size_t zrowui_shim_dl_last_error(uint8_t *out, size_t out_cap) {
    size_t n = g_dl_err_len;
    if (out != NULL && out_cap > 0 && n > 0) {
        size_t copy_n = (n < out_cap) ? n : out_cap;
        memcpy(out, g_dl_err, copy_n);
        return copy_n;
    }
    return n;
}

uint32_t zrowui_shim_call_u32_void(uint64_t fn_ptr) {
    if (fn_ptr == 0) {
        return 0;
    }
    typedef uint32_t (*fn_t)(void);
    fn_t fn = (fn_t)(uintptr_t)fn_ptr;
    return fn();
}

uint64_t zrowui_shim_call_u64_u64(uint64_t fn_ptr, uint64_t a0) {
    if (fn_ptr == 0) {
        return 0;
    }
    typedef uint64_t (*fn_t)(uint64_t);
    fn_t fn = (fn_t)(uintptr_t)fn_ptr;
    return fn(a0);
}

int32_t zrowui_shim_call_i32_u64_u64(uint64_t fn_ptr, uint64_t a0, uint64_t a1) {
    if (fn_ptr == 0) {
        return -EINVAL;
    }
    typedef int32_t (*fn_t)(uint64_t, uint64_t);
    fn_t fn = (fn_t)(uintptr_t)fn_ptr;
    return fn(a0, a1);
}

int32_t zrowui_shim_call_i32_vtable_bounded(
    uint64_t vtable_ptr,
    uint32_t table_bytes,
    uint32_t slot_index,
    uint64_t ctx,
    uint64_t a0,
    uint64_t a1
) {
    if (vtable_ptr == 0 || (vtable_ptr % sizeof(uint64_t)) != 0u) {
        return -EINVAL;
    }
    uint64_t need = ((uint64_t)slot_index + 1u) * sizeof(uint64_t);
    if (need > (uint64_t)table_bytes) {
        return -EINVAL;
    }
    const uint64_t *slots = (const uint64_t *)(uintptr_t)vtable_ptr;
    uint64_t fn_ptr = slots[slot_index];
    if (fn_ptr == 0) {
        return -ENOSYS;
    }
    typedef int32_t (*vfn_t)(uint64_t, uint64_t, uint64_t);
    vfn_t fn = (vfn_t)(uintptr_t)fn_ptr;
    return fn(ctx, a0, a1);
}

int32_t zrowui_shim_call_i32_vtable(
    uint64_t vtable_ptr,
    uint32_t slot_index,
    uint64_t ctx,
    uint64_t a0,
    uint64_t a1
) {
    if (vtable_ptr == 0 || slot_index < 2u || (vtable_ptr % sizeof(uint64_t)) != 0u) {
        return -EINVAL;
    }
    uint32_t table_bytes = read_u32_le((const uint8_t *)(uintptr_t)vtable_ptr);
    if (table_bytes < 16u) {
        return -EINVAL;
    }
    return zrowui_shim_call_i32_vtable_bounded(vtable_ptr, table_bytes, slot_index, ctx, a0, a1);
}

#ifndef _WIN32
#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
typedef struct ElfFindIdCtx {
    uintptr_t target_addr;
    uint8_t *out;
    size_t out_cap;
    uint32_t *out_len;
    int32_t rc;
    int found_image;
} ElfFindIdCtx;

static int elf_find_id_cb(struct dl_phdr_info *info, size_t size, void *data) {
    (void)size;
    ElfFindIdCtx *ctx = (ElfFindIdCtx *)data;
    if (info == NULL || info->dlpi_phdr == NULL || info->dlpi_phnum == 0) {
        return 0;
    }
    uintptr_t bias = (uintptr_t)info->dlpi_addr;
    int match = 0;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_LOAD || ph->p_memsz == 0) {
            continue;
        }
        uintptr_t start = bias + (uintptr_t)ph->p_vaddr;
        if ((uintptr_t)ph->p_memsz > UINTPTR_MAX - start) {
            continue;
        }
        uintptr_t end = start + (uintptr_t)ph->p_memsz;
        if (ctx->target_addr >= start && ctx->target_addr < end) {
            match = 1;
            break;
        }
    }
    if (!match) {
        return 0;
    }
    ctx->found_image = 1;
    ctx->rc = -3;
    for (ElfW(Half) i = 0; i < info->dlpi_phnum; ++i) {
        const ElfW(Phdr) *ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_NOTE || ph->p_filesz == 0 || ph->p_filesz > ZROWUI_MAX_LOAD_CMDS) {
            continue;
        }
        const uint8_t *note = (const uint8_t *)(bias + (uintptr_t)ph->p_vaddr);
        size_t primary = (ph->p_align == 8u) ? 8u : 4u;
        int32_t rc = parse_elf_notes(note, (size_t)ph->p_filesz, primary, ctx->out, ctx->out_cap, ctx->out_len);
        if (rc == -5 && primary == 8u) {
            rc = parse_elf_notes(note, (size_t)ph->p_filesz, 4u, ctx->out, ctx->out_cap, ctx->out_len);
        }
        if (rc == 0 || rc == -6) {
            ctx->rc = rc;
            return 1;
        }
    }
    return 1;
}
#endif

int32_t zrowui_shim_dl_image_id_of_addr(uint64_t addr, uint8_t *out, size_t out_cap, uint32_t *out_len) {
    if (addr == 0 || out == NULL || out_len == NULL) {
        return -4;
    }
    *out_len = 0;

#if defined(__linux__) || defined(__FreeBSD__) || defined(__OpenBSD__) || defined(__NetBSD__)
    ElfFindIdCtx ctx;
    ctx.target_addr = (uintptr_t)addr;
    ctx.out = out;
    ctx.out_cap = out_cap;
    ctx.out_len = out_len;
    ctx.rc = -2;
    ctx.found_image = 0;
    (void)dl_iterate_phdr(elf_find_id_cb, &ctx);
    return ctx.rc;
#else
    Dl_info info;
    memset(&info, 0, sizeof(info));
    if (dladdr((const void *)(uintptr_t)addr, &info) == 0 || info.dli_fbase == NULL) {
        return -2;
    }
    const uint8_t *base = (const uint8_t *)info.dli_fbase;
    uint32_t magic = read_u32_le(base);
    if (magic == 0xfeedfacfu) {
        uint32_t ncmds = read_u32_le(base + 16u);
        uint32_t sizeofcmds = read_u32_le(base + 20u);
        if (sizeofcmds > ZROWUI_MAX_LOAD_CMDS) {
            return -5;
        }
        return parse_macho_uuid_from_cmds(base + 32u, sizeofcmds, ncmds, out, out_cap, out_len);
    }
    if (memcmp(base, "\x7f" "ELF", 4) == 0) {
        if (base[4] != 2u || base[5] != 1u || base[6] != 1u) {
            return -5;
        }
        uint16_t e_phentsize = read_u16_le(base + 54u);
        uint16_t e_phnum = read_u16_le(base + 56u);
        uint64_t e_phoff = read_u64_le(base + 32u);
        if (e_phentsize < 56u || e_phnum == 0u || e_phnum > 256u || e_phoff < 64u || e_phoff > ZROWUI_MAX_LOAD_CMDS) {
            return -5;
        }
        uint64_t ph_bytes = (uint64_t)e_phnum * (uint64_t)e_phentsize;
        if (ph_bytes > ZROWUI_MAX_LOAD_CMDS || (uintptr_t)base > UINTPTR_MAX - (uintptr_t)e_phoff - (uintptr_t)ph_bytes) {
            return -5;
        }
        uintptr_t min_load_vaddr = UINTPTR_MAX;
        int has_load = 0;
        for (uint16_t i = 0; i < e_phnum; ++i) {
            const uint8_t *ph = base + e_phoff + (uint64_t)i * e_phentsize;
            if (read_u32_le(ph) == 1u) {
                uintptr_t vaddr = (uintptr_t)read_u64_le(ph + 16u);
                if (!has_load || vaddr < min_load_vaddr) {
                    min_load_vaddr = vaddr;
                    has_load = 1;
                }
            }
        }
        if (!has_load) {
            return -5;
        }
        uintptr_t load_bias = (uintptr_t)base - min_load_vaddr;
        for (uint16_t i = 0; i < e_phnum; ++i) {
            const uint8_t *ph = base + e_phoff + (uint64_t)i * e_phentsize;
            uint32_t p_type = read_u32_le(ph);
            if (p_type != 4u) {
                continue;
            }
            uint64_t p_vaddr = read_u64_le(ph + 16u);
            uint64_t p_filesz = read_u64_le(ph + 32u);
            uint64_t p_align = read_u64_le(ph + 48u);
            if (p_filesz == 0 || p_filesz > ZROWUI_MAX_LOAD_CMDS) {
                continue;
            }
            const uint8_t *note = (const uint8_t *)(load_bias + (uintptr_t)p_vaddr);
            size_t primary = (p_align == 8u) ? 8u : 4u;
            int32_t rc = parse_elf_notes(note, (size_t)p_filesz, primary, out, out_cap, out_len);
            if (rc == -5 && primary == 8u) {
                rc = parse_elf_notes(note, (size_t)p_filesz, 4u, out, out_cap, out_len);
            }
            if (rc == 0 || rc == -6) {
                return rc;
            }
        }
        return -3;
    }
    return -5;
#endif
}

int32_t zrowui_shim_dl_file_id(const uint8_t *path, size_t path_len, uint8_t *out, size_t out_cap, uint32_t *out_len) {
    if (path == NULL || path_len == 0 || out == NULL || out_len == NULL) {
        return -4;
    }
    *out_len = 0;

    char stack_path[512];
    char *path_z = dup_cstr(path, path_len, stack_path, sizeof(stack_path));
    if (path_z == NULL) {
        return -4;
    }

    int open_flags = O_RDONLY;
#ifdef O_CLOEXEC
    open_flags |= O_CLOEXEC;
#endif
    int fd = open(path_z, open_flags);
    if (path_z != stack_path) {
        free(path_z);
    }
    if (fd < 0) {
        return -1;
    }

    uint8_t head[64];
    memset(head, 0, sizeof(head));
    if (!pread_exact(fd, head, 32u, 0u)) {
        close(fd);
        return -5;
    }

    uint32_t be_magic = read_u32_be(head);
    uint64_t base_off = 0u;
    if (be_magic == 0xcafebabeu || be_magic == 0xcafebabfu) {
        int wide = (be_magic == 0xcafebabfu);
        uint32_t count = read_u32_be(head + 4u);
        int32_t want_cpu = expected_macho_cpu();
        if (count == 0u || count > ZROWUI_MAX_FAT_ARCHES || want_cpu < 0) {
            close(fd);
            return -5;
        }
        uint64_t entry_sz = wide ? 32u : 20u;
        int found = 0;
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t arch[32];
            if (!pread_exact(fd, arch, (size_t)entry_sz, 8u + (uint64_t)i * entry_sz)) {
                close(fd);
                return -5;
            }
            if (read_i32_be(arch) == want_cpu) {
                base_off = wide ? read_u64_be(arch + 8u) : (uint64_t)read_u32_be(arch + 8u);
                found = 1;
                break;
            }
        }
        if (!found || !pread_exact(fd, head, 32u, base_off)) {
            close(fd);
            return -5;
        }
    }

    uint32_t le_magic = read_u32_le(head);
    if (le_magic == 0xfeedfacfu) {
        int32_t cputype = read_i32_le(head + 4u);
        int32_t want_cpu = expected_macho_cpu();
        if (want_cpu >= 0 && cputype != want_cpu) {
            close(fd);
            return -5;
        }
        uint32_t ncmds = read_u32_le(head + 16u);
        uint32_t sizeofcmds = read_u32_le(head + 20u);
        if (sizeofcmds > ZROWUI_MAX_LOAD_CMDS) {
            close(fd);
            return -5;
        }
        uint8_t *cmds = (uint8_t *)malloc(sizeofcmds > 0 ? sizeofcmds : 1u);
        if (cmds == NULL) {
            close(fd);
            return -5;
        }
        int ok = pread_exact(fd, cmds, sizeofcmds, base_off + 32u);
        close(fd);
        if (!ok) {
            free(cmds);
            return -5;
        }
        int32_t rc = parse_macho_uuid_from_cmds(cmds, sizeofcmds, ncmds, out, out_cap, out_len);
        free(cmds);
        return rc;
    }

    if (memcmp(head, "\x7f" "ELF", 4) == 0) {
        if (!pread_exact(fd, head + 32u, 32u, 32u)) {
            close(fd);
            return -5;
        }
        if (head[4] != 2u || head[5] != 1u || head[6] != 1u) {
            close(fd);
            return -5;
        }
        uint16_t e_type = read_u16_le(head + 16u);
        uint16_t e_machine = read_u16_le(head + 18u);
        uint16_t want_m = expected_elf_machine();
        uint16_t e_phentsize = read_u16_le(head + 54u);
        uint16_t e_phnum = read_u16_le(head + 56u);
        uint64_t e_phoff = read_u64_le(head + 32u);
        if (e_type != 3u || (want_m != 0u && e_machine != want_m) || e_phentsize < 56u || e_phnum == 0u || e_phoff < 64u) {
            close(fd);
            return -5;
        }
        uint64_t ph_bytes = (uint64_t)e_phnum * (uint64_t)e_phentsize;
        if (ph_bytes > ZROWUI_MAX_LOAD_CMDS) {
            close(fd);
            return -5;
        }
        uint8_t *phdrs = (uint8_t *)malloc((size_t)ph_bytes);
        if (phdrs == NULL || !pread_exact(fd, phdrs, (size_t)ph_bytes, e_phoff)) {
            free(phdrs);
            close(fd);
            return -5;
        }
        int32_t final_rc = -3;
        for (uint16_t i = 0; i < e_phnum; ++i) {
            const uint8_t *ph = phdrs + (size_t)i * e_phentsize;
            uint32_t p_type = read_u32_le(ph);
            if (p_type != 4u) {
                continue;
            }
            uint64_t p_offset = read_u64_le(ph + 8u);
            uint64_t p_filesz = read_u64_le(ph + 32u);
            uint64_t p_align = read_u64_le(ph + 48u);
            if (p_filesz == 0u || p_filesz > ZROWUI_MAX_LOAD_CMDS) {
                continue;
            }
            uint8_t *note = (uint8_t *)malloc((size_t)p_filesz);
            if (note == NULL) {
                continue;
            }
            if (pread_exact(fd, note, (size_t)p_filesz, p_offset)) {
                size_t primary = (p_align == 8u) ? 8u : 4u;
                int32_t rc = parse_elf_notes(note, (size_t)p_filesz, primary, out, out_cap, out_len);
                if (rc == -5 && primary == 8u) {
                    rc = parse_elf_notes(note, (size_t)p_filesz, 4u, out, out_cap, out_len);
                }
                if (rc == 0 || rc == -6) {
                    free(note);
                    final_rc = rc;
                    break;
                }
                final_rc = rc;
            }
            free(note);
        }
        free(phdrs);
        close(fd);
        return final_rc;
    }

    close(fd);
    return -5;
}
#endif
#endif
