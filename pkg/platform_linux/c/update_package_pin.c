/* Pin libzrowui.so until process exit before packaging acquires stateful resources. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <dlfcn.h>
#include <pthread.h>

__attribute__((visibility("hidden"))) int zr_update_package_pin(void);
static pthread_once_t pin_once = PTHREAD_ONCE_INIT;
static void *pinned_image;

static void pin_image(void) {
    Dl_info own = {0}, symbol_image = {0};
    if (!dladdr((const void *)&zr_update_package_pin, &own) || !own.dli_fname || !own.dli_fbase) return;
    void *handle = dlopen(own.dli_fname, RTLD_NOLOAD | RTLD_NOW | RTLD_NODELETE);
    if (!handle) return;
    void *symbol = dlsym(handle, "zrowui_update_package_build");
    if (!symbol || !dladdr(symbol, &symbol_image) || symbol_image.dli_fbase != own.dli_fbase) {
        (void)dlclose(handle);
        return;
    }
    pinned_image = handle;
}

int zr_update_package_pin(void) {
    return pthread_once(&pin_once, pin_image) == 0 && pinned_image != NULL;
}
