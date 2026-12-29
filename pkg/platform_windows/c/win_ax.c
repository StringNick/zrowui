#include "win_internal.h"
#include "win_bridge.h"

#include <objbase.h>
#include <oleauto.h>
#include <stdlib.h>
#include <string.h>

// Minimal portable UI Automation COM root provider (no brittle C++ header dependencies).
static const GUID ZWB_IID_IUnknown = {
    0x00000000, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}
};
static const GUID ZWB_IID_IRawElementProviderSimple = {
    0xD6DD68D1, 0x86FD, 0x4332, {0x86, 0x66, 0x9A, 0xBE, 0xDE, 0xA2, 0xD2, 0x4C}
};

enum {
    ZWB_UIA_RootObjectId = -25,
    ZWB_UIA_ControlTypePropertyId = 30003,
    ZWB_UIA_NamePropertyId = 30005,
    ZWB_UIA_WindowControlTypeId = 50032,
    ZWB_UIA_LayoutInvalidatedEventId = 20008,
    ZWB_UIA_AutomationFocusChangedEventId = 20005,
};

typedef struct ZwbAxProviderVtbl ZwbAxProviderVtbl;
typedef struct ZwbAxProvider {
    const ZwbAxProviderVtbl *lpVtbl;
    LONG ref_count;
    HWND hwnd;
    ZwbWin *win;
} ZwbAxProvider;

struct ZwbAxProviderVtbl {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZwbAxProvider *, REFIID, void **);
    ULONG   (STDMETHODCALLTYPE *AddRef)(ZwbAxProvider *);
    ULONG   (STDMETHODCALLTYPE *Release)(ZwbAxProvider *);
    HRESULT (STDMETHODCALLTYPE *get_ProviderOptions)(ZwbAxProvider *, int *);
    HRESULT (STDMETHODCALLTYPE *GetPatternProvider)(ZwbAxProvider *, int, IUnknown **);
    HRESULT (STDMETHODCALLTYPE *GetPropertyValue)(ZwbAxProvider *, int, VARIANT *);
    HRESULT (STDMETHODCALLTYPE *get_HostRawElementProvider)(ZwbAxProvider *, void **);
};

typedef LRESULT (WINAPI *pfn_UiaReturnRawElementProvider)(HWND, WPARAM, LPARAM, void *);
typedef HRESULT (WINAPI *pfn_UiaHostProviderFromHwnd)(HWND, void **);
typedef HRESULT (WINAPI *pfn_UiaRaiseAutomationEvent)(void *, int);
typedef HRESULT (WINAPI *pfn_UiaRaiseNotificationEvent)(void *, int, int, BSTR, BSTR);

static pfn_UiaReturnRawElementProvider g_uia_return = NULL;
static pfn_UiaHostProviderFromHwnd g_uia_host_from_hwnd = NULL;
static pfn_UiaRaiseAutomationEvent g_uia_raise_event = NULL;
static pfn_UiaRaiseNotificationEvent g_uia_raise_notify = NULL;
static INIT_ONCE g_ax_init = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK init_uia_cb(PINIT_ONCE once, PVOID p, PVOID *ctx) {
    (void)once; (void)p; (void)ctx;
    HMODULE mod = LoadLibraryW(L"uiautomationcore.dll");
    if (mod) {
        g_uia_return = (pfn_UiaReturnRawElementProvider)(void *)GetProcAddress(mod, "UiaReturnRawElementProvider");
        g_uia_host_from_hwnd = (pfn_UiaHostProviderFromHwnd)(void *)GetProcAddress(mod, "UiaHostProviderFromHwnd");
        g_uia_raise_event = (pfn_UiaRaiseAutomationEvent)(void *)GetProcAddress(mod, "UiaRaiseAutomationEvent");
        g_uia_raise_notify = (pfn_UiaRaiseNotificationEvent)(void *)GetProcAddress(mod, "UiaRaiseNotificationEvent");
    }
    return TRUE;
}

static HRESULT STDMETHODCALLTYPE ax_qi(ZwbAxProvider *self, REFIID riid, void **ppv) {
    if (!ppv) return E_POINTER;
    if (IsEqualIID(riid, &ZWB_IID_IUnknown) || IsEqualIID(riid, &ZWB_IID_IRawElementProviderSimple)) {
        *ppv = self;
        self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE ax_addref(ZwbAxProvider *self) {
    return (ULONG)InterlockedIncrement(&self->ref_count);
}

static ULONG STDMETHODCALLTYPE ax_release(ZwbAxProvider *self) {
    LONG c = InterlockedDecrement(&self->ref_count);
    if (c == 0) free(self);
    return (ULONG)c;
}

static HRESULT STDMETHODCALLTYPE ax_provider_options(ZwbAxProvider *self, int *opts) {
    (void)self;
    if (!opts) return E_POINTER;
    *opts = 1 | 2; // ServerSideProvider | UseComThreading
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ax_get_pattern(ZwbAxProvider *self, int pattern_id, IUnknown **ret) {
    (void)self; (void)pattern_id;
    if (ret) *ret = NULL;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ax_get_prop(ZwbAxProvider *self, int prop_id, VARIANT *ret) {
    if (!ret) return E_POINTER;
    VariantInit(ret);
    if (prop_id == ZWB_UIA_ControlTypePropertyId) {
        ret->vt = VT_I4;
        ret->lVal = ZWB_UIA_WindowControlTypeId;
    } else if (prop_id == ZWB_UIA_NamePropertyId && self->hwnd) {
        wchar_t title[256] = {0};
        GetWindowTextW(self->hwnd, title, 256);
        ret->vt = VT_BSTR;
        ret->bstrVal = SysAllocString(title);
    }
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE ax_host_provider(ZwbAxProvider *self, void **ret) {
    if (!ret) return E_POINTER;
    *ret = NULL;
    if (g_uia_host_from_hwnd && self->hwnd) {
        return g_uia_host_from_hwnd(self->hwnd, ret);
    }
    return S_OK;
}

static const ZwbAxProviderVtbl g_ax_vtbl = {
    ax_qi, ax_addref, ax_release, ax_provider_options, ax_get_pattern, ax_get_prop, ax_host_provider
};

static ZwbAxProvider *ensure_provider(ZwbWin *w) {
    if (!w) return NULL;
    if (!w->ax_provider) {
        ZwbAxProvider *p = (ZwbAxProvider *)calloc(1, sizeof(*p));
        if (!p) return NULL;
        p->lpVtbl = &g_ax_vtbl;
        p->ref_count = 1;
        p->hwnd = w->hwnd;
        p->win = w;
        w->ax_provider = p;
    }
    return (ZwbAxProvider *)w->ax_provider;
}

int zwb_ax_handle_getobject(ZwbWin *w, WPARAM wp, LPARAM lp, LRESULT *out) {
    InitOnceExecuteOnce(&g_ax_init, init_uia_cb, NULL, NULL);
    if ((LONG)lp != ZWB_UIA_RootObjectId || !g_uia_return) return 0;
    if (w->host.ax_nodes) w->host.ax_nodes(w->host.user, NULL, NULL, NULL);  // somebody listens: the tree is made from now on
    ZwbAxProvider *p = ensure_provider(w);
    if (!p) return 0;
    if (out) *out = g_uia_return(w->hwnd, wp, lp, p);
    return 1;
}

void zwb_ax_detach(ZwbWin *w) {
    if (!w || !w->ax_provider) return;
    ZwbAxProvider *p = (ZwbAxProvider *)w->ax_provider;
    p->win = NULL;
    p->hwnd = NULL;
    if (w->hwnd && g_uia_return) g_uia_return(w->hwnd, 0, 0, NULL);  // UIA forgets the window
    p->lpVtbl->Release(p);
    w->ax_provider = NULL;
}

void zwb_ax_notify_changed(ZwbWin *w, int layout, uint32_t focus_index, uint32_t focus_gen) {
    InitOnceExecuteOnce(&g_ax_init, init_uia_cb, NULL, NULL);
    if (!w || !g_uia_raise_event) return;
    ZwbAxProvider *p = ensure_provider(w);
    if (!p) return;
    if (layout) g_uia_raise_event(p, ZWB_UIA_LayoutInvalidatedEventId);
    if (focus_gen != 0) {
        (void)focus_index;
        g_uia_raise_event(p, ZWB_UIA_AutomationFocusChangedEventId);
    }
}

int zwb_ax_notify_announce(ZwbWin *w, const uint8_t *utf8, size_t len, int assertive) {
    InitOnceExecuteOnce(&g_ax_init, init_uia_cb, NULL, NULL);
    if (!w || !utf8 || len == 0) return ZW_FAILED;
    if (!g_uia_raise_notify) return ZW_OK;
    ZwbAxProvider *p = ensure_provider(w);
    if (!p) return ZW_FAILED;
    wchar_t *wt = zwb_utf8_to_wide(utf8, len, NULL);
    if (!wt) return ZW_FAILED;
    BSTR text = SysAllocString(wt);
    BSTR act = SysAllocString(L"zrowui");
    free(wt);
    int processing = assertive ? 0 : 2; // ImportantAll vs MostRecent
    HRESULT hr = g_uia_raise_notify(p, 4 /* NotificationKind_Other */, processing, text, act);
    if (text) SysFreeString(text);
    if (act) SysFreeString(act);
    return SUCCEEDED(hr) ? ZW_OK : ZW_FAILED;
}
