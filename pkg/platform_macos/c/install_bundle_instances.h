#pragma once
#include <stdint.h>
#include <sys/types.h>

/* Internal helper primitive: is any process other than `ignore` executing from inside the application bundle that `bundle_fd` names?
 * The install helper asks this before it swaps the bundle, so an instance that the user reopened while the helper re-verified keeps its files. */
typedef enum {
    ZR_INSTANCES_NONE = 0,
    ZR_INSTANCES_RUNNING = 1,
    ZR_INSTANCES_FAILED = 2
} zr_instances_result;
/* `bundle_fd` is a directory descriptor of the bundle. A process counts when the path of its executable is below the bundle's path; processes
 * whose path cannot be read (other users, exited) are not instances of a bundle this user can swap. Failure to enumerate fails closed (FAILED). */
__attribute__((visibility("hidden"))) zr_instances_result zr_install_bundle_instances(int bundle_fd, pid_t ignore, uint32_t *count);
