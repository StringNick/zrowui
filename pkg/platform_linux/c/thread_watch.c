#include <dlfcn.h>
// glibc requires a binding mode even for RTLD_NOLOAD. Reuse the portable pthread
// destructor unchanged, but make its lifetime pin effective on Linux too.
#define dlopen(path, flags) dlopen((path), (flags) | RTLD_NOW)
#include "thread_watch_common.c"
