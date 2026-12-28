// Private test seam for dock.m (host tests only); never part of the public ABI.
#ifndef ZROWUI_DOCK_INTERNAL_H
#define ZROWUI_DOCK_INTERNAL_H
#include "services_internal.h"

#ifdef ZR_TEST_HOOKS
// Main. on = record instead of touching the Dock tile; app_active = bounce returns token 0 like an active app.
ZS_API void zs_dock_test_fake(BOOL on, BOOL app_active);
ZS_API const char *zs_dock_test_label(void);
ZS_API uint32_t zs_dock_test_bounces(uint32_t *last_kind, uint32_t *cancelled);
#endif
#endif
