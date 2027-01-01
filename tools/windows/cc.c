// clang and the Windows SDK for `blood build --target windows-x64`, played by `zig cc`: on a Mac or Linux, and on Windows without Visual Studio.
//     cc -O1 tools/windows/cc.c -o wincc && BLOOD_CC=$PWD/wincc blood build app/counter_demo --release --target windows-x64 -o counter.exe
//     zig cc -target x86_64-windows-gnu -O1 tools/windows/cc.c -o cc.exe      for t.cmd on Windows
// `zig` comes from ZIG or the path. ARM64 is not in it.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#include <process.h>
#define zr_exists(p) (_access((p), 0) == 0)
#else
#include <unistd.h>
#define zr_exists(p) (access((p), F_OK) == 0)
#endif

static int is(const char *a, const char *b) { return !strcmp(a, b); }
static int starts(const char *a, const char *b) { return !strncmp(a, b, strlen(b)); }
static int ends(const char *a, const char *b) { size_t n = strlen(a), m = strlen(b); return n >= m && is(a + n - m, b); }

static char *rewrite_win_lib_dir(const char *dir) {
    size_t len = strlen(dir);
    while (len > 0 && (dir[len - 1] == '/' || dir[len - 1] == '\\')) len--;
    const char *suf_p = "/lib/windows-x64";
    const char *suf_w = "\\lib\\windows-x64";
    size_t slen = strlen(suf_p);
    if (len < slen) return NULL;
    if (memcmp(dir + len - slen, suf_p, slen) != 0 && memcmp(dir + len - slen, suf_w, slen) != 0) return NULL;
    char *cand = malloc(len + 5u);
    if (!cand) return NULL;
    memcpy(cand, dir, len);
    memcpy(cand + len, "-gnu", 5u);
    if (!zr_exists(cand)) { free(cand); return NULL; }
    return cand;
}

static char *rewrite_win_hb_lib(const char *path) {
    size_t len = strlen(path);
    const char *suf_p = "/lib/windows-x64/zrowui_harfbuzz.lib";
    const char *suf_w = "\\lib\\windows-x64\\zrowui_harfbuzz.lib";
    const char *rep_p = "/lib/windows-x64-gnu/libzrowui_harfbuzz.a";
    const char *rep_w = "\\lib\\windows-x64-gnu\\libzrowui_harfbuzz.a";
    size_t slen = strlen(suf_p);
    size_t rlen = strlen(rep_p);
    const char *rep = NULL;
    if (len >= slen && memcmp(path + len - slen, suf_p, slen) == 0) rep = rep_p;
    else if (len >= slen && memcmp(path + len - slen, suf_w, slen) == 0) rep = rep_w;
    if (!rep) return NULL;
    size_t prefix = len - slen;
    char *cand = malloc(prefix + rlen + 1u);
    if (!cand) return NULL;
    memcpy(cand, path, prefix);
    memcpy(cand + prefix, rep, rlen + 1u);
    if (!zr_exists(cand)) { free(cand); return NULL; }
    return cand;
}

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
            if (is(x, "zrowui_harfbuzz.lib")) x = "-lzrowui_harfbuzz";
            else if (starts(x, "-L") && x[2]) {
                char *gnu_dir = rewrite_win_lib_dir(x + 2);
                if (gnu_dir) {
                    char *s = malloc(strlen(gnu_dir) + 3u);
                    if (!s) return 1;
                    sprintf(s, "-L%s", gnu_dir);
                    free(gnu_dir);
                    out[at++] = s;
                    continue;
                }
            } else if (is(x, "-L") && i + 1 < n) {
                char *gnu_dir = rewrite_win_lib_dir(a[i + 1]);
                if (gnu_dir) {
                    out[at++] = "-L";
                    out[at++] = gnu_dir;
                    i++;
                    continue;
                }
            } else {
                char *gnu_lib = rewrite_win_hb_lib(x);
                if (gnu_lib) { out[at++] = gnu_lib; continue; }
            }
        }
        if (starts(x, "--target=") || starts(x, "-fms-runtime-lib") || starts(x, "-fuse-ld") || starts(x, "-ffile-compilation-dir") || starts(x, "-fdebug-compilation-dir")
            || is(x, "-mno-incremental-linker-compatible") || is(x, "-faddrsig") || is(x, "-Werror=frame-larger-than")) continue;
        out[at++] = is(x, "-march=x86-64-v3") ? "-mcpu=x86_64_v3" : x;
    }
    if (!compile && !asks) { out[at++] = "-lc++"; out[at++] = "-Wl,--gc-sections"; }
    return run(out);
}
