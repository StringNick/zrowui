#pragma once
#include <stdint.h>
typedef struct { int32_t pid; int32_t socket_fd; int32_t ack_fd; } zr_install_helper_child;
/* Derive the nested helper from the already-authenticated running app fd. Any pid/fds returned
 * remain caller-owned even when the result is uncertain. Never transfer authority until the
 * hello's kernel peer identity has separately been verified. */
__attribute__((visibility("hidden"))) int32_t zr_install_helper_spawn(int32_t app_fd, zr_install_helper_child *out);
