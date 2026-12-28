#include "update_signature.h"
#include "install_app_parent.h"
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#include <errno.h>
#include <fcntl.h>
#include <mach/message.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static const SecCSFlags validation_flags = kSecCSCheckAllArchitectures |
    kSecCSCheckNestedCode | kSecCSStrictValidate | kSecCSSingleThreaded |
    kSecCSNoNetworkAccess;
static const CFStringRef developer_requirement = CFSTR(
    "anchor apple generic and certificate 1[field.1.2.840.113635.100.6.2.6] exists "
    "and certificate leaf[field.1.2.840.113635.100.6.1.13] exists");

typedef struct { char team[11]; char bundle[129]; uint64_t build; } identity;
static const CFStringRef notarized_clause = CFSTR(" and notarized");

static bool path_valid(const char *s, bool app) {
    if (!s) return false;
    size_t n = strnlen(s, 4096);
    if (n < 2 || n == 4096 || s[0] != '/' || (app && (n < 6 || strcmp(s + n - 4, ".app")))) return false;
    size_t start = 1;
    for (size_t i = 1; i <= n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (i < n && (c < 32 || c == 127)) return false;
        if (c == '/' || i == n) {
            size_t len = i - start;
            if (!len || (len == 1 && s[start] == '.') ||
                (len == 2 && s[start] == '.' && s[start + 1] == '.')) return false;
            start = i + 1;
        }
    }
    return true;
}

static bool copy_ascii(CFTypeRef value, char *dst, size_t cap) {
    if (!value || CFGetTypeID(value) != CFStringGetTypeID()) return false;
    CFStringRef str = (CFStringRef)value;
    CFIndex len = CFStringGetLength(str);
    if (len <= 0 || (size_t)len >= cap) return false;
    for (CFIndex i = 0; i < len; ++i) {
        UniChar ch = CFStringGetCharacterAtIndex(str, i);
        if (ch < 33 || ch > 126) return false;
        dst[i] = (char)ch;
    }
    dst[len] = '\0';
    return true;
}
static bool team_valid(const char *s) {
    if (strlen(s) != 10) return false;
    for (size_t i = 0; i < 10; ++i)
        if (!((s[i] >= 'A' && s[i] <= 'Z') || (s[i] >= '0' && s[i] <= '9'))) return false;
    return true;
}
static bool alnum_lower(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }
static bool bundle_valid(const char *s) {
    size_t n = strlen(s), start = 0, dots = 0;
    if (n > 128 || !n) return false;
    for (size_t i = 0; i <= n; ++i) {
        if (s[i] == '.' || !s[i]) {
            if (i == start || !alnum_lower(s[start]) || !alnum_lower(s[i - 1])) return false;
            if (s[i]) ++dots;
            start = i + 1;
        } else if (!alnum_lower(s[i]) && s[i] != '-') return false;
    }
    size_t first = strcspn(s, ".");
    if ((first == 3 && (!strncmp(s,"con",3) || !strncmp(s,"prn",3) ||
                        !strncmp(s,"aux",3) || !strncmp(s,"nul",3))) ||
        (first == 4 && (!strncmp(s,"com",3) || !strncmp(s,"lpt",3)) && s[3] >= '1' && s[3] <= '9')) return false;
    return dots > 0;
}

/* CFBundleVersion of the signed Info.plist: a canonical decimal (no sign, no leading zero, at most 2^64-1).
 * Anything else reads as build 0, which no update rule accepts as a staged build. */
static uint64_t signed_build(CFTypeRef value) {
    char text[21];
    if (!copy_ascii(value, text, sizeof(text))) return 0;
    size_t n = strlen(text);
    if (!n || (n > 1 && text[0] == '0')) return 0;
    uint64_t build = 0;
    for (size_t i = 0; i < n; ++i) {
        if (text[i] < '0' || text[i] > '9') return 0;
        uint64_t digit = (uint64_t)(text[i] - '0');
        if (build > (UINT64_MAX - digit) / 10) return 0;
        build = build * 10 + digit;
    }
    return build;
}

static OSStatus code_create(const char *path, SecStaticCodeRef *code) {
    CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
                              (const UInt8 *)path, (CFIndex)strlen(path), true);
    if (!url) return errSecAllocate;
    OSStatus status = SecStaticCodeCreateWithPath(url, kSecCSDefaultFlags, code);
    CFRelease(url);
    return status;
}
static OSStatus validate(SecStaticCodeRef code, SecRequirementRef req, int64_t *error_code) {
    CFErrorRef error = NULL;
    OSStatus status = SecStaticCodeCheckValidityWithErrors(code, validation_flags, req, &error);
    if (error) { *error_code = (int64_t)CFErrorGetCode(error); CFRelease(error); }
    return status;
}
static OSStatus read_identity(SecStaticCodeRef code, identity *out) {
    CFDictionaryRef dict = NULL;
    OSStatus status = SecCodeCopySigningInformation(code, kSecCSSigningInformation, &dict);
    if (status != errSecSuccess) return status;
    if (!dict || CFGetTypeID(dict) != CFDictionaryGetTypeID()) { if (dict) CFRelease(dict); return errSecInternalComponent; }
    CFTypeRef plist = CFDictionaryGetValue(dict, kSecCodeInfoPList);
    CFTypeRef bundle = CFDictionaryGetValue(dict, kSecCodeInfoIdentifier);
    CFTypeRef team = CFDictionaryGetValue(dict, kSecCodeInfoTeamIdentifier);
    char signed_plist_bundle[129];
    bool ok = plist && CFGetTypeID(plist) == CFDictionaryGetTypeID() &&
        copy_ascii(team, out->team, sizeof(out->team)) && team_valid(out->team) &&
        copy_ascii(bundle, out->bundle, sizeof(out->bundle)) && bundle_valid(out->bundle) &&
        copy_ascii(CFDictionaryGetValue((CFDictionaryRef)plist, CFSTR("CFBundleIdentifier")),
                   signed_plist_bundle, sizeof(signed_plist_bundle)) &&
        !strcmp(signed_plist_bundle, out->bundle);
    if (ok) out->build = signed_build(CFDictionaryGetValue((CFDictionaryRef)plist, CFSTR("CFBundleVersion")));
    CFRelease(dict);
    return ok ? errSecSuccess : errSecCSReqFailed;
}
#ifdef ZR_SIGNATURE_TEST
static bool test_fail_next_close;
void zr_signature_test_fail_next_close(void) { test_fail_next_close = true; }
#endif
static void record_close(zr_sig_report *r, int fd) {
    if (fd < 0) return;
    int closed = close(fd);
#ifdef ZR_SIGNATURE_TEST
    if (test_fail_next_close) { test_fail_next_close = false; closed = -1; errno = EIO; }
#endif
    if (closed != 0) { ++r->cleanup_count; if (!r->cleanup_errno) r->cleanup_errno = errno; }
}
static bool same_inode(const struct stat *a, const struct stat *b) {
    return a->st_dev == b->st_dev && a->st_ino == b->st_ino && S_ISDIR(b->st_mode);
}
static int open_dir(const char *path) {
    return open(path, O_RDONLY | O_DIRECTORY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
}

/* Dynamic validation compares against the process's in-memory signature. */
static OSStatus running_binding(SecCodeRef self, SecStaticCodeRef installed) {
    CFDictionaryRef info = NULL;
    SecRequirementRef req = NULL;
    OSStatus status = SecCodeCopySigningInformation(installed, kSecCSDefaultFlags, &info);
    if (status != errSecSuccess) return status;
    CFTypeRef value = info ? CFDictionaryGetValue(info, kSecCodeInfoUnique) : NULL;
    if (!value || CFGetTypeID(value) != CFDataGetTypeID() || CFDataGetLength(value) != 20) {
        status = errSecCSReqFailed;
        goto done;
    }
    const UInt8 *hash = CFDataGetBytePtr(value);
    char expression[51];
    static const char hex[] = "0123456789abcdef";
    memcpy(expression, "cdhash H\"", 9);
    for (size_t i = 0; i < 20; ++i) {
        expression[9 + 2 * i] = hex[hash[i] >> 4];
        expression[10 + 2 * i] = hex[hash[i] & 15];
    }
    expression[49] = '"'; expression[50] = '\0';
    CFStringRef text = CFStringCreateWithCString(kCFAllocatorDefault, expression, kCFStringEncodingASCII);
    if (!text) { status = errSecAllocate; goto done; }
    status = SecRequirementCreateWithString(text, kSecCSDefaultFlags, &req);
    CFRelease(text);
    if (status == errSecSuccess && req) status = SecCodeCheckValidity(self, kSecCSDefaultFlags, req);
    else if (status == errSecSuccess) status = errSecInternalComponent;
done:
    if (req) CFRelease(req);
    if (info) CFRelease(info);
    return status;
}

/* The update rule, applied once both trees validated against the bound Developer ID requirement and their
 * identities were read. `notarized` is the staged tree's status against that requirement plus `notarized`.
 * expected_build 0 asks for identity only (post-swap layout, recovery); any other value is the release build
 * the stage must carry: notarized, the descriptor's build, newer than the installed signed build. */
static zr_sig_status update_rule(const identity *installed, const identity *staged, OSStatus notarized,
                                 uint64_t expected_build, zr_sig_step *step) {
    *step = ZR_STEP_IDENTITY;
    if (strcmp(installed->team, staged->team) || strcmp(installed->bundle, staged->bundle)) return ZR_SIG_STAGED_INVALID;
    if (!expected_build) { *step = ZR_STEP_NONE; return ZR_SIG_OK; }
    *step = ZR_STEP_STAGED_NOTARIZED;
    if (notarized != errSecSuccess) return ZR_SIG_NOT_NOTARIZED;
    *step = ZR_STEP_BUILD;
    if (staged->build != expected_build || staged->build <= installed->build) return ZR_SIG_ROLLBACK;
    *step = ZR_STEP_NONE;
    return ZR_SIG_OK;
}

static zr_sig_status verify_pair(const char *installed, const char *staged, SecCodeRef self, uint64_t expected_build, zr_sig_report *r) {
    if (!r) return ZR_SIG_INPUT;
    memset(r, 0, sizeof(*r));
    zr_sig_status result = ZR_SIG_INPUT;
    zr_sig_step step = ZR_STEP_INPUT;
    int a = -1, b = -1, check = -1;
    struct stat as, bs, cs;
    SecStaticCodeRef ac = NULL, bc = NULL;
    SecRequirementRef generic = NULL, bound = NULL, notarized = NULL;
    CFStringRef text = NULL, notarized_text = NULL;
    identity ai = {{0},{0},0}, bi = {{0},{0},0};
    OSStatus os = errSecSuccess;
    if (!path_valid(installed, true) || !path_valid(staged, false)) goto done;
    result = ZR_SIG_IO; step = ZR_STEP_OPEN_INSTALLED;
    a = open_dir(installed);
    if (a < 0 || fstat(a, &as) || !S_ISDIR(as.st_mode)) { r->system_errno = errno; goto done; }
    step = ZR_STEP_OPEN_STAGED;
    b = open_dir(staged);
    if (b < 0 || fstat(b, &bs) || !S_ISDIR(bs.st_mode)) { r->system_errno = errno; goto done; }
    result = ZR_SIG_SYSTEM; step = ZR_STEP_REQUIREMENT;
    os = SecRequirementCreateWithString(developer_requirement, kSecCSDefaultFlags, &generic);
    if (os != errSecSuccess || !generic) goto done;
    result = ZR_SIG_INSTALLED_INVALID; step = ZR_STEP_INSTALLED_CREATE;
    os = code_create(installed, &ac);
    if (os != errSecSuccess || !ac) goto done;
    step = ZR_STEP_INSTALLED_VALIDATE;
    os = validate(ac, generic, &r->cf_error_code);
    if (os != errSecSuccess) goto done;
    step = ZR_STEP_INSTALLED_INFO;
    os = read_identity(ac, &ai);
    if (os != errSecSuccess) goto done;
    result = ZR_SIG_SYSTEM; step = ZR_STEP_REQUIREMENT;
    /* Identity fields have already been reduced to a restricted ASCII grammar. */
    text = CFStringCreateWithFormat(kCFAllocatorDefault, NULL,
        CFSTR("%@ and certificate leaf[subject.OU] = \"%s\" and identifier \"%s\""),
        developer_requirement, ai.team, ai.bundle);
    if (!text) { os = errSecAllocate; goto done; }
    os = SecRequirementCreateWithString(text, kSecCSDefaultFlags, &bound);
    if (os != errSecSuccess || !bound) goto done;
    result = ZR_SIG_INSTALLED_INVALID; step = ZR_STEP_INSTALLED_BOUND;
    os = validate(ac, bound, &r->cf_error_code);
    if (os != errSecSuccess) goto done;
    if (self) {
        step = ZR_STEP_RUNNING_BINDING;
        os = running_binding(self, ac);
        if (os != errSecSuccess) goto done;
    }
    result = ZR_SIG_STAGED_INVALID; step = ZR_STEP_STAGED_CREATE;
    os = code_create(staged, &bc);
    if (os != errSecSuccess || !bc) goto done;
    step = ZR_STEP_STAGED_VALIDATE;
    os = validate(bc, bound, &r->cf_error_code);
    if (os != errSecSuccess) goto done;
    step = ZR_STEP_STAGED_INFO;
    os = read_identity(bc, &bi);
    if (os != errSecSuccess) goto done;
    r->installed_build = ai.build; r->staged_build = bi.build; r->expected_build = expected_build;
    OSStatus notarized_status = errSecCSReqFailed;
    if (expected_build && !strcmp(ai.team, bi.team) && !strcmp(ai.bundle, bi.bundle)) {
        result = ZR_SIG_SYSTEM; step = ZR_STEP_REQUIREMENT;
        notarized_text = CFStringCreateWithFormat(kCFAllocatorDefault, NULL, CFSTR("%@%@"), text, notarized_clause);
        if (!notarized_text) { os = errSecAllocate; goto done; }
        os = SecRequirementCreateWithString(notarized_text, kSecCSDefaultFlags, &notarized);
        if (os != errSecSuccess || !notarized) goto done;
        /* Offline: a stapled ticket answers (and registers it locally); an unstapled, never-seen build fails. */
        notarized_status = validate(bc, notarized, &r->cf_error_code);
    }
    result = update_rule(&ai, &bi, notarized_status, expected_build, &step);
    if (result != ZR_SIG_OK) { os = step == ZR_STEP_STAGED_NOTARIZED ? notarized_status : errSecCSReqFailed; goto done; }
    result = ZR_SIG_CHANGED; step = ZR_STEP_RECHECK_INSTALLED;
    check = open_dir(installed);
    if (check < 0 || fstat(check, &cs) || !same_inode(&as, &cs)) { r->system_errno = errno; goto done; }
    record_close(r, check); check = -1;
    step = ZR_STEP_RECHECK_STAGED;
    check = open_dir(staged);
    if (check < 0 || fstat(check, &cs) || !same_inode(&bs, &cs)) { r->system_errno = errno; goto done; }
    record_close(r, check); check = -1;
    result = ZR_SIG_OK; step = ZR_STEP_NONE;
 done:
    if (bc) CFRelease(bc);
    if (ac) CFRelease(ac);
    if (bound) CFRelease(bound);
    if (notarized) CFRelease(notarized);
    if (notarized_text) CFRelease(notarized_text);
    if (text) CFRelease(text);
    if (generic) CFRelease(generic);
    record_close(r, check); record_close(r, b); record_close(r, a);
    r->step = step; r->os_status = (int32_t)os;
    if (result == ZR_SIG_OK && r->cleanup_count) result = ZR_SIG_CLEANUP_UNCERTAIN;
    if (result == ZR_SIG_OK) { memcpy(r->team, ai.team, sizeof(ai.team)); memcpy(r->bundle, ai.bundle, sizeof(ai.bundle)); }
    r->status = result;
    return result;
}

/* F_GETPATH alone is not an identity proof: reopen with no symlink traversal
 * and compare to the descriptor retained by the stage owner. */
static bool stage_path(int fd, char path[MAXPATHLEN], struct stat *held, zr_sig_report *report) {
    struct stat found;
    if (fd < 0) { errno = EBADF; return false; }
    if (fstat(fd, held)) return false;
    if (!S_ISDIR(held->st_mode)) { errno = ENOTDIR; return false; }
    if (fcntl(fd, F_GETPATH, path)) return false;
    if (!path_valid(path, false)) { errno = EINVAL; return false; }
    int check = open_dir(path);
    if (check < 0) return false;
    bool stat_ok = !fstat(check, &found);
    int saved = stat_ok ? 0 : errno;
    bool match = stat_ok && same_inode(held, &found);
    unsigned cleanup_before = report->cleanup_count;
    record_close(report, check);
    if (report->cleanup_count != cleanup_before) return false;
    if (!match) errno = stat_ok ? ESTALE : saved;
    return match;
}

int32_t zr_signature_running_bundle(int32_t held_fd, char team[11], char bundle[129]) {
    uint64_t build = 0;
    return zr_signature_running_identity(held_fd, team, bundle, &build);
}
int32_t zr_signature_running_identity(int32_t held_fd, char team[11], char bundle[129], uint64_t *build) {
    if (!team || !bundle || !build || held_fd < -1) return -1;
    SecCodeRef self = NULL;
    SecStaticCodeRef code = NULL;
    SecRequirementRef requirement = NULL, bound = NULL;
    CFStringRef expression = NULL;
    CFURLRef url = NULL;
    zr_sig_report report = {0};
    identity id = {{0}, {0}, 0};
    struct stat held, checked;
    char path[MAXPATHLEN], before[MAXPATHLEN], after[MAXPATHLEN];
    int fd = -1, result = -1;
    OSStatus os = SecCodeCopySelf(kSecCSDefaultFlags, &self);
    if (os != errSecSuccess || !self) goto done;
    os = SecCodeCopyPath(self, kSecCSDefaultFlags, &url);
    if (os != errSecSuccess || !url || !CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof(path)) || !path_valid(path, true)) goto done;
    fd = open_dir(path);
    if (fd < 0 || !stage_path(fd, before, &held, &report) || strcmp(before, path)) goto done;
    if (held_fd >= 0 && (!stage_path(held_fd, after, &checked, &report) || strcmp(after, path) || !same_inode(&held, &checked))) goto done;
    os = SecRequirementCreateWithString(developer_requirement, kSecCSDefaultFlags, &requirement);
    if (os != errSecSuccess || !requirement) goto done;
    os = code_create(path, &code);
    if (os != errSecSuccess || !code || validate(code, requirement, &report.cf_error_code) != errSecSuccess ||
        read_identity(code, &id) != errSecSuccess) goto done;
    expression = CFStringCreateWithFormat(kCFAllocatorDefault, NULL,
        CFSTR("%@ and certificate leaf[subject.OU] = \"%s\" and identifier \"%s\""),
        developer_requirement, id.team, id.bundle);
    if (!expression || SecRequirementCreateWithString(expression, kSecCSDefaultFlags, &bound) != errSecSuccess || !bound ||
        validate(code, bound, &report.cf_error_code) != errSecSuccess || running_binding(self, code) != errSecSuccess) goto done;
    if (!stage_path(fd, after, &checked, &report) || strcmp(before, after) || !same_inode(&held, &checked)) goto done;
    if (held_fd >= 0 && (!stage_path(held_fd, after, &checked, &report) || strcmp(before, after) || !same_inode(&held, &checked))) goto done;
    memcpy(team, id.team, sizeof(id.team));
    memcpy(bundle, id.bundle, sizeof(id.bundle));
    *build = id.build;
    if (held_fd < 0) { result = fd; fd = -1; }
    else result = 0;
done:
    record_close(&report, fd);
    if (report.cleanup_count) {
        if (result > 0 && held_fd < 0) record_close(&report, result);
        result = -1;
    }
    if (code) CFRelease(code);
    if (bound) CFRelease(bound);
    if (expression) CFRelease(expression);
    if (requirement) CFRelease(requirement);
    if (url) CFRelease(url);
    if (self) CFRelease(self);
    return result;
}

zr_sig_status zr_signature_verify_running_stage(int32_t stage_fd, uint64_t expected_build, zr_sig_report *r) {
    if (!r) return ZR_SIG_INPUT;
    memset(r, 0, sizeof(*r));
    r->status = ZR_SIG_SYSTEM; r->step = ZR_STEP_RUNNING_PATH;
    SecCodeRef self = NULL;
    CFURLRef url = NULL;
    char path[4096], staged[MAXPATHLEN], after[MAXPATHLEN];
    struct stat held, checked;
    if (!stage_path(stage_fd, staged, &held, r)) { r->status = ZR_SIG_IO; r->step = ZR_STEP_OPEN_STAGED; r->system_errno = errno; return r->status; }
    OSStatus os = SecCodeCopySelf(kSecCSDefaultFlags, &self);
    if (os == errSecSuccess && self) os = SecCodeCopyPath(self, kSecCSDefaultFlags, &url);
    if (os == errSecSuccess && url && CFURLGetFileSystemRepresentation(url, true, (UInt8 *)path, sizeof(path)) && path_valid(path, true)) {
        zr_sig_status result = verify_pair(path, staged, self, expected_build, r);
        if (!stage_path(stage_fd, after, &checked, r) || strcmp(staged, after) || !same_inode(&held, &checked)) {
            if (result == ZR_SIG_OK) {
                r->status = result = r->cleanup_count ? ZR_SIG_CLEANUP_UNCERTAIN : ZR_SIG_CHANGED;
                r->step = ZR_STEP_RECHECK_STAGED;
                memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle));
            }
            r->system_errno = errno;
        }
        CFRelease(url); CFRelease(self);
        return result;
    }
    if (os == errSecSuccess) os = errSecCSReqFailed;
    r->os_status = (int32_t)os;
    if (url) CFRelease(url);
    if (self) CFRelease(self);
    return r->status;
}

int32_t zr_signature_stage_status(int32_t stage_fd, uint64_t expected_build) {
    zr_sig_report report;
    zr_sig_status status = zr_signature_verify_running_stage(stage_fd, expected_build, &report);
    return report.cleanup_count ? -1 : (int32_t)status;
}

/* This check runs in the still-running application. The connected peer token is supplied by the kernel;
 * the only executable accepted is the signed nested helper inside the pinned running bundle. */
zr_sig_status zr_signature_verify_helper_peer(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, zr_sig_report *r) {
    if (!r) return ZR_SIG_INPUT;
    zr_sig_status result = zr_signature_verify_running_stage(stage_fd, expected_build, r);
    if (result != ZR_SIG_OK) return result;
    SecCodeRef self = NULL, peer = NULL;
    SecStaticCodeRef helper = NULL;
    SecRequirementRef generic = NULL;
    CFURLRef self_url = NULL, peer_url = NULL, helper_url = NULL;
    CFDataRef token_data = NULL;
    CFDictionaryRef attrs = NULL, info = NULL;
    audit_token_t token, token_after;
    socklen_t token_size = sizeof(token), after_size = sizeof(token_after), peer_size, type_size = sizeof(int);
    int socket_type = 0;
    struct sockaddr_storage peer_address;
    uid_t peer_uid = (uid_t)-1;
    gid_t peer_gid = (gid_t)-1;
    struct stat app_stat, app_after, helper_stat, peer_stat, helper_after;
    char app_path[MAXPATHLEN], app_path_after[MAXPATHLEN], self_path[MAXPATHLEN];
    char helper_path[MAXPATHLEN], peer_path[MAXPATHLEN], team[11];
    int helper_fd = -1, peer_fd = -1, check_fd = -1;
    OSStatus os = errSecSuccess;
    result = ZR_SIG_INPUT;
    r->step = ZR_STEP_INPUT;
    peer_size = sizeof(peer_address);
    if (socket_fd < 0 || getpeername(socket_fd, (struct sockaddr *)&peer_address, &peer_size) != 0 ||
        peer_address.ss_family != AF_UNIX || getsockopt(socket_fd, SOL_SOCKET, SO_TYPE, &socket_type, &type_size) != 0 ||
        type_size != sizeof(socket_type) || socket_type != SOCK_STREAM ||
        getpeereid(socket_fd, &peer_uid, &peer_gid) != 0 || peer_uid != geteuid() ||
        getsockopt(socket_fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &token_size) != 0 ||
        token_size != sizeof(token)) goto done;
    result = ZR_SIG_CHANGED;
    r->step = ZR_STEP_RUNNING_PATH;
    if (!stage_path(app_fd, app_path, &app_stat, r) || !path_valid(app_path, true)) goto done;
    os = SecCodeCopySelf(kSecCSDefaultFlags, &self);
    if (os == errSecSuccess && self) os = SecCodeCopyPath(self, kSecCSDefaultFlags, &self_url);
    if (os != errSecSuccess || !self_url || !CFURLGetFileSystemRepresentation(self_url, true, (UInt8 *)self_path, sizeof(self_path)) || strcmp(app_path, self_path)) goto done;
    int length = snprintf(helper_path, sizeof(helper_path), "%s/Contents/Helpers/zrowui-update", app_path);
    if (length <= 0 || (size_t)length >= sizeof(helper_path)) goto done;
    helper_fd = open(helper_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (helper_fd < 0 || fstat(helper_fd, &helper_stat) != 0 || !S_ISREG(helper_stat.st_mode)) goto done;
    result = ZR_SIG_SYSTEM;
    r->step = ZR_STEP_REQUIREMENT;
    token_data = CFDataCreate(kCFAllocatorDefault, (const UInt8 *)&token, sizeof(token));
    if (!token_data) { os = errSecAllocate; goto done; }
    const void *keys[] = { kSecGuestAttributeAudit };
    const void *values[] = { token_data };
    attrs = CFDictionaryCreate(kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!attrs) { os = errSecAllocate; goto done; }
    result = ZR_SIG_INSTALLED_INVALID;
    r->step = ZR_STEP_RUNNING_BINDING;
    os = SecCodeCopyGuestWithAttributes(NULL, attrs, kSecCSDefaultFlags, &peer);
    if (os != errSecSuccess || !peer) goto done;
    os = SecCodeCopyPath(peer, kSecCSDefaultFlags, &peer_url);
    if (os != errSecSuccess || !peer_url || !CFURLGetFileSystemRepresentation(peer_url, true, (UInt8 *)peer_path, sizeof(peer_path))) goto done;
    peer_fd = open(peer_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (peer_fd < 0 || fstat(peer_fd, &peer_stat) != 0 || !S_ISREG(peer_stat.st_mode) ||
        helper_stat.st_dev != peer_stat.st_dev || helper_stat.st_ino != peer_stat.st_ino) goto done;
    helper_url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault, (const UInt8 *)helper_path, (CFIndex)strlen(helper_path), false);
    if (!helper_url) { os = errSecAllocate; goto done; }
    os = SecStaticCodeCreateWithPath(helper_url, kSecCSDefaultFlags, &helper);
    if (os != errSecSuccess || !helper) goto done;
    os = SecRequirementCreateWithString(developer_requirement, kSecCSDefaultFlags, &generic);
    if (os != errSecSuccess || !generic) goto done;
    os = validate(helper, generic, &r->cf_error_code);
    if (os != errSecSuccess) goto done;
    os = SecCodeCopySigningInformation(helper, kSecCSSigningInformation, &info);
    if (os != errSecSuccess || !info || CFGetTypeID(info) != CFDictionaryGetTypeID() ||
        !copy_ascii(CFDictionaryGetValue(info, kSecCodeInfoTeamIdentifier), team, sizeof(team)) ||
        !team_valid(team) || strcmp(team, r->team)) { os = errSecCSReqFailed; goto done; }
    os = running_binding(peer, helper);
    if (os != errSecSuccess) goto done;
    result = ZR_SIG_CHANGED;
    r->step = ZR_STEP_RECHECK_INSTALLED;
    if (!stage_path(app_fd, app_path_after, &app_after, r) || strcmp(app_path, app_path_after) || !same_inode(&app_stat, &app_after)) goto done;
    check_fd = open(helper_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (check_fd < 0 || fstat(check_fd, &helper_after) != 0 || !S_ISREG(helper_after.st_mode) ||
        helper_stat.st_dev != helper_after.st_dev || helper_stat.st_ino != helper_after.st_ino ||
        getsockopt(socket_fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token_after, &after_size) != 0 ||
        after_size != sizeof(token_after) || memcmp(&token, &token_after, sizeof(token)) != 0) goto done;
    result = ZR_SIG_OK;
    r->step = ZR_STEP_NONE;
done:
    if (info) CFRelease(info);
    if (generic) CFRelease(generic);
    if (helper) CFRelease(helper);
    if (peer) CFRelease(peer);
    if (self) CFRelease(self);
    if (attrs) CFRelease(attrs);
    if (token_data) CFRelease(token_data);
    if (helper_url) CFRelease(helper_url);
    if (peer_url) CFRelease(peer_url);
    if (self_url) CFRelease(self_url);
    record_close(r, check_fd); record_close(r, peer_fd); record_close(r, helper_fd);
    r->os_status = (int32_t)os;
    if (r->cleanup_count) result = ZR_SIG_CLEANUP_UNCERTAIN;
    if (result != ZR_SIG_OK) { memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle)); }
    r->status = result;
    return result;
}

static int64_t ack_now_ms(void) {
    struct timespec t;
    return clock_gettime(CLOCK_MONOTONIC, &t) == 0 ? (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000 : -1;
}
/* The pipe is dedicated: no other reader may consume bytes. EOF proves no writer can append to this frame. */
static bool ack_frame(int fd, const uint8_t nonce[32], uint32_t timeout_ms) {
    struct stat info;
    int flags;
    if (fd < 0 || !nonce || timeout_ms > 60000 || fstat(fd, &info) != 0 || !S_ISFIFO(info.st_mode) ||
        (flags = fcntl(fd, F_GETFL)) < 0 || (flags & O_ACCMODE) != O_RDONLY) return false;
    int64_t now = ack_now_ms();
    if (now < 0) return false;
    int64_t deadline = now + timeout_ms;
    unsigned char frame[41]; size_t used = 0;
    for (;;) {
        now = ack_now_ms();
        if (now < 0) return false;
        int remaining = deadline > now ? (int)(deadline - now) : 0;
        struct pollfd p = { .fd = fd, .events = POLLIN };
        int ready = poll(&p, 1, remaining);
        if (ready < 0 && errno == EINTR) { if (ack_now_ms() >= deadline) return false; continue; }
        if (ready <= 0 || !(p.revents & (POLLIN | POLLHUP))) return false;
        ssize_t n = read(fd, frame + used, sizeof(frame) - used);
        if (n < 0 && errno == EINTR) { if (ack_now_ms() >= deadline) return false; continue; }
        if (n < 0) return false;
        if (n == 0) break;
        used += (size_t)n;
        if (used == sizeof(frame)) return false;
    }
    if (used != 40 || memcmp(frame, "ZRWACK01", 8) != 0) return false;
    unsigned diff = 0;
    for (size_t i = 0; i < 32; ++i) diff |= frame[8 + i] ^ nonce[i];
    return diff == 0;
}
zr_sig_status zr_signature_verify_helper_ack(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, int32_t ack_fd,
                                              const uint8_t nonce[32], uint32_t timeout_ms, uint64_t expected_build, zr_sig_report *r) {
    if (!r || !nonce || timeout_ms > 60000) return ZR_SIG_INPUT;
    zr_sig_status result = zr_signature_verify_helper_peer(socket_fd, app_fd, stage_fd, expected_build, r);
    if (result != ZR_SIG_OK) return result;
    audit_token_t before, after;
    socklen_t before_size = sizeof(before), after_size = sizeof(after);
    if (getsockopt(socket_fd, SOL_LOCAL, LOCAL_PEERTOKEN, &before, &before_size) != 0 || before_size != sizeof(before) ||
        !ack_frame(ack_fd, nonce, timeout_ms)) {
        r->status = ZR_SIG_IO;
        memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle));
        return r->status;
    }
    result = zr_signature_verify_helper_peer(socket_fd, app_fd, stage_fd, expected_build, r);
    if (result != ZR_SIG_OK) return result;
    if (getsockopt(socket_fd, SOL_LOCAL, LOCAL_PEERTOKEN, &after, &after_size) != 0 || after_size != sizeof(after) ||
        memcmp(&before, &after, sizeof(before)) != 0) {
        r->status = ZR_SIG_CHANGED;
        memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle));
        return r->status;
    }
    return ZR_SIG_OK;
}

static zr_sig_status helper_self_binding(const char *app_path, zr_sig_report *r) {
    SecCodeRef self = NULL;
    SecStaticCodeRef helper = NULL;
    SecRequirementRef generic = NULL;
    CFURLRef self_url = NULL, helper_url = NULL;
    CFDictionaryRef info = NULL;
    int helper_fd = -1, self_fd = -1, check_fd = -1;
    struct stat expected, actual, after;
    char helper_path[MAXPATHLEN], self_path[MAXPATHLEN], team[11];
    OSStatus os = errSecSuccess;
    zr_sig_status result = ZR_SIG_INSTALLED_INVALID;
    r->step = ZR_STEP_RUNNING_BINDING;
    int length = snprintf(helper_path, sizeof(helper_path), "%s/Contents/Helpers/zrowui-update", app_path);
    if (length <= 0 || (size_t)length >= sizeof(helper_path)) goto done;
    helper_fd = open(helper_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (helper_fd < 0 || fstat(helper_fd, &expected) != 0 || !S_ISREG(expected.st_mode)) goto done;
    os = SecCodeCopySelf(kSecCSDefaultFlags, &self);
    if (os == errSecSuccess && self) os = SecCodeCopyPath(self, kSecCSDefaultFlags, &self_url);
    if (os != errSecSuccess || !self_url || !CFURLGetFileSystemRepresentation(self_url, true, (UInt8 *)self_path, sizeof(self_path))) goto done;
    self_fd = open(self_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (self_fd < 0 || fstat(self_fd, &actual) != 0 || !S_ISREG(actual.st_mode) ||
        expected.st_dev != actual.st_dev || expected.st_ino != actual.st_ino) goto done;
    helper_url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault, (const UInt8 *)helper_path, (CFIndex)strlen(helper_path), false);
    if (!helper_url) { os = errSecAllocate; goto done; }
    os = SecStaticCodeCreateWithPath(helper_url, kSecCSDefaultFlags, &helper);
    if (os != errSecSuccess || !helper) goto done;
    os = SecRequirementCreateWithString(developer_requirement, kSecCSDefaultFlags, &generic);
    if (os != errSecSuccess || !generic) goto done;
    os = validate(helper, generic, &r->cf_error_code);
    if (os != errSecSuccess) goto done;
    os = SecCodeCopySigningInformation(helper, kSecCSSigningInformation, &info);
    if (os != errSecSuccess || !info || CFGetTypeID(info) != CFDictionaryGetTypeID() ||
        !copy_ascii(CFDictionaryGetValue(info, kSecCodeInfoTeamIdentifier), team, sizeof(team)) ||
        !team_valid(team) || strcmp(team, r->team)) { os = errSecCSReqFailed; goto done; }
    os = running_binding(self, helper);
    if (os != errSecSuccess) goto done;
    result = ZR_SIG_CHANGED;
    check_fd = open(helper_path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW_ANY | O_CLOEXEC);
    if (check_fd < 0 || fstat(check_fd, &after) != 0 || !S_ISREG(after.st_mode) ||
        expected.st_dev != after.st_dev || expected.st_ino != after.st_ino) goto done;
    result = ZR_SIG_OK;
    r->step = ZR_STEP_NONE;
done:
    if (info) CFRelease(info);
    if (generic) CFRelease(generic);
    if (helper) CFRelease(helper);
    if (self) CFRelease(self);
    if (helper_url) CFRelease(helper_url);
    if (self_url) CFRelease(self_url);
    record_close(r, check_fd); record_close(r, self_fd); record_close(r, helper_fd);
    r->os_status = (int32_t)os;
    if (r->cleanup_count) result = ZR_SIG_CLEANUP_UNCERTAIN;
    if (result != ZR_SIG_OK) { memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle)); }
    r->status = result;
    return result;
}

static zr_sig_status helper_app_stage(int32_t app_fd, int32_t stage_fd, SecCodeRef parent, uint64_t expected_build, zr_sig_report *r) {
    if (!r) return ZR_SIG_INPUT;
    memset(r, 0, sizeof(*r));
    char app_path[MAXPATHLEN], stage_name[MAXPATHLEN], after[MAXPATHLEN];
    struct stat app, stage, check;
    if (!stage_path(app_fd, app_path, &app, r) || !path_valid(app_path, true) ||
        !stage_path(stage_fd, stage_name, &stage, r)) {
        r->status = r->cleanup_count ? ZR_SIG_CLEANUP_UNCERTAIN : ZR_SIG_IO;
        return r->status;
    }
    zr_sig_status result = verify_pair(app_path, stage_name, parent, expected_build, r);
    if (result != ZR_SIG_OK) return result;
    result = helper_self_binding(app_path, r);
    if (result != ZR_SIG_OK) return result;
    if (!stage_path(app_fd, after, &check, r) || strcmp(app_path, after) || !same_inode(&app, &check) ||
        !stage_path(stage_fd, after, &check, r) || strcmp(stage_name, after) || !same_inode(&stage, &check)) {
        r->status = r->cleanup_count ? ZR_SIG_CLEANUP_UNCERTAIN : ZR_SIG_CHANGED;
        memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle));
        return r->status;
    }
    return ZR_SIG_OK;
}

zr_sig_status zr_signature_verify_helper_static(int32_t app_fd, int32_t stage_fd, uint64_t expected_build, zr_sig_report *r) {
    return helper_app_stage(app_fd, stage_fd, NULL, expected_build, r);
}
static bool journal_component(const uint8_t *name, uint32_t length, bool app) {
    if (!name || !length || length > 255) return false;
    if (app && (length <= 4 || memcmp(name + length - 4, ".app", 4) != 0)) return false;
    if (!app && (length != 39 || memcmp(name, ".stage-", 7) != 0)) return false;
    for (uint32_t i = 0; i < length; ++i) {
        if (name[i] == '/' || name[i] < 32 || name[i] == 127) return false;
        if (!app && i >= 7 && !((name[i] >= '0' && name[i] <= '9') || (name[i] >= 'a' && name[i] <= 'f'))) return false;
    }
    return true;
}
zr_sig_status zr_signature_verify_helper_layout(int32_t parent_fd, int32_t current_fd, int32_t other_fd, int32_t helper_owner_fd,
                                                 uint64_t parent_device, uint64_t parent_inode, const uint8_t *app_name, uint32_t app_len,
                                                 const uint8_t stage_name[39], zr_sig_report *r) {
    if (!r) return ZR_SIG_INPUT;
    memset(r, 0, sizeof(*r));
    if (!journal_component(app_name, app_len, true) || !journal_component(stage_name, 39, false)) {
        r->status = ZR_SIG_INPUT; return r->status;
    }
    char app[256], stage[40], current_path[MAXPATHLEN], other_path[MAXPATHLEN], owner_path[MAXPATHLEN], after[MAXPATHLEN];
    memcpy(app, app_name, app_len); app[app_len] = 0;
    memcpy(stage, stage_name, 39); stage[39] = 0;
    struct stat parent, parent_after, current, other, owner, named, checked;
    if (fstat(parent_fd, &parent) != 0 || !zr_app_parent_allowed(&parent) ||
        (uint64_t)(uint32_t)parent.st_dev != parent_device || (uint64_t)parent.st_ino != parent_inode ||
        !stage_path(current_fd, current_path, &current, r) || !path_valid(current_path, true) ||
        !stage_path(other_fd, other_path, &other, r) || !stage_path(helper_owner_fd, owner_path, &owner, r) ||
        (!same_inode(&owner, &current) && !same_inode(&owner, &other)) ||
        fstatat(parent_fd, app, &named, AT_SYMLINK_NOFOLLOW) != 0 || !same_inode(&current, &named) ||
        fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) != 0 || !same_inode(&other, &named)) {
        r->status = r->cleanup_count ? ZR_SIG_CLEANUP_UNCERTAIN : ZR_SIG_CHANGED; return r->status;
    }
    zr_sig_status result = verify_pair(current_path, other_path, NULL, 0, r);
    if (result != ZR_SIG_OK) return result;
    result = helper_self_binding(owner_path, r);
    if (result != ZR_SIG_OK) return result;
    if (fstat(parent_fd, &parent_after) != 0 || !zr_app_parent_allowed(&parent_after) || !same_inode(&parent, &parent_after) ||
        fstatat(parent_fd, app, &named, AT_SYMLINK_NOFOLLOW) != 0 || !same_inode(&current, &named) ||
        fstatat(parent_fd, stage, &named, AT_SYMLINK_NOFOLLOW) != 0 || !same_inode(&other, &named) ||
        !stage_path(current_fd, after, &checked, r) || strcmp(current_path, after) || !same_inode(&current, &checked) ||
        !stage_path(other_fd, after, &checked, r) || strcmp(other_path, after) || !same_inode(&other, &checked) ||
        !stage_path(helper_owner_fd, after, &checked, r) || strcmp(owner_path, after) || !same_inode(&owner, &checked)) {
        r->status = r->cleanup_count ? ZR_SIG_CLEANUP_UNCERTAIN : ZR_SIG_CHANGED;
        memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle));
        return r->status;
    }
    return ZR_SIG_OK;
}
zr_sig_status zr_signature_verify_helper_parent(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, zr_sig_report *r) {
    if (!r) return ZR_SIG_INPUT;
    memset(r, 0, sizeof(*r));
    audit_token_t token, after;
    socklen_t n = sizeof(token), after_n = sizeof(after), addr_n, type_n = sizeof(int);
    struct sockaddr_storage address;
    uid_t uid = (uid_t)-1; gid_t gid = (gid_t)-1;
    int type = 0;
    addr_n = sizeof(address);
    if (socket_fd < 0 || getpeername(socket_fd, (struct sockaddr *)&address, &addr_n) != 0 || address.ss_family != AF_UNIX ||
        getsockopt(socket_fd, SOL_SOCKET, SO_TYPE, &type, &type_n) != 0 || type_n != sizeof(type) || type != SOCK_STREAM ||
        getpeereid(socket_fd, &uid, &gid) != 0 || uid != geteuid() ||
        getsockopt(socket_fd, SOL_LOCAL, LOCAL_PEERTOKEN, &token, &n) != 0 || n != sizeof(token)) {
        r->status = ZR_SIG_INPUT; return r->status;
    }
    CFDataRef data = CFDataCreate(kCFAllocatorDefault, (const UInt8 *)&token, sizeof(token));
    if (!data) { r->status = ZR_SIG_SYSTEM; return r->status; }
    const void *k[] = { kSecGuestAttributeAudit }; const void *v[] = { data };
    CFDictionaryRef attrs = CFDictionaryCreate(kCFAllocatorDefault, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!attrs) { CFRelease(data); r->status = ZR_SIG_SYSTEM; return r->status; }
    SecCodeRef parent = NULL;
    OSStatus os = SecCodeCopyGuestWithAttributes(NULL, attrs, kSecCSDefaultFlags, &parent);
    zr_sig_status result = ZR_SIG_INSTALLED_INVALID;
    if (os == errSecSuccess && parent) {
        result = helper_app_stage(app_fd, stage_fd, parent, expected_build, r);
        if (result == ZR_SIG_OK && (getsockopt(socket_fd, SOL_LOCAL, LOCAL_PEERTOKEN, &after, &after_n) != 0 ||
            after_n != sizeof(after) || memcmp(&token, &after, sizeof(token)) != 0)) result = ZR_SIG_CHANGED;
    } else r->os_status = (int32_t)os;
    if (parent) CFRelease(parent);
    CFRelease(attrs); CFRelease(data);
    r->status = result;
    if (result != ZR_SIG_OK) { memset(r->team, 0, sizeof(r->team)); memset(r->bundle, 0, sizeof(r->bundle)); }
    return result;
}
static int32_t helper_status(zr_sig_status status, const zr_sig_report *report, char bundle[129]) {
    if (!bundle) return -1;
    memset(bundle, 0, 129);
    if (status == ZR_SIG_OK) memcpy(bundle, report->bundle, 129);
    return report->cleanup_count ? -1 : (int32_t)status;
}
int32_t zr_signature_helper_parent_status(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, char bundle[129]) {
    zr_sig_report report;
    zr_sig_status status = zr_signature_verify_helper_parent(socket_fd, app_fd, stage_fd, expected_build, &report);
    return helper_status(status, &report, bundle);
}
/* Internal helper-only identity binding; both values come from the dynamically authenticated parent. */
int32_t zr_signature_helper_parent_identity_status(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, char team[11], char bundle[129]) {
    if (!team || !bundle) return -1;
    zr_sig_report report;
    zr_sig_status status = zr_signature_verify_helper_parent(socket_fd, app_fd, stage_fd, 0, &report);
    memset(team, 0, 11);
    if (status == ZR_SIG_OK && report.cleanup_count == 0) memcpy(team, report.team, 11);
    return helper_status(status, &report, bundle);
}
int32_t zr_signature_helper_peer_status(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, char bundle[129]) {
    zr_sig_report report;
    zr_sig_status status = zr_signature_verify_helper_peer(socket_fd, app_fd, stage_fd, expected_build, &report);
    return helper_status(status, &report, bundle);
}
int32_t zr_signature_helper_static_status(int32_t app_fd, int32_t stage_fd, uint64_t expected_build, char bundle[129]) {
    zr_sig_report report;
    zr_sig_status status = zr_signature_verify_helper_static(app_fd, stage_fd, expected_build, &report);
    return helper_status(status, &report, bundle);
}
int32_t zr_signature_helper_layout_status(int32_t parent_fd, int32_t current_fd, int32_t other_fd, int32_t helper_owner_fd,
                                          uint64_t parent_device, uint64_t parent_inode, const uint8_t *app_name, uint32_t app_len,
                                          const uint8_t stage_name[39], char bundle[129]) {
    zr_sig_report report = {0};
    zr_sig_status status = zr_signature_verify_helper_layout(parent_fd, current_fd, other_fd, helper_owner_fd,
        parent_device, parent_inode, app_name, app_len, stage_name, &report);
    return helper_status(status, &report, bundle);
}
/* Only the one-shot helper may call this for its own unreaped child. WNOWAIT reserves
 * the PID, including after exit, so a reused PID can never authenticate this launch. */
static int32_t helper_child_status(int32_t app_fd, int32_t pid, char bundle[129], bool test_adhoc) {
    zr_sig_report report = {0};
    SecStaticCodeRef code = NULL; SecCodeRef child = NULL; SecRequirementRef requirement = NULL;
    CFNumberRef number = NULL; CFDictionaryRef attrs = NULL; CFURLRef child_url = NULL;
    char path[MAXPATHLEN], after[MAXPATHLEN], child_path[MAXPATHLEN]; struct stat pinned, checked;
    siginfo_t observed = {0}; identity id = {{0},{0},0}; int32_t result = ZR_SIG_CHANGED;
    if (!bundle || pid <= 1 || waitid(P_PID, (id_t)pid, &observed, WEXITED | WNOHANG | WNOWAIT) != 0 ||
        (observed.si_pid != 0 && (observed.si_pid != pid || (observed.si_code != CLD_STOPPED && observed.si_code != CLD_CONTINUED))) ||
        !stage_path(app_fd, path, &pinned, &report) || !path_valid(path, true)) goto done;
    OSStatus os = code_create(path, &code);
    if (os == errSecSuccess && !test_adhoc) os = SecRequirementCreateWithString(developer_requirement, kSecCSDefaultFlags, &requirement);
    if (os == errSecSuccess && (!code || (!test_adhoc && !requirement))) os = errSecInternalComponent;
    if (os == errSecSuccess) os = validate(code, requirement, &report.cf_error_code);
    if (os == errSecSuccess && !test_adhoc) os = read_identity(code, &id);
    if (os != errSecSuccess) {
#ifdef ZR_SIGNATURE_TEST
        if (test_adhoc) fprintf(stderr, "child static verification os=%d cf=%lld\n", (int)os, (long long)report.cf_error_code);
#endif
        result = ZR_SIG_INSTALLED_INVALID; goto done;
    }
    number = CFNumberCreate(NULL, kCFNumberSInt32Type, &pid);
    if (!number) { result = ZR_SIG_SYSTEM; goto done; }
    const void *keys[] = { kSecGuestAttributePid }; const void *values[] = { number };
    attrs = CFDictionaryCreate(NULL, keys, values, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    if (!attrs) { result = ZR_SIG_SYSTEM; goto done; }
    os = SecCodeCopyGuestWithAttributes(NULL, attrs, kSecCSDefaultFlags, &child);
    if (os == errSecSuccess && child) os = SecCodeCopyPath(child, kSecCSDefaultFlags, &child_url);
    bool path_ok = os == errSecSuccess && child_url && CFURLGetFileSystemRepresentation(child_url, true, (UInt8 *)child_path, sizeof(child_path));
    OSStatus binding = path_ok ? running_binding(child, code) : errSecInternalComponent;
    if (!path_ok || strcmp(path, child_path) || binding != errSecSuccess) {
#ifdef ZR_SIGNATURE_TEST
        if (test_adhoc) fprintf(stderr, "child dynamic os=%d path_ok=%d app=%s child=%s binding=%d\n", (int)os, path_ok, path, path_ok ? child_path : "(none)", (int)binding);
#endif
        result = ZR_SIG_INSTALLED_INVALID; goto done;
    }
    memset(&observed, 0, sizeof(observed));
    if (waitid(P_PID, (id_t)pid, &observed, WEXITED | WNOHANG | WNOWAIT) != 0 ||
        (observed.si_pid != 0 && (observed.si_pid != pid || (observed.si_code != CLD_STOPPED && observed.si_code != CLD_CONTINUED))) ||
        !stage_path(app_fd, after, &checked, &report) || strcmp(path, after) || !same_inode(&pinned, &checked)) goto done;
    memcpy(report.bundle, id.bundle, sizeof(report.bundle)); result = ZR_SIG_OK;
done:
    if (child_url) CFRelease(child_url); if (child) CFRelease(child); if (attrs) CFRelease(attrs);
    if (number) CFRelease(number); if (requirement) CFRelease(requirement); if (code) CFRelease(code);
    return helper_status((zr_sig_status)result, &report, bundle);
}
int32_t zr_signature_helper_child_status(int32_t app_fd, int32_t pid, char bundle[129]) {
    return helper_child_status(app_fd, pid, bundle, false);
}
#ifdef ZR_SIGNATURE_TEST
int32_t zr_signature_test_child_adhoc(int32_t app_fd, int32_t pid) {
    char bundle[129]; return helper_child_status(app_fd, pid, bundle, true);
}
#endif
int32_t zr_signature_helper_ack_status(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, int32_t ack_fd,
                                       const uint8_t nonce[32], uint32_t timeout_ms, uint64_t expected_build,
                                       const uint8_t *expected_app_id, uint32_t app_id_len) {
    if (!expected_app_id || app_id_len == 0 || app_id_len > 128) return ZR_SIG_INPUT;
    zr_sig_report report = {0};
    zr_sig_status status = zr_signature_verify_helper_ack(socket_fd, app_fd, stage_fd, ack_fd, nonce, timeout_ms, expected_build, &report);
    if (report.cleanup_count) return -1;
    if (status != ZR_SIG_OK) return (int32_t)status;
    if (strnlen(report.bundle, sizeof(report.bundle)) != app_id_len || memcmp(report.bundle, expected_app_id, app_id_len)) return ZR_SIG_CHANGED;
    return ZR_SIG_OK;
}

/* Publisher preflight: the same static policy as a staged tree, for a bundle at an absolute path. The bound
 * requirement uses the expected team and identifier when given, else the bundle's own; `notarized` adds the
 * notarization clause (offline: a stapled ticket answers). No running binding and no build rule. */
zr_sig_status zr_signature_inspect(const char *path, const char *team, const char *bundle, bool notarized, zr_sig_report *r) {
    if (!r) return ZR_SIG_INPUT;
    memset(r, 0, sizeof(*r));
    zr_sig_status result = ZR_SIG_INPUT;
    zr_sig_step step = ZR_STEP_INPUT;
    SecStaticCodeRef code = NULL;
    SecRequirementRef generic = NULL, bound = NULL, full = NULL;
    CFStringRef text = NULL, full_text = NULL;
    identity id = {{0},{0},0};
    OSStatus os = errSecSuccess;
    if (!path_valid(path, true) || (team && (strlen(team) >= sizeof(id.team) || !team_valid(team))) ||
        (bundle && (strlen(bundle) >= sizeof(id.bundle) || !bundle_valid(bundle)))) goto done;
    result = ZR_SIG_SYSTEM; step = ZR_STEP_REQUIREMENT;
    os = SecRequirementCreateWithString(developer_requirement, kSecCSDefaultFlags, &generic);
    if (os != errSecSuccess || !generic) goto done;
    result = ZR_SIG_STAGED_INVALID; step = ZR_STEP_STAGED_CREATE;
    os = code_create(path, &code);
    if (os != errSecSuccess || !code) goto done;
    step = ZR_STEP_STAGED_VALIDATE;
    os = validate(code, generic, &r->cf_error_code);
    if (os != errSecSuccess) goto done;
    step = ZR_STEP_STAGED_INFO;
    os = read_identity(code, &id);
    if (os != errSecSuccess) goto done;
    step = ZR_STEP_IDENTITY;
    if ((team && strcmp(team, id.team)) || (bundle && strcmp(bundle, id.bundle))) { os = errSecCSReqFailed; goto done; }
    result = ZR_SIG_SYSTEM; step = ZR_STEP_REQUIREMENT;
    text = CFStringCreateWithFormat(kCFAllocatorDefault, NULL,
        CFSTR("%@ and certificate leaf[subject.OU] = \"%s\" and identifier \"%s\""), developer_requirement, id.team, id.bundle);
    if (!text) { os = errSecAllocate; goto done; }
    os = SecRequirementCreateWithString(text, kSecCSDefaultFlags, &bound);
    if (os != errSecSuccess || !bound) goto done;
    result = ZR_SIG_STAGED_INVALID; step = ZR_STEP_STAGED_VALIDATE;
    os = validate(code, bound, &r->cf_error_code);
    if (os != errSecSuccess) goto done;
    if (notarized) {
        result = ZR_SIG_SYSTEM; step = ZR_STEP_REQUIREMENT;
        full_text = CFStringCreateWithFormat(kCFAllocatorDefault, NULL, CFSTR("%@%@"), text, notarized_clause);
        if (!full_text) { os = errSecAllocate; goto done; }
        os = SecRequirementCreateWithString(full_text, kSecCSDefaultFlags, &full);
        if (os != errSecSuccess || !full) goto done;
        result = ZR_SIG_NOT_NOTARIZED; step = ZR_STEP_STAGED_NOTARIZED;
        os = validate(code, full, &r->cf_error_code);
        if (os != errSecSuccess) goto done;
    }
    result = ZR_SIG_OK; step = ZR_STEP_NONE;
done:
    if (full) CFRelease(full);
    if (full_text) CFRelease(full_text);
    if (bound) CFRelease(bound);
    if (text) CFRelease(text);
    if (generic) CFRelease(generic);
    if (code) CFRelease(code);
    r->step = step; r->os_status = (int32_t)os; r->status = result;
    if (result == ZR_SIG_OK) { memcpy(r->team, id.team, sizeof(id.team)); memcpy(r->bundle, id.bundle, sizeof(id.bundle)); r->staged_build = id.build; }
    return result;
}

#ifdef ZR_SIGNATURE_TEST
int32_t zr_signature_test_ack_frame(int32_t fd, const uint8_t nonce[32], uint32_t timeout_ms) {
    return ack_frame(fd, nonce, timeout_ms) ? 1 : 0;
}
zr_sig_status zr_signature_verify_pair(const char *installed, const char *staged, zr_sig_report *r) {
    return verify_pair(installed, staged, NULL, 0, r);
}
int32_t zr_signature_test_update_rule(const char *installed_team, const char *installed_bundle, uint64_t installed_build,
                                      const char *staged_team, const char *staged_bundle, uint64_t staged_build,
                                      int32_t notarized, uint64_t expected_build, int32_t *step) {
    identity a = {{0},{0},installed_build}, b = {{0},{0},staged_build};
    if (!step || strlen(installed_team) >= sizeof(a.team) || strlen(staged_team) >= sizeof(b.team) ||
        strlen(installed_bundle) >= sizeof(a.bundle) || strlen(staged_bundle) >= sizeof(b.bundle)) return -1;
    strcpy(a.team, installed_team); strcpy(a.bundle, installed_bundle);
    strcpy(b.team, staged_team); strcpy(b.bundle, staged_bundle);
    zr_sig_step s = ZR_STEP_INPUT;
    zr_sig_status result = update_rule(&a, &b, (OSStatus)notarized, expected_build, &s);
    *step = (int32_t)s;
    return (int32_t)result;
}
int32_t zr_signature_test_signed_build(const char *text) {
    CFStringRef value = CFStringCreateWithCString(kCFAllocatorDefault, text, kCFStringEncodingUTF8);
    if (!value) return -1;
    uint64_t build = signed_build(value);
    CFRelease(value);
    return build > INT32_MAX ? -2 : (int32_t)build;
}
int32_t zr_signature_test_running_binding(const char *installed) {
    SecCodeRef self = NULL;
    SecStaticCodeRef code = NULL;
    if (!path_valid(installed, true)) return errSecParam;
    OSStatus status = SecCodeCopySelf(kSecCSDefaultFlags, &self);
    if (status == errSecSuccess) status = code_create(installed, &code);
    if (status == errSecSuccess && code && self) {
        int64_t detail = 0;
        status = validate(code, NULL, &detail);
        if (status == errSecSuccess) status = running_binding(self, code);
    }
    if (code) CFRelease(code);
    if (self) CFRelease(self);
    return (int32_t)status;
}
int32_t zr_signature_test_stage_integrity(int32_t stage_fd) {
    char path[MAXPATHLEN], after[MAXPATHLEN];
    struct stat held, checked;
    zr_sig_report report = {0};
    if (!stage_path(stage_fd, path, &held, &report)) return errSecParam;
    SecStaticCodeRef code = NULL;
    OSStatus status = code_create(path, &code);
    if (status == errSecSuccess && code) {
        int64_t detail = 0;
        status = validate(code, NULL, &detail);
    }
    if (!stage_path(stage_fd, after, &checked, &report) || strcmp(path, after) || !same_inode(&held, &checked)) status = errSecCSReqFailed;
    if (code) CFRelease(code);
    return (int32_t)status;
}
int32_t zr_signature_test_integrity(const char *path) {
    SecStaticCodeRef code = NULL;
    if (!path_valid(path, true)) return errSecParam;
    OSStatus status = code_create(path, &code);
    int64_t detail = 0;
    if (status == errSecSuccess && code) status = validate(code, NULL, &detail);
    if (code) CFRelease(code);
    return (int32_t)status;
}
#endif
