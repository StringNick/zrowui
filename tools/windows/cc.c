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
static int is_sep(char c) { return c == '/' || c == '\\'; }
static char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c; }

static int ci_eq(const char *a, const char *b) {
    while (*a && *b) {
        if (ascii_lower(*a) != ascii_lower(*b)) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static int ci_path_eq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char ca = a[i], cb = b[i];
        if (is_sep(ca) && is_sep(cb)) continue;
        if (ascii_lower(ca) != ascii_lower(cb)) return 0;
    }
    return 1;
}

static int match_suffix_boundary(const char *s, size_t len, const char *suffix, size_t *out_prefix_len) {
    size_t slen = strlen(suffix);
    if (len < slen) return 0;
    size_t p = len - slen;
    if (p > 0 && !is_sep(s[p - 1])) return 0;
    if (!ci_path_eq(s + p, suffix, slen)) return 0;
    *out_prefix_len = p;
    return 1;
}

static char *build_hb_candidate(const char *prefix, size_t prefix_len, const char *rel, int normalize_prefix_seps) {
    size_t rlen = strlen(rel);
    char *cand = malloc(prefix_len + rlen + 1u);
    if (!cand) return NULL;
    for (size_t i = 0; i < prefix_len; i++) {
        cand[i] = (normalize_prefix_seps && prefix[i] == '\\') ? '/' : prefix[i];
    }
    memcpy(cand + prefix_len, rel, rlen + 1u);
    return cand;
}

static char *find_existing_hb_candidate(const char *prefix, size_t prefix_len, const char *rel, int *oom) {
    char *cand = build_hb_candidate(prefix, prefix_len, rel, 0);
    if (!cand) { *oom = 1; return NULL; }
    if (zr_exists(cand)) return cand;
    free(cand);
#ifndef _WIN32
    if (memchr(prefix, '\\', prefix_len) != NULL) {
        cand = build_hb_candidate(prefix, prefix_len, rel, 1);
        if (!cand) { *oom = 1; return NULL; }
        if (zr_exists(cand)) return cand;
        free(cand);
    }
#endif
    return NULL;
}

static int dir_has_hb_archive(const char *dir, int *oom) {
    size_t len = strlen(dir);
    while (len > 0 && is_sep(dir[len - 1])) len--;
    char *cand = find_existing_hb_candidate(dir, len, "/libzrowui_harfbuzz.a", oom);
    if (!cand && !*oom && len == 0) cand = find_existing_hb_candidate(".", 1, "/libzrowui_harfbuzz.a", oom);
    if (cand) { free(cand); return 1; }
    return 0;
}

static char *resolve_hb_from_dir(const char *dir, int *oom) {
    size_t len = strlen(dir);
    while (len > 0 && is_sep(dir[len - 1])) len--;
    size_t prefix_len = 0;
    if (!match_suffix_boundary(dir, len, "lib/windows-x64", &prefix_len)) return NULL;
    return find_existing_hb_candidate(dir, prefix_len, "lib/windows-x64-gnu/libzrowui_harfbuzz.a", oom);
}

static char *resolve_hb_from_dirs(char *const *lib_dirs, int lib_dir_count, int *oom) {
    for (int i = 0; i < lib_dir_count; i++) {
        char *resolved = resolve_hb_from_dir(lib_dirs[i], oom);
        if (resolved || *oom) return resolved;
        if (dir_has_hb_archive(lib_dirs[i], oom) || *oom) return NULL;
    }
    return NULL;
}

static char *rewrite_win_hb_lib(const char *path, int *oom) {
    size_t len = strlen(path);
    size_t prefix_len = 0;
    if (!match_suffix_boundary(path, len, "lib/windows-x64/zrowui_harfbuzz.lib", &prefix_len)) return NULL;
    return find_existing_hb_candidate(path, prefix_len, "lib/windows-x64-gnu/libzrowui_harfbuzz.a", oom);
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
        if (!*x) { fprintf(stderr, "cc: out of memory\n"); return 1; }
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

static int takes_next_arg(const char *x) {
    return is(x, "-o") || is(x, "-L") || is(x, "-l") || is(x, "-I") || is(x, "-isystem")
        || is(x, "-iquote") || is(x, "-idirafter") || is(x, "-imacros") || is(x, "-isysroot")
        || is(x, "-include") || is(x, "-MF") || is(x, "-MT") || is(x, "-MQ") || is(x, "-x")
        || is(x, "-D") || is(x, "-U") || is(x, "-B") || is(x, "-T") || is(x, "-mllvm")
        || is(x, "-target") || is(x, "-Xlinker");
}

int main(int n, char **a) {
    const char *zig = getenv("ZIG");
    char **out = calloc((size_t)n + 8u, sizeof *out);
    char **lib_dirs = calloc((size_t)n + 1u, sizeof *lib_dirs);
    int at = 0, lib_dir_count = 0, compile = 0, cpp = 0, asks = n > 1 && is(a[1], "-v"), oom = 0;
    if (!out || !lib_dirs) { free(out); free(lib_dirs); fprintf(stderr, "cc: out of memory\n"); return 1; }
    for (int i = 1; i < n; i++) {
        if (is(a[i], "-Xclang") && i + 1 < n) {
            if (is(a[i + 1], "-header-include-file") && i + 3 < n && is(a[i + 2], "-Xclang")) i += 3;
            else i += 1;
            continue;
        }
        if (takes_next_arg(a[i]) && i + 1 < n) {
            if (is(a[i], "-L")) lib_dirs[lib_dir_count++] = a[i + 1];
            i++;
            continue;
        }
        if (is(a[i], "-c") || is(a[i], "-E")) compile = 1;
        if (ends(a[i], ".cc")) cpp = 1;
        if (is(a[i], "--version") || starts(a[i], "-print-prog-name")) asks = 1;
        if (starts(a[i], "-L") && a[i][2]) lib_dirs[lib_dir_count++] = a[i] + 2;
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
        if (is(x, "-Xclang") && i + 1 < n) {
            if (is(a[i + 1], "-header-include-file") && i + 3 < n && is(a[i + 2], "-Xclang")) i += 3;
            else i += 1;
            continue;
        }
        if (takes_next_arg(x) && i + 1 < n) {
            // Forward paired options and their operands verbatim so e.g. -o lib/windows-x64/zrowui_harfbuzz.lib is never rewritten.
            out[at++] = x;
            out[at++] = a[++i];
            continue;
        }
        if (is(x, "--")) continue;
        if (!compile) {
            if (starts(x, "-Wl,/STACK:")) {
                size_t slen = strlen(x + 11);
                char *s = malloc(slen + 13u);
                if (!s) { fprintf(stderr, "cc: out of memory\n"); return 1; }
                memcpy(s, "-Wl,--stack,", 12u);
                memcpy(s + 12u, x + 11, slen + 1u);
                out[at++] = s;
                continue;
            }
            if (starts(x, "-Wl,/") || is(x, "-lmsvcrt") || is(x, "-lucrt") || is(x, "-lvcruntime") || is(x, "-llegacy_stdio_definitions")) continue;
            if (is(x, "-lsynchronization")) x = "-lapi-ms-win-core-synch-l1-2-0";
            if (ci_eq(x, "zrowui_harfbuzz.lib") || is(x, "-lzrowui_harfbuzz")) {
                char *gnu_lib = resolve_hb_from_dirs(lib_dirs, lib_dir_count, &oom);
                if (oom) { fprintf(stderr, "cc: out of memory\n"); return 1; }
                if (gnu_lib) { out[at++] = gnu_lib; continue; }
                x = "-lzrowui_harfbuzz";
            } else {
                char *gnu_lib = rewrite_win_hb_lib(x, &oom);
                if (oom) { fprintf(stderr, "cc: out of memory\n"); return 1; }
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
