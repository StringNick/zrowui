// clang and the Windows SDK for `blood build --target windows-x64`, played by `zig cc`: on a Mac or Linux, and on Windows without Visual Studio.
//     cc -O1 tools/windows/cc.c -o wincc && BLOOD_CC=$PWD/wincc blood build app/counter_demo --release --target windows-x64 -o counter.exe
//     zig cc -target x86_64-windows-gnu -O1 tools/windows/cc.c -o cc.exe      for t.cmd on Windows
// `zig` comes from ZIG or the path. ARM64 is not in it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

static int is(const char *a, const char *b) { return !strcmp(a, b); }
static int starts(const char *a, const char *b) { return !strncmp(a, b, strlen(b)); }
static int ends(const char *a, const char *b) { size_t n = strlen(a), m = strlen(b); return n >= m && is(a + n - m, b); }

static int run(char **a) {
#ifdef _WIN32
    static char line[32760];  // as long as Windows takes it
    size_t at = 0;
    for (char **x = a; *x; x++) {
        if (at + 2 * strlen(*x) + 4 >= sizeof line) { fprintf(stderr, "cc: the command is too long\n"); return 97; }
        // Backslashes count double before a quote.
        char *from = line + at;
        if (at) line[at++] = ' ';
        line[at++] = '"';
        for (const char *p = *x;; p++) {
            size_t n = 0;
            while (*p == '\\') { n++; p++; }
            for (size_t k = !*p || *p == '"' ? 2 * n : n; k; k--) line[at++] = '\\';
            if (!*p) break;
            if (*p == '"') line[at++] = '\\';
            line[at++] = *p;
        }
        line[at++] = '"';
        line[at] = 0;
        *x = _strdup(x == a ? from : from + 1);
    }
    char *program = getenv("ZIG");
    intptr_t rc = _spawnvp(_P_WAIT, program ? program : "zig", (const char *const *)a);
    if (rc < 0) fprintf(stderr, "cc: zig is not there\n");
    return rc < 0 ? 98 : (int)rc;
#else
    execvp(a[0], a);
    fprintf(stderr, "cc: %s is not there\n", a[0]);
    return 98;
#endif
}

int main(int n, char **a) {
    const char *zig = getenv("ZIG");
    char **out = calloc((size_t)n + 8u, sizeof *out);
    int at = 0, compile = 0, cpp = 0, asks = n > 1 && is(a[1], "-v");
    if (!out) return 1;
    for (int i = 1; i < n; i++) {
        if (is(a[i], "-c") || is(a[i], "-E")) compile = 1;
        if (ends(a[i], ".cc")) cpp = 1;
        if (is(a[i], "--version") || starts(a[i], "-print-prog-name")) asks = 1;
    }
    out[at++] = (char *)(zig ? zig : "zig");
    out[at++] = cpp ? "c++" : "cc";
    if (!asks) { out[at++] = "-target"; out[at++] = "x86_64-windows-gnu"; }
#ifndef _WIN32
    else { out[0] = "clang"; at = 1; }
#endif
    for (int i = 1; i < n; i++) {
        char *x = a[i];
        if (asks) { out[at++] = x; continue; }
        if (is(x, "-Xlinker") && i + 1 < n && a[i + 1][0] == '/') { i++; continue; }
        if (is(x, "-Xclang") && i + 1 < n) { i += is(a[i + 1], "-header-include-file") ? 3 : 1; continue; }
        if (is(x, "--")) continue;
        if (!compile) {
            if (starts(x, "-Wl,/STACK:")) { char *s = malloc(strlen(x) + 16u); sprintf(s, "-Wl,--stack,%s", x + 11); out[at++] = s; continue; }
            if (starts(x, "-Wl,/") || is(x, "-lmsvcrt") || is(x, "-lucrt") || is(x, "-lvcruntime") || is(x, "-llegacy_stdio_definitions")) continue;
            if (is(x, "-lsynchronization")) x = "-lapi-ms-win-core-synch-l1-2-0";
        }
        if (starts(x, "--target=") || starts(x, "-fms-runtime-lib") || starts(x, "-fuse-ld") || starts(x, "-ffile-compilation-dir") || starts(x, "-fdebug-compilation-dir")
            || is(x, "-mno-incremental-linker-compatible") || is(x, "-faddrsig") || is(x, "-Werror=frame-larger-than")) continue;
        out[at++] = is(x, "-march=x86-64-v3") ? "-mcpu=x86_64_v3" : x;
    }
    if (!compile && !asks) { out[at++] = "-lc++"; out[at++] = "-Wl,--gc-sections"; }
    return run(out);
}
