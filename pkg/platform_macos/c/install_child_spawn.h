#pragma once
#include "install_health.h"
#include <stdint.h>
/* Internal, one-shot helper only. Caller must authenticate the bundle before invoking this
 * function and authenticate the suspended child before SIGCONT and any health response.
 * A spawned child is always returned even on uncertainty and must not be discarded. */
typedef struct { zr_install_child child; int health_fd; } zr_install_spawned;
__attribute__((visibility("hidden"))) int32_t zr_install_spawn_pending(int app_fd, const uint8_t nonce[32], zr_install_spawned *out);
/* Creates the app suspended, with no pending marker or health descriptors. The caller
 * authenticates its live code and sends SIGCONT only after a successful match. */
__attribute__((visibility("hidden"))) int32_t zr_install_spawn_app(int app_fd, zr_install_spawned *out);
