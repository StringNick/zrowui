// Internal, main-thread-only scope for a programmatic menu key-equivalent dispatch (targeted test synthesis): while a scope is
// active, a menu action reports ZS_SRC_KEY and the originating window id instead of guessing from NSApp.currentEvent (which is nil
// outside -[NSApplication sendEvent:]). Not part of the zrowui C ABI; hidden symbols only.
#ifndef ZROWUI_MENU_SCOPE_H
#define ZROWUI_MENU_SCOPE_H

#include <stdint.h>

#include "services.h"  // ZS_SRC_*, ZS_API

#ifdef __cplusplus
extern "C" {
#endif

#define ZS_SCOPE_API __attribute__((visibility("hidden")))

// Main thread. Pushes one scope (bounded). Returns 1 when it was stored; 0 for a non-main caller or a full stack. The caller pops
// exactly when the push returned 1.
ZS_SCOPE_API int zs_menu_scope_push(uint32_t source, uint64_t origin_window_id);
ZS_SCOPE_API void zs_menu_scope_pop(void);
ZS_SCOPE_API int zs_menu_scope_active(void);
// The innermost scope's source (ZS_SRC_BAR when none) and origin window id (0 when none).
ZS_SCOPE_API uint32_t zs_menu_scope_source(void);
ZS_SCOPE_API uint64_t zs_menu_scope_origin(void);

#ifdef __cplusplus
}
#endif

#endif
