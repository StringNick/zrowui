# `zrowui_ffi_shims`

Reusable minimal C/ObjC shim layer for `zrowui` (Blood `0.0.19`).

## Modules

- `event_ring.{h,c}` / `event_ring.blood`: 256 KiB anonymous `mmap(MAP_ANON)` ring bracketed by `PROT_NONE` guard pages (`sysconf(_SC_PAGESIZE)`), non-blocking `AF_UNIX` `socketpair` doorbell (`FD_CLOEXEC`, `SO_NOSIGPIPE` on Darwin / `MSG_NOSIGNAL` on Linux), `shutdown(SHUT_WR)`, `drain_doorbell`, bounds-checked `write_u32`.
- `dl_shim.{h,c}` / `dl_shim.blood`: `dlopen`/`dlsym`/`dlclose` with `RTLD_NODELETE`/`RTLD_NOLOAD`/`RTLD_FIRST`/`RTLD_LAZY`, self-pinning, thread-local `dlerror`, indirect call and extension vtable helpers (avoids Blood `@export` + `@indirect` restriction), and Mach-O `LC_UUID` (thin + fat64) / ELF64 LE `NT_GNU_BUILD_ID` readers.
- `thread_shim.{h,c}` / `thread_shim.blood`: `pthread_create` with custom stack size and `enter`/`entry`/`leave` trampoline, `join`/`detach`, `is_main_thread`, `self_id`, `monotonic_ns`, `os_unfair_lock` (macOS; `pthread_mutex_t` fallback elsewhere), `pthread_mutex_t`, `pthread_cond_t`.
- `incbin_shim.{h,c}` / `incbin_shim.blood`: embeds the 16-byte probe asset (`ZROWUI_INCBIN_01`) directly as a C byte array (no `#embed` or inline assembly), exported through `extern service IncbinShimC` and verified on every compiler by `ffi_shims_tests.blood`.
- `objc_probe.{h,m}` (macOS) / `objc_probe_stub.c` (Linux) / `objc_probe.blood`: real ARC Objective-C probe (`#if !__has_feature(objc_arc) #error`) linking `Foundation`, `AppKit`, `Metal`, `CoreText`, and `QuartzCore`.

## Blood `0.0.19` `c_flags` Allowlist Findings

Error message when rejected:
`'<flag>' is not allowed in 'c_flags': a path stays inside its package, and a flag is a language, macro, warning, optimisation or system-dir flag`

### Accepted
- ObjC ARC: `-fobjc-arc`, `-fno-objc-arc`
- PIC / ABI subset: `-fPIC`, `-fno-common`, `-fno-strict-aliasing`
- Language standard: `-std=c99`, `-std=c11`, `-std=c17`, `-std=c23`, `-std=gnu99`, `-std=gnu11`, `-std=gnu17`, `-std=c++17`, `-std=c++20`
- Macros: `-DFOO`, `-DDEBUG=1`, `-D_GNU_SOURCE`, `-D_POSIX_C_SOURCE=200809L`, `-DNDEBUG`, `-UDEBUG`
- Optimization & debug: `-O0`, `-O1`, `-O2`, `-O3`, `-Os`, `-Oz`, `-g`
- Warnings: `-Wall`, `-Wextra`, `-Werror`, `-Werror=unused-function`, `-Wno-unused-parameter`, `-Wno-deprecated-declarations`, `-Wstrict-prototypes`, `-w`
- Threads: `-pthread`
- Relative include dirs inside package: `-I.`, `-Isub`

### Rejected
- Visibility: `-fvisibility=hidden`, `-fvisibility=default`, `-fvisibility=internal`
  (Note: `blood build --emit cdylib` already hides all non-`@export` symbols in the resulting `.dylib` — verified via `nm -gU`.)
- ObjC/Clang extras: `-fobjc-exceptions`, `-fobjc-weak`, `-fobjc-arc-exceptions`, `-fobjc-link-runtime`, `-fblocks`, `-fmodules`, `-x`, `objective-c`
- Codegen/ABI flags: `-fpic`, `-fPIE`, `-fpie`, `-fno-pie`, `-fno-exceptions`, `-fexceptions`, `-fno-rtti`, `-frtti`, `-fstrict-aliasing`, `-fwrapv`, `-fno-omit-frame-pointer`, `-ffunction-sections`, `-fdata-sections`, `-fno-stack-protector`, `-fstack-protector-strong`, `-ffast-math`, `-fno-fast-math`, `-funsigned-char`, `-fsigned-char`, `-fno-builtin`, `-fshort-enums`, `-fms-extensions`, `-fcolor-diagnostics`, `-pipe`, `-pedantic`
- Debug variants: `-g0`, `-g2`, `-g3`, `-ggdb`, `-gline-tables-only`
- Target / arch / deployment min: `-mmacosx-version-min=15.0`, `-mios-version-min=15.0`, `-target`, `-arch`, `-isysroot`, `-march=native`, `-mcpu=apple-m1`, `-mfpu=neon`, `-msse4.2`, `-mavx2`
- Sanitizers / LTO / linker: `-fsanitize=address`, `-fno-sanitize=all`, `-flto`, `-Wl,--version-script`
- External / multi-arg include flags: `-I/tmp`, `-isystem` (both standalone and paired with relative dir), `-include`

## Blood `0.0.19` FFI Quirks Discovered

1. `provide { std.Unsafe }` is forbidden outside `std` and the compiler (cannot be granted in `package.blood`). Raw pointer reads/writes belong in C shims.
2. `pub extern const` is a syntax error (`expected service after extern`). Export C binary assets and constants through `extern service` functions.
3. `@export` functions can directly declare `needs { pkg.ExternServiceC }` (without `@indirect`) and be wired cleanly into `cdylib` exports; intermediate helper functions declare `needs { ... }` instead of `provide { ... }`.
4. `assert expr is .Some(v)` is rejected (`unsupported_pattern`); use `assert expr.is_some()` + `if expr is .Some(v) { ... }`.
5. `cdylib` builds export only `@export(...)` symbols and the 5 `<rt-prefix>_*` runtime symbols (`thread_enter`, `thread_leave`, `last_trap_code`, `last_trap_msg`, `cdylib_last_trap`). Blood test executables may hide static C shim symbols from `dlsym`, whereas `dlopen` on self inside a `cdylib` resolves `@export` symbols cleanly.
6. Inline assembly (`.incbin` inside `__asm__(...)`) is refused in external fetched packages (`-fno-gnu-inline-asm`). Use `#embed` where `__has_embed` is defined and generated C byte arrays otherwise (Android NDK 26–28 do not define `__has_embed`).
