// FR-9 global shortcuts shim (service 20 on macOS, platform/macos/global_shortcuts.zig): Carbon hot keys (RegisterEventHotKey), the one
// system-wide shortcut API that needs no Accessibility permission. Mechanism only: the Zig side maps keys, keeps the set and the events.
// Main thread only: Carbon delivers hot-key events through the application event target on the main run loop.
#include <Carbon/Carbon.h>
#import <AppKit/AppKit.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdint.h>

// Carbon is loaded lazily on first hot-key call so apps that never register global shortcuts pay zero startup cost.
static struct {
    OSStatus (*get_param)(EventRef, EventParamName, EventParamType, EventParamType *, ByteCount, ByteCount *, void *);
    UInt32 (*get_kind)(EventRef);
    EventTime (*get_time)(EventRef);
    EventTime (*cur_time)(void);
    EventTargetRef (*app_target)(void);
    OSStatus (*install_handler)(EventTargetRef, EventHandlerUPP, ItemCount, const EventTypeSpec *, void *, EventHandlerRef *);
    OSStatus (*remove_handler)(EventHandlerRef);
    OSStatus (*reg_hotkey)(UInt32, UInt32, EventHotKeyID, EventTargetRef, OptionBits, EventHotKeyRef *);
    OSStatus (*unreg_hotkey)(EventHotKeyRef);
    TISInputSourceRef (*copy_layout)(void);
    void *(*tis_prop)(TISInputSourceRef, CFStringRef);
    CFStringRef layout_data_key;
    OSStatus (*uc_translate)(const UCKeyboardLayout *, UInt16, UInt16, UInt32, UInt32, OptionBits, UInt32 *, UniCharCount, UniCharCount *, UniChar *);
    UInt8 (*kbd_type)(void);
    OSStatus (*create_event)(CFAllocatorRef, UInt32, UInt32, EventTime, EventAttributes, EventRef *);
    OSStatus (*set_param)(EventRef, EventParamName, EventParamType, ByteCount, const void *);
    OSStatus (*send_event)(EventRef, EventTargetRef);
    void (*release_event)(EventRef);
    bool ready;
} g_carbon;

static bool ensure_carbon(void) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        void *h = dlopen("/System/Library/Frameworks/Carbon.framework/Carbon", RTLD_LAZY | RTLD_LOCAL);
        if (!h) return;
        g_carbon.get_param = dlsym(h, "GetEventParameter");
        g_carbon.get_kind = dlsym(h, "GetEventKind");
        g_carbon.get_time = dlsym(h, "GetEventTime");
        g_carbon.cur_time = dlsym(h, "GetCurrentEventTime");
        g_carbon.app_target = dlsym(h, "GetApplicationEventTarget");
        g_carbon.install_handler = dlsym(h, "InstallEventHandler");
        g_carbon.remove_handler = dlsym(h, "RemoveEventHandler");
        g_carbon.reg_hotkey = dlsym(h, "RegisterEventHotKey");
        g_carbon.unreg_hotkey = dlsym(h, "UnregisterEventHotKey");
        g_carbon.copy_layout = dlsym(h, "TISCopyCurrentKeyboardLayoutInputSource");
        g_carbon.tis_prop = dlsym(h, "TISGetInputSourceProperty");
        CFStringRef *kp = dlsym(h, "kTISPropertyUnicodeKeyLayoutData");
        g_carbon.layout_data_key = kp ? *kp : NULL;
        g_carbon.uc_translate = dlsym(h, "UCKeyTranslate");
        g_carbon.kbd_type = dlsym(h, "LMGetKbdType");
        g_carbon.create_event = dlsym(h, "CreateEvent");
        g_carbon.set_param = dlsym(h, "SetEventParameter");
        g_carbon.send_event = dlsym(h, "SendEventToEventTarget");
        g_carbon.release_event = dlsym(h, "ReleaseEvent");
        g_carbon.ready = g_carbon.get_param && g_carbon.get_kind && g_carbon.get_time && g_carbon.app_target &&
                         g_carbon.install_handler && g_carbon.remove_handler && g_carbon.reg_hotkey && g_carbon.unreg_hotkey;
    });
    return g_carbon.ready;
}

enum { ZS_HK_MAX = 32 };
enum { ZS_HK_OK = 0, ZS_HK_FAILED = -1, ZS_HK_UNAVAILABLE = -2, ZS_HK_CONFLICT = -3, ZS_HK_STALE = -4 };
static const OSType zs_hk_signature = 'zrwh';

static EventHandlerRef g_handler;
static EventHotKeyRef g_refs[ZS_HK_MAX];
static void (*g_fire)(void *, uint32_t, uint32_t, uint64_t);
static void *g_user;

static OSStatus hotkey_event(EventHandlerCallRef next, EventRef event, void *data) {
    (void)next;
    (void)data;
    EventHotKeyID hk;
    if (g_carbon.get_param(event, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof hk, NULL, &hk) != noErr) return eventNotHandledErr;
    if (hk.signature != zs_hk_signature || hk.id >= ZS_HK_MAX || !g_refs[hk.id]) return eventNotHandledErr;
    const uint32_t pressed = g_carbon.get_kind(event) == kEventHotKeyPressed ? 1 : 0;
    const uint64_t ms = (uint64_t)(g_carbon.get_time(event) * 1000.0);  // seconds since startup
    if (g_fire) g_fire(g_user, hk.id, pressed, ms);
    return noErr;
}

// Installs the application event handler for hot-key presses and releases: `fire(user, slot, pressed, timestamp_ms)` on the main thread.
// ZS_HK_OK; ZS_HK_FAILED off the main thread or when Carbon refuses. Idempotent (a second call only replaces the callback).
int zs_hotkeys_install(void (*fire)(void *, uint32_t, uint32_t, uint64_t), void *user) {
    if (!pthread_main_np() || !fire || !ensure_carbon()) return ZS_HK_FAILED;
    g_fire = fire;
    g_user = user;
    if (g_handler) return ZS_HK_OK;
    const EventTypeSpec types[] = { { kEventClassKeyboard, kEventHotKeyPressed }, { kEventClassKeyboard, kEventHotKeyReleased } };
    if (g_carbon.install_handler(g_carbon.app_target(), hotkey_event, 2, types, NULL, &g_handler) != noErr) {
        g_handler = NULL;
        return ZS_HK_FAILED;
    }
    return ZS_HK_OK;
}

// Unregisters every hot key and removes the handler. Main thread; idempotent.
void zs_hotkeys_uninstall(void) {
    for (uint32_t i = 0; i < ZS_HK_MAX; i++) {
        if (g_refs[i] && g_carbon.unreg_hotkey) g_carbon.unreg_hotkey(g_refs[i]);
        g_refs[i] = NULL;
    }
    if (g_handler && g_carbon.remove_handler) g_carbon.remove_handler(g_handler);
    g_handler = NULL;
    g_fire = NULL;
    g_user = NULL;
}

// Registers slot `slot` as virtual key `keycode` with Carbon modifiers `mods`, exclusively: ZS_HK_CONFLICT when this or another process
// already holds that combination (eventHotKeyExistsErr), ZS_HK_UNAVAILABLE when the system refuses it as reserved, ZS_HK_FAILED otherwise.
int zs_hotkey_register(uint32_t slot, uint32_t keycode, uint32_t mods) {
    if (!pthread_main_np() || slot >= ZS_HK_MAX || g_refs[slot] || !g_handler || !ensure_carbon()) return ZS_HK_FAILED;
    const EventHotKeyID hk = { .signature = zs_hk_signature, .id = slot };
    EventHotKeyRef ref = NULL;
    const OSStatus st = g_carbon.reg_hotkey(keycode, mods, hk, g_carbon.app_target(), kEventHotKeyExclusive, &ref);
    if (st == eventHotKeyExistsErr) return ZS_HK_CONFLICT;
    if (st == eventHotKeyInvalidErr) return ZS_HK_UNAVAILABLE;
    if (st != noErr || !ref) return ZS_HK_FAILED;
    g_refs[slot] = ref;
    return ZS_HK_OK;
}

void zs_hotkey_unregister(uint32_t slot) {
    if (slot >= ZS_HK_MAX || !g_refs[slot]) return;
    if (g_carbon.unreg_hotkey) g_carbon.unreg_hotkey(g_refs[slot]);
    g_refs[slot] = NULL;
}

// The virtual key that types `ch` (a lower-case ASCII printable character) on the current keyboard layout with no modifiers, or -1 when the
// layout has none (then the caller uses the ANSI position). Main thread.
int zs_hotkey_layout_code(uint32_t ch) {
    if (!pthread_main_np() || ch < 0x20 || ch >= 0x7f || !ensure_carbon() ||
        !g_carbon.copy_layout || !g_carbon.tis_prop || !g_carbon.layout_data_key || !g_carbon.uc_translate || !g_carbon.kbd_type) return -1;
    int found = -1;
    TISInputSourceRef source = g_carbon.copy_layout();
    if (!source) return -1;
    CFDataRef data = (CFDataRef)g_carbon.tis_prop(source, g_carbon.layout_data_key);
    if (data) {
        const UCKeyboardLayout *layout = (const UCKeyboardLayout *)CFDataGetBytePtr(data);
        for (UInt16 code = 0; code < 128 && found < 0; code++) {
            UInt32 dead = 0;
            UniChar chars[4];
            UniCharCount len = 0;
            if (g_carbon.uc_translate(layout, code, kUCKeyActionDown, 0, g_carbon.kbd_type(), kUCKeyTranslateNoDeadKeysBit, &dead, 4, &len, chars) != noErr) continue;
            if (len == 1 && chars[0] == ch) found = code;
        }
    }
    CFRelease(source);
    return found;
}

// TEST ONLY (the test UI service's `hotkey_fire`): sends the Carbon event a press (pressed 1) or a release (0) of slot `slot` makes to the
// application event target, so the installed handler runs as it does for a real key. ZS_HK_STALE when the slot is not registered.
int zs_hotkey_test_fire(uint32_t slot, uint32_t pressed) {
    if (!pthread_main_np() || !ensure_carbon() || !g_carbon.create_event || !g_carbon.cur_time || !g_carbon.set_param || !g_carbon.send_event || !g_carbon.release_event) return ZS_HK_FAILED;
    if (slot >= ZS_HK_MAX || !g_refs[slot]) return ZS_HK_STALE;
    EventRef event = NULL;
    if (g_carbon.create_event(NULL, kEventClassKeyboard, pressed ? kEventHotKeyPressed : kEventHotKeyReleased, g_carbon.cur_time(), kEventAttributeNone, &event) != noErr) return ZS_HK_FAILED;
    const EventHotKeyID hk = { .signature = zs_hk_signature, .id = slot };
    OSStatus st = g_carbon.set_param(event, kEventParamDirectObject, typeEventHotKeyID, sizeof hk, &hk);
    if (st == noErr) st = g_carbon.send_event(event, g_carbon.app_target());
    g_carbon.release_event(event);
    return st == noErr ? ZS_HK_OK : ZS_HK_FAILED;
}

// The hot keys registered now (the test UI service's `hotkey_count`).
uint32_t zs_hotkey_count(void) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < ZS_HK_MAX; i++) n += g_refs[i] != NULL;
    return n;
}
