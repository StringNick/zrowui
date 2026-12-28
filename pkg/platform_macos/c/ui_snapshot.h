// TEST ONLY (ZR_TEST_HOOKS): the fixed-width AppKit state snapshot that the app test actions publish. Mirrors wire.UiSnapshot in
// core/wire.zig field for field (both sides assert the size); never part of the public ABI.
#ifndef ZROWUI_UI_SNAPSHOT_H
#define ZROWUI_UI_SNAPSHOT_H
#include <stdint.h>

enum {
    ZS_UI_TRAY = 1, ZS_UI_DOCK = 2, ZS_UI_PANEL = 3,
    ZS_UI_FLAG_TEMPLATE = 1, ZS_UI_FLAG_IMAGE = 2, ZS_UI_FLAG_VISIBLE = 4, ZS_UI_FLAG_SHADOW = 8,
    ZS_UI_FLAG_CAN_KEY = 16, ZS_UI_FLAG_NONACTIVATING = 32, ZS_UI_FLAG_PANEL = 64, ZS_UI_FLAG_MONITORS = 128,
    ZS_UI_FLAG_OPAQUE = 256, ZS_UI_FLAG_FADING = 512,
};

typedef struct zs_ui_snapshot {
    uint32_t serial, kind, present, flags, menu_items;
    int32_t level;
    uint32_t title_len, tip_len, badge_len, menu_len;
    float bounds[4];
    float aux[4];
    char title[64];
    char tip[64];
    char badge[32];
    char menu[128];
} zs_ui_snapshot;
_Static_assert(sizeof(zs_ui_snapshot) == 360, "wire.UiSnapshot mirror");

#endif
