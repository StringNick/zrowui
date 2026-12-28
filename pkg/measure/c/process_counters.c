// Counters of this process and of the machine it runs on. Instructions do not depend on what else the machine runs, as wall time does.
// Every one of them may be missing: 0, or -1 for the heat, means "not known here", never "nothing".
#ifndef __wasm__
#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE
#endif
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

// How hot the device is, in the steps of iOS and macOS: from "serious" on the system slows the processor down.
enum { HEAT_UNKNOWN = -1, HEAT_NOMINAL = 0, HEAT_FAIR = 1, HEAT_SERIOUS = 2, HEAT_CRITICAL = 3 };

#if defined(__APPLE__)
#include <TargetConditionals.h>
#include <objc/message.h>
#include <objc/runtime.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <unistd.h>

// `libproc.h` is not in the SDK of iOS, the function is in its libSystem. A benchmark is not for the App Store.
extern int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer);

static int usage(struct rusage_info_v4 *info) { return proc_pid_rusage(getpid(), RUSAGE_INFO_V4, (rusage_info_t *)info) == 0; }

uint64_t zrowui_measure_instructions(void) {
    struct rusage_info_v4 info;
    return usage(&info) ? info.ri_instructions : 0;
}

uint64_t zrowui_measure_footprint(void) {
    struct rusage_info_v4 info;
    return usage(&info) ? info.ri_phys_footprint : 0;
}

uint64_t zrowui_measure_footprint_peak(void) {
    struct rusage_info_v4 info;
    return usage(&info) ? info.ri_lifetime_max_phys_footprint : 0;
}

int32_t zrowui_measure_heat(void) {
#if TARGET_OS_SIMULATOR
    return HEAT_UNKNOWN;
#else
    Class info = objc_getClass("NSProcessInfo");
    if (!info) return HEAT_UNKNOWN;
    id here = ((id (*)(Class, SEL))objc_msgSend)(info, sel_registerName("processInfo"));
    return (int32_t)((long (*)(id, SEL))objc_msgSend)(here, sel_registerName("thermalState"));
#endif
}

// Since the system began to start this process.
uint64_t zrowui_measure_age(void) {
    struct kinfo_proc info;
    size_t n = sizeof info;
    int name[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid() };
    if (sysctl(name, 4, &info, &n, NULL, 0) != 0 || n == 0) return 0;
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    int64_t ns = ((int64_t)now.tv_sec - info.kp_proc.p_starttime.tv_sec) * 1000000000ll + now.tv_nsec - (int64_t)info.kp_proc.p_starttime.tv_usec * 1000ll;
    return ns > 0 ? (uint64_t)ns : 0;
}

static void known_as(const char *name, char *out, size_t cap) {
    size_t n = cap;
    if (sysctlbyname(name, out, &n, NULL, 0) != 0) out[0] = 0;
}

static void describe(char *system, char *model, size_t cap) {
    char version[64] = "";
    known_as("kern.osproductversion", version, sizeof version);
#if TARGET_OS_SIMULATOR
    const char *shown = getenv("SIMULATOR_MODEL_IDENTIFIER"), *runtime = getenv("SIMULATOR_RUNTIME_VERSION");
    snprintf(system, cap, "ios %s simulator", runtime ? runtime : "");
    snprintf(model, cap, "%s", shown ? shown : "");
#elif TARGET_OS_IPHONE
    snprintf(system, cap, "ios %s", version);
    known_as("hw.machine", model, cap);
#else
    snprintf(system, cap, "macos %s", version);
    known_as("hw.model", model, cap);
#endif
}

#elif defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>

uint64_t zrowui_measure_instructions(void) {
    ULONG64 cycles = 0;
    if (QueryProcessCycleTime(GetCurrentProcess(), &cycles)) {
        return (uint64_t)cycles;
    }
    FILETIME creation, exit_t, kernel_t, user_t;
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit_t, &kernel_t, &user_t)) {
        return 0;
    }
    uint64_t k = ((uint64_t)kernel_t.dwHighDateTime << 32) | (uint64_t)kernel_t.dwLowDateTime;
    uint64_t u = ((uint64_t)user_t.dwHighDateTime << 32) | (uint64_t)user_t.dwLowDateTime;
    return (k + u) * 100ull;
}

uint64_t zrowui_measure_footprint(void) {
    PROCESS_MEMORY_COUNTERS pmc;
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return 0;
    }
    return (uint64_t)pmc.WorkingSetSize;
}

uint64_t zrowui_measure_footprint_peak(void) {
    PROCESS_MEMORY_COUNTERS pmc;
    pmc.cb = sizeof(pmc);
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        return 0;
    }
    return (uint64_t)pmc.PeakWorkingSetSize;
}

int32_t zrowui_measure_heat(void) {
    return HEAT_UNKNOWN;
}

uint64_t zrowui_measure_age(void) {
    FILETIME creation, exit_t, kernel_t, user_t, now;
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit_t, &kernel_t, &user_t)) {
        return 0;
    }
    GetSystemTimeAsFileTime(&now);
    uint64_t c = ((uint64_t)creation.dwHighDateTime << 32) | (uint64_t)creation.dwLowDateTime;
    uint64_t n = ((uint64_t)now.dwHighDateTime << 32) | (uint64_t)now.dwLowDateTime;
    return n > c ? (n - c) * 100ull : 0;
}

static void describe(char *system, char *model, size_t cap) {
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    const char *arch = si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64 ? "arm64"
                     : si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ? "x86_64"
                     : "";
    snprintf(system, cap, "windows");
    snprintf(model, cap, "%s", arch);
}

#elif defined(__linux__)
#include <dlfcn.h>
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <unistd.h>
#if defined(__ANDROID__)
#include <sys/system_properties.h>
#endif

// The kernel counts for this process and the threads it starts from now on. Containers, virtual machines and Android phones mostly refuse.
uint64_t zrowui_measure_instructions(void) {
    static int fd = -2;
    if (fd == -2) {
        struct perf_event_attr a;
        memset(&a, 0, sizeof a);
        a.type = PERF_TYPE_HARDWARE;
        a.size = sizeof a;
        a.config = PERF_COUNT_HW_INSTRUCTIONS;
        a.exclude_kernel = 1;
        a.exclude_hv = 1;
        a.inherit = 1;
        fd = (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, PERF_FLAG_FD_CLOEXEC);
    }
    uint64_t n = 0;
    return fd >= 0 && read(fd, &n, sizeof n) == (ssize_t)sizeof n ? n : 0;
}

// What is in memory now, and the most of it, as `ps` and `top` say it.
static uint64_t status_bytes(const char *key) {
    FILE *f = fopen("/proc/self/status", "re");
    if (!f) return 0;
    char line[256];
    unsigned long long kib = 0;
    size_t n = strlen(key);
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, key, n) == 0) { sscanf(line + n, "%llu", &kib); break; }
    }
    fclose(f);
    return (uint64_t)kib * 1024u;
}

// Since the system began to start this process, to a hundredth of a second.
uint64_t zrowui_measure_age(void) {
    FILE *f = fopen("/proc/self/stat", "re");
    if (!f) return 0;
    char line[1024];
    size_t n = fread(line, 1, sizeof line - 1, f);
    fclose(f);
    line[n] = 0;
    // The name in brackets may have spaces of its own; the start is the 20th word after it.
    char *at = strrchr(line, ')');
    for (int i = 0; at && i < 20; i++) at = strchr(at + 1, ' ');
    long ticks = sysconf(_SC_CLK_TCK);
    struct timespec now;
    if (!at || ticks <= 0 || clock_gettime(CLOCK_BOOTTIME, &now) != 0) return 0;
    double begun = strtod(at, NULL) / (double)ticks, is = (double)now.tv_sec + (double)now.tv_nsec / 1e9;
    return is > begun ? (uint64_t)((is - begun) * 1e9) : 0;
}

uint64_t zrowui_measure_footprint(void) { return status_bytes("VmRSS:"); }
uint64_t zrowui_measure_footprint_peak(void) { return status_bytes("VmHWM:"); }

#if defined(__ANDROID__)
int32_t zrowui_measure_heat(void) {
    // Android 11 and newer; looked up, because an app may run on an older one.
    static void *manager;
    static int (*status)(void *);
    static int asked;
    if (!asked) {
        asked = 1;
        void *lib = dlopen("libandroid.so", RTLD_NOW);
        void *(*acquire)(void) = lib ? (void *(*)(void))dlsym(lib, "AThermal_acquireManager") : NULL;
        status = lib ? (int (*)(void *))dlsym(lib, "AThermal_getCurrentThermalStatus") : NULL;
        if (acquire && status) manager = acquire();
    }
    if (!manager) return HEAT_UNKNOWN;
    // none, light, moderate, severe, critical, emergency, shutdown
    int s = status(manager);
    return s < 0 ? HEAT_UNKNOWN : s <= 1 ? s : s <= 3 ? HEAT_SERIOUS : HEAT_CRITICAL;
}
#else
// One line of a small file, without its end.
static int line_of(const char *path, char *out, size_t cap) {
    out[0] = 0;
    FILE *f = fopen(path, "re");
    if (!f) return 0;
    int got = fgets(out, (int)cap, f) != NULL;
    fclose(f);
    out[strcspn(out, "\r\n")] = 0;
    return got && out[0];
}

int32_t zrowui_measure_heat(void) {
    // Each zone names the temperatures at which the kernel does something: "passive" slows down, "hot" and "critical" are worse.
    int32_t worst = HEAT_UNKNOWN;
    for (int z = 0; z < 32; z++) {
        char path[128], text[64];
        snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/temp", z);
        if (!line_of(path, text, sizeof text)) continue;
        long now = strtol(text, NULL, 10);
        for (int t = 0; t < 16; t++) {
            snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/trip_point_%d_type", z, t);
            if (!line_of(path, text, sizeof text)) break;
            int32_t step = strcmp(text, "passive") == 0 ? HEAT_SERIOUS : strcmp(text, "hot") == 0 || strcmp(text, "critical") == 0 ? HEAT_CRITICAL : HEAT_UNKNOWN;
            if (step == HEAT_UNKNOWN) continue;
            snprintf(path, sizeof path, "/sys/class/thermal/thermal_zone%d/trip_point_%d_temp", z, t);
            if (!line_of(path, text, sizeof text)) continue;
            long at = strtol(text, NULL, 10);
            if (at <= 0) continue;
            int32_t is = now >= at ? step : HEAT_NOMINAL;
            if (is > worst) worst = is;
        }
    }
    return worst;
}
#endif

static void describe(char *system, char *model, size_t cap) {
#if defined(__ANDROID__)
    char version[PROP_VALUE_MAX] = "", maker[PROP_VALUE_MAX] = "", name[PROP_VALUE_MAX] = "", virtual[PROP_VALUE_MAX] = "";
    __system_property_get("ro.build.version.release", version);
    __system_property_get("ro.product.manufacturer", maker);
    __system_property_get("ro.product.model", name);
    __system_property_get("ro.boot.qemu", virtual);
    snprintf(system, cap, "android %s%s", version, virtual[0] == '1' ? " emulator" : "");
    snprintf(model, cap, "%s %s", maker, name);
#else
    struct utsname u;
    char release[65] = "";
    if (uname(&u) == 0) snprintf(release, sizeof release, "%.64s", u.release);
    snprintf(system, cap, "linux %s", release);
    if (!line_of("/sys/class/dmi/id/product_name", model, cap) && !line_of("/proc/device-tree/model", model, cap)) snprintf(model, cap, "%s", u.machine);
#endif
}

#else
uint64_t zrowui_measure_instructions(void) { return 0; }
uint64_t zrowui_measure_footprint(void) { return 0; }
uint64_t zrowui_measure_footprint_peak(void) { return 0; }
uint64_t zrowui_measure_age(void) { return 0; }
int32_t zrowui_measure_heat(void) { return HEAT_UNKNOWN; }
static void describe(char *system, char *model, size_t cap) { (void)cap; system[0] = model[0] = 0; }
#endif

// "ios 26.1", "iPhone17,1": two lines. What was measured on one machine says nothing about another.
uint32_t zrowui_measure_machine(uint8_t *out, size_t cap) {
    char system[160] = "", model[160] = "", both[330];
    describe(system, model, sizeof system);
    int n = snprintf(both, sizeof both, "%s\n%s", system, model);
    if (n < 0 || (size_t)n > cap) return 0;
    memcpy(out, both, (size_t)n);
    return (uint32_t)n;
}

static uint64_t monotonic_ns(void) {
#ifdef _WIN32
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&c);
    uint64_t q = (uint64_t)c.QuadPart, d = (uint64_t)f.QuadPart;
    return (q / d) * 1000000000ull + ((q % d) * 1000000000ull) / d;
#else
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
#endif
}

// The time of a fixed piece of work. A processor that was slowed down, by heat or to save power, takes longer for it; that is seen also where
// no system tells of heat.
uint64_t zrowui_measure_yardstick(void) {
    uint64_t best = UINT64_MAX;
    for (int round = 0; round < 7; round++) {
        uint64_t a = monotonic_ns();
        uint64_t x = 0x9E3779B97F4A7C15u + (uint64_t)round;
        for (uint32_t i = 0; i < 1000000u; i++) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; }
        volatile uint64_t keep = x;
        (void)keep;
        uint64_t ns = monotonic_ns() - a;
        if (ns < best) best = ns;
    }
    return best;
}
#endif
