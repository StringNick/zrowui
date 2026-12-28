#pragma once
#include <stdint.h>
/* Internal process-wide singleton, bound to a live native context identity. The launcher must supply
 * the dedicated inherited challenge read fd 3 and response write fd 4. No nonce crosses into JS.
 * Calls are bounded. Return 0 success, 1 invalid capability, 2 I/O, 3 busy/state, 4 uncertain cleanup.
 * A return of 4 permanently quarantines this process; do not rearm or reuse it. */
__attribute__((visibility("hidden"))) int32_t zr_install_health_sender_open(const void *owner);
__attribute__((visibility("hidden"))) int32_t zr_install_health_sender_confirm(const void *owner);
__attribute__((visibility("hidden"))) int32_t zr_install_health_sender_close(const void *owner);
#ifdef ZR_HEALTH_SENDER_TEST
void zr_install_health_sender_test_fail_trylock(void);
void zr_install_health_sender_test_fail_unlock(void);
#endif
