// DirectWrite system font lookup for Windows.
// Compiled as C++ because the Microsoft Windows SDK's <dwrite.h> is C++-only.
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
#include <dwrite.h>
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

typedef HRESULT (WINAPI *ZrDWriteCreateFactoryFn)(
    DWRITE_FACTORY_TYPE factory_type,
    REFIID iid,
    IUnknown **factory
);

static INIT_ONCE g_dwrite_once = INIT_ONCE_STATIC_INIT;
static HMODULE g_dwrite_mod = NULL;
static IDWriteFactory *g_dwrite_factory = NULL;
static IDWriteFontCollection *g_dwrite_collection = NULL;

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
    HRESULT hr = create_fn(DWRITE_FACTORY_TYPE_SHARED, ZR_IID_IDWriteFactory, &unk);
    if (FAILED(hr) || unk == NULL) {
        FreeLibrary(mod);
        return TRUE;
    }
    IDWriteFactory *factory = reinterpret_cast<IDWriteFactory *>(unk);
    IDWriteFontCollection *collection = NULL;
    hr = factory->GetSystemFontCollection(&collection, FALSE);
    if (FAILED(hr) || collection == NULL) {
        collection = NULL;
    }
    g_dwrite_mod = mod;
    g_dwrite_factory = factory;
    g_dwrite_collection = collection;
    return TRUE;
}

static IDWriteFactory *get_dwrite_factory(void) {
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

static DWRITE_FONT_WEIGHT map_dwrite_weight(uint16_t weight) {
    if (weight == 0) {
        return DWRITE_FONT_WEIGHT_NORMAL;
    }
    if (weight > 999u) {
        return (DWRITE_FONT_WEIGHT)999;
    }
    return (DWRITE_FONT_WEIGHT)weight;
}

extern "C" int32_t zr_hb_win_find_font_path(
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

    IDWriteFactory *factory = get_dwrite_factory();
    if (factory == NULL) {
        return -2;
    }
    IDWriteFontCollection *collection = g_dwrite_collection;
    if (collection == NULL) {
        return -4;
    }

    wchar_t stack_fam[160];
    wchar_t *wfam = utf8_to_wide_local(family_utf8, family_len, stack_fam, 160);
    if (wfam == NULL) {
        return -1;
    }

    int32_t rc = -4;
    IDWriteFontFamily *family = NULL;
    IDWriteFont *font = NULL;
    IDWriteFontFace *face = NULL;
    IDWriteFontFile **files = NULL;
    IDWriteFontFile *stack_files[4] = { NULL, NULL, NULL, NULL };
    UINT32 file_count = 0;
    IDWriteFontFileLoader *loader = NULL;
    IDWriteLocalFontFileLoader *local_loader = NULL;
    wchar_t stack_path[512];
    wchar_t *path_buf = NULL;

    do {
        UINT32 fam_index = 0;
        BOOL exists = FALSE;
        HRESULT hr = collection->FindFamilyName(wfam, &fam_index, &exists);
        if (FAILED(hr) || !exists) {
            rc = -3;
            break;
        }

        hr = collection->GetFontFamily(fam_index, &family);
        if (FAILED(hr) || family == NULL) {
            break;
        }

        DWRITE_FONT_STYLE style = (italic != 0) ? DWRITE_FONT_STYLE_ITALIC : DWRITE_FONT_STYLE_NORMAL;
        hr = family->GetFirstMatchingFont(
            map_dwrite_weight(weight),
            DWRITE_FONT_STRETCH_NORMAL,
            style,
            &font
        );
        if (FAILED(hr) || font == NULL) {
            rc = -3;
            break;
        }

        hr = font->CreateFontFace(&face);
        if (FAILED(hr) || face == NULL) {
            break;
        }

        hr = face->GetFiles(&file_count, NULL);
        if (FAILED(hr) || file_count == 0) {
            break;
        }

        files = (file_count <= 4u) ? stack_files : (IDWriteFontFile **)calloc(file_count, sizeof(IDWriteFontFile *));
        if (files == NULL) {
            break;
        }
        hr = face->GetFiles(&file_count, files);
        if (FAILED(hr) || file_count == 0 || files[0] == NULL) {
            break;
        }

        hr = files[0]->GetLoader(&loader);
        if (FAILED(hr) || loader == NULL) {
            break;
        }

        hr = loader->QueryInterface(ZR_IID_IDWriteLocalFontFileLoader, reinterpret_cast<void **>(&local_loader));
        if (FAILED(hr) || local_loader == NULL) {
            break;
        }

        const void *ref_key = NULL;
        UINT32 ref_key_size = 0;
        hr = files[0]->GetReferenceKey(&ref_key, &ref_key_size);
        if (FAILED(hr) || ref_key == NULL) {
            break;
        }

        UINT32 wpath_len = 0;
        hr = local_loader->GetFilePathLengthFromKey(ref_key, ref_key_size, &wpath_len);
        if (FAILED(hr) || wpath_len == 0 || wpath_len >= (UINT32)INT_MAX) {
            break;
        }

        size_t buf_elems = (size_t)wpath_len + 1u;
        path_buf = (buf_elems <= 512u) ? stack_path : (wchar_t *)malloc(buf_elems * sizeof(wchar_t));
        if (path_buf == NULL) {
            break;
        }

        hr = local_loader->GetFilePathFromKey(ref_key, ref_key_size, path_buf, wpath_len + 1u);
        if (FAILED(hr)) {
            break;
        }

        rc = wide_to_utf8_out(path_buf, (size_t)wpath_len, out_path_utf8, out_cap, out_len);
        if (rc == 0) {
            *out_face_index = (uint32_t)face->GetIndex();
        }
    } while (0);

    if (path_buf != NULL && path_buf != stack_path) {
        free(path_buf);
    }
    if (local_loader != NULL) {
        local_loader->Release();
    }
    if (loader != NULL) {
        loader->Release();
    }
    if (files != NULL) {
        for (UINT32 i = 0; i < file_count; ++i) {
            if (files[i] != NULL) {
                files[i]->Release();
            }
        }
        if (files != stack_files) {
            free(files);
        }
    }
    if (face != NULL) {
        face->Release();
    }
    if (font != NULL) {
        font->Release();
    }
    if (family != NULL) {
        family->Release();
    }
    if (wfam != stack_fam) {
        free(wfam);
    }
    return rc;
}

extern "C" int32_t zr_hb_win_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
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

extern "C" int32_t zr_hb_win_user_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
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

extern "C" int32_t zr_hb_win_file_exists(const uint8_t *path_utf8, size_t path_len) {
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

extern "C" int32_t zr_hb_win_find_font_path(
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

extern "C" int32_t zr_hb_win_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
    (void)out_path_utf8; (void)out_cap;
    if (out_len != NULL) *out_len = 0;
    return -2;
}

extern "C" int32_t zr_hb_win_user_fonts_dir(uint8_t *out_path_utf8, size_t out_cap, uint32_t *out_len) {
    (void)out_path_utf8; (void)out_cap;
    if (out_len != NULL) *out_len = 0;
    return -2;
}

extern "C" int32_t zr_hb_win_file_exists(const uint8_t *path_utf8, size_t path_len) {
    (void)path_utf8; (void)path_len;
    return 0;
}

#endif
