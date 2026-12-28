// ---- text input services (T1f)
static int g_secure_enables;         // EnableSecureEventInput calls of ours not yet balanced by a Disable, all windows
static uint32_t g_secure_unavailable;  // enables refused because the functions could not all be resolved (reported, see zw_text_secure)
#ifdef ZR_TEST_HOOKS
static uint32_t g_sim_missing;       // tests (ZW_TXS_SECURE_API): which symbols resolution pretends not to find, ZW_SIM_*
#endif
enum { ZW_SIM_ENABLE = 1, ZW_SIM_DISABLE = 2, ZW_SIM_QUERY = 4, ZW_SIM_INPUT_SOURCE = 8 };

// Secure event input and input sources are Carbon (HIToolbox) APIs. The library does not link Carbon: loading it at startup costs every application that
// never has a secure field (measured: the 50-round load/unload host test became flaky with it linked), so the functions are resolved on first use.
typedef int32_t (*zw_secure_fn)(void);
typedef unsigned char (*zw_secure_query_fn)(void);
static void *carbon_symbol(const char *name, uint32_t sim_bit) {
    static void *handle;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ handle = dlopen("/System/Library/Frameworks/Carbon.framework/Carbon", RTLD_LAZY | RTLD_LOCAL); });
#ifdef ZR_TEST_HOOKS
    if (g_sim_missing & sim_bit) return NULL;
#else
    (void)sim_bit;
#endif
    return handle ? dlsym(handle, name) : NULL;
}
#ifdef ZR_TEST_HOOKS
// IsSecureEventInputEnabled(): whether any process holds secure event input (tests).
static uint32_t secure_input_enabled(void) {
    zw_secure_query_fn q = (zw_secure_query_fn)carbon_symbol("IsSecureEventInputEnabled", ZW_SIM_QUERY);
    return q && q() ? 1u : 0u;
}
#endif

// The keyboard input source (TIS, HIToolbox). While a secure field restricts the input to Roman sources AppKit may switch a non-Roman source away; the
// source that was current when secure input began is remembered and selected again when the last restriction ends, if the user has not moved to
// another one meanwhile (the current source is a Roman one, which is what the restriction left).
typedef CFTypeRef (*zw_tis_current_fn)(void);
typedef int32_t (*zw_tis_select_fn)(CFTypeRef);
typedef CFTypeRef (*zw_tis_property_fn)(CFTypeRef, CFStringRef);
typedef CFArrayRef (*zw_tis_list_fn)(CFDictionaryRef, unsigned char);
static CFTypeRef g_saved_source;  // retained; non-null only between the first enable and the last disable, and only for a non-Roman source
static CFTypeRef g_after_source;  // retained; the source that was current right after the restriction applied (what restoring compares against)
static bool tis_functions(zw_tis_current_fn *cur, zw_tis_select_fn *sel, zw_tis_property_fn *prop, CFStringRef *id_key, CFStringRef *ascii_key) {
    *cur = (zw_tis_current_fn)carbon_symbol("TISCopyCurrentKeyboardInputSource", ZW_SIM_INPUT_SOURCE);
    *sel = (zw_tis_select_fn)carbon_symbol("TISSelectInputSource", ZW_SIM_INPUT_SOURCE);
    *prop = (zw_tis_property_fn)carbon_symbol("TISGetInputSourceProperty", ZW_SIM_INPUT_SOURCE);
    CFStringRef *k1 = (CFStringRef *)carbon_symbol("kTISPropertyInputSourceID", ZW_SIM_INPUT_SOURCE);
    CFStringRef *k2 = (CFStringRef *)carbon_symbol("kTISPropertyInputSourceIsASCIICapable", ZW_SIM_INPUT_SOURCE);
    if (!*cur || !*sel || !*prop || !k1 || !k2 || !*k1 || !*k2) return false;
    *id_key = *k1;
    *ascii_key = *k2;
    return true;
}
static bool source_is_roman(zw_tis_property_fn prop, CFStringRef ascii_key, CFTypeRef src) {
    CFTypeRef v = prop(src, ascii_key);
    return v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue((CFBooleanRef)v);
}
static void source_save(void) {
    zw_tis_current_fn cur; zw_tis_select_fn sel; zw_tis_property_fn prop; CFStringRef idk, ak;
    if (g_saved_source || !tis_functions(&cur, &sel, &prop, &idk, &ak)) return;
    CFTypeRef c = cur();
    if (!c) return;
    if (source_is_roman(prop, ak, c)) CFRelease(c);  // nothing to give back
    else g_saved_source = c;
}
// Called right after the Roman-only restriction is in force: remembers which source the restriction left current.
static void source_after(void) {
    zw_tis_current_fn cur; zw_tis_select_fn sel; zw_tis_property_fn prop; CFStringRef idk, ak;
    if (!g_saved_source || g_after_source || !tis_functions(&cur, &sel, &prop, &idk, &ak)) return;
    g_after_source = cur();
}
// Selects the saved original again only when the current source is still the one the restriction left: a switch the user made on purpose (to another
// Roman source, say) stays.
static void source_restore(void) {
    CFTypeRef saved = g_saved_source, after = g_after_source;
    g_saved_source = NULL;
    g_after_source = NULL;
    if (saved) {
        zw_tis_current_fn cur; zw_tis_select_fn sel; zw_tis_property_fn prop; CFStringRef idk, ak;
        if (after && tis_functions(&cur, &sel, &prop, &idk, &ak)) {
            CFTypeRef c = cur();
            if (c) {
                CFTypeRef a = prop(c, idk), b = prop(after, idk);
                if (a && b && CFEqual(a, b)) sel(saved);
                CFRelease(c);
            }
        }
        CFRelease(saved);
    }
    if (after) CFRelease(after);
}
#ifdef ZR_TEST_HOOKS
// The identifier of the current keyboard input source (tests), nil when it cannot be read.
static NSString *current_source_id(void) {
    zw_tis_current_fn cur; zw_tis_select_fn sel; zw_tis_property_fn prop; CFStringRef idk, ak;
    if (!tis_functions(&cur, &sel, &prop, &idk, &ak)) return nil;
    CFTypeRef c = cur();
    if (!c) return nil;
    CFTypeRef v = prop(c, idk);
    NSString *r = v && CFGetTypeID(v) == CFStringGetTypeID() ? [(__bridge NSString *)v copy] : nil;
    CFRelease(c);
    return r;
}
// Selects the keyboard input source with that identifier (tests). False when there is none or the call failed.
static bool select_source_id(NSString *source_id) {
    zw_tis_current_fn cur; zw_tis_select_fn sel; zw_tis_property_fn prop; CFStringRef idk, ak;
    if (!tis_functions(&cur, &sel, &prop, &idk, &ak)) return false;
    zw_tis_list_fn list = (zw_tis_list_fn)carbon_symbol("TISCreateInputSourceList", ZW_SIM_INPUT_SOURCE);
    if (!list) return false;
    CFArrayRef found = list((__bridge CFDictionaryRef)@{(__bridge NSString *)idk: source_id}, 0);
    bool ok = false;
    if (found) {
        if (CFArrayGetCount(found) > 0) ok = sel((CFTypeRef)CFArrayGetValueAtIndex(found, 0)) == 0;
        CFRelease(found);
    }
    return ok;
}
#endif

// Turns secure event input on or off for the window (decision 11). Enabling needs EnableSecureEventInput and the DisableSecureEventInput that
// balances it: when either cannot be resolved nothing is enabled (it could never be given back), the failure is counted and reported on stderr,
// and ZW_UNAVAILABLE is returned; the caller reports it too and does not retry. A window that holds an enable remembers the Disable it resolved,
// so giving it back never depends on a later lookup. The caller serializes (main thread).
int zw_text_secure(zw_id id, int on) {
    ZrWin *w = lookup(id);
    if (!w) return ZW_STALE;
    if (on && !w->secure) {
        zw_secure_fn enable = (zw_secure_fn)carbon_symbol("EnableSecureEventInput", ZW_SIM_ENABLE);
        zw_secure_fn disable = (zw_secure_fn)carbon_symbol("DisableSecureEventInput", ZW_SIM_DISABLE);
        if (!enable || !disable) {
            g_secure_unavailable++;
            fprintf(stderr, "zrowui: %s is not available: a secure text field cannot use secure event input and its text is not protected from other processes\n", !enable ? "EnableSecureEventInput" : "DisableSecureEventInput");
            return ZW_UNAVAILABLE;
        }
        if (g_secure_enables == 0) source_save();
        enable();
        w->secure = true;
        w->secure_disable = disable;
        g_secure_enables++;
        // A password is typed with a Roman input source: no composition for it (decision 11).
        if (w->view.inputContext) w->view.inputContext.allowedInputSourceLocales = @[ NSAllRomanInputSourcesLocaleIdentifier ];
        if (g_secure_enables == 1) source_after();
    } else if (!on && w->secure) {
        w->secure = false;
        g_secure_enables--;
        w->secure_disable();
        w->secure_disable = NULL;
        if (w->view.inputContext) w->view.inputContext.allowedInputSourceLocales = nil;
        if (g_secure_enables == 0) source_restore();
    }
    return ZW_OK;
}
