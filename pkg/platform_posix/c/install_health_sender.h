#ifndef ZR_POSIX_INSTALL_HEALTH_SENDER_H
#define ZR_POSIX_INSTALL_HEALTH_SENDER_H
#include <stdint.h>
// Return codes: 0=ok, 1=invalid, 2=io, 3=busy, 4=uncertain (process poisoned).
int32_t zr_posix_health_sender_open(uint64_t owner_token);
int32_t zr_posix_health_sender_confirm(uint64_t owner_token);
int32_t zr_posix_health_sender_close(uint64_t owner_token);
#endif
