// See services.h (menus). Objective-C with ARC; main thread only except zs_key_equivalent/zs_role_selector.
// Items carry the command id in `tag` and {kind, role, flags} packed in `representedObject`; whether a command item is
// enabled/checked is read from the core's state table inside validateMenuItem, synchronously, never through a callback
// into JavaScript. Role items use AppKit first-responder selectors with no target, matching standard AppKit convention.
#import <AppKit/AppKit.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>

#include <stdatomic.h>
#include <time.h>

#include "services_internal.h"
#include "key_trace.h"
#include "menu_scope.h"
#include "loop.h"

#ifdef ZR_TEST_HOOKS
static void ktm(const char *fmt, ...) {
    if (!zw_key_trace_enabled()) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    zw_key_trace_line(line);
}
#else
#define ktm(...) ((void)0)
#endif

// Residue counters (zs_test_residue, the GUI host's reset check): live menu objects and live tray objects (status items) of this process.
// Atomic: the reset check reads them from its own thread. Both count from the object's init to its dealloc (ARC), so an object that
// a free leaves retained, as the menu did before CFRelease, shows in the count.
static _Atomic uint32_t g_menus_live;
static _Atomic uint32_t g_status_items_live;

@implementation ZSMenu
- (instancetype)init {
    self = [super init];
    if (self) atomic_fetch_add_explicit(&g_menus_live, 1, memory_order_relaxed);
    return self;
}
- (void)dealloc { atomic_fetch_sub_explicit(&g_menus_live, 1, memory_order_relaxed); }
@end

static const zs_command_table *state_table;
static void (*command_handler)(void *, uint32_t, uint32_t);
static void *command_user;
static bool ime_block;          // a native field is composing: command items are disabled (key equivalents included)
static bool popup_active;       // a context menu is tracking: activations of its own items are ZS_SRC_CONTEXT

// Programmatic menu key-equivalent scope (targeted synthesis): bounded, main thread only. The innermost entry supplies the source and
// origin window while a menu action runs; outside it NSApp.currentEvent remains the source of truth for real clicks and keys.
enum { ZS_SCOPE_CAP = 8 };
static struct {
    uint32_t source;
    uint64_t origin;
} menu_scope[ZS_SCOPE_CAP];
static uint32_t menu_scope_depth;

int zs_menu_scope_push(uint32_t source, uint64_t origin_window_id) {
    if (!zs_is_main() || menu_scope_depth == ZS_SCOPE_CAP) return 0;
    menu_scope[menu_scope_depth].source = source;
    menu_scope[menu_scope_depth].origin = origin_window_id;
    menu_scope_depth++;
    return 1;
}
void zs_menu_scope_pop(void) {
    if (zs_is_main() && menu_scope_depth != 0) menu_scope_depth--;
}
int zs_menu_scope_active(void) { return menu_scope_depth != 0 ? 1 : 0; }
uint32_t zs_menu_scope_source(void) { return menu_scope_depth ? menu_scope[menu_scope_depth - 1].source : ZS_SRC_BAR; }
uint64_t zs_menu_scope_origin(void) { return menu_scope_depth ? menu_scope[menu_scope_depth - 1].origin : 0; }

@interface ZSPopup : NSObject
@property(nonatomic) uint64_t token, generation;
@property(nonatomic, strong) ZSMenu *menu;
@property(nonatomic, strong) NSView *view;
@property(nonatomic) float x, y;
@property(nonatomic) uint32_t flags;
@property(nonatomic) BOOL tracking, finished;
@property(nonatomic) uint32_t chosen;                        // the id of an item of this popup's own menu tree activated while it tracked; 0 = none
@property(nonatomic) uint64_t beganNs;                      // A10: CLOCK_UPTIME_RAW at zs_menu_popup
@property(nonatomic) uint32_t ownerIndex, ownerGeneration;  // zs_modal_set_owner; 0, 0 = none
@property(nonatomic, copy) void (^done)(int32_t status, uint32_t item);  // a framework popup (zs_menu_popup_native): its completion, not the sink
@end
@implementation ZSPopup
@end
static NSMutableArray<ZSPopup *> *popups;  // started, not finished
static ZSPopup *tracking_popup;

// Whether `m` is `root` or one of its submenus (an item's menu walked up its supermenus).
static BOOL in_menu_tree(NSMenu *m, NSMenu *root) {
    for (NSMenu *at = m; at != nil; at = at.supermenu)
        if (at == root) return YES;
    return NO;
}
static bool hidden_popups;  // tests: popups register but never track

// Standard AppKit first-responder role selectors.
static const char *const role_selectors[ZS_ROLE_LAST + 1] = {
    [ZS_ROLE_UNDO] = "undo:",
    [ZS_ROLE_REDO] = "redo:",
    [ZS_ROLE_CUT] = "cut:",
    [ZS_ROLE_COPY] = "copy:",
    [ZS_ROLE_PASTE] = "paste:",
    [ZS_ROLE_PASTE_AND_MATCH] = "pasteAsPlainText:",
    [ZS_ROLE_DELETE] = "delete:",
    [ZS_ROLE_SELECT_ALL] = "selectAll:",
    [ZS_ROLE_MINIMIZE] = "performMiniaturize:",
    [ZS_ROLE_ZOOM] = "performZoom:",
    [ZS_ROLE_CLOSE] = "performClose:",
    [ZS_ROLE_FRONT] = "arrangeInFront:",
    [ZS_ROLE_TOGGLE_FULLSCREEN] = "toggleFullScreen:",
    [ZS_ROLE_ABOUT] = "orderFrontStandardAboutPanel:",
    [ZS_ROLE_HIDE] = "hide:",
    [ZS_ROLE_HIDE_OTHERS] = "hideOtherApplications:",
    [ZS_ROLE_UNHIDE] = "unhideAllApplications:",
    [ZS_ROLE_QUIT] = "terminate:",
    [ZS_ROLE_START_SPEAKING] = "startSpeaking:",
    [ZS_ROLE_STOP_SPEAKING] = "stopSpeaking:",
};

const char *zs_role_selector(uint32_t role) { return role <= ZS_ROLE_LAST ? role_selectors[role] : NULL; }

static bool is_submenu_role(uint32_t role) { return role == ZS_ROLE_SERVICES || role == ZS_ROLE_WINDOW || role == ZS_ROLE_HELP; }

// ------------------------------------------------------------------------------------------ key equivalents

static int key_equivalent_impl(zs_accel a, uint16_t chars[2], uint32_t *out_len, uint64_t *out_mask) {
    if (!chars || !out_len || !out_mask || a.mods > 15 || a.key.len == 0 || !a.key.ptr) return ZS_INVALID;
    NSString *key = zs_string(a.key);
    if (!key || key.length == 0) return ZS_INVALID;
    unichar c = 0;
    if (key.length == 1) {
        c = [key characterAtIndex:0];
        if (c < 0x20 && c != 0) return ZS_INVALID;
        if (c == 0x7f || (c >= 0x80 && c <= 0x9f) || (c >= 0xd800 && c <= 0xdfff) || (c >= 0xf700 && c <= 0xf8ff) || c == 0) return ZS_INVALID;
        NSString *lower = key.lowercaseString;
        if (lower.length == 1) c = [lower characterAtIndex:0];
        // AppKit matches shifted ASCII letters against uppercase equivalents, with Shift still in the mask.
        if ((a.mods & ZS_MOD_SHIFT) && [key characterAtIndex:0] <= 0x7f && c >= 'a' && c <= 'z') c -= 'a' - 'A';
    } else {
        static const struct { const char *name; unichar c; } named[] = {
            {"Enter", '\r'}, {"Tab", '\t'}, {"Backspace", 0x08}, {"Escape", 0x1b}, {"Delete", NSDeleteFunctionKey},
            {"ArrowUp", NSUpArrowFunctionKey}, {"ArrowDown", NSDownArrowFunctionKey}, {"ArrowLeft", NSLeftArrowFunctionKey},
            {"ArrowRight", NSRightArrowFunctionKey}, {"Home", NSHomeFunctionKey}, {"End", NSEndFunctionKey},
            {"PageUp", NSPageUpFunctionKey}, {"PageDown", NSPageDownFunctionKey}, {"Insert", NSInsertFunctionKey},
        };
        for (size_t i = 0; i < sizeof named / sizeof named[0]; i++)
            if ([key isEqualToString:@(named[i].name)]) c = named[i].c;
        if (!c && key.length >= 2 && key.length <= 3 && [key characterAtIndex:0] == 'F') {
            int n = 0;
            for (NSUInteger i = 1; i < key.length; i++) {
                unichar d = [key characterAtIndex:i];
                if (d < '0' || d > '9') { n = 0; break; }
                n = n * 10 + (d - '0');
            }
            if (n >= 1 && n <= 35 && [key characterAtIndex:1] != '0') c = (unichar)(NSF1FunctionKey + n - 1);
        }
        if (!c) return ZS_INVALID;
    }
    uint64_t mask = 0;
    if (a.mods & ZS_MOD_SHIFT) mask |= NSEventModifierFlagShift;
    if (a.mods & ZS_MOD_CTRL) mask |= NSEventModifierFlagControl;
    if (a.mods & ZS_MOD_ALT) mask |= NSEventModifierFlagOption;
    if (a.mods & ZS_MOD_CMD) mask |= NSEventModifierFlagCommand;
    chars[0] = c;
    chars[1] = 0;
    *out_len = 1;
    *out_mask = mask;
    return ZS_OK;
}

// Any thread: the Foundation strings made above are autoreleased and a background thread has no pool of its own.
int zs_key_equivalent(zs_accel a, uint16_t chars[2], uint32_t *out_len, uint64_t *out_mask) {
    @autoreleasepool {
        return key_equivalent_impl(a, chars, out_len, out_mask);
    }
}

// ------------------------------------------------------------------------------------------ target and validation

static const zs_command_state *lookup(uint32_t id) {
    const zs_command_table *t = state_table;
    if (!t || !t->entries) return NULL;
    uint32_t lo = 0, hi = t->count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const uint32_t v = t->entries[mid].id;
        if (v == id) return &t->entries[mid];
        if (v < id) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

// representedObject: bits 0-7 flags, 8-15 role, 16-19 kind.
static NSNumber *pack(const zs_menu_item *it) { return @((uint32_t)(it->flags & 0xff) | (it->role << 8) | (it->kind << 16)); }
static uint32_t packed_of(NSMenuItem *item) { return [item.representedObject isKindOfClass:[NSNumber class]] ? [item.representedObject unsignedIntValue] : 0; }
static uint32_t flags_of(NSMenuItem *item) { return packed_of(item) & 0xff; }
static uint32_t role_of(NSMenuItem *item) { return (packed_of(item) >> 8) & 0xff; }
static uint32_t kind_of(NSMenuItem *item) { return (packed_of(item) >> 16) & 0xf; }

static void apply_check(NSMenuItem *item) {
    if (!(flags_of(item) & ZS_MI_CHECKABLE)) return;
    const zs_command_state *s = lookup((uint32_t)item.tag);
    item.state = s && (s->flags & ZS_CMD_CHECKED) ? NSControlStateValueOn : NSControlStateValueOff;
}

@implementation ZSMenuTarget
+ (ZSMenuTarget *)shared {
    static ZSMenuTarget *t;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ t = [ZSMenuTarget new]; });
    return t;
}
- (BOOL)validateMenuItem:(NSMenuItem *)item {
    apply_check(item);
    const zs_command_state *s = lookup((uint32_t)item.tag);
    BOOL enabled = YES;
    const char *reason = "ok";
    if (ime_block && kind_of(item) == ZS_MENU_ITEM && role_of(item) == ZS_ROLE_NONE) {  // a marked composition owns the keys
        enabled = NO;
        reason = "ime";
    } else if (flags_of(item) & ZS_MI_DISABLED) {
        enabled = NO;
        reason = "disabled_flag";
    } else if (!s) {
        enabled = NO;
        reason = "no_state";
    } else if (!(s->flags & ZS_CMD_ENABLED)) {
        enabled = NO;
        reason = "state_disabled";
    }
    ktm("validate tag=%u kind=%u role=%u enabled=%d reason=%s key=\"%s\" mask=%llu flags=%u", (uint32_t)item.tag, kind_of(item), role_of(item),
        enabled ? 1 : 0, reason, item.keyEquivalent.length ? item.keyEquivalent.UTF8String : "", (unsigned long long)item.keyEquivalentModifierMask,
        (unsigned)flags_of(item));
    (void)s;      // only the trace build reads the state entry
    (void)reason; // only the trace build reads the reason
    return enabled;
}
- (void)menuItemClicked:(NSMenuItem *)item {
    const uint32_t id = (uint32_t)item.tag;
    // Only an item of the tracking popup's own menu tree answers the popup. Another menu's item activated while it tracks (a menu bar key
    // equivalent, a bar or status menu, a programmatic dispatch run in the tracking run loop mode) is that menu's command, with its own source:
    // taken as the popup's answer it was an id the popup never had ("chosen id 10 is not in the menu") and the command itself was lost.
    ZSPopup *own = popup_active && tracking_popup && in_menu_tree(item.menu, tracking_popup.menu.menu) ? tracking_popup : nil;
    const uint32_t source = zs_menu_source_of_event(NSApp.currentEvent, own != nil);
    const zs_command_state *s = lookup(id);
    ktm("action command=%u source=%u popup=%d own=%d enabled=%d key=\"%s\" mask=%llu", id, source, popup_active ? 1 : 0, own ? 1 : 0,
        s && (s->flags & ZS_CMD_ENABLED) ? 1 : 0, item.keyEquivalent.length ? item.keyEquivalent.UTF8String : "",
        (unsigned long long)item.keyEquivalentModifierMask);
    (void)s; // only the trace build reads the state entry
    if (own) {
        if (own.chosen == 0) own.chosen = id;  // the first answer stands: AppKit ends tracking after it
        // A static popup (a context menu) answers through its own completion: its choice is not a command event.
        if (own.menu.isStatic) return;
    }
    if (command_handler) command_handler(command_user, id, source);
}
@end

// The content view of a live window id is in window.m (direct hidden call). The windowless host target
// defines a test stub for zw_origin_view in services_test.m; the scoped path there only runs when tests push it.

static BOOL zs_is_edit_forwarded_role(uint32_t role) {
    return role == ZS_ROLE_COPY || role == ZS_ROLE_CUT || role == ZS_ROLE_PASTE || role == ZS_ROLE_SELECT_ALL || role == ZS_ROLE_UNDO || role == ZS_ROLE_REDO;
}

// The effective responder for a standard Edit role: inside an applicable scoped KEY dispatch the origin window's
// content view (no fallback when stale or unknown); otherwise AppKit's ordinary nil-target responder lookup. Popup
// tracking wins over any outer KEY origin, and a nested popup never inherits it. Never returns the forwarder itself.
static BOOL zs_edit_item_disabled(id sender) {
    if ([sender isKindOfClass:[NSMenuItem class]]) {
        NSMenuItem *item = (NSMenuItem *)sender;
        if ([item.representedObject isKindOfClass:[NSNumber class]]) {
            const uint32_t packed = [(NSNumber *)item.representedObject unsignedIntValue];
            if (packed & ZS_MI_DISABLED) return YES;
        }
    }
    return NO;
}

static id zs_edit_effective_responder(SEL action, id sender) {
    // A statically disabled role item never resolves: it cannot be re-enabled by a capable responder,
    // even with NSMenu autoenables. This mirrors the command-item disabled_flag gate.
    if (zs_edit_item_disabled(sender)) return nil;
    if (popup_active) {
        id t = [NSApp targetForAction:action to:nil from:sender];
        if (t == (id)[ZSEditForwarder shared]) return nil;
        return t;
    }
    if (zs_menu_scope_active() && zs_menu_scope_source() == ZS_SRC_KEY) {
        const uint64_t origin = zs_menu_scope_origin();
        // Scoped KEY with a 0, stale or unknown origin resolves to nothing: never fall back to another window.
        // (Outside any scope the ordinary responder lookup below still applies to physical bar/click dispatch.)
        if (origin == 0) return nil;
        NSView *v = zw_origin_view(origin);
        if (v == nil) return nil;
        return v;
    }
    {
        id t = [NSApp targetForAction:action to:nil from:sender];
        if (t == (id)[ZSEditForwarder shared]) return nil;
        return t;
    }
}

id zs_edit_test_effective_responder(SEL action, id sender) {
    if (!zs_is_main()) return nil;
    return zs_edit_effective_responder(action, sender);
}

@implementation ZSEditForwarder
+ (ZSEditForwarder *)shared {
    static ZSEditForwarder *t;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ t = [ZSEditForwarder new]; });
    return t;
}
- (BOOL)validateMenuItem:(NSMenuItem *)item {
    const SEL a = item.action;
    id r = zs_edit_effective_responder(a, item);
    if (r == nil || r == self) return NO;
    if ([r respondsToSelector:@selector(validateMenuItem:)]) return [(id)r validateMenuItem:item];
    if ([r respondsToSelector:@selector(validateUserInterfaceItem:)]) return [(id)r validateUserInterfaceItem:(id<NSValidatedUserInterfaceItem>)item];
    return YES;
}
- (BOOL)validateUserInterfaceItem:(id<NSValidatedUserInterfaceItem>)item {
    const SEL a = item.action;
    id r = zs_edit_effective_responder(a, (id)item);
    if (r == nil || r == self) return NO;
    if ([r respondsToSelector:@selector(validateUserInterfaceItem:)]) return [(id)r validateUserInterfaceItem:item];
    if ([r respondsToSelector:@selector(validateMenuItem:)] && [(id)item isKindOfClass:[NSMenuItem class]]) return [(id)r validateMenuItem:(NSMenuItem *)item];
    return YES;
}
- (void)forward:(SEL)a sender:(id)sender {
    if (zs_edit_item_disabled(sender)) return;
    id r = zs_edit_effective_responder(a, sender);
    if (r == nil || r == self) return;
    BOOL enabled = YES;
    if ([r respondsToSelector:@selector(validateUserInterfaceItem:)]) enabled = [(id)r validateUserInterfaceItem:(id)sender];
    else if ([r respondsToSelector:@selector(validateMenuItem:)] && [sender isKindOfClass:[NSMenuItem class]]) enabled = [(id)r validateMenuItem:(NSMenuItem *)sender];
    if (!enabled) return;
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Warc-performSelector-leaks"
    [r performSelector:a withObject:sender];
#pragma clang diagnostic pop
}
- (void)copy:(id)sender { [self forward:_cmd sender:sender]; }
- (void)cut:(id)sender { [self forward:_cmd sender:sender]; }
- (void)paste:(id)sender { [self forward:_cmd sender:sender]; }
- (void)selectAll:(id)sender { [self forward:_cmd sender:sender]; }
- (void)undo:(id)sender { [self forward:_cmd sender:sender]; }
- (void)redo:(id)sender { [self forward:_cmd sender:sender]; }
@end

uint32_t zs_menu_effective_source(void) {
    if (!zs_is_main()) return ZS_SRC_BAR;
    return zs_menu_source_of_event(NSApp.currentEvent, popup_active);
}

int zs_menu_is_popup(void) {
    return popup_active ? 1 : 0;
}

uint32_t zs_menu_source_of_event(NSEvent *event, bool popup) {
    if (popup) return ZS_SRC_CONTEXT;
    if (zs_menu_scope_active()) return zs_menu_scope_source();
    // A key equivalent reaches the item while the key down is the current event; a click or a performAction does not.
    return event && event.type == NSEventTypeKeyDown ? ZS_SRC_KEY : ZS_SRC_BAR;
}

int zs_command_table_valid(const zs_command_table *t) {
    if (!t) return 1;
    if (t->count && !t->entries) return 0;
    for (uint32_t i = 0; i < t->count; i++) {
        if (t->entries[i].id == 0) return 0;
        if (i && t->entries[i - 1].id >= t->entries[i].id) return 0;
    }
    return 1;
}

void zs_menu_set_state_table(const zs_command_table *table) {
    if (!zs_is_main()) return;
    assert(zs_command_table_valid(table) && "zs_command_table must be sorted by id, ascending, unique, nonzero");
    state_table = table;
}
void zs_menu_set_handler(void (*on_command)(void *, uint32_t, uint32_t), void *user) {
    if (!zs_is_main()) return;
    command_handler = on_command;
    command_user = user;
}
void zs_menu_set_ime_block(int on) {
    if (!zs_is_main()) return;
    ime_block = on != 0;
}

// ------------------------------------------------------------------------------------------ spec checks

typedef struct check_state {
    uint32_t items;
    bool st;                       // ZS_SPEC_STATIC
    NSMutableIndexSet *ids;        // static: the command ids seen (they must be unique)
} check_state;

static int check_items(const zs_menu_item *items, uint32_t count, uint32_t depth, check_state *st) {
    if (count && !items) return ZS_INVALID;
    if (depth > ZS_MENU_MAX_DEPTH) return ZS_LIMIT;
    for (uint32_t i = 0; i < count; i++) {
        const zs_menu_item *it = &items[i];
        if (++st->items > ZS_MENU_MAX_ITEMS) return ZS_LIMIT;
        if (it->kind < ZS_MENU_ITEM || it->kind > ZS_MENU_SUBMENU || it->role > ZS_ROLE_LAST) return ZS_INVALID;
        if (it->flags & ~(uint32_t)(ZS_MI_DISABLED | ZS_MI_HIDDEN | ZS_MI_CHECKABLE | ZS_MI_CHECKED)) return ZS_INVALID;
        if ((it->flags & ZS_MI_CHECKED) && (!st->st || !(it->flags & ZS_MI_CHECKABLE))) return ZS_INVALID;
        if (st->st && it->role) return ZS_INVALID;  // role items validate along the responder chain, not from the spec
        if (!zs_span_valid(it->label) || !zs_string(it->label)) return ZS_INVALID;
        if (it->kind == ZS_MENU_SEPARATOR) {
            if (it->role || it->command_id || it->accel.key.len || it->label.len || it->child_count) return ZS_INVALID;
            continue;
        }
        if (it->kind == ZS_MENU_ITEM && (is_submenu_role(it->role) || it->child_count)) return ZS_INVALID;
        if (it->kind == ZS_MENU_SUBMENU && (it->role && !is_submenu_role(it->role))) return ZS_INVALID;
        if (it->kind == ZS_MENU_SUBMENU && (it->command_id || it->accel.key.len)) return ZS_INVALID;
        if (st->st && it->kind == ZS_MENU_ITEM) {
            if (it->command_id == 0 || [st->ids containsIndex:it->command_id]) return ZS_INVALID;  // the id is what a popup answers with
            [st->ids addIndex:it->command_id];
        }
        if (it->accel.key.len || it->accel.mods) {
            uint16_t ch[2];
            uint32_t n;
            uint64_t mask;
            if (zs_key_equivalent(it->accel, ch, &n, &mask) != ZS_OK) return ZS_INVALID;
        }
        if (it->kind == ZS_MENU_SUBMENU) {
            int rc = check_items(it->children, it->child_count, depth + 1, st);
            if (rc) return rc;
        }
    }
    return ZS_OK;
}

// ------------------------------------------------------------------------------------------ build and diff

static void set_key(NSMenuItem *item, const zs_menu_item *it, uint32_t *changes_in_item) {
    NSString *key = @"";
    NSUInteger mask = 0;
    if (it->accel.key.len) {
        uint16_t ch[2];
        uint32_t n;
        uint64_t m;
        zs_key_equivalent(it->accel, ch, &n, &m);  // validated by check_items
        key = [NSString stringWithCharacters:ch length:n];
        mask = (NSUInteger)m;
    }
    if (!key.length) {
        // Materialize AppKit's implicit role shortcut before clearing it (notably Minimize's Cmd+M).
        NSString *current = item.keyEquivalent;
        item.keyEquivalent = current;
        item.keyEquivalent = @"";
        if (current.length) (*changes_in_item)++;
    } else if (![item.keyEquivalent isEqualToString:key]) { item.keyEquivalent = key; (*changes_in_item)++; }
    if (key.length && item.keyEquivalentModifierMask != mask) { item.keyEquivalentModifierMask = mask; (*changes_in_item)++; }
}

static NSMenuItem *make_item(const zs_menu_item *it, uint32_t *created, bool st);

static NSMenu *make_menu(NSString *title, const zs_menu_item *items, uint32_t count, uint32_t *created, bool st) {
    NSMenu *m = [[NSMenu alloc] initWithTitle:title];
    m.autoenablesItems = !st;  // command items validate against the table; role items along the responder chain; a static menu is as its spec says
    for (uint32_t i = 0; i < count; i++) [m addItem:make_item(&items[i], created, st)];
    return m;
}

// A static item shows what its flags say; the table-driven one is validated later (validateMenuItem).
static void apply_static(NSMenuItem *item, const zs_menu_item *it) {
    item.enabled = !(it->flags & ZS_MI_DISABLED);
    item.state = (it->flags & ZS_MI_CHECKABLE) && (it->flags & ZS_MI_CHECKED) ? NSControlStateValueOn : NSControlStateValueOff;
}

static NSMenuItem *make_item(const zs_menu_item *it, uint32_t *created, bool st) {
    (*created)++;
    NSMenuItem *item;
    if (it->kind == ZS_MENU_SEPARATOR) {
        item = [NSMenuItem separatorItem];
    } else {
        NSString *label = zs_string(it->label);
        const char *sel = zs_role_selector(it->role);
        SEL action = sel ? NSSelectorFromString(@(sel)) : (it->kind == ZS_MENU_ITEM ? @selector(menuItemClicked:) : NULL);
        item = [[NSMenuItem alloc] initWithTitle:label action:action keyEquivalent:@""];
        if (it->kind == ZS_MENU_ITEM && !sel) item.target = [ZSMenuTarget shared];
        // The six standard Edit roles keep their standard selectors but forward through a stateless target, so a
        // targeted synthesis can choose the origin window's content view. Other roles keep AppKit's nil target.
        if (it->kind == ZS_MENU_ITEM && sel && zs_is_edit_forwarded_role(it->role)) item.target = [ZSEditForwarder shared];
        uint32_t ignored = 0;
        set_key(item, it, &ignored);
        if (it->kind == ZS_MENU_SUBMENU) item.submenu = make_menu(label, it->children, it->child_count, created, st);
    }
    item.tag = it->command_id;
    item.hidden = (it->flags & ZS_MI_HIDDEN) != 0;
    item.representedObject = pack(it);
    if (st && it->kind != ZS_MENU_SEPARATOR) apply_static(item, it);
    else apply_check(item);
    return item;
}

static uint32_t subtree(NSMenuItem *item) {
    uint32_t n = 1;
    for (NSMenuItem *c in item.submenu.itemArray) n += subtree(c);
    return n;
}

static bool compatible(NSMenuItem *existing, const zs_menu_item *it) {
    return kind_of(existing) == it->kind && role_of(existing) == it->role && (existing.hasSubmenu == (it->kind == ZS_MENU_SUBMENU));
}

static void reconcile(NSMenu *m, const zs_menu_item *items, uint32_t count, uint32_t *changes, bool st);

// Updates a compatible item in place. Counts one change per item that differed.
static void update_item(NSMenuItem *item, const zs_menu_item *it, uint32_t *changes, bool st) {
    uint32_t diff = 0;
    if (it->kind != ZS_MENU_SEPARATOR) {
        NSString *label = zs_string(it->label);
        if (![item.title isEqualToString:label]) { item.title = label; diff++; }
        set_key(item, it, &diff);
    }
    if (item.tag != (NSInteger)it->command_id) { item.tag = it->command_id; diff++; }
    if (item.hidden != ((it->flags & ZS_MI_HIDDEN) != 0)) { item.hidden = (it->flags & ZS_MI_HIDDEN) != 0; diff++; }
    NSNumber *p = pack(it);
    if (![item.representedObject isEqual:p]) { item.representedObject = p; diff++; }
    if (st && it->kind != ZS_MENU_SEPARATOR) apply_static(item, it);
    else apply_check(item);
    if (it->kind == ZS_MENU_SUBMENU) {
        if (![item.submenu.title isEqualToString:item.title]) item.submenu.title = item.title;
        item.submenu.autoenablesItems = !st;
        reconcile(item.submenu, it->children, it->child_count, changes, st);
    }
    if (diff) (*changes)++;
}

static void reconcile(NSMenu *m, const zs_menu_item *items, uint32_t count, uint32_t *changes, bool st) {
    for (uint32_t i = 0; i < count; i++) {
        NSMenuItem *existing = (NSInteger)i < m.numberOfItems ? [m itemAtIndex:i] : nil;
        if (existing && compatible(existing, &items[i])) {
            update_item(existing, &items[i], changes, st);
            continue;
        }
        if (existing) {
            *changes += subtree(existing);
            [m removeItemAtIndex:i];
        }
        uint32_t created = 0;
        NSMenuItem *fresh = make_item(&items[i], &created, st);
        *changes += created;
        [m insertItem:fresh atIndex:i];
    }
    while (m.numberOfItems > (NSInteger)count) {
        *changes += subtree([m itemAtIndex:m.numberOfItems - 1]);
        [m removeItemAtIndex:m.numberOfItems - 1];
    }
}

static void register_roles(NSMenu *m) {
    for (NSMenuItem *item in m.itemArray) {
        if (!item.hasSubmenu) continue;
        switch (role_of(item)) {
        case ZS_ROLE_SERVICES: [NSApp setServicesMenu:item.submenu]; break;
        case ZS_ROLE_WINDOW: [NSApp setWindowsMenu:item.submenu]; break;
        case ZS_ROLE_HELP: [NSApp setHelpMenu:item.submenu]; break;
        default: break;
        }
        register_roles(item.submenu);
    }
}

// ------------------------------------------------------------------------------------------ public

static ZSMenu *menu_of(zs_menu *m) { return m ? (__bridge ZSMenu *)m : nil; }

int zs_menu_new(zs_menu **out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out) return ZS_INVALID;
    @autoreleasepool {
        ZSMenu *h = [ZSMenu new];
        h.menu = [[NSMenu alloc] initWithTitle:@""];
        *out = (zs_menu *)CFBridgingRetain(h);
        return ZS_OK;
    }
}

void zs_menu_free(zs_menu *menu) {
    if (!menu || !zs_is_main()) return;
    @autoreleasepool {
        CFRelease((CFTypeRef)menu);
    }
}

int zs_menu_update(zs_menu *menu, const zs_menu_spec *spec, uint32_t *out_changes) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        ZSMenu *h = menu_of(menu);
        if (!h || !spec || !out_changes || (spec->flags & ~(uint32_t)ZS_SPEC_STATIC)) return ZS_INVALID;
        const bool is_static = (spec->flags & ZS_SPEC_STATIC) != 0;
        check_state st = {.st = is_static, .ids = is_static ? [NSMutableIndexSet indexSet] : nil};
        int rc = check_items(spec->items, spec->count, 1, &st);
        if (rc) return rc;
        uint32_t changes = 0;
        h.isStatic = is_static;
        h.menu.autoenablesItems = !is_static;
        reconcile(h.menu, spec->items, spec->count, &changes, is_static);
        if (NSApp && NSApp.mainMenu == h.menu) register_roles(h.menu);
        *out_changes = changes;
        return ZS_OK;
    }
}

int zs_menu_install_bar(zs_menu *menu) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        zl_register_launch_defaults();
        [NSApplication sharedApplication];
        if (!menu) {
            [NSApp setMainMenu:nil];
            return ZS_OK;
        }
        ZSMenu *h = menu_of(menu);
        if (!h) return ZS_INVALID;
        for (NSMenuItem *item in h.menu.itemArray)
            if (!item.hasSubmenu) return ZS_INVALID;
        [NSApp setMainMenu:h.menu];
        register_roles(h.menu);
        return ZS_OK;
    }
}

// ------------------------------------------------------------------------------------------ bar inspection (tests)
// Read-only views of the installed application menu bar for the host tests: the item at a preorder index, its state as AppKit
// validates it, and the activation AppKit performs for it. Nothing here is used by the product path.
static NSMenuItem *bar_item_at(NSMenu *m, uint32_t want, uint32_t *seen) {
    for (NSMenuItem *item in m.itemArray) {
        if (*seen == want) return item;
        (*seen)++;
        if (item.submenu) {
            NSMenuItem *found = bar_item_at(item.submenu, want, seen);
            if (found) return found;
        }
    }
    return nil;
}

static NSMenuItem *bar_item(uint32_t index) {
    if (!NSApp.mainMenu) return nil;
    uint32_t seen = 0;
    return bar_item_at(NSApp.mainMenu, index, &seen);
}

static int item_enabled(NSMenuItem *item) {
    id target = item.target;
    if (!target && item.action) target = [NSApp targetForAction:item.action to:nil from:item];
    if (!target) return 0;
    if ([target respondsToSelector:@selector(validateMenuItem:)]) return [target validateMenuItem:item] ? 1 : 0;
    if ([target respondsToSelector:@selector(validateUserInterfaceItem:)]) return [target validateUserInterfaceItem:item] ? 1 : 0;
    return 1;
}

int zs_menu_test_bar_count(uint32_t *out) {
    if (!zs_is_main() || !out) return ZS_INVALID;
    if (!NSApp.mainMenu) {
        *out = 0;
        return ZS_OK;
    }
    uint32_t n = 0;
    while (bar_item(n)) n++;
    *out = n;
    return ZS_OK;
}

// The installed bar's object identity (the NSMenu* NSApp holds), for tests that prove a failed update did not replace it.
uint64_t zs_menu_test_bar_pointer(void) {
    if (!zs_is_main()) return 0;
    return (uint64_t)(uintptr_t)(__bridge void *)NSApp.mainMenu;
}

int zs_menu_test_bar_item(uint32_t index, uint32_t out[8], char *label, uint32_t cap, uint32_t *label_len, uint16_t key[2], uint32_t *key_len) {
    if (!zs_is_main() || !out || !label_len || !key_len) return ZS_INVALID;
    NSMenuItem *item = bar_item(index);
    if (!item) return ZS_INVALID;
    out[0] = kind_of(item);
    out[1] = role_of(item);
    out[2] = (uint32_t)item.tag;
    out[3] = flags_of(item);
    out[4] = item.submenu ? (uint32_t)item.submenu.numberOfItems : 0;
    out[5] = (uint32_t)item_enabled(item);
    out[6] = item.state == NSControlStateValueOn ? 1 : 0;
    const NSEventModifierFlags mask = item.keyEquivalent.length ? item.keyEquivalentModifierMask : 0;
    out[7] = (mask & NSEventModifierFlagShift ? ZS_MOD_SHIFT : 0) | (mask & NSEventModifierFlagControl ? ZS_MOD_CTRL : 0) |
             (mask & NSEventModifierFlagOption ? ZS_MOD_ALT : 0) | (mask & NSEventModifierFlagCommand ? ZS_MOD_CMD : 0);
    NSData *bytes = [item.title dataUsingEncoding:NSUTF8StringEncoding];
    const NSUInteger n = bytes ? MIN(bytes.length, (NSUInteger)cap) : 0;
    if (n) memcpy(label, bytes.bytes, n);
    *label_len = (uint32_t)n;
    NSString *k = item.keyEquivalent;
    uint32_t kn = 0;
    if (key && k.length > 0 && k.length <= 2) {
        [k getCharacters:key range:NSMakeRange(0, k.length)];
        kn = (uint32_t)k.length;
    }
    *key_len = kn;
    return ZS_OK;
}

int zs_menu_test_bar_activate(uint32_t index) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    NSMenuItem *item = bar_item(index);
    if (!item) return ZS_INVALID;
    NSMenu *owner = item.menu;
    const NSInteger at = owner ? [owner indexOfItem:item] : -1;
    if (at < 0) return ZS_INVALID;
    [owner performActionForItemAtIndex:at];
    return ZS_OK;
}

// Completes a popup once (stop, cancel and the end of tracking race). Delivery is dropped if the services were stopped since.
static void finish_popup(ZSPopup *p, int32_t status, uint32_t id) {
    if (p.finished) return;
    p.finished = YES;
    [popups removeObject:p];
    if (p.done) {
        void (^done)(int32_t, uint32_t) = p.done;
        p.done = nil;
        done(status, id);
        return;
    }
    const zs_completions *sink = zs_sink();
    if (sink && zs_generation() == p.generation) sink->popup(sink->user, p.token, status, id);
}

static NSMutableArray<ZSPopup *> *deferred_popups;  // wait for a finished popup's tracking loop to return; main thread

static void run_popup(ZSPopup *p);

// After a tracking loop returned: starts the next popup that waited for it, in order. Through the run loop, not nested in the caller.
static void run_deferred_popup(void) {
    while (deferred_popups.count) {
        ZSPopup *next = deferred_popups.firstObject;
        [deferred_popups removeObjectAtIndex:0];
        if (next.finished) continue;  // canceled while it waited
        zs_perform_main(^{ run_popup(next); });
        return;
    }
}

// The tracking state around `popUpMenuPositioningItem:` (split out so a test can hold it without AppKit's modal loop).
static void begin_tracking(ZSPopup *p) {
    p.tracking = YES;
    p.chosen = 0;
    tracking_popup = p;
    popup_active = true;
}

// The tracking loop returned (`chosen`: AppKit says an item was chosen): the popup completes, then a popup that waited for it starts.
static void end_tracking(ZSPopup *p, BOOL chosen) {
    popup_active = false;
    tracking_popup = nil;
    p.tracking = NO;
    // AppKit's "chosen" without an item of this popup's own tree (only another menu's item fired) is no answer: the popup was dismissed.
    const uint32_t id = chosen ? p.chosen : 0;
    finish_popup(p, id != 0 ? ZS_OK : ZS_CANCELED, id);  // no-op if stop or cancel completed it already
    run_deferred_popup();
}

static void run_popup(ZSPopup *p) {
    if (p.finished) return;  // canceled while queued
    if (hidden_popups) return;  // tests: stays registered until chosen, canceled or stopped
    if (tracking_popup) {
        if (tracking_popup.finished) {
            // The popup on screen was already answered (chosen, canceled) and its menu is on its way out: cancelTracking ends the
            // loop on a later turn. This one waits for that instead of being refused.
            if (!deferred_popups) deferred_popups = [NSMutableArray array];
            [deferred_popups addObject:p];
            return;
        }
        finish_popup(p, ZS_CANCELED, 0);  // a live menu is tracking: never nest tracking
        return;
    }
    NSView *view = p.view;
    if (view && !view.window) {  // the view's window is gone (closed, or the view was removed): nothing to anchor the menu to
        finish_popup(p, ZS_CANCELED, 0);
        return;
    }
    NSPoint at;
    if (view) {
        if (p.flags & ZS_POPUP_AT_MOUSE) at = [view convertPoint:view.window.mouseLocationOutsideOfEventStream fromView:nil];
        else at = NSMakePoint(p.x, view.isFlipped ? p.y : view.bounds.size.height - p.y);
    } else {
        // Screen points from the top left of the primary display (zw_state's convention); AppKit's origin is the bottom left.
        NSScreen *primary = NSScreen.screens.firstObject;
        if (!primary) {  // no display: nowhere to show the menu
            finish_popup(p, ZS_CANCELED, 0);
            return;
        }
        const CGFloat screen_h = primary.frame.size.height;
        at = (p.flags & ZS_POPUP_AT_MOUSE) ? [NSEvent mouseLocation] : NSMakePoint(p.x, screen_h - p.y);
    }
    // Right to left: the items are laid out from the right and submenus open to the left. A menu popped up in a view takes the
    // view's direction, so it is switched for the time the menu shows (standard AppKit RTL popup handling).
    const NSUserInterfaceLayoutDirection was = view ? view.userInterfaceLayoutDirection : NSUserInterfaceLayoutDirectionLeftToRight;
    if (p.flags & ZS_POPUP_RTL) {
        p.menu.menu.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;
        view.userInterfaceLayoutDirection = NSUserInterfaceLayoutDirectionRightToLeft;
    }
    begin_tracking(p);
    if ([view isKindOfClass:NSStatusBarButton.class]) [(NSStatusBarButton *)view highlight:YES];
    const BOOL chosen = [p.menu.menu popUpMenuPositioningItem:nil atLocation:at inView:view];
    if ([view isKindOfClass:NSStatusBarButton.class]) [(NSStatusBarButton *)view highlight:NO];
    if (view && (p.flags & ZS_POPUP_RTL)) view.userInterfaceLayoutDirection = was;
    end_tracking(p, chosen);
}

int zs_menu_popup(zs_menu *menu, void *view, float x, float y, uint32_t flags, uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSMenu *h = menu_of(menu);
    if (!h || (flags & ~(uint32_t)(ZS_POPUP_AT_MOUSE | ZS_POPUP_RTL)) || !isfinite(x) || !isfinite(y)) return ZS_INVALID;
    const uint64_t gen = zs_generation();
    if (!gen) return ZS_UNAVAILABLE;
    for (ZSPopup *o in popups)
        if (o.token == token) return ZS_INVALID;
    ZSPopup *p = [ZSPopup new];
    p.token = token;
    p.generation = gen;
    p.menu = h;
    p.view = view ? (__bridge NSView *)view : nil;
    p.x = x;
    p.y = y;
    p.flags = flags;
    p.beganNs = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    if (!popups) popups = [NSMutableArray array];
    [popups addObject:p];
    // Common modes of the main run loop: runs also while another menu or a sheet tracks, and does not queue behind (or stall)
    // main-queue work.
    zs_perform_main(^{ run_popup(p); });
    return ZS_OK;
}

int zs_menu_popup_native(NSView *view, float x, float y, NSArray<NSString *> *items, uint32_t owner_index, uint32_t owner_generation,
                         void (^done)(int32_t status, uint32_t item)) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!view || !done || items.count == 0 || items.count > 64 || !isfinite(x) || !isfinite(y)) return ZS_INVALID;
    const uint64_t gen = zs_generation();
    if (!gen) return ZS_UNAVAILABLE;
    // A static menu (a context menu): no command table, enabled items, the choice answers the popup (menuItemClicked: returns before the handler).
    ZSMenu *menu = [ZSMenu new];
    menu.menu = [[NSMenu alloc] initWithTitle:@""];
    menu.menu.autoenablesItems = NO;
    menu.isStatic = YES;
    NSInteger tag = 0;
    for (NSString *title in items) {
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title action:@selector(menuItemClicked:) keyEquivalent:@""];
        item.target = [ZSMenuTarget shared];
        item.tag = ++tag;
        item.enabled = YES;
        [menu.menu addItem:item];
    }
    // Framework popups take tokens with the top bit set: platform request ids (the app's popups) never reach it, so the two never collide.
    static uint64_t native_seq;
    ZSPopup *p = [ZSPopup new];
    p.token = (1ull << 63) | ++native_seq;
    p.generation = gen;
    p.menu = menu;
    p.view = view;
    p.x = x;
    p.y = y;
    p.flags = 0;
    p.beganNs = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    p.ownerIndex = owner_index;
    p.ownerGeneration = owner_generation;
    p.done = done;
    if (!popups) popups = [NSMutableArray array];
    [popups addObject:p];
    zs_perform_main(^{ run_popup(p); });
    return ZS_OK;
}

int zs_popup_cancel(uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    for (ZSPopup *p in [popups copy]) {
        if (p.token != token) continue;
        finish_popup(p, ZS_CANCELED, 0);
        if (p.tracking) [p.menu.menu cancelTracking];
        return ZS_OK;
    }
    return ZS_INVALID;
}

void zs_popups_window_closing(void *window) {
    if (!zs_is_main() || !window) return;
    NSWindow *w = (__bridge NSWindow *)window;
    for (ZSPopup *p in [popups copy]) {
        if (p.view.window != w) continue;
        finish_popup(p, ZS_CANCELED, 0);
        if (p.tracking) [p.menu.menu cancelTracking];
    }
}

void zs_menu_cancel_tracking(void) {
    if (!zs_is_main()) return;
    for (ZSPopup *p in [popups copy]) {
        finish_popup(p, ZS_CANCELED, 0);
        if (p.tracking) [p.menu.menu cancelTracking];
    }
    [NSApp.mainMenu cancelTracking];  // a bar menu being tracked while stop arrives
}

int zs_menu_test_activate(zs_menu *menu, const uint32_t *path, uint32_t depth) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSMenu *h = menu_of(menu);
    if (!h || !path || depth == 0) return ZS_INVALID;
    NSMenu *m = h.menu;
    for (uint32_t i = 0; i + 1 < depth; i++) {
        if (path[i] >= (uint32_t)m.numberOfItems) return ZS_INVALID;
        m = [m itemAtIndex:path[i]].submenu;
        if (!m) return ZS_INVALID;
    }
    if (path[depth - 1] >= (uint32_t)m.numberOfItems) return ZS_INVALID;
    [m performActionForItemAtIndex:path[depth - 1]];
    return ZS_OK;
}

void zs_popup_test_hidden(int on) {
    if (!zs_is_main()) return;
    hidden_popups = on != 0;
}

static ZSPopup *popup_for_token(uint64_t token) {
    for (ZSPopup *p in popups)
        if (p.token == token && !p.finished) return p;
    return nil;
}

uint64_t zs_popup_latest_token(void) {
    if (!zs_is_main()) return 0;
    for (ZSPopup *p in [popups reverseObjectEnumerator])
        if (!p.finished) return p.token;
    return 0;
}

static bool has_enabled_item(NSMenu *m, uint32_t id) {
    for (NSMenuItem *item in m.itemArray) {
        if (item.hasSubmenu) {
            if (has_enabled_item(item.submenu, id)) return true;
        } else if (!item.separatorItem && !item.hidden && item.enabled && (uint32_t)item.tag == id) {
            return true;
        }
    }
    return false;
}

int zs_popup_test_choose(uint64_t token, uint32_t id) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSPopup *p = popup_for_token(token);
    if (!p || id == 0 || !has_enabled_item(p.menu.menu, id)) return ZS_INVALID;
    finish_popup(p, ZS_OK, id);
    if (p.tracking) [p.menu.menu cancelTracking];
    return ZS_OK;
}

// ---- A10: the open popups for the modal registry of panels.m.
static NSArray *describe_items(NSMenu *m) {
    NSMutableArray *out = [NSMutableArray array];
    for (NSMenuItem *item in m.itemArray) {
        if (item.separatorItem) {
            [out addObject:@{@"kind": @"separator"}];
            continue;
        }
        NSMutableDictionary *d = [@{
            @"kind": item.hasSubmenu ? @"submenu" : @"item",
            @"label": item.title ?: @"",
            @"enabled": item.enabled ? @YES : @NO,
            @"hidden": item.hidden ? @YES : @NO,
        } mutableCopy];
        if (item.hasSubmenu) d[@"items"] = describe_items(item.submenu);
        else {
            d[@"id"] = @((uint32_t)item.tag);
            d[@"checked"] = item.state == NSControlStateValueOn ? @YES : @NO;
        }
        [out addObject:d];
    }
    return out;
}

void zs_popups_describe(NSMutableArray<NSDictionary *> *out, uint64_t now) {
    if (!zs_is_main()) return;
    for (ZSPopup *p in popups) {
        if (p.finished) continue;
        NSString *anchor = !p.view ? @"screen" : [p.view isKindOfClass:NSStatusBarButton.class] ? @"status-item" : @"view";
        [out addObject:@{
            @"id": [NSString stringWithFormat:@"%llu", (unsigned long long)p.token],
            @"kind": @"menu",
            @"window": zs_owner_json(p.ownerIndex, p.ownerGeneration),
            @"presentation": @"menu",
            @"anchor": anchor,
            @"pendingMs": @(p.beganNs && now > p.beganNs ? (now - p.beganNs) / 1000000u : 0),
            @"shown": p.tracking ? @YES : @NO,
            @"windowNumber": [NSNull null],
            @"items": describe_items(p.menu.menu),
            @"answers": @[ @"item", @"cancel" ],
        }];
    }
}

BOOL zs_popup_set_owner(uint64_t token, uint32_t index, uint32_t generation) {
    ZSPopup *p = popup_for_token(token);
    if (!p) return NO;
    p.ownerIndex = index;
    p.ownerGeneration = generation;
    return YES;
}

uint32_t zs_popups_open(uint64_t *last_token) {
    uint32_t n = 0;
    for (ZSPopup *p in popups)
        if (!p.finished) {
            n++;
            if (last_token) *last_token = p.token;
        }
    return n;
}

int zs_popup_answer(uint64_t token, uint32_t action, uint32_t value, NSString **why) {
    ZSPopup *p = popup_for_token(token);
    if (!p) return ZS_FORMAT_UNAVAILABLE;
    if (action == ZS_MODAL_CANCEL) {  // Escape or a click outside: no choice
        finish_popup(p, ZS_CANCELED, 0);
        if (p.tracking) [p.menu.menu cancelTracking];
        return ZS_OK;
    }
    if (action != ZS_MODAL_ITEM) {
        *why = @"kind: a menu is answered with item or cancel";
        return ZS_INVALID;
    }
    if (value == 0 || !has_enabled_item(p.menu.menu, value)) {
        *why = [NSString stringWithFormat:@"item: the menu has no enabled, visible item with id %u", value];
        return ZS_INVALID;
    }
    finish_popup(p, ZS_OK, value);
    if (p.tracking) [p.menu.menu cancelTracking];
    return ZS_OK;
}

int zs_popup_test_track(uint64_t token, int phase) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (phase == 1) {
        ZSPopup *p = popup_for_token(token);
        if (!p || p.tracking || tracking_popup) return ZS_INVALID;
        begin_tracking(p);
        return ZS_OK;
    }
    if (phase != 2 && phase != 3) return ZS_INVALID;
    ZSPopup *p = tracking_popup;
    if (!p || p.token != token) return ZS_INVALID;
    end_tracking(p, phase == 2);
    return ZS_OK;
}

int zs_popup_test_tracking(uint64_t token) {
    if (!zs_is_main()) return 0;
    ZSPopup *p = popup_for_token(token);
    return p && p.tracking ? 1 : 0;
}

// P1 status items share the menu builder, validator and popup tracker above.
@interface ZSTray : NSObject
@property(nonatomic, strong) NSStatusItem *item;
@property(nonatomic, strong) ZSMenu *menu;
@property(nonatomic) uint64_t handle, generation, popupToken;
@property(nonatomic) BOOL observing, dark, manualClick;
@property(nonatomic) void *user;
@property(nonatomic) void (*event)(void *, uint64_t, uint32_t, uint32_t);
@end
static ZSTray *tray_of(zs_tray *t) { return t ? (__bridge ZSTray *)t : nil; }
static BOOL tray_dark(ZSTray *t) {
    return [[t.item.button.effectiveAppearance bestMatchFromAppearancesWithNames:
        @[NSAppearanceNameAqua, NSAppearanceNameDarkAqua]] isEqualToString:NSAppearanceNameDarkAqua];
}
@implementation ZSTray
- (instancetype)init {
    self = [super init];
    if (self) atomic_fetch_add_explicit(&g_status_items_live, 1, memory_order_relaxed);
    return self;
}
- (void)dealloc { atomic_fetch_sub_explicit(&g_status_items_live, 1, memory_order_relaxed); }
- (void)emit:(uint32_t)kind {
    if (self.item && self.event && self.generation == zs_generation())
        self.event(self.user, self.handle, kind, self.dark ? 1 : 0);
}
// The click path of the status item: kind 2 = right button, kind 4 = double-left, else left. The button action and the test hook share it.
- (void)click:(uint32_t)kind {
    if (kind == 2 || kind == 4) [self emit:kind];
    else if (!self.manualClick && self.menu.menu.numberOfItems) (void)zs_tray_popup((__bridge zs_tray *)self, self.handle);
    else [self emit:1];
}
- (void)clicked:(id)sender {
    (void)sender;
    NSEvent *ev = NSApp.currentEvent;
    uint32_t kind = 1;
    if (ev.type == NSEventTypeRightMouseUp) kind = 2;
    else if (ev.clickCount >= 2) kind = 4;
    [self click:kind];
}
- (void)observeValueForKeyPath:(NSString *)path ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
    (void)path; (void)object; (void)change; (void)context;
    const BOOL dark = tray_dark(self);
    if (dark != self.dark) { self.dark = dark; [self emit:3]; }
}
@end

int zs_tray_icon(zs_tray *tray, zs_span png, uint32_t templ) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        ZSTray *t = tray_of(tray);
        if (!t.item || templ > 1 || png.len > 1024 * 1024 || !zs_span_valid(png)) return ZS_INVALID;
        NSImage *image = nil;
        if (png.len) {
            static const unsigned char signature[8] = {137,80,78,71,13,10,26,10};
            if (png.len < 24 || memcmp(png.ptr, signature, 8) != 0) return ZS_INVALID;
            const unsigned char *b = (const unsigned char *)png.ptr;
            const uint32_t w = ((uint32_t)b[16]<<24)|((uint32_t)b[17]<<16)|((uint32_t)b[18]<<8)|b[19];
            const uint32_t h = ((uint32_t)b[20]<<24)|((uint32_t)b[21]<<16)|((uint32_t)b[22]<<8)|b[23];
            if (!w || !h || w > 1024 || h > 1024) return ZS_INVALID;
            image = [[NSImage alloc] initWithData:[NSData dataWithBytes:png.ptr length:png.len]];
            if (!image || image.size.height <= 0) return ZS_INVALID;
            image.size = NSMakeSize(image.size.width * 18 / image.size.height, 18);
            image.template = templ != 0;
        }
        t.item.button.image = image;
        return ZS_OK;
    }
}
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
static bool hidden_trays;
// TEST ONLY, main thread. A tray made from now on leaves the menu bar before it is drawn there. Its button and menu work; it has no place.
int zs_tray_test_hide(int on) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    hidden_trays = on != 0;
    return ZS_OK;
}
#endif

int zs_tray_new(zs_span id, zs_span title, zs_span tip, zs_span png, uint32_t templ,
                void (*event)(void *, uint64_t, uint32_t, uint32_t), void *user, uint64_t handle, zs_tray **out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out || !handle || !event || id.len > 256 || title.len > 4096 || tip.len > 4096) return ZS_INVALID;
    *out = NULL;
    if (!zs_generation()) return ZS_UNAVAILABLE;
    @autoreleasepool {
        NSString *name = zs_string(id), *label = zs_string(title), *tooltip = zs_string(tip);
        if (!name || !label || !tooltip) return ZS_INVALID;
        ZSTray *t = [ZSTray new];
        t.item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
        if (!t.item.button) {
            if (t.item) [NSStatusBar.systemStatusBar removeStatusItem:t.item];
            return ZS_UNAVAILABLE;
        }
        zs_tray *borrowed = (__bridge zs_tray *)t;
        const int rc = zs_tray_icon(borrowed, png, templ);
        if (rc != ZS_OK) { [NSStatusBar.systemStatusBar removeStatusItem:t.item]; return rc; }
        if (name.length) t.item.autosaveName = name;
        t.item.button.title = label;
        // A number beside the icon keeps its width while it counts.
        t.item.button.imagePosition = NSImageLeading;
        t.item.button.font = [NSFont monospacedDigitSystemFontOfSize:NSFont.systemFontSize weight:NSFontWeightMedium];
        t.item.button.toolTip = tooltip;
        t.handle = handle; t.generation = zs_generation(); t.event = event; t.user = user;
        t.item.button.target = t;
        t.item.button.action = @selector(clicked:);
        [t.item.button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];
        t.dark = tray_dark(t);
        [t.item.button addObserver:t forKeyPath:@"effectiveAppearance" options:0 context:NULL];
        t.observing = YES;
#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
        if (hidden_trays) [NSStatusBar.systemStatusBar removeStatusItem:t.item];
#endif
        *out = (__bridge_retained zs_tray *)t;
        return ZS_OK;
    }
}
int zs_tray_text(zs_tray *tray, zs_span text, uint32_t tooltip) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        ZSTray *t = tray_of(tray);
        if (!t.item || text.len > 4096 || tooltip > 1) return ZS_INVALID;
        NSString *s = zs_string(text);
        if (!s) return ZS_INVALID;
        if (tooltip) t.item.button.toolTip = s; else t.item.button.title = s;
        return ZS_OK;
    }
}
int zs_tray_menu(zs_tray *tray, const zs_menu_spec *spec) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        ZSTray *t = tray_of(tray);
        if (!t.item || !spec || (spec->flags & ~(uint32_t)ZS_SPEC_STATIC)) return ZS_INVALID;
        const bool is_static = (spec->flags & ZS_SPEC_STATIC) != 0;
        check_state state = {.st = is_static, .ids = is_static ? [NSMutableIndexSet indexSet] : nil};
        const int valid = check_items(spec->items, spec->count, 1, &state);
        if (valid != ZS_OK) return valid;
        if (t.popupToken) (void)zs_popup_cancel(t.popupToken);
        if (!t.menu) {
            zs_menu *m = NULL;
            const int rc = zs_menu_new(&m);
            if (rc != ZS_OK) return rc;
            t.menu = (__bridge_transfer ZSMenu *)m;
        }
        uint32_t changes = 0;
        return zs_menu_update((__bridge zs_menu *)t.menu, spec, &changes);
    }
}
int zs_tray_set_manual_click(zs_tray *tray, int manual) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSTray *t = tray_of(tray);
    if (!t.item) return ZS_INVALID;
    t.manualClick = manual != 0;
    return ZS_OK;
}
int zs_tray_popup(zs_tray *tray, uint64_t token) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        ZSTray *t = tray_of(tray);
        if (!t.item || !t.menu.menu.numberOfItems || !t.item.button.window) return ZS_UNAVAILABLE;
        if (t.popupToken) (void)zs_popup_cancel(t.popupToken);
        NSStatusBarButton *b = t.item.button;
        const int rc = zs_menu_popup((__bridge zs_menu *)t.menu, (__bridge void *)b,
            0, b.bounds.size.height, 0, token);
        if (rc == ZS_OK) t.popupToken = token;
        return rc;
    }
}
int zs_tray_info(zs_tray *tray, float bounds[4], uint32_t *dark) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    @autoreleasepool {
        ZSTray *t = tray_of(tray);
        if (!t.item || !bounds || !dark) return ZS_INVALID;
        memset(bounds, 0, sizeof(float) * 4);
        NSStatusBarButton *b = t.item.button;
        if (b.window && NSScreen.screens.count) {
            const NSRect r = [b.window convertRectToScreen:[b convertRect:b.bounds toView:nil]];
            const CGFloat bar = NSStatusBar.systemStatusBar.thickness;
            BOOL placed = NO;
            for (NSScreen *screen in NSScreen.screens) {
                const NSRect f = screen.frame;
                if (NSIntersectsRect(r, f) && NSMaxY(r) >= NSMaxY(f) - bar - 1) placed = YES;
            }
            if (!placed) { *dark = tray_dark(t) ? 1 : 0; return ZS_OK; }
            bounds[0] = r.origin.x; bounds[1] = NSScreen.screens.firstObject.frame.size.height - NSMaxY(r);
            bounds[2] = r.size.width; bounds[3] = r.size.height;
        }
        *dark = tray_dark(t) ? 1 : 0;
        return ZS_OK;
    }
}
void zs_tray_free(zs_tray *tray) {
    if (!zs_is_main() || !tray) return;
    @autoreleasepool {
        ZSTray *t = (__bridge_transfer ZSTray *)tray;
        t.event = NULL; t.user = NULL;
        if (t.popupToken) (void)zs_popup_cancel(t.popupToken);
        t.item.button.target = nil; t.item.button.action = NULL;
        if (t.observing) [t.item.button removeObserver:t forKeyPath:@"effectiveAppearance"];
        t.observing = NO;
        t.item.menu = nil;
        [NSStatusBar.systemStatusBar removeStatusItem:t.item];
        t.item = nil; t.menu = nil;
    }
}

// TEST ONLY (zrowui_platform_test_residue): the live menu objects and status items of this process, any thread. ZS_OK.
int zs_test_residue(uint32_t *menus, uint32_t *status_items) {
    if (!menus || !status_items) return ZS_INVALID;
    *menus = atomic_load_explicit(&g_menus_live, memory_order_acquire);
    *status_items = atomic_load_explicit(&g_status_items_live, memory_order_acquire);
    return ZS_OK;
}

#if defined(ZR_TEST_HOOKS) || defined(ZR_AUTOMATION_SYNTH)
// TEST ONLY, main thread. Runs the status item's own click path in-process (no CGEvent, no desktop input).
// kind: 1 = left, 2 = right, 4 = double-left.
int zs_tray_test_click(zs_tray *tray, uint32_t kind) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSTray *t = tray_of(tray);
    if (!t.item || (kind != 1 && kind != 2 && kind != 4)) return ZS_INVALID;
    [t click:kind];
    return ZS_OK;
}
// TEST ONLY, main thread. Forces the status item button's own appearance (0 aqua, 1 dark aqua, 2 inherit the menu bar's): the real KVO path of
// `effectiveAppearance` then reports the change. The menu bar itself and the system setting are never touched.
int zs_tray_test_appearance(zs_tray *tray, uint32_t mode) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSTray *t = tray_of(tray);
    if (!t.item || mode > 2) return ZS_INVALID;
    t.item.button.appearance = mode == 2 ? nil : [NSAppearance appearanceNamed:mode == 1 ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    return ZS_OK;
}
// TEST ONLY, main thread. Validates and chooses an enabled item in the tray's attached menu via the real popup completion path
// without blocking in AppKit's modal menu tracking loop.
int zs_tray_test_choose_menu(zs_tray *tray, uint32_t command_id) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    ZSTray *t = tray_of(tray);
    if (!t.item || !t.menu || command_id == 0) return ZS_INVALID;
    if (!has_enabled_item(t.menu.menu, command_id)) return ZS_INVALID;
    if (t.popupToken && popup_for_token(t.popupToken)) {
        return zs_popup_test_choose(t.popupToken, command_id);
    }
    const bool prev_hidden = hidden_popups;
    hidden_popups = true;
    const uint64_t token = t.handle;
    const int rc = zs_menu_popup((__bridge zs_menu *)t.menu, (__bridge void *)t.item.button, 0, 0, 0, token);
    hidden_popups = prev_hidden;
    if (rc != ZS_OK) return rc;
    t.popupToken = token;
    return zs_popup_test_choose(token, command_id);
}
#endif

#ifdef ZR_TEST_HOOKS
#include "ui_snapshot.h"
static void ui_copy(char *dst, size_t cap, uint32_t *len, NSString *s) {
    const char *u = s.UTF8String ?: "";
    size_t n = strlen(u);
    if (n > cap) n = cap;
    memcpy(dst, u, n);
    *len = (uint32_t)n;
}
// TEST ONLY, main thread. The AppKit state of the status item: button title/tooltip, template flag, image presence, the menu's item titles
// and the button's frame in screen points (origin top left of the primary display).
int zs_tray_test_snapshot(zs_tray *tray, zs_ui_snapshot *out) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!out) return ZS_INVALID;
    memset(out, 0, sizeof *out);
    out->kind = ZS_UI_TRAY;
    ZSTray *t = tray_of(tray);
    if (!t.item) return ZS_OK;
    out->present = 1;
    NSStatusBarButton *b = t.item.button;
    ui_copy(out->title, sizeof out->title, &out->title_len, b.title);
    ui_copy(out->tip, sizeof out->tip, &out->tip_len, b.toolTip ?: @"");
    if (b.image) out->flags |= ZS_UI_FLAG_IMAGE | (b.image.template ? ZS_UI_FLAG_TEMPLATE : 0);
    if (b.window && b.window.isVisible) out->flags |= ZS_UI_FLAG_VISIBLE;
    NSMenu *menu = t.menu.menu;
    out->menu_items = (uint32_t)menu.numberOfItems;
    NSMutableString *titles = [NSMutableString string];
    for (NSMenuItem *item in menu.itemArray) {
        if (titles.length) [titles appendString:@"\n"];
        [titles appendString:item.isSeparatorItem ? @"-" : item.title];
    }
    ui_copy(out->menu, sizeof out->menu, &out->menu_len, titles);
    float bounds[4];
    uint32_t dark;
    if (zs_tray_info(tray, bounds, &dark) == ZS_OK) memcpy(out->bounds, bounds, sizeof bounds);
    return ZS_OK;
}
#endif
