#include "win_internal.h"
#include "win_bridge.h"

#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wincred.h>
#include <winhttp.h>
#include <dwmapi.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdatomic.h>

enum {
    ZWB_PANEL_OPEN = 1,
    ZWB_PANEL_SAVE = 2,
    ZWB_PANEL_MULTIPLE = 1,
    ZWB_PANEL_FILES = 2,
    ZWB_PANEL_DIRS = 4,
    ZWB_PANEL_HIDDEN = 8,
    ZWB_PANEL_CREATE_DIRS = 16,
    ZWB_PANEL_OK = 0,
    ZWB_PANEL_INVALID = -1,
    ZWB_PANEL_CANCELED = -7,
    ZWB_PANEL_UNAVAILABLE = -9,
};

static const GUID ZWB_CLSID_FileOpenDialog = {
    0xDC1C5A9C, 0xE88A, 0x4DDE, {0xA5, 0xA1, 0x60, 0xF8, 0x2A, 0x20, 0xAE, 0xF7}
};
static const GUID ZWB_IID_IFileOpenDialog = {
    0xD57C7288, 0xD4AD, 0x4768, {0xBE, 0x02, 0x9D, 0x96, 0x95, 0x32, 0xD9, 0x60}
};
static const GUID ZWB_CLSID_FileSaveDialog = {
    0xC0B4E2F3, 0xBA21, 0x4773, {0x8D, 0xBA, 0x33, 0x5E, 0xC9, 0x46, 0xEB, 0x8B}
};
static const GUID ZWB_IID_IFileSaveDialog = {
    0x84BCCD23, 0x5FDE, 0x4CDB, {0xAE, 0xA4, 0xAF, 0x64, 0xB8, 0x3D, 0x78, 0xAB}
};
static const GUID ZWB_IID_IShellItem = {
    0x43826D1E, 0xE718, 0x42EE, {0xBC, 0x55, 0xA1, 0xE2, 0x61, 0xC3, 0x7B, 0xFE}
};

typedef struct ZwbPanelTask {
    uint64_t token;
    HWND owner;
    uint32_t kind;
    uint32_t flags;
    wchar_t *title;
    wchar_t *button;
    wchar_t *default_name;
    wchar_t *folder;
    HANDLE thread;
    _Atomic int32_t done;
    _Atomic int32_t canceled;
    int32_t status;
    uint32_t path_count;
    uint8_t *packed_paths;
    size_t packed_len;
    struct ZwbPanelTask *next;
} ZwbPanelTask;

static ZwbPanelTask *g_panels = NULL;
static uint64_t g_next_panel_token = 1;
static int g_panel_hidden = 0;
static int g_alert_hidden = 0;
static uint32_t g_alert_hidden_count = 0;
static uint32_t g_hotkey_count = 0;
static CRITICAL_SECTION g_panel_cs;
static INIT_ONCE g_svc_init = INIT_ONCE_STATIC_INIT;

typedef HRESULT (WINAPI *pfn_SetCurrentProcessExplicitAppUserModelID)(PCWSTR);

static BOOL CALLBACK svc_init_cb(PINIT_ONCE once, PVOID p, PVOID *ctx) {
    (void)once; (void)p; (void)ctx;
    InitializeCriticalSection(&g_panel_cs);
    HMODULE sh32 = GetModuleHandleW(L"shell32.dll");
    if (sh32) {
        pfn_SetCurrentProcessExplicitAppUserModelID set_id =
            (pfn_SetCurrentProcessExplicitAppUserModelID)(void *)GetProcAddress(
                sh32, "SetCurrentProcessExplicitAppUserModelID");
        if (set_id) set_id(L"dev.zrowui.app");
    }
    return TRUE;
}

static void append_packed_path(uint8_t **buf, size_t *len, size_t *cap, const wchar_t *wp) {
    if (!wp) return;
    size_t ulen = 0;
    char *u8 = zwb_wide_to_utf8(wp, (int)wcslen(wp), &ulen);
    if (!u8) return;
    while (*len + 4 + ulen > *cap) {
        size_t nc = *cap ? *cap * 2 : 512;
        while (*len + 4 + ulen > nc) nc *= 2;
        uint8_t *nb = (uint8_t *)realloc(*buf, nc);
        if (!nb) { free(u8); return; }
        *buf = nb; *cap = nc;
    }
    uint32_t n32 = (uint32_t)ulen;
    memcpy(*buf + *len, &n32, 4); *len += 4;
    memcpy(*buf + *len, u8, ulen); *len += ulen;
    free(u8);
}

static DWORD WINAPI panel_thread_proc(LPVOID param) {
    ZwbPanelTask *t = (ZwbPanelTask *)param;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    uint8_t *out = NULL;
    size_t out_len = 0, out_cap = 0;
    uint32_t count = 0;
    int32_t status = ZWB_PANEL_CANCELED;

    if (atomic_load(&t->canceled)) {
        status = ZWB_PANEL_CANCELED;
    } else if (t->kind == ZWB_PANEL_OPEN) {
        IFileOpenDialog *dlg = NULL;
        if (SUCCEEDED(CoCreateInstance(&ZWB_CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                &ZWB_IID_IFileOpenDialog, (void **)&dlg)) && dlg) {
            DWORD opts = 0;
            dlg->lpVtbl->GetOptions(dlg, &opts);
            opts |= FOS_FORCEFILESYSTEM;
            if (t->flags & ZWB_PANEL_DIRS) opts |= FOS_PICKFOLDERS;
            if (t->flags & ZWB_PANEL_MULTIPLE) opts |= FOS_ALLOWMULTISELECT;
            dlg->lpVtbl->SetOptions(dlg, opts);
            if (t->title && t->title[0]) dlg->lpVtbl->SetTitle(dlg, t->title);
            if (t->button && t->button[0]) dlg->lpVtbl->SetOkButtonLabel(dlg, t->button);
            if (t->folder && t->folder[0]) {
                IShellItem *dir = NULL;
                if (SUCCEEDED(SHCreateItemFromParsingName(t->folder, NULL, &ZWB_IID_IShellItem, (void **)&dir)) && dir) {
                    dlg->lpVtbl->SetFolder(dlg, dir);
                    dir->lpVtbl->Release(dir);
                }
            }
            HRESULT hr = dlg->lpVtbl->Show(dlg, t->owner);
            if (SUCCEEDED(hr)) {
                IShellItemArray *res = NULL;
                if (SUCCEEDED(dlg->lpVtbl->GetResults(dlg, &res)) && res) {
                    DWORD n = 0;
                    res->lpVtbl->GetCount(res, &n);
                    for (DWORD i = 0; i < n; i++) {
                        IShellItem *it = NULL;
                        if (SUCCEEDED(res->lpVtbl->GetItemAt(res, i, &it)) && it) {
                            PWSTR p = NULL;
                            if (SUCCEEDED(it->lpVtbl->GetDisplayName(it, SIGDN_FILESYSPATH, &p)) && p) {
                                append_packed_path(&out, &out_len, &out_cap, p);
                                count++;
                                CoTaskMemFree(p);
                            }
                            it->lpVtbl->Release(it);
                        }
                    }
                    res->lpVtbl->Release(res);
                }
                status = ZWB_PANEL_OK;
            } else {
                status = (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) ? ZWB_PANEL_CANCELED : ZWB_PANEL_UNAVAILABLE;
            }
            dlg->lpVtbl->Release(dlg);
        } else {
            status = ZWB_PANEL_UNAVAILABLE;
        }
    } else {
        IFileSaveDialog *dlg = NULL;
        if (SUCCEEDED(CoCreateInstance(&ZWB_CLSID_FileSaveDialog, NULL, CLSCTX_INPROC_SERVER,
                &ZWB_IID_IFileSaveDialog, (void **)&dlg)) && dlg) {
            DWORD opts = 0;
            dlg->lpVtbl->GetOptions(dlg, &opts);
            opts |= FOS_FORCEFILESYSTEM | FOS_OVERWRITEPROMPT;
            dlg->lpVtbl->SetOptions(dlg, opts);
            if (t->title && t->title[0]) dlg->lpVtbl->SetTitle(dlg, t->title);
            if (t->button && t->button[0]) dlg->lpVtbl->SetOkButtonLabel(dlg, t->button);
            if (t->default_name && t->default_name[0]) dlg->lpVtbl->SetFileName(dlg, t->default_name);
            if (t->folder && t->folder[0]) {
                IShellItem *dir = NULL;
                if (SUCCEEDED(SHCreateItemFromParsingName(t->folder, NULL, &ZWB_IID_IShellItem, (void **)&dir)) && dir) {
                    dlg->lpVtbl->SetFolder(dlg, dir);
                    dir->lpVtbl->Release(dir);
                }
            }
            HRESULT hr = dlg->lpVtbl->Show(dlg, t->owner);
            if (SUCCEEDED(hr)) {
                IShellItem *it = NULL;
                if (SUCCEEDED(dlg->lpVtbl->GetResult(dlg, &it)) && it) {
                    PWSTR p = NULL;
                    if (SUCCEEDED(it->lpVtbl->GetDisplayName(it, SIGDN_FILESYSPATH, &p)) && p) {
                        append_packed_path(&out, &out_len, &out_cap, p);
                        count = 1;
                        CoTaskMemFree(p);
                    }
                    it->lpVtbl->Release(it);
                }
                status = ZWB_PANEL_OK;
            } else {
                status = (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) ? ZWB_PANEL_CANCELED : ZWB_PANEL_UNAVAILABLE;
            }
            dlg->lpVtbl->Release(dlg);
        } else {
            status = ZWB_PANEL_UNAVAILABLE;
        }
    }

    t->packed_paths = out;
    t->packed_len = out_len;
    t->path_count = count;
    t->status = atomic_load(&t->canceled) ? ZWB_PANEL_CANCELED : status;
    atomic_store_explicit(&t->done, 1, memory_order_release);
    CoUninitialize();
    zwb_loop_wake();
    return 0;
}

static wchar_t *read_packed_wstr(const uint8_t **at, const uint8_t *end) {
    if (end - *at < 4) return NULL;
    uint32_t n = 0;
    memcpy(&n, *at, 4);
    *at += 4;
    if ((size_t)(end - *at) < n) return NULL;
    wchar_t *w = zwb_utf8_to_wide(*at, n, NULL);
    *at += n;
    return w;
}

int32_t zwb_panel_open(uint64_t win, uint32_t kind, uint32_t flags, const uint8_t *packed, size_t len, uint32_t type_count, uint64_t *token) {
    (void)type_count;
    InitOnceExecuteOnce(&g_svc_init, svc_init_cb, NULL, NULL);
    if (!token) return ZWB_PANEL_INVALID;
    ZwbPanelTask *t = (ZwbPanelTask *)calloc(1, sizeof(*t));
    if (!t) return ZWB_PANEL_UNAVAILABLE;
    t->token = g_next_panel_token++;
    t->kind = kind;
    t->flags = flags;
    t->owner = win ? (HWND)(uintptr_t)win : zwb_win_primary_hwnd();
    if (packed && len > 0) {
        const uint8_t *at = packed, *end = packed + len;
        t->title = read_packed_wstr(&at, end);
        free(read_packed_wstr(&at, end)); // message (unused by IFileDialog)
        t->button = read_packed_wstr(&at, end);
        t->default_name = read_packed_wstr(&at, end);
        t->folder = read_packed_wstr(&at, end);
    }
    if (g_panel_hidden) {
        t->status = ZWB_PANEL_CANCELED;
        atomic_store_explicit(&t->done, 1, memory_order_release);
    } else {
        t->thread = CreateThread(NULL, 0, panel_thread_proc, t, 0, NULL);
        if (!t->thread) {
            free(t->title); free(t->button); free(t->default_name); free(t->folder); free(t);
            return ZWB_PANEL_UNAVAILABLE;
        }
    }
    EnterCriticalSection(&g_panel_cs);
    t->next = g_panels;
    g_panels = t;
    LeaveCriticalSection(&g_panel_cs);
    *token = t->token;
    return ZWB_PANEL_OK;
}

static void free_panel_task(ZwbPanelTask *t) {
    if (t->thread) CloseHandle(t->thread);
    free(t->title); free(t->button); free(t->default_name); free(t->folder);
    free(t->packed_paths);
    free(t);
}

int32_t zwb_panel_poll(uint64_t token, uint8_t *out, size_t cap, int32_t *status, uint32_t *count, uint64_t *need) {
    InitOnceExecuteOnce(&g_svc_init, svc_init_cb, NULL, NULL);
    EnterCriticalSection(&g_panel_cs);
    ZwbPanelTask **pp = &g_panels;
    while (*pp && (*pp)->token != token) pp = &(*pp)->next;
    ZwbPanelTask *t = *pp;
    if (!t) { LeaveCriticalSection(&g_panel_cs); return -1; }
    if (!atomic_load_explicit(&t->done, memory_order_acquire)) { LeaveCriticalSection(&g_panel_cs); return 0; }
    if (t->packed_len > cap) {
        if (need) *need = (uint64_t)t->packed_len;
        LeaveCriticalSection(&g_panel_cs);
        return 2;
    }
    *pp = t->next;
    LeaveCriticalSection(&g_panel_cs);
    if (t->packed_paths && t->packed_len > 0 && out) memcpy(out, t->packed_paths, t->packed_len);
    if (status) *status = t->status;
    if (count) *count = t->path_count;
    if (need) *need = (uint64_t)t->packed_len;
    free_panel_task(t);
    return 1;
}

int32_t zwb_panel_cancel_token(uint64_t token) {
    InitOnceExecuteOnce(&g_svc_init, svc_init_cb, NULL, NULL);
    EnterCriticalSection(&g_panel_cs);
    for (ZwbPanelTask *t = g_panels; t; t = t->next) {
        if (t->token == token) atomic_store_explicit(&t->canceled, 1, memory_order_release);
    }
    LeaveCriticalSection(&g_panel_cs);
    return 0;
}

void zwb_panels_cancel_all(void) {
    InitOnceExecuteOnce(&g_svc_init, svc_init_cb, NULL, NULL);
    EnterCriticalSection(&g_panel_cs);
    for (ZwbPanelTask *t = g_panels; t; t = t->next) {
        atomic_store_explicit(&t->canceled, 1, memory_order_release);
    }
    LeaveCriticalSection(&g_panel_cs);
}

void zwb_panel_test_hidden(int32_t on) { g_panel_hidden = on != 0; }

// ---- Shell / File / Trash / Alert ----

static int is_allowed_url_scheme(const uint8_t *url, size_t len) {
    if (!url || len == 0) return 0;
    for (size_t i = 0; i < len; i++) {
        if (url[i] < 0x20u || url[i] == 0x7Fu) return 0;
    }
    size_t colon = 0;
    while (colon < len && url[colon] != ':') colon++;
    if (colon == 0 || colon >= len) return 0;
    char scheme[16];
    if (colon >= sizeof(scheme)) return 0;
    for (size_t i = 0; i < colon; i++) {
        unsigned char c = url[i];
        if (c >= 'A' && c <= 'Z') c = (unsigned char)(c + ('a' - 'A'));
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.')) return 0;
        scheme[i] = (char)c;
    }
    scheme[colon] = '\0';
    if (strcmp(scheme, "https") == 0 || strcmp(scheme, "http") == 0) {
        return (colon + 3 < len && url[colon + 1] == '/' && url[colon + 2] == '/');
    }
    if (strcmp(scheme, "mailto") == 0) {
        return (colon + 1 < len);
    }
    return 0;
}

static wchar_t *quote_win_arg(const wchar_t *arg) {
    if (!arg) return NULL;
    size_t n = wcslen(arg);
    size_t cap = n * 2 + 4;
    wchar_t *out = (wchar_t *)malloc(cap * sizeof(wchar_t));
    if (!out) return NULL;
    size_t k = 0;
    out[k++] = L'"';
    size_t bs = 0;
    for (size_t i = 0; i < n; i++) {
        wchar_t ch = arg[i];
        if (ch == L'\\') {
            bs++;
        } else if (ch == L'"') {
            for (size_t j = 0; j < bs * 2 + 1; j++) out[k++] = L'\\';
            out[k++] = L'"';
            bs = 0;
        } else {
            for (size_t j = 0; j < bs; j++) out[k++] = L'\\';
            bs = 0;
            out[k++] = ch;
        }
    }
    for (size_t j = 0; j < bs * 2; j++) out[k++] = L'\\';
    out[k++] = L'"';
    out[k] = L'\0';
    return out;
}

int32_t zwb_os_file_open(const uint8_t *target, size_t len, int32_t is_path, const uint8_t *app, size_t app_len) {
    if (!target || len == 0) return ZWB_ZOS_INVALID;
    if (!is_path && !app && !is_allowed_url_scheme(target, len)) {
        return ZWB_ZOS_INVALID;
    }
    wchar_t *wt = zwb_utf8_to_wide(target, len, NULL);
    wchar_t *wa = (app && app_len > 0) ? zwb_utf8_to_wide(app, app_len, NULL) : NULL;
    if (!wt) { free(wa); return ZWB_ZOS_INVALID; }
    wchar_t *qargs = NULL;
    if (wa) {
        qargs = quote_win_arg(wt);
        if (!qargs) { free(wt); free(wa); return ZWB_ZOS_FAILED; }
    }
    HINSTANCE res = wa ? ShellExecuteW(NULL, L"open", wa, qargs, NULL, SW_SHOWNORMAL)
                       : ShellExecuteW(NULL, L"open", wt, NULL, NULL, SW_SHOWNORMAL);
    free(qargs); free(wt); free(wa);
    return ((intptr_t)res > 32) ? ZWB_ZOS_OK : ZWB_ZOS_FAILED;
}

int32_t zwb_os_file_reveal(const uint8_t *path, size_t len) {
    wchar_t *wp = zwb_utf8_to_wide(path, len, NULL);
    if (!wp) return ZWB_ZOS_INVALID;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(wp);
    free(wp);
    if (!pidl) return ZWB_ZOS_NOT_FOUND;
    HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, NULL, 0);
    ILFree(pidl);
    return SUCCEEDED(hr) ? ZWB_ZOS_OK : ZWB_ZOS_FAILED;
}

int32_t zwb_os_file_rename_exclusive(const uint8_t *from, size_t from_len, const uint8_t *to, size_t to_len) {
    wchar_t *wf = zwb_utf8_to_wide(from, from_len, NULL);
    wchar_t *wt = zwb_utf8_to_wide(to, to_len, NULL);
    if (!wf || !wt) { free(wf); free(wt); return ZWB_ZOS_INVALID; }
    BOOL ok = MoveFileExW(wf, wt, 0);
    DWORD err = ok ? 0 : GetLastError();
    free(wf); free(wt);
    if (ok) return ZWB_ZOS_OK;
    if (err == ERROR_FILE_EXISTS || err == ERROR_ALREADY_EXISTS) return ZWB_ZOS_EXISTS;
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) return ZWB_ZOS_NOT_FOUND;
    if (err == ERROR_ACCESS_DENIED) return ZWB_ZOS_DENIED;
    return ZWB_ZOS_FAILED;
}

int32_t zwb_os_trash_move(const uint8_t *path, size_t len, uint8_t *out, size_t out_cap, uint64_t *out_len) {
    (void)out; (void)out_cap;
    if (out_len) *out_len = 0;
    size_t wlen = 0;
    wchar_t *wp = zwb_utf8_to_wide(path, len, &wlen);
    if (!wp) return ZWB_ZOS_INVALID;
    wchar_t *dbl = (wchar_t *)calloc(wlen + 2, sizeof(wchar_t));
    if (!dbl) { free(wp); return ZWB_ZOS_NO_MEMORY; }
    memcpy(dbl, wp, wlen * sizeof(wchar_t));
    free(wp);
    SHFILEOPSTRUCTW op;
    memset(&op, 0, sizeof(op));
    op.wFunc = FO_DELETE;
    op.pFrom = dbl;
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI;
    int rc = SHFileOperationW(&op);
    free(dbl);
    return (rc == 0 && !op.fAnyOperationsAborted) ? ZWB_ZOS_OK : ZWB_ZOS_FAILED;
}

int32_t zwb_alert_error(const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len) {
    if (g_alert_hidden) { g_alert_hidden_count++; return 0; }
    wchar_t *wt = zwb_utf8_to_wide(title, title_len, NULL);
    wchar_t *wb = zwb_utf8_to_wide(body, body_len, NULL);
    MessageBoxW(zwb_win_primary_hwnd(), wb ? wb : L"", wt ? wt : L"Error", MB_ICONERROR | MB_OK);
    free(wt); free(wb);
    return 0;
}

void zwb_alert_error_test_hidden(int32_t on) { g_alert_hidden = on != 0; if (on) g_alert_hidden_count = 0; }
uint32_t zwb_alert_error_test_count(void) { return g_alert_hidden_count; }

// ---- Thread-safe Windows Credential Manager (Keychain) ----

static wchar_t *cred_target(const uint8_t *svc, size_t svc_len, const uint8_t *acct, size_t acct_len) {
    wchar_t *ws = zwb_utf8_to_wide(svc, svc_len, NULL);
    wchar_t *wa = zwb_utf8_to_wide(acct, acct_len, NULL);
    if (!ws || !wa) { free(ws); free(wa); return NULL; }
    size_t cap = wcslen(ws) + wcslen(wa) + 16;
    wchar_t *out = (wchar_t *)malloc(cap * sizeof(wchar_t));
    if (out) snwprintf(out, cap, L"zrowui:%ls/%ls", ws, wa);
    free(ws); free(wa);
    return out;
}

int32_t zwb_os_keychain_get(const uint8_t *svc, size_t svc_len, const uint8_t *acct, size_t acct_len, uint8_t *out, size_t out_cap, uint64_t *out_len) {
    if (out_len) *out_len = 0;
    wchar_t *target = cred_target(svc, svc_len, acct, acct_len);
    if (!target) return ZWB_ZOS_INVALID;
    PCREDENTIALW cred = NULL;
    BOOL ok = CredReadW(target, CRED_TYPE_GENERIC, 0, &cred);
    DWORD err = ok ? 0 : GetLastError();
    free(target);
    if (!ok || !cred) {
        return (err == ERROR_NOT_FOUND) ? ZWB_ZOS_NOT_FOUND : ZWB_ZOS_FAILED;
    }
    if (cred->CredentialBlobSize > out_cap) {
        CredFree(cred);
        return ZWB_ZOS_TOO_LARGE;
    }
    if (cred->CredentialBlobSize > 0 && out) {
        memcpy(out, cred->CredentialBlob, cred->CredentialBlobSize);
    }
    if (out_len) *out_len = (uint64_t)cred->CredentialBlobSize;
    CredFree(cred);
    return ZWB_ZOS_OK;
}

int32_t zwb_os_keychain_set(const uint8_t *svc, size_t svc_len, const uint8_t *acct, size_t acct_len, const uint8_t *label, size_t label_len, const uint8_t *secret, size_t secret_len, uint32_t accessible) {
    (void)accessible;
    if (secret_len > CRED_MAX_CREDENTIAL_BLOB_SIZE) return ZWB_ZOS_TOO_LARGE;
    wchar_t *target = cred_target(svc, svc_len, acct, acct_len);
    wchar_t *wlabel = (label && label_len > 0) ? zwb_utf8_to_wide(label, label_len, NULL) : NULL;
    if (!target) { free(wlabel); return ZWB_ZOS_INVALID; }
    CREDENTIALW cred;
    memset(&cred, 0, sizeof(cred));
    cred.Type = CRED_TYPE_GENERIC;
    cred.TargetName = target;
    cred.Comment = wlabel;
    cred.CredentialBlobSize = (DWORD)secret_len;
    cred.CredentialBlob = (LPBYTE)secret;
    cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
    BOOL ok = CredWriteW(&cred, 0);
    free(target); free(wlabel);
    return ok ? ZWB_ZOS_OK : ZWB_ZOS_FAILED;
}

int32_t zwb_os_keychain_delete(const uint8_t *svc, size_t svc_len, const uint8_t *acct, size_t acct_len) {
    wchar_t *target = cred_target(svc, svc_len, acct, acct_len);
    if (!target) return ZWB_ZOS_INVALID;
    BOOL ok = CredDeleteW(target, CRED_TYPE_GENERIC, 0);
    DWORD err = ok ? 0 : GetLastError();
    free(target);
    if (ok) return ZWB_ZOS_OK;
    return (err == ERROR_NOT_FOUND) ? ZWB_ZOS_NOT_FOUND : ZWB_ZOS_FAILED;
}

// ---- Appearance, Locale, Screens, Notifications, Hotkeys, Login Item, Power, HTTP ----

typedef struct ZwbRawAppearance {
    uint32_t dark, high_contrast, reduce_transparency, reduce_motion;
    uint32_t accent_valid, accent_rgb, color_mask;
    uint32_t colors[21];
} ZwbRawAppearance;

int32_t zwb_appearance_read(void *out_raw_appearance) {
    if (!out_raw_appearance) return -1;
    ZwbRawAppearance *a = (ZwbRawAppearance *)out_raw_appearance;
    memset(a, 0, sizeof(*a));
    DWORD light = 1, sz = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &sz) == ERROR_SUCCESS) {
        a->dark = (light == 0) ? 1u : 0u;
    }
    DWORD trans = 1; sz = sizeof(trans);
    if (RegGetValueW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"EnableTransparency", RRF_RT_REG_DWORD, NULL, &trans, &sz) == ERROR_SUCCESS) {
        a->reduce_transparency = (trans == 0) ? 1u : 0u;
    }
    BOOL anim = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0)) {
        a->reduce_motion = anim ? 0u : 1u;
    }
    HIGHCONTRASTW hc;
    memset(&hc, 0, sizeof(hc));
    hc.cbSize = sizeof(hc);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(hc), &hc, 0)) {
        a->high_contrast = (hc.dwFlags & HCF_HIGHCONTRASTON) ? 1u : 0u;
    }
    DWORD argb = 0; BOOL opaque = FALSE;
    if (SUCCEEDED(DwmGetColorizationColor(&argb, &opaque))) {
        a->accent_valid = 1u;
        a->accent_rgb = argb & 0x00FFFFFFu;
    }
    return 0;
}

uint64_t zwb_locale_preferred(uint8_t *out, size_t cap) {
    wchar_t name[LOCALE_NAME_MAX_LENGTH];
    int n = GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH);
    if (n <= 1) return 0;
    size_t ulen = 0;
    char *u8 = zwb_wide_to_utf8(name, n - 1, &ulen);
    if (!u8) return 0;
    size_t cpy = ulen < cap ? ulen : cap;
    if (out && cpy) memcpy(out, u8, cpy);
    free(u8);
    return (uint64_t)cpy;
}

uint64_t zwb_locale_first(uint8_t *out, size_t cap) {
    return zwb_locale_preferred(out, cap);
}

typedef struct ZwbRawScreen {
    uint32_t id, wide;
    double x, y, w, h, vx, vy, vw, vh, scale, refresh_hz;
} ZwbRawScreen;

uint32_t zwb_screens_list(void *out_raw_screens, size_t out_len, uint32_t cap) {
    zw_display tmp[16];
    uint32_t max_c = cap < 16 ? cap : 16;
    uint32_t count = zwb_win_displays(tmp, 16, max_c);
    uint32_t avail = (uint32_t)(out_len / sizeof(ZwbRawScreen));
    if (out_raw_screens) {
        ZwbRawScreen *rs = (ZwbRawScreen *)out_raw_screens;
        uint32_t n = count < avail ? count : avail;
        for (uint32_t i = 0; i < n; i++) {
            memset(&rs[i], 0, sizeof(rs[i]));
            rs[i].id = tmp[i].id;
            rs[i].x = tmp[i].x; rs[i].y = tmp[i].y; rs[i].w = tmp[i].w; rs[i].h = tmp[i].h;
            rs[i].vx = tmp[i].x; rs[i].vy = tmp[i].y; rs[i].vw = tmp[i].w; rs[i].vh = tmp[i].h;
            rs[i].scale = tmp[i].scale;
            rs[i].refresh_hz = 60.0;
        }
    }
    return count;
}

int32_t zwb_notifications_available(void) { return 1; }

int32_t zwb_notify(uint32_t op, const uint8_t *title, size_t title_len, const uint8_t *body, size_t body_len, uint32_t token) {
    InitOnceExecuteOnce(&g_svc_init, svc_init_cb, NULL, NULL);
    if (op == 2) {
        // Windows balloon/toast notifications need no explicit permission prompt.
        zwb_app_event_push(2u, token, 2u); // granted
        return 0;
    }
    wchar_t *wt = zwb_utf8_to_wide(title, title_len, NULL);
    wchar_t *wb = zwb_utf8_to_wide(body, body_len, NULL);
    zwb_tray_notify_balloon(wt, wb);
    free(wt); free(wb);
    zwb_app_event_push(2u, token, 0u); // shown
    return 0;
}

int zwb_hotkey_handle_msg(WPARAM wp, LPARAM lp) {
    (void)lp;
    zwb_app_event_push(1u, (uint32_t)wp, 0u);
    return 1;
}

int32_t zwb_hotkey_register(uint32_t slot, uint32_t keycode, uint32_t mods) {
    HWND hwnd = zwb_msg_window();
    if (!hwnd) return -1;
    UINT wmods = 0;
    if (mods & 1u) wmods |= MOD_SHIFT;
    if (mods & 2u) wmods |= MOD_CONTROL;
    if (mods & 4u) wmods |= MOD_ALT;
    if (mods & 8u) wmods |= MOD_WIN;
    if (!RegisterHotKey(hwnd, (int)slot, wmods | 0x4000u, keycode)) {
        return GetLastError() == ERROR_HOTKEY_ALREADY_REGISTERED ? -3 : -1;
    }
    g_hotkey_count++;
    return 0;
}

void zwb_hotkey_unregister(uint32_t slot) {
    HWND hwnd = zwb_msg_window();
    if (hwnd && UnregisterHotKey(hwnd, (int)slot) && g_hotkey_count > 0) g_hotkey_count--;
}

uint32_t zwb_hotkey_count(void) { return g_hotkey_count; }

int32_t zwb_login_item_status(void) {
    DWORD sz = 0;
    LONG rc = RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
        L"zrowui", RRF_RT_REG_SZ, NULL, NULL, &sz);
    return rc == ERROR_SUCCESS ? 1 : 0;
}

int32_t zwb_login_item_set(int32_t on) {
    HKEY hkey = NULL;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
            0, KEY_SET_VALUE, &hkey) != ERROR_SUCCESS) return -1;
    LONG rc = 0;
    if (on) {
        wchar_t exe[MAX_PATH];
        DWORD n = GetModuleFileNameW(NULL, exe, MAX_PATH);
        if (n == 0 || n >= MAX_PATH) {
            RegCloseKey(hkey);
            return -1;
        }
        wchar_t quoted[MAX_PATH + 4];
        quoted[0] = L'"';
        memcpy(quoted + 1, exe, n * sizeof(wchar_t));
        quoted[1 + n] = L'"';
        quoted[2 + n] = L'\0';
        rc = RegSetValueExW(hkey, L"zrowui", 0, REG_SZ, (const BYTE *)quoted, (n + 3) * sizeof(wchar_t));
    } else {
        rc = RegDeleteValueW(hkey, L"zrowui");
        if (rc == ERROR_FILE_NOT_FOUND) rc = ERROR_SUCCESS;
    }
    RegCloseKey(hkey);
    return rc == ERROR_SUCCESS ? 0 : -1;
}

int32_t zwb_power_keep_awake(int32_t on) {
    EXECUTION_STATE st = on ? (ES_CONTINUOUS | ES_SYSTEM_REQUIRED) : ES_CONTINUOUS;
    return SetThreadExecutionState(st) ? 0 : -1;
}

int32_t zwb_url_check(const uint8_t *url, size_t len) {
    return is_allowed_url_scheme(url, len) ? 0 : ZWB_ZOS_INVALID;
}

int32_t zwb_url_open(const uint8_t *url, size_t len, uint64_t token) {
    (void)token;
    if (!is_allowed_url_scheme(url, len)) return ZWB_ZOS_INVALID;
    return zwb_os_file_open(url, len, 0, NULL, 0);
}

int32_t zwb_url_reveal(const uint8_t *path, size_t len) {
    return zwb_os_file_reveal(path, len);
}

int32_t zwb_update_http_get(const uint8_t *url, size_t url_len, uint32_t timeout_ms, uint8_t *out, size_t cap, uint64_t *out_len, uint32_t *out_status) {
    if (out_len) *out_len = 0;
    if (out_status) *out_status = 0;
    if (!url || url_len == 0) return -1;
    wchar_t *wurl = zwb_utf8_to_wide(url, url_len, NULL);
    if (!wurl) return -1;
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {0}, path[1024] = {0};
    uc.lpszHostName = host; uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path; uc.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(wurl, (DWORD)wcslen(wurl), 0, &uc)) { free(wurl); return -1; }
    free(wurl);
    if (uc.nScheme != INTERNET_SCHEME_HTTPS) return -1;
    if (cap > 0 && !out) return -1;

    HINTERNET ses = WinHttpOpen(L"zrowui/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return -1;
    int tmo = timeout_ms ? (int)timeout_ms : 15000;
    WinHttpSetTimeouts(ses, tmo, tmo, tmo, tmo);
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path[0] ? path : L"/", NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
        WINHTTP_FLAG_SECURE) : NULL;
    int32_t rc = -1;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, NULL, 0, 0, 0) && WinHttpReceiveResponse(req, NULL)) {
        DWORD status = 0, ssz = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &ssz, NULL);
        if (out_status) *out_status = status;
        size_t total = 0;
        int overflow = 0;
        for (;;) {
            DWORD avail = 0;
            if (!WinHttpQueryDataAvailable(req, &avail) || avail == 0) break;
            if ((size_t)avail > cap - total) { overflow = 1; break; }
            DWORD got = 0;
            if (!WinHttpReadData(req, out + total, avail, &got) || got == 0) break;
            total += got;
        }
        if (!overflow) {
            if (out_len) *out_len = (uint64_t)total;
            rc = 0;
        } else {
            rc = -2;
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    return rc;
}

void zwb_services_cleanup(void) {
    zwb_panels_cancel_all();
    zwb_guard_stop();
}
