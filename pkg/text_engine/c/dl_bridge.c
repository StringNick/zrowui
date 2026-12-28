#ifndef __wasm__
#include "hb_bridge.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#endif
#include <stdlib.h>
#include <string.h>

// ------------------------------------------------------------------ Owned byte buffer & mmap

uint64_t zr_hb_bytes_alloc_copy(const uint8_t *data, size_t len) {
    if (data == NULL || len == 0) {
        return 0;
    }
    uint8_t *buf = (uint8_t *)malloc(len);
    if (buf == NULL) {
        return 0;
    }
    memcpy(buf, data, len);
    return (uint64_t)(uintptr_t)buf;
}

void zr_hb_bytes_free(uint64_t ptr_raw) {
    if (ptr_raw != 0) {
        free((void *)(uintptr_t)ptr_raw);
    }
}

uint32_t zr_hb_bytes_copy_out(uint64_t ptr_raw, uint32_t len, uint32_t offset, uint8_t *out, size_t out_cap) {
    if (ptr_raw == 0 || out == NULL || out_cap == 0 || offset >= len) {
        return 0;
    }
    uint32_t avail = len - offset;
    uint32_t n = (avail < out_cap) ? avail : (uint32_t)out_cap;
    memcpy(out, ((const uint8_t *)(uintptr_t)ptr_raw) + offset, n);
    return n;
}

static char *dup_cstr_local(const uint8_t *s, size_t len, char *stack_buf, size_t stack_cap) {
    if (s == NULL) {
        return NULL;
    }
    if (memchr(s, 0, len) != NULL) {
        return NULL;
    }
    char *dst = (len + 1u <= stack_cap) ? stack_buf : (char *)malloc(len + 1u);
    if (dst == NULL) {
        return NULL;
    }
    if (len > 0) {
        memcpy(dst, s, len);
    }
    dst[len] = '\0';
    return dst;
}

#ifdef _WIN32
static wchar_t *utf8_to_wide_local(const uint8_t *s, size_t len, wchar_t *stack_buf, size_t stack_cap) {
    if (s == NULL || len == 0) {
        return NULL;
    }
    if (memchr(s, 0, len) != NULL || len > (size_t)INT_MAX) {
        return NULL;
    }
    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)s, (int)len, NULL, 0);
    if (need <= 0) {
        return NULL;
    }
    size_t total = (size_t)need + 1u;
    wchar_t *dst = (total <= stack_cap) ? stack_buf : (wchar_t *)malloc(total * sizeof(wchar_t));
    if (dst == NULL) {
        return NULL;
    }
    int wrote = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)s, (int)len, dst, need);
    if (wrote != need) {
        if (dst != stack_buf) {
            free(dst);
        }
        return NULL;
    }
    dst[need] = L'\0';
    return dst;
}

static int is_linux_only_soname(const char *name) {
    if (name == NULL) {
        return 1;
    }
    return strncmp(name, "libfontconfig", 13) == 0 || strncmp(name, "libthai", 7) == 0;
}

static void *zr_dlopen(const char *name) {
    if (name == NULL || name[0] == '\0' || is_linux_only_soname(name)) {
        return NULL;
    }
    wchar_t stack_wname[260];
    size_t nlen = strlen(name);
    wchar_t *wname = utf8_to_wide_local((const uint8_t *)name, nlen, stack_wname, 260);
    if (wname == NULL) {
        return NULL;
    }
    HMODULE mod = LoadLibraryW(wname);
    if (wname != stack_wname) {
        free(wname);
    }
    return (void *)mod;
}

static void *zr_dlsym(void *handle, const char *sym) {
    if (handle == NULL || sym == NULL) {
        return NULL;
    }
    FARPROC proc = GetProcAddress((HMODULE)handle, sym);
    return (void *)(uintptr_t)proc;
}

static void zr_dlclose(void *handle) {
    if (handle != NULL) {
        FreeLibrary((HMODULE)handle);
    }
}

static const char *zr_dlerror(void) {
    return "dynamic library unavailable on Windows";
}

int32_t zr_hb_file_map(const uint8_t *path, size_t path_len, uint64_t *out_ptr, uint32_t *out_len) {
    if (path == NULL || path_len == 0 || out_ptr == NULL || out_len == NULL) {
        return -1;
    }
    *out_ptr = 0;
    *out_len = 0;
    wchar_t stack_wpath[512];
    wchar_t *wpath = utf8_to_wide_local(path, path_len, stack_wpath, 512);
    if (wpath == NULL) {
        return -1;
    }
    HANDLE fh = CreateFileW(
        wpath,
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        NULL
    );
    if (wpath != stack_wpath) {
        free(wpath);
    }
    if (fh == INVALID_HANDLE_VALUE) {
        return -2;
    }
    LARGE_INTEGER file_size;
    file_size.QuadPart = 0;
    if (!GetFileSizeEx(fh, &file_size) || file_size.QuadPart <= 0 || (uint64_t)file_size.QuadPart > (uint64_t)UINT32_MAX) {
        CloseHandle(fh);
        return -3;
    }
    HANDLE mh = CreateFileMappingW(fh, NULL, PAGE_READONLY, 0, 0, NULL);
    if (mh == NULL) {
        CloseHandle(fh);
        return -4;
    }
    void *mapped = MapViewOfFile(mh, FILE_MAP_READ, 0, 0, 0);
    CloseHandle(mh);
    CloseHandle(fh);
    if (mapped == NULL) {
        return -4;
    }
    *out_ptr = (uint64_t)(uintptr_t)mapped;
    *out_len = (uint32_t)file_size.QuadPart;
    return 0;
}

void zr_hb_file_unmap(uint64_t ptr_raw, uint32_t len) {
    (void)len;
    if (ptr_raw != 0) {
        UnmapViewOfFile((LPCVOID)(uintptr_t)ptr_raw);
    }
}
#else
static void *zr_dlopen(const char *name) {
    return dlopen(name, RTLD_LAZY | RTLD_LOCAL);
}

static void *zr_dlsym(void *handle, const char *sym) {
    return dlsym(handle, sym);
}

static void zr_dlclose(void *handle) {
    if (handle != NULL) {
        dlclose(handle);
    }
}

static const char *zr_dlerror(void) {
    return dlerror();
}

int32_t zr_hb_file_map(const uint8_t *path, size_t path_len, uint64_t *out_ptr, uint32_t *out_len) {
    if (path == NULL || path_len == 0 || out_ptr == NULL || out_len == NULL) {
        return -1;
    }
    *out_ptr = 0;
    *out_len = 0;
    char stack_path[1024];
    char *path_z = dup_cstr_local(path, path_len, stack_path, sizeof(stack_path));
    if (path_z == NULL) {
        return -1;
    }
    int flags = O_RDONLY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    int fd = open(path_z, flags);
    if (path_z != stack_path) {
        free(path_z);
    }
    if (fd < 0) {
        return -2;
    }
    off_t end = lseek(fd, 0, SEEK_END);
    if (end <= 0 || end > (off_t)UINT32_MAX) {
        close(fd);
        return -3;
    }
    size_t len = (size_t)end;
    void *mapped = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (mapped == MAP_FAILED) {
        return -4;
    }
    *out_ptr = (uint64_t)(uintptr_t)mapped;
    *out_len = (uint32_t)len;
    return 0;
}

void zr_hb_file_unmap(uint64_t ptr_raw, uint32_t len) {
    if (ptr_raw != 0 && len > 0) {
        munmap((void *)(uintptr_t)ptr_raw, (size_t)len);
    }
}
#endif

// ------------------------------------------------------------------ Optional libthai (dlopen)

typedef void ZrThBrk;

typedef struct ZrThaiCtx {
    void *dl;
    ZrThBrk *brk;
    int32_t status; // 0 ready, 1 missing lib, 2 missing sym, 3 no dictionary
    ZrThBrk *(*th_brk_new)(const char *dictpath);
    void (*th_brk_delete)(ZrThBrk *brk);
    int (*th_brk_wc_find_breaks)(ZrThBrk *brk, const int32_t *s, int *pos, size_t pos_sz);
} ZrThaiCtx;

#define LOAD_SYM(dl, dst, name) do { \
    void *sym_ = zr_dlsym((dl), (name)); \
    if (sym_ == NULL) { goto missing_sym; } \
    memcpy(&(dst), &sym_, sizeof(sym_)); \
} while (0)

int32_t zr_hb_thai_open(const uint8_t *soname, size_t soname_len, uint64_t *out_handle) {
    if (out_handle == NULL || soname == NULL || soname_len == 0) {
        return 1;
    }
    *out_handle = 0;
    ZrThaiCtx *ctx = (ZrThaiCtx *)calloc(1, sizeof(ZrThaiCtx));
    if (ctx == NULL) {
        return -1;
    }
    char stack_name[256];
    char *name_z = dup_cstr_local(soname, soname_len, stack_name, sizeof(stack_name));
    if (name_z == NULL) {
        ctx->status = 1;
        *out_handle = (uint64_t)(uintptr_t)ctx;
        return 1;
    }
    (void)zr_dlerror();
    void *dl = zr_dlopen(name_z);
    if (name_z != stack_name) {
        free(name_z);
    }
    if (dl == NULL) {
        ctx->status = 1;
        *out_handle = (uint64_t)(uintptr_t)ctx;
        return 1;
    }
    ctx->dl = dl;
    LOAD_SYM(dl, ctx->th_brk_new, "th_brk_new");
    LOAD_SYM(dl, ctx->th_brk_delete, "th_brk_delete");
    LOAD_SYM(dl, ctx->th_brk_wc_find_breaks, "th_brk_wc_find_breaks");
    ctx->brk = ctx->th_brk_new(NULL);
    ctx->status = (ctx->brk != NULL) ? 0 : 3;
    *out_handle = (uint64_t)(uintptr_t)ctx;
    return ctx->status;

missing_sym:
    zr_dlclose(dl);
    ctx->dl = NULL;
    ctx->status = 2;
    *out_handle = (uint64_t)(uintptr_t)ctx;
    return 2;
}

void zr_hb_thai_close(uint64_t h) {
    if (h == 0) {
        return;
    }
    ZrThaiCtx *ctx = (ZrThaiCtx *)(uintptr_t)h;
    if (ctx->brk != NULL && ctx->th_brk_delete != NULL) {
        ctx->th_brk_delete(ctx->brk);
    }
    if (ctx->dl != NULL) {
        zr_dlclose(ctx->dl);
    }
    free(ctx);
}

int32_t zr_hb_thai_status(uint64_t h) {
    if (h == 0) {
        return 1;
    }
    return ((const ZrThaiCtx *)(uintptr_t)h)->status;
}

int32_t zr_hb_thai_find_breaks(uint64_t h, const int32_t *wide, size_t wide_len, int32_t *out_pos, size_t pos_cap) {
    if (h == 0 || wide == NULL || wide_len == 0 || out_pos == NULL || pos_cap == 0) {
        return 0;
    }
    ZrThaiCtx *ctx = (ZrThaiCtx *)(uintptr_t)h;
    if (ctx->brk == NULL || ctx->th_brk_wc_find_breaks == NULL) {
        return 0;
    }
    // Caller must NUL-terminate `wide`.
    return (int32_t)ctx->th_brk_wc_find_breaks(ctx->brk, wide, out_pos, pos_cap);
}

// ------------------------------------------------------------------ Optional libfontconfig (dlopen)

typedef struct ZrFcFontSet {
    int nfont;
    int sfont;
    void **fonts;
} ZrFcFontSet;

typedef struct ZrFcCtx {
    void *dl;
    int32_t status; // 0 ready, 1 missing lib, 2 missing sym
    char last_err[256];
    void *(*FcInitLoadConfigAndFonts)(void);
    void *(*FcConfigCreate)(void);
    int (*FcConfigParseAndLoad)(void *, const char *, int);
    int (*FcConfigBuildFonts)(void *);
    void (*FcConfigDestroy)(void *);
    int (*FcConfigUptoDate)(void *);
    void *(*FcPatternCreate)(void);
    void (*FcPatternDestroy)(void *);
    int (*FcPatternAddString)(void *, const char *, const char *);
    int (*FcPatternAddInteger)(void *, const char *, int);
    int (*FcPatternGetString)(const void *, const char *, int, const char **);
    int (*FcPatternGetInteger)(const void *, const char *, int, int *);
    int (*FcPatternGetDouble)(const void *, const char *, int, double *);
    int (*FcPatternGetBool)(const void *, const char *, int, int *);
    int (*FcPatternGetCharSet)(const void *, const char *, int, void **);
    int (*FcConfigSubstitute)(void *, void *, int);
    void (*FcDefaultSubstitute)(void *);
    ZrFcFontSet *(*FcFontSort)(void *, void *, int, void **, int *);
    void *(*FcFontMatch)(void *, void *, int *);
    void (*FcFontSetDestroy)(ZrFcFontSet *);
    int (*FcCharSetHasChar)(const void *, uint32_t);
    void *(*FcCharSetCopy)(void *);
    void (*FcCharSetDestroy)(void *);
    int (*FcWeightFromOpenType)(int);
    int (*FcWeightToOpenType)(int);
} ZrFcCtx;

static void fc_set_err(ZrFcCtx *ctx, const char *msg) {
    if (msg == NULL) {
        ctx->last_err[0] = '\0';
        return;
    }
    size_t n = strlen(msg);
    if (n >= sizeof(ctx->last_err)) {
        n = sizeof(ctx->last_err) - 1u;
    }
    memcpy(ctx->last_err, msg, n);
    ctx->last_err[n] = '\0';
}

int32_t zr_hb_fc_open(const uint8_t *soname, size_t soname_len, uint64_t *out_handle) {
    if (out_handle == NULL || soname == NULL || soname_len == 0) {
        return 1;
    }
    *out_handle = 0;
    ZrFcCtx *ctx = (ZrFcCtx *)calloc(1, sizeof(ZrFcCtx));
    if (ctx == NULL) {
        return -1;
    }
    char stack_name[256];
    char *name_z = dup_cstr_local(soname, soname_len, stack_name, sizeof(stack_name));
    if (name_z == NULL) {
        ctx->status = 1;
        fc_set_err(ctx, "invalid fontconfig soname");
        *out_handle = (uint64_t)(uintptr_t)ctx;
        return 1;
    }
    (void)zr_dlerror();
    void *dl = zr_dlopen(name_z);
    if (name_z != stack_name) {
        free(name_z);
    }
    if (dl == NULL) {
        ctx->status = 1;
        fc_set_err(ctx, zr_dlerror());
        *out_handle = (uint64_t)(uintptr_t)ctx;
        return 1;
    }
    ctx->dl = dl;
    LOAD_SYM(dl, ctx->FcInitLoadConfigAndFonts, "FcInitLoadConfigAndFonts");
    LOAD_SYM(dl, ctx->FcConfigCreate, "FcConfigCreate");
    LOAD_SYM(dl, ctx->FcConfigParseAndLoad, "FcConfigParseAndLoad");
    LOAD_SYM(dl, ctx->FcConfigBuildFonts, "FcConfigBuildFonts");
    LOAD_SYM(dl, ctx->FcConfigDestroy, "FcConfigDestroy");
    LOAD_SYM(dl, ctx->FcConfigUptoDate, "FcConfigUptoDate");
    LOAD_SYM(dl, ctx->FcPatternCreate, "FcPatternCreate");
    LOAD_SYM(dl, ctx->FcPatternDestroy, "FcPatternDestroy");
    LOAD_SYM(dl, ctx->FcPatternAddString, "FcPatternAddString");
    LOAD_SYM(dl, ctx->FcPatternAddInteger, "FcPatternAddInteger");
    LOAD_SYM(dl, ctx->FcPatternGetString, "FcPatternGetString");
    LOAD_SYM(dl, ctx->FcPatternGetInteger, "FcPatternGetInteger");
    LOAD_SYM(dl, ctx->FcPatternGetDouble, "FcPatternGetDouble");
    LOAD_SYM(dl, ctx->FcPatternGetBool, "FcPatternGetBool");
    LOAD_SYM(dl, ctx->FcPatternGetCharSet, "FcPatternGetCharSet");
    LOAD_SYM(dl, ctx->FcConfigSubstitute, "FcConfigSubstitute");
    LOAD_SYM(dl, ctx->FcDefaultSubstitute, "FcDefaultSubstitute");
    LOAD_SYM(dl, ctx->FcFontSort, "FcFontSort");
    LOAD_SYM(dl, ctx->FcFontMatch, "FcFontMatch");
    LOAD_SYM(dl, ctx->FcFontSetDestroy, "FcFontSetDestroy");
    LOAD_SYM(dl, ctx->FcCharSetHasChar, "FcCharSetHasChar");
    LOAD_SYM(dl, ctx->FcCharSetCopy, "FcCharSetCopy");
    LOAD_SYM(dl, ctx->FcCharSetDestroy, "FcCharSetDestroy");
    LOAD_SYM(dl, ctx->FcWeightFromOpenType, "FcWeightFromOpenType");
    LOAD_SYM(dl, ctx->FcWeightToOpenType, "FcWeightToOpenType");
    ctx->status = 0;
    *out_handle = (uint64_t)(uintptr_t)ctx;
    return 0;

missing_sym:
    fc_set_err(ctx, "missing fontconfig symbol");
    zr_dlclose(dl);
    ctx->dl = NULL;
    ctx->status = 2;
    *out_handle = (uint64_t)(uintptr_t)ctx;
    return 2;
}

void zr_hb_fc_close(uint64_t h) {
    if (h == 0) {
        return;
    }
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx->dl != NULL) {
        zr_dlclose(ctx->dl);
    }
    free(ctx);
}

int32_t zr_hb_fc_last_error(uint64_t h, uint8_t *out, size_t out_cap) {
    if (h == 0 || out == NULL || out_cap == 0) {
        return 0;
    }
    const ZrFcCtx *ctx = (const ZrFcCtx *)(uintptr_t)h;
    size_t n = strlen(ctx->last_err);
    if (n > out_cap) {
        n = out_cap;
    }
    if (n > 0) {
        memcpy(out, ctx->last_err, n);
    }
    return (int32_t)n;
}

uint64_t zr_hb_fc_load_default_config(uint64_t h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0) {
        return 0;
    }
    return (uint64_t)(uintptr_t)ctx->FcInitLoadConfigAndFonts();
}

uint64_t zr_hb_fc_load_config_file(uint64_t h, const uint8_t *path, size_t path_len) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || path == NULL || path_len == 0) {
        return 0;
    }
    char stack_path[1024];
    char *path_z = dup_cstr_local(path, path_len, stack_path, sizeof(stack_path));
    if (path_z == NULL) {
        return 0;
    }
    void *c = ctx->FcConfigCreate();
    if (c == NULL) {
        if (path_z != stack_path) free(path_z);
        return 0;
    }
    int ok = ctx->FcConfigParseAndLoad(c, path_z, 1) != 0 && ctx->FcConfigBuildFonts(c) != 0;
    if (path_z != stack_path) free(path_z);
    if (!ok) {
        ctx->FcConfigDestroy(c);
        return 0;
    }
    return (uint64_t)(uintptr_t)c;
}

void zr_hb_fc_config_destroy(uint64_t h, uint64_t cfg_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx != NULL && ctx->status == 0 && cfg_h != 0) {
        ctx->FcConfigDestroy((void *)(uintptr_t)cfg_h);
    }
}

int32_t zr_hb_fc_config_upto_date(uint64_t h, uint64_t cfg_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || cfg_h == 0) {
        return 0;
    }
    return ctx->FcConfigUptoDate((void *)(uintptr_t)cfg_h) != 0 ? 1 : 0;
}

int32_t zr_hb_fc_weight_from_ot(uint64_t h, int32_t ot_weight) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0) {
        return 80;
    }
    return ctx->FcWeightFromOpenType(ot_weight);
}

int32_t zr_hb_fc_weight_to_ot(uint64_t h, int32_t fc_weight) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0) {
        return 400;
    }
    return ctx->FcWeightToOpenType(fc_weight);
}

uint64_t zr_hb_fc_pattern_make(
    uint64_t h,
    uint64_t cfg_h,
    const uint8_t *preferred,
    size_t preferred_len,
    const uint8_t *family,
    size_t family_len,
    int32_t ot_weight,
    int32_t slant,
    const uint8_t *lang,
    size_t lang_len
) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || family == NULL || family_len == 0) {
        return 0;
    }
    void *p = ctx->FcPatternCreate();
    if (p == NULL) {
        return 0;
    }
    char stack_buf[512];
    if (preferred != NULL && preferred_len > 0) {
        char *pz = dup_cstr_local(preferred, preferred_len, stack_buf, sizeof(stack_buf));
        if (pz == NULL) {
            ctx->FcPatternDestroy(p);
            return 0;
        }
        int ok = ctx->FcPatternAddString(p, "family", pz);
        if (pz != stack_buf) free(pz);
        if (ok == 0) {
            ctx->FcPatternDestroy(p);
            return 0;
        }
    }
    char *fz = dup_cstr_local(family, family_len, stack_buf, sizeof(stack_buf));
    if (fz == NULL) {
        ctx->FcPatternDestroy(p);
        return 0;
    }
    int ok = ctx->FcPatternAddString(p, "family", fz);
    if (fz != stack_buf) free(fz);
    if (ok == 0) {
        ctx->FcPatternDestroy(p);
        return 0;
    }
    if (ctx->FcPatternAddInteger(p, "weight", ctx->FcWeightFromOpenType(ot_weight)) == 0) {
        ctx->FcPatternDestroy(p);
        return 0;
    }
    if (ctx->FcPatternAddInteger(p, "slant", slant) == 0) {
        ctx->FcPatternDestroy(p);
        return 0;
    }
    if (lang != NULL && lang_len > 0) {
        char *lz = dup_cstr_local(lang, lang_len, stack_buf, sizeof(stack_buf));
        if (lz == NULL) {
            ctx->FcPatternDestroy(p);
            return 0;
        }
        ok = ctx->FcPatternAddString(p, "lang", lz);
        if (lz != stack_buf) free(lz);
        if (ok == 0) {
            ctx->FcPatternDestroy(p);
            return 0;
        }
    }
    (void)ctx->FcConfigSubstitute((void *)(uintptr_t)cfg_h, p, 0);
    ctx->FcDefaultSubstitute(p);
    return (uint64_t)(uintptr_t)p;
}

void zr_hb_fc_pattern_destroy(uint64_t h, uint64_t pat_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx != NULL && ctx->status == 0 && pat_h != 0) {
        ctx->FcPatternDestroy((void *)(uintptr_t)pat_h);
    }
}

uint64_t zr_hb_fc_font_match(uint64_t h, uint64_t cfg_h, uint64_t pat_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || pat_h == 0) {
        return 0;
    }
    int res = 0;
    return (uint64_t)(uintptr_t)ctx->FcFontMatch((void *)(uintptr_t)cfg_h, (void *)(uintptr_t)pat_h, &res);
}

uint64_t zr_hb_fc_font_sort(uint64_t h, uint64_t cfg_h, uint64_t pat_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || pat_h == 0) {
        return 0;
    }
    int res = 0;
    return (uint64_t)(uintptr_t)ctx->FcFontSort((void *)(uintptr_t)cfg_h, (void *)(uintptr_t)pat_h, 1, NULL, &res);
}

uint32_t zr_hb_fc_font_set_count(uint64_t h, uint64_t set_h) {
    (void)h;
    if (set_h == 0) {
        return 0;
    }
    const ZrFcFontSet *set = (const ZrFcFontSet *)(uintptr_t)set_h;
    return (set->nfont > 0 && set->fonts != NULL) ? (uint32_t)set->nfont : 0;
}

uint64_t zr_hb_fc_font_set_get(uint64_t h, uint64_t set_h, uint32_t index) {
    (void)h;
    if (set_h == 0) {
        return 0;
    }
    const ZrFcFontSet *set = (const ZrFcFontSet *)(uintptr_t)set_h;
    if (set->fonts == NULL || (int)index >= set->nfont) {
        return 0;
    }
    return (uint64_t)(uintptr_t)set->fonts[index];
}

void zr_hb_fc_font_set_destroy(uint64_t h, uint64_t set_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx != NULL && ctx->status == 0 && set_h != 0) {
        ctx->FcFontSetDestroy((ZrFcFontSet *)(uintptr_t)set_h);
    }
}

uint32_t zr_hb_fc_pat_get_string(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, uint8_t *out, size_t out_cap) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || pat_h == 0 || obj == NULL || obj_len == 0) {
        return 0;
    }
    char stack_obj[64];
    char *oz = dup_cstr_local(obj, obj_len, stack_obj, sizeof(stack_obj));
    if (oz == NULL) {
        return 0;
    }
    const char *val = NULL;
    int rc = ctx->FcPatternGetString((const void *)(uintptr_t)pat_h, oz, index, &val);
    if (oz != stack_obj) free(oz);
    if (rc != 0 || val == NULL) {
        return 0;
    }
    size_t n = strlen(val);
    if (out != NULL && out_cap > 0) {
        size_t c = (n < out_cap) ? n : out_cap;
        memcpy(out, val, c);
        return (uint32_t)c;
    }
    return (uint32_t)n;
}

int32_t zr_hb_fc_pat_get_int(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, int32_t *out_val) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || pat_h == 0 || obj == NULL || out_val == NULL) {
        return 0;
    }
    char stack_obj[64];
    char *oz = dup_cstr_local(obj, obj_len, stack_obj, sizeof(stack_obj));
    if (oz == NULL) {
        return 0;
    }
    int rc = ctx->FcPatternGetInteger((const void *)(uintptr_t)pat_h, oz, index, out_val);
    if (oz != stack_obj) free(oz);
    return rc == 0 ? 1 : 0;
}

int32_t zr_hb_fc_pat_get_double(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, double *out_val) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || pat_h == 0 || obj == NULL || out_val == NULL) {
        return 0;
    }
    char stack_obj[64];
    char *oz = dup_cstr_local(obj, obj_len, stack_obj, sizeof(stack_obj));
    if (oz == NULL) {
        return 0;
    }
    int rc = ctx->FcPatternGetDouble((const void *)(uintptr_t)pat_h, oz, index, out_val);
    if (oz != stack_obj) free(oz);
    return rc == 0 ? 1 : 0;
}

int32_t zr_hb_fc_pat_get_bool(uint64_t h, uint64_t pat_h, const uint8_t *obj, size_t obj_len, int32_t index, int32_t *out_val) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || pat_h == 0 || obj == NULL || out_val == NULL) {
        return 0;
    }
    char stack_obj[64];
    char *oz = dup_cstr_local(obj, obj_len, stack_obj, sizeof(stack_obj));
    if (oz == NULL) {
        return 0;
    }
    int rc = ctx->FcPatternGetBool((const void *)(uintptr_t)pat_h, oz, index, out_val);
    if (oz != stack_obj) free(oz);
    return rc == 0 ? 1 : 0;
}

uint64_t zr_hb_fc_pat_copy_charset(uint64_t h, uint64_t pat_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || pat_h == 0) {
        return 0;
    }
    void *cs = NULL;
    if (ctx->FcPatternGetCharSet((const void *)(uintptr_t)pat_h, "charset", 0, &cs) != 0 || cs == NULL) {
        return 0;
    }
    return (uint64_t)(uintptr_t)ctx->FcCharSetCopy(cs);
}

int32_t zr_hb_fc_charset_has_char(uint64_t h, uint64_t cs_h, uint32_t cp) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx == NULL || ctx->status != 0 || cs_h == 0) {
        return 0;
    }
    return ctx->FcCharSetHasChar((const void *)(uintptr_t)cs_h, cp) != 0 ? 1 : 0;
}

void zr_hb_fc_charset_destroy(uint64_t h, uint64_t cs_h) {
    ZrFcCtx *ctx = (ZrFcCtx *)(uintptr_t)h;
    if (ctx != NULL && ctx->status == 0 && cs_h != 0) {
        ctx->FcCharSetDestroy((void *)(uintptr_t)cs_h);
    }
}
#endif
