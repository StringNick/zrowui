// DirectWrite system font lookup for Windows.
// Pure C using private COM vtables so builds never require a C++ compiler or C++-only <dwrite.h>.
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
#include <unknwn.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

// Define GUIDs locally so linking only requires kernel32, ole32, and dwrite (no uuid.lib dependency).
static const GUID ZR_IID_IDWriteFactory = {
    0xb859ee5au, 0xd838u, 0x4b5bu,
    { 0xa2u, 0xe8u, 0x1au, 0xdcu, 0x7du, 0x93u, 0xdbu, 0x48u }
};

static const GUID ZR_IID_IDWriteLocalFontFileLoader = {
    0xb2d9f3ecu, 0xc9feu, 0x4a11u,
    { 0xa2u, 0xecu, 0xd8u, 0x62u, 0x08u, 0xf7u, 0xc0u, 0xa2u }
};

// DirectWrite enum values (matching Windows SDK <dwrite.h>).
typedef enum ZrDWriteFactoryType {
    ZR_DWRITE_FACTORY_TYPE_SHARED = 0
} ZrDWriteFactoryType;

typedef enum ZrDWriteFontWeight {
    ZR_DWRITE_FONT_WEIGHT_NORMAL = 400
} ZrDWriteFontWeight;

typedef enum ZrDWriteFontStretch {
    ZR_DWRITE_FONT_STRETCH_NORMAL = 5
} ZrDWriteFontStretch;

typedef enum ZrDWriteFontStyle {
    ZR_DWRITE_FONT_STYLE_NORMAL = 0,
    ZR_DWRITE_FONT_STYLE_ITALIC = 2
} ZrDWriteFontStyle;

// Private pure-C DirectWrite COM vtables (exact Windows SDK slot order, including all inherited slots).
typedef struct ZrDWriteFactory ZrDWriteFactory;
typedef struct ZrDWriteFontCollection ZrDWriteFontCollection;
typedef struct ZrDWriteFontFamily ZrDWriteFontFamily;
typedef struct ZrDWriteFont ZrDWriteFont;
typedef struct ZrDWriteFontFace ZrDWriteFontFace;
typedef struct ZrDWriteFontFile ZrDWriteFontFile;
typedef struct ZrDWriteFontFileLoader ZrDWriteFontFileLoader;
typedef struct ZrDWriteLocalFontFileLoader ZrDWriteLocalFontFileLoader;

typedef struct ZrDWriteFactoryVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteFactory *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteFactory *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteFactory *self);
    // IDWriteFactory (slots 3..7)
    HRESULT (STDMETHODCALLTYPE *GetSystemFontCollection)(ZrDWriteFactory *self, ZrDWriteFontCollection **collection, BOOL check_for_updates);
    HRESULT (STDMETHODCALLTYPE *CreateCustomFontCollection)(ZrDWriteFactory *self, void *loader, const void *key, UINT32 key_size, ZrDWriteFontCollection **collection);
    HRESULT (STDMETHODCALLTYPE *RegisterFontCollectionLoader)(ZrDWriteFactory *self, void *loader);
    HRESULT (STDMETHODCALLTYPE *UnregisterFontCollectionLoader)(ZrDWriteFactory *self, void *loader);
    HRESULT (STDMETHODCALLTYPE *CreateFontFileReference)(ZrDWriteFactory *self, const WCHAR *path, const FILETIME *writetime, ZrDWriteFontFile **font_file);
} ZrDWriteFactoryVtbl;

struct ZrDWriteFactory {
    const ZrDWriteFactoryVtbl *lpVtbl;
};

typedef struct ZrDWriteFontCollectionVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteFontCollection *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteFontCollection *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteFontCollection *self);
    // IDWriteFontCollection (slots 3..6)
    UINT32 (STDMETHODCALLTYPE *GetFontFamilyCount)(ZrDWriteFontCollection *self);
    HRESULT (STDMETHODCALLTYPE *GetFontFamily)(ZrDWriteFontCollection *self, UINT32 index, ZrDWriteFontFamily **family);
    HRESULT (STDMETHODCALLTYPE *FindFamilyName)(ZrDWriteFontCollection *self, const WCHAR *name, UINT32 *index, BOOL *exists);
    HRESULT (STDMETHODCALLTYPE *GetFontFromFontFace)(ZrDWriteFontCollection *self, ZrDWriteFontFace *face, ZrDWriteFont **font);
} ZrDWriteFontCollectionVtbl;

struct ZrDWriteFontCollection {
    const ZrDWriteFontCollectionVtbl *lpVtbl;
};

typedef struct ZrDWriteFontFamilyVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteFontFamily *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteFontFamily *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteFontFamily *self);
    // IDWriteFontList (slots 3..5)
    HRESULT (STDMETHODCALLTYPE *GetFontCollection)(ZrDWriteFontFamily *self, ZrDWriteFontCollection **collection);
    UINT32 (STDMETHODCALLTYPE *GetFontCount)(ZrDWriteFontFamily *self);
    HRESULT (STDMETHODCALLTYPE *GetFont)(ZrDWriteFontFamily *self, UINT32 index, ZrDWriteFont **font);
    // IDWriteFontFamily (slots 6..8)
    HRESULT (STDMETHODCALLTYPE *GetFamilyNames)(ZrDWriteFontFamily *self, void **names);
    HRESULT (STDMETHODCALLTYPE *GetFirstMatchingFont)(ZrDWriteFontFamily *self, ZrDWriteFontWeight weight, ZrDWriteFontStretch stretch, ZrDWriteFontStyle style, ZrDWriteFont **font);
    HRESULT (STDMETHODCALLTYPE *GetMatchingFonts)(ZrDWriteFontFamily *self, ZrDWriteFontWeight weight, ZrDWriteFontStretch stretch, ZrDWriteFontStyle style, void **fonts);
} ZrDWriteFontFamilyVtbl;

struct ZrDWriteFontFamily {
    const ZrDWriteFontFamilyVtbl *lpVtbl;
};

typedef struct ZrDWriteFontVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteFont *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteFont *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteFont *self);
    // IDWriteFont (slots 3..13)
    HRESULT (STDMETHODCALLTYPE *GetFontFamily)(ZrDWriteFont *self, ZrDWriteFontFamily **family);
    ZrDWriteFontWeight (STDMETHODCALLTYPE *GetWeight)(ZrDWriteFont *self);
    ZrDWriteFontStretch (STDMETHODCALLTYPE *GetStretch)(ZrDWriteFont *self);
    ZrDWriteFontStyle (STDMETHODCALLTYPE *GetStyle)(ZrDWriteFont *self);
    BOOL (STDMETHODCALLTYPE *IsSymbolFont)(ZrDWriteFont *self);
    HRESULT (STDMETHODCALLTYPE *GetFaceNames)(ZrDWriteFont *self, void **names);
    HRESULT (STDMETHODCALLTYPE *GetInformationalStrings)(ZrDWriteFont *self, int string_id, void **strings, BOOL *exists);
    int (STDMETHODCALLTYPE *GetSimulations)(ZrDWriteFont *self);
    void (STDMETHODCALLTYPE *GetMetrics)(ZrDWriteFont *self, void *metrics);
    HRESULT (STDMETHODCALLTYPE *HasCharacter)(ZrDWriteFont *self, UINT32 value, BOOL *exists);
    HRESULT (STDMETHODCALLTYPE *CreateFontFace)(ZrDWriteFont *self, ZrDWriteFontFace **face);
} ZrDWriteFontVtbl;

struct ZrDWriteFont {
    const ZrDWriteFontVtbl *lpVtbl;
};

typedef struct ZrDWriteFontFaceVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteFontFace *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteFontFace *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteFontFace *self);
    // IDWriteFontFace (slots 3..5)
    int (STDMETHODCALLTYPE *GetType)(ZrDWriteFontFace *self);
    HRESULT (STDMETHODCALLTYPE *GetFiles)(ZrDWriteFontFace *self, UINT32 *number_of_files, ZrDWriteFontFile **font_files);
    UINT32 (STDMETHODCALLTYPE *GetIndex)(ZrDWriteFontFace *self);
} ZrDWriteFontFaceVtbl;

struct ZrDWriteFontFace {
    const ZrDWriteFontFaceVtbl *lpVtbl;
};

typedef struct ZrDWriteFontFileVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteFontFile *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteFontFile *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteFontFile *self);
    // IDWriteFontFile (slots 3..5)
    HRESULT (STDMETHODCALLTYPE *GetReferenceKey)(ZrDWriteFontFile *self, const void **key, UINT32 *key_size);
    HRESULT (STDMETHODCALLTYPE *GetLoader)(ZrDWriteFontFile *self, ZrDWriteFontFileLoader **loader);
    HRESULT (STDMETHODCALLTYPE *Analyze)(ZrDWriteFontFile *self, BOOL *is_supported, int *file_type, int *face_type, UINT32 *faces_num);
} ZrDWriteFontFileVtbl;

struct ZrDWriteFontFile {
    const ZrDWriteFontFileVtbl *lpVtbl;
};

typedef struct ZrDWriteFontFileLoaderVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteFontFileLoader *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteFontFileLoader *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteFontFileLoader *self);
    // IDWriteFontFileLoader (slot 3)
    HRESULT (STDMETHODCALLTYPE *CreateStreamFromKey)(ZrDWriteFontFileLoader *self, const void *key, UINT32 key_size, void **stream);
} ZrDWriteFontFileLoaderVtbl;

struct ZrDWriteFontFileLoader {
    const ZrDWriteFontFileLoaderVtbl *lpVtbl;
};

typedef struct ZrDWriteLocalFontFileLoaderVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrDWriteLocalFontFileLoader *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrDWriteLocalFontFileLoader *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrDWriteLocalFontFileLoader *self);
    // IDWriteFontFileLoader (slot 3)
    HRESULT (STDMETHODCALLTYPE *CreateStreamFromKey)(ZrDWriteLocalFontFileLoader *self, const void *key, UINT32 key_size, void **stream);
    // IDWriteLocalFontFileLoader (slots 4..6)
    HRESULT (STDMETHODCALLTYPE *GetFilePathLengthFromKey)(ZrDWriteLocalFontFileLoader *self, const void *key, UINT32 key_size, UINT32 *length);
    HRESULT (STDMETHODCALLTYPE *GetFilePathFromKey)(ZrDWriteLocalFontFileLoader *self, const void *key, UINT32 key_size, WCHAR *path, UINT32 length);
    HRESULT (STDMETHODCALLTYPE *GetLastWriteTimeFromKey)(ZrDWriteLocalFontFileLoader *self, const void *key, UINT32 key_size, FILETIME *writetime);
} ZrDWriteLocalFontFileLoaderVtbl;

struct ZrDWriteLocalFontFileLoader {
    const ZrDWriteLocalFontFileLoaderVtbl *lpVtbl;
};

typedef HRESULT (WINAPI *ZrDWriteCreateFactoryFn)(
    ZrDWriteFactoryType factory_type,
    REFIID iid,
    IUnknown **factory
);

static INIT_ONCE g_dwrite_once = INIT_ONCE_STATIC_INIT;
static HMODULE g_dwrite_mod = NULL;
static ZrDWriteFactory *g_dwrite_factory = NULL;
static ZrDWriteFontCollection *g_dwrite_collection = NULL;

static BOOL CALLBACK init_dwrite_factory(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;

    HMODULE mod = LoadLibraryW(L"dwrite.dll");
    if (mod == NULL) {
        return TRUE;
    }
    FARPROC proc = GetProcAddress(mod, "DWriteCreateFactory");
    if (proc == NULL) {
        FreeLibrary(mod);
        return TRUE;
    }
    ZrDWriteCreateFactoryFn create_fn = NULL;
    memcpy(&create_fn, &proc, sizeof(create_fn));

    IUnknown *unk = NULL;
    HRESULT hr = create_fn(ZR_DWRITE_FACTORY_TYPE_SHARED, &ZR_IID_IDWriteFactory, &unk);
    if (FAILED(hr) || unk == NULL) {
        FreeLibrary(mod);
        return TRUE;
    }
    ZrDWriteFactory *factory = (ZrDWriteFactory *)unk;
    ZrDWriteFontCollection *collection = NULL;
    hr = factory->lpVtbl->GetSystemFontCollection(factory, &collection, FALSE);
    if (FAILED(hr) || collection == NULL) {
        collection = NULL;
    }
    g_dwrite_mod = mod;
    g_dwrite_factory = factory;
    g_dwrite_collection = collection;
    return TRUE;
}

static ZrDWriteFactory *get_dwrite_factory(void) {
    InitOnceExecuteOnce(&g_dwrite_once, init_dwrite_factory, NULL, NULL);
    return g_dwrite_factory;
}

static wchar_t *utf8_to_wide_local(const uint8_t *s, size_t len, wchar_t *stack_buf, size_t stack_cap) {
    if (s == NULL || len == 0 || len > (size_t)INT_MAX) {
        return NULL;
    }
    if (memchr(s, 0, len) != NULL) {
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

static int32_t wide_to_utf8_out(
    const wchar_t *wstr,
    size_t wlen,
    uint8_t *out_path_utf8,
    size_t out_cap,
    uint32_t *out_len
) {
    if (out_len == NULL) {
        return -1;
    }
    *out_len = 0;
    if (wstr == NULL || wlen == 0 || wlen > (size_t)INT_MAX) {
        return -4;
    }
    int need = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wstr, (int)wlen, NULL, 0, NULL, NULL);
    if (need <= 0) {
        return -4;
    }
    *out_len = (uint32_t)need;
    if (out_path_utf8 == NULL || out_cap < (size_t)need) {
        return -5;
    }
    int wrote = WideCharToMultiByte(
        CP_UTF8,
        WC_ERR_INVALID_CHARS,
        wstr,
        (int)wlen,
        (char *)out_path_utf8,
        need,
        NULL,
        NULL
    );
    if (wrote != need) {
        *out_len = 0;
        return -4;
    }
    return 0;
}

static int32_t append_wide_suffix(
    const wchar_t *base,
    size_t base_len,
    const wchar_t *suffix,
    size_t suffix_len,
    uint8_t *out_path_utf8,
    size_t out_cap,
    uint32_t *out_len
) {
    if (base == NULL || base_len == 0) {
        return -2;
    }
    // Strip trailing separator before appending suffix that starts with backslash.
    while (base_len > 0 && (base[base_len - 1] == L'\\' || base[base_len - 1] == L'/')) {
        base_len -= 1;
    }
    size_t total = base_len + suffix_len;
    wchar_t stack_buf[512];
    wchar_t *buf = (total + 1u <= 512u) ? stack_buf : (wchar_t *)malloc((total + 1u) * sizeof(wchar_t));
    if (buf == NULL) {
        return -4;
    }
    memcpy(buf, base, base_len * sizeof(wchar_t));
    memcpy(buf + base_len, suffix, suffix_len * sizeof(wchar_t));
    buf[total] = L'\0';
    int32_t rc = wide_to_utf8_out(buf, total, out_path_utf8, out_cap, out_len);
    if (buf != stack_buf) {
        free(buf);
    }
    return rc;
}

static ZrDWriteFontWeight map_dwrite_weight(uint16_t weight) {
    if (weight == 0) {
        return ZR_DWRITE_FONT_WEIGHT_NORMAL;
    }
    if (weight > 999u) {
        return (ZrDWriteFontWeight)999;
    }
    return (ZrDWriteFontWeight)weight;
}

int32_t zr_hb_win_find_font_path(
    const uint8_t *family_utf8,
    size_t family_len,
    uint16_t weight,
    int32_t italic,
    uint8_t *out_path_utf8,
    size_t out_cap,
    uint32_t *out_len,
    uint32_t *out_face_index
) {
    if (family_utf8 == NULL || family_len == 0 || out_len == NULL || out_face_index == NULL) {
        return -1;
    }
    *out_len = 0;
    *out_face_index = 0;

    ZrDWriteFactory *factory = get_dwrite_factory();
    if (factory == NULL) {
        return -2;
    }
    ZrDWriteFontCollection *collection = g_dwrite_collection;
    if (collection == NULL) {
        return -4;
    }

    wchar_t stack_fam[160];
    wchar_t *wfam = utf8_to_wide_local(family_utf8, family_len, stack_fam, 160);
    if (wfam == NULL) {
        return -1;
    }

    int32_t rc = -4;
    ZrDWriteFontFamily *family = NULL;
    ZrDWriteFont *font = NULL;
    ZrDWriteFontFace *face = NULL;
    ZrDWriteFontFile **files = NULL;
    ZrDWriteFontFile *stack_files[4] = { NULL, NULL, NULL, NULL };
    UINT32 file_count = 0;
    ZrDWriteFontFileLoader *loader = NULL;
    ZrDWriteLocalFontFileLoader *local_loader = NULL;
    wchar_t stack_path[512];
    wchar_t *path_buf = NULL;

    do {
        UINT32 fam_index = 0;
        BOOL exists = FALSE;
        HRESULT hr = collection->lpVtbl->FindFamilyName(collection, wfam, &fam_index, &exists);
        if (FAILED(hr) || !exists) {
            rc = -3;
            break;
        }

        hr = collection->lpVtbl->GetFontFamily(collection, fam_index, &family);
        if (FAILED(hr) || family == NULL) {
            break;
        }

        ZrDWriteFontStyle style = (italic != 0) ? ZR_DWRITE_FONT_STYLE_ITALIC : ZR_DWRITE_FONT_STYLE_NORMAL;
        hr = family->lpVtbl->GetFirstMatchingFont(
            family,
            map_dwrite_weight(weight),
            ZR_DWRITE_FONT_STRETCH_NORMAL,
            style,
            &font
        );
        if (FAILED(hr) || font == NULL) {
            rc = -3;
            break;
        }

        hr = font->lpVtbl->CreateFontFace(font, &face);
        if (FAILED(hr) || face == NULL) {
            break;
        }

        hr = face->lpVtbl->GetFiles(face, &file_count, NULL);
        if (FAILED(hr) || file_count == 0) {
            break;
        }

        files = (file_count <= 4u) ? stack_files : (ZrDWriteFontFile **)calloc(file_count, sizeof(ZrDWriteFontFile *));
        if (files == NULL) {
            break;
        }
        hr = face->lpVtbl->GetFiles(face, &file_count, files);
        if (FAILED(hr) || file_count == 0 || files[0] == NULL) {
            break;
        }

        hr = files[0]->lpVtbl->GetLoader(files[0], &loader);
        if (FAILED(hr) || loader == NULL) {
            break;
        }

        void *local_loader_raw = NULL;
        hr = loader->lpVtbl->QueryInterface(loader, &ZR_IID_IDWriteLocalFontFileLoader, &local_loader_raw);
        if (FAILED(hr) || local_loader_raw == NULL) {
            break;
        }
        local_loader = (ZrDWriteLocalFontFileLoader *)local_loader_raw;

        const void *ref_key = NULL;
        UINT32 ref_key_size = 0;
        hr = files[0]->lpVtbl->GetReferenceKey(files[0], &ref_key, &ref_key_size);
        if (FAILED(hr) || ref_key == NULL) {
            break;
        }

        UINT32 wpath_len = 0;
        hr = local_loader->lpVtbl->GetFilePathLengthFromKey(local_loader, ref_key, ref_key_size, &wpath_len);
        if (FAILED(hr) || wpath_len == 0 || wpath_len >= (UINT32)INT_MAX) {
            break;
        }

        size_t buf_elems = (size_t)wpath_len + 1u;
        path_buf = (buf_elems <= 512u) ? stack_path : (wchar_t *)malloc(buf_elems * sizeof(wchar_t));
        if (path_buf == NULL) {
            break;
        }

        hr = local_loader->lpVtbl->GetFilePathFromKey(local_loader, ref_key, ref_key_size, path_buf, wpath_len + 1u);
        if (FAILED(hr)) {
            break;
        }

        rc = wide_to_utf8_out(path_buf, (size_t)wpath_len, out_path_utf8, out_cap, out_len);
        if (rc == 0) {
            *out_face_index = (uint32_t)face->lpVtbl->GetIndex(face);
        }
    } while (0);

    if (path_buf != NULL && path_buf != stack_path) {
        free(path_buf);
    }
    if (local_loader != NULL) {
        local_loader->lpVtbl->Release(local_loader);
    }
    if (loader != NULL) {
        loader->lpVtbl->Release(loader);
    }
    if (files != NULL) {
        for (UINT32 i = 0; i < file_count; ++i) {
            if (files[i] != NULL) {
                files[i]->lpVtbl->Release(files[i]);
            }
        }
        if (files != stack_files) {
            free(files);
        }
    }
    if (face != NULL) {
        face->lpVtbl->Release(face);
    }
    if (font != NULL) {
        font->lpVtbl->Release(font);
    }
    if (family != NULL) {
        family->lpVtbl->Release(family);
    }
    if (wfam != stack_fam) {
        free(wfam);
    }
    return rc;
}

int32_t zr_hb_win_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
    if (out_len == NULL) {
        return -1;
    }
    *out_len = 0;

    wchar_t stack_buf[320];
    wchar_t *wbuf = stack_buf;
    UINT cap = 320u;
    UINT n = GetWindowsDirectoryW(wbuf, cap);
    if (n == 0) {
        return -2;
    }
    if (n >= cap) {
        cap = n + 1u;
        wbuf = (wchar_t *)malloc((size_t)cap * sizeof(wchar_t));
        if (wbuf == NULL) {
            return -4;
        }
        n = GetWindowsDirectoryW(wbuf, cap);
        if (n == 0 || n >= cap) {
            free(wbuf);
            return -2;
        }
    }
    static const wchar_t kSuffix[] = L"\\Fonts";
    int32_t rc = append_wide_suffix(wbuf, (size_t)n, kSuffix, 6u, out_path_utf8, out_cap, out_len);
    if (wbuf != stack_buf) {
        free(wbuf);
    }
    return rc;
}

int32_t zr_hb_win_user_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
    if (out_len == NULL) {
        return -1;
    }
    *out_len = 0;

    wchar_t stack_buf[320];
    wchar_t *wbuf = stack_buf;
    DWORD cap = 320u;
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", wbuf, cap);
    if (n == 0) {
        return -2;
    }
    if (n >= cap) {
        cap = n + 1u;
        wbuf = (wchar_t *)malloc((size_t)cap * sizeof(wchar_t));
        if (wbuf == NULL) {
            return -4;
        }
        n = GetEnvironmentVariableW(L"LOCALAPPDATA", wbuf, cap);
        if (n == 0 || n >= cap) {
            free(wbuf);
            return -2;
        }
    }
    static const wchar_t kSuffix[] = L"\\Microsoft\\Windows\\Fonts";
    int32_t rc = append_wide_suffix(wbuf, (size_t)n, kSuffix, 24u, out_path_utf8, out_cap, out_len);
    if (wbuf != stack_buf) {
        free(wbuf);
    }
    return rc;
}

int32_t zr_hb_win_file_exists(const uint8_t *path_utf8, size_t path_len) {
    if (path_utf8 == NULL || path_len == 0) {
        return 0;
    }
    wchar_t stack_buf[512];
    wchar_t *wpath = utf8_to_wide_local(path_utf8, path_len, stack_buf, 512);
    if (wpath == NULL) {
        return 0;
    }
    DWORD attrs = GetFileAttributesW(wpath);
    if (wpath != stack_buf) {
        free(wpath);
    }
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return 0;
    }
    return (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ? 1 : 0;
}

#else

int32_t zr_hb_win_find_font_path(
    const uint8_t *family_utf8,
    size_t family_len,
    uint16_t weight,
    int32_t italic,
    uint8_t *out_path_utf8,
    size_t out_cap,
    uint32_t *out_len,
    uint32_t *out_face_index
) {
    (void)family_utf8; (void)family_len; (void)weight; (void)italic;
    (void)out_path_utf8; (void)out_cap;
    if (out_len != NULL) *out_len = 0;
    if (out_face_index != NULL) *out_face_index = 0;
    return -2;
}

int32_t zr_hb_win_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
    (void)out_path_utf8; (void)out_cap;
    if (out_len != NULL) *out_len = 0;
    return -2;
}

int32_t zr_hb_win_user_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
    (void)out_path_utf8; (void)out_cap;
    if (out_len != NULL) *out_len = 0;
    return -2;
}

int32_t zr_hb_win_file_exists(const uint8_t *path_utf8, size_t path_len) {
    (void)path_utf8; (void)path_len;
    return 0;
}

#endif
