/* Pin this exact image until process exit before packaging can acquire resources. This preserves its registry
 * quarantine if a Worker dies or unloads its own handle. The caller must not load independent image copies. */
#include <dlfcn.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <pthread.h>
#include <stdint.h>
#include <string.h>

__attribute__((visibility("hidden"))) int zr_update_package_pin(void);
static pthread_once_t pin_once = PTHREAD_ONCE_INIT;
static void *pinned_image;
static void pin_image(void) {
    Dl_info own = {0};
    if (!dladdr((const void *)&zr_update_package_pin, &own) || !own.dli_fname || !own.dli_fbase) return;
    const struct mach_header *mh = (const struct mach_header *)own.dli_fbase;
    if ((mh->magic == MH_MAGIC_64 || mh->magic == MH_MAGIC) && mh->filetype == MH_EXECUTE) {
        // The main Mach-O executable is never unloaded.
        pinned_image = own.dli_fbase;
        return;
    }
    void *handle = dlopen(own.dli_fname, RTLD_NOLOAD | RTLD_NOW | RTLD_NODELETE | RTLD_FIRST);
    if (!handle) return;
    uint32_t matches = 0;
    int found_self = 0;
    const uint32_t count = _dyld_image_count();
    for (uint32_t i = 0; i < count; i++) {
        const char *name = _dyld_get_image_name(i);
        if (name && strcmp(name, own.dli_fname) == 0) {
            matches++;
            if ((const void *)_dyld_get_image_header(i) == own.dli_fbase) found_self = 1;
        }
    }
    if (found_self && matches == 1) {
        pinned_image = handle;
        return;
    }
    Dl_info symbol_image = {0};
    void *symbol = dlsym(handle, "zrowui_abi_hash");
    if (symbol && dladdr(symbol, &symbol_image) && symbol_image.dli_fbase == own.dli_fbase) {
        pinned_image = handle;
        return;
    }
    (void)dlclose(handle);
}
int zr_update_package_pin(void) {
    return pthread_once(&pin_once, pin_image) == 0 && pinned_image != NULL;
}
