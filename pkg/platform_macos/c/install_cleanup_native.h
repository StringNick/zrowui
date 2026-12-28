#pragma once
#include <stdint.h>
/* Internal cleanup engine. Caller must hold the install lock, authenticate current app, validate the
 * journal and persist matching cleanup intent before calling. Never pass caller-supplied names. */
typedef enum { ZR_CLEAN_DONE, ZR_CLEAN_MORE, ZR_CLEAN_INVALID, ZR_CLEAN_UNSAFE, ZR_CLEAN_UNCERTAIN } zr_clean_result;
__attribute__((visibility("hidden"))) zr_clean_result zr_install_cleanup_batch(int parent_fd, const char stage[40], uint64_t parent_dev, uint64_t parent_ino, uint64_t root_dev, uint64_t root_ino, uint32_t max_entries, uint32_t max_ms);
/* ALLOCATING has no persisted root inode: only a fresh, empty, private directory can be removed. */
__attribute__((visibility("hidden"))) zr_clean_result zr_install_cleanup_empty(int parent_fd, const char stage[40], uint64_t parent_dev, uint64_t parent_ino);
#ifdef ZR_CLEANUP_TEST
void zr_install_cleanup_test_cross_device(int enabled);
void zr_install_cleanup_test_crash_after_unlink(void);
#endif
