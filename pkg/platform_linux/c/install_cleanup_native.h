#pragma once
#include <stdint.h>
typedef enum { ZR_CLEAN_DONE, ZR_CLEAN_MORE, ZR_CLEAN_INVALID, ZR_CLEAN_UNSAFE, ZR_CLEAN_UNCERTAIN } zr_clean_result;
__attribute__((visibility("hidden"))) zr_clean_result zr_install_cleanup_batch(int parent_fd, const char stage[40], uint64_t parent_dev, uint64_t parent_ino, uint64_t root_dev, uint64_t root_ino, uint32_t max_entries, uint32_t max_ms);
__attribute__((visibility("hidden"))) zr_clean_result zr_install_cleanup_dir(int parent_fd, const char *dir_name, uint64_t parent_dev, uint64_t parent_ino, uint64_t root_dev, uint64_t root_ino, uint32_t max_entries, uint32_t max_ms);
__attribute__((visibility("hidden"))) zr_clean_result zr_install_cleanup_empty(int parent_fd, const char stage[40], uint64_t parent_dev, uint64_t parent_ino);
