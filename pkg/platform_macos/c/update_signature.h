#ifndef ZR_SIGNATURE_H
#define ZR_SIGNATURE_H

#include <stdbool.h>
#include <stdint.h>

/* Internal verifier, no ABI or install authority. The caller must hold exclusive control of both trees and
 * their ancestor namespaces through their next use, excluding other writers,
 * writable descriptors, renames and mount changes. The framework resolves
 * paths itself; held fds and rechecks cannot defend against a racing peer.
 * Nested validation covers standard locations and does not require nested
 * code to have the root Team ID. With a nonzero expected build the staged tree must also be notarized
 * (offline, kSecCSNoNetworkAccess: a stapled ticket), carry that signed CFBundleVersion and be newer than
 * the installed signed build. This is not online revocation, Gatekeeper policy or metadata fidelity. */
typedef enum {
    ZR_SIG_OK, ZR_SIG_INPUT, ZR_SIG_IO, ZR_SIG_SYSTEM,
    ZR_SIG_INSTALLED_INVALID, ZR_SIG_STAGED_INVALID, ZR_SIG_CHANGED,
    ZR_SIG_CLEANUP_UNCERTAIN, ZR_SIG_NOT_NOTARIZED, ZR_SIG_ROLLBACK
} zr_sig_status;
typedef enum {
    ZR_STEP_NONE, ZR_STEP_INPUT, ZR_STEP_OPEN_INSTALLED, ZR_STEP_OPEN_STAGED,
    ZR_STEP_REQUIREMENT, ZR_STEP_INSTALLED_CREATE, ZR_STEP_INSTALLED_VALIDATE,
    ZR_STEP_INSTALLED_INFO, ZR_STEP_INSTALLED_BOUND, ZR_STEP_STAGED_CREATE,
    ZR_STEP_STAGED_VALIDATE, ZR_STEP_STAGED_INFO, ZR_STEP_IDENTITY,
    ZR_STEP_RECHECK_INSTALLED, ZR_STEP_RECHECK_STAGED,
    ZR_STEP_RUNNING_PATH, ZR_STEP_RUNNING_BINDING, ZR_STEP_STAGED_NOTARIZED, ZR_STEP_BUILD
} zr_sig_step;
typedef struct {
    zr_sig_status status;
    zr_sig_step step;
    int32_t os_status;
    int64_t cf_error_code;
    int system_errno;
    unsigned cleanup_count;
    int cleanup_errno;
    char team[11];
    char bundle[129];
    /* Signed CFBundleVersion of each tree (0 when absent or not canonical) and the build asked for. */
    uint64_t installed_build;
    uint64_t staged_build;
    uint64_t expected_build;
} zr_sig_report;

/* The stage fd is borrowed and must remain open and exclusively owned. Its
 * resolved path is checked against the held inode before and after validation.
 * The installed bundle is obtained from the running process and its signature
 * is bound back to that process before staged verification. expected_build 0 checks identity only
 * (recovery); otherwise the update rule above applies. */
zr_sig_status zr_signature_verify_running_stage(int32_t stage_fd, uint64_t expected_build, zr_sig_report *report);
int32_t zr_signature_stage_status(int32_t stage_fd, uint64_t expected_build);
/* Publisher preflight on an absolute .app path: Developer ID validity, the expected team/identifier when
 * given (NULL = the bundle's own), and the notarization clause when asked. On OK the report carries team,
 * bundle and staged_build. Read-only; not install authority. */
zr_sig_status zr_signature_inspect(const char *path, const char *team, const char *bundle, bool notarized, zr_sig_report *report);
/* Internal, read-only peer check. app_fd and stage_fd remain owned by the caller. The expected helper
 * is derived from the pinned running bundle, never from the socket sender or a JS path. A successful
 * check is not an ACK, trust-state proof, ownership transfer, or installation authority. */
__attribute__((visibility("hidden"))) zr_sig_status zr_signature_verify_helper_peer(
    int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, zr_sig_report *report);
/* The coordinator owns a dedicated read-only pipe whose write end went only to that helper. A valid,
 * bounded nonce frame and pipe EOF are bracketed by full peer identity checks. This proves neither
 * PREPARED nor trust-lock ownership; both remain mandatory before any ownership release. */
__attribute__((visibility("hidden"))) zr_sig_status zr_signature_verify_helper_ack(
    int32_t socket_fd, int32_t app_fd, int32_t stage_fd, int32_t ack_fd,
    const uint8_t nonce[32], uint32_t timeout_ms, uint64_t expected_build, zr_sig_report *report);
/* Helper-side checks: the parent variant binds the socket's kernel audit token to the live signed app.
 * The static variant is for after an independently observed parent exit; it is not proof of exit. Both
 * require this executable to match the installed app's signed nested helper and team. */
__attribute__((visibility("hidden"))) zr_sig_status zr_signature_verify_helper_parent(
    int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, zr_sig_report *report);
__attribute__((visibility("hidden"))) zr_sig_status zr_signature_verify_helper_static(
    int32_t app_fd, int32_t stage_fd, uint64_t expected_build, zr_sig_report *report);
/* Post-swap static verification. Names and parent identity come from the locked, validated install
 * journal; `current_fd` is the app, `other_fd` is the exact retained stage. The running helper must
 * belong to one of these pinned trees. This is not proof of parent or child process exit. */
__attribute__((visibility("hidden"))) zr_sig_status zr_signature_verify_helper_layout(
    int32_t parent_fd, int32_t current_fd, int32_t other_fd, int32_t helper_owner_fd,
    uint64_t parent_device, uint64_t parent_inode, const uint8_t *app_name, uint32_t app_len,
    const uint8_t stage_name[39], zr_sig_report *report);
/* Fixed-width internal wrappers for the helper. On success `bundle` receives a NUL-terminated
 * identifier; the caller must compare it with the selection's app id. */
__attribute__((visibility("hidden"))) int32_t zr_signature_helper_parent_status(
    int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, char bundle[129]);
__attribute__((visibility("hidden"))) int32_t zr_signature_helper_peer_status(int32_t socket_fd, int32_t app_fd, int32_t stage_fd, uint64_t expected_build, char bundle[129]);
__attribute__((visibility("hidden"))) int32_t zr_signature_helper_static_status(
    int32_t app_fd, int32_t stage_fd, uint64_t expected_build, char bundle[129]);
__attribute__((visibility("hidden"))) int32_t zr_signature_helper_ack_status(
    int32_t socket_fd, int32_t app_fd, int32_t stage_fd, int32_t ack_fd,
    const uint8_t nonce[32], uint32_t timeout_ms, uint64_t expected_build, const uint8_t *expected_app_id, uint32_t app_id_len);
__attribute__((visibility("hidden"))) int32_t zr_signature_helper_layout_status(
    int32_t parent_fd, int32_t current_fd, int32_t other_fd, int32_t helper_owner_fd,
    uint64_t parent_device, uint64_t parent_inode, const uint8_t *app_name, uint32_t app_len,
    const uint8_t stage_name[39], char bundle[129]);
/* Helper-owned unreaped child only; validates dynamic running code against pinned signed app. */
__attribute__((visibility("hidden"))) int32_t zr_signature_helper_child_status(int32_t app_fd, int32_t pid, char bundle[129]);
/* Open the running Developer ID bundle, or revalidate an already held descriptor. The caller
 * excludes concurrent same-UID mutation and owns the returned descriptor. */
__attribute__((visibility("hidden"))) int32_t zr_signature_running_bundle(int32_t held_fd, char team[11], char bundle[129]);
/* As above, also returning the signed CFBundleVersion (0 when absent or not canonical). */
__attribute__((visibility("hidden"))) int32_t zr_signature_running_identity(int32_t held_fd, char team[11], char bundle[129], uint64_t *build);
#ifdef ZR_SIGNATURE_TEST
int32_t zr_signature_test_child_adhoc(int32_t app_fd, int32_t pid);
#endif
#ifdef ZR_SIGNATURE_TEST
zr_sig_status zr_signature_verify_pair(const char *installed, const char *staged,
                                       zr_sig_report *report);
int32_t zr_signature_test_running_binding(const char *installed);
int32_t zr_signature_test_stage_integrity(int32_t stage_fd);
/* Tests only: checks integrity under the same flags without Developer ID
 * policy. A successful result must NEVER be treated as authorization. */
int32_t zr_signature_test_integrity(const char *path);
/* Simulate an ambiguous close after closing the descriptor in the test. */
void zr_signature_test_fail_next_close(void);
/* The update rule alone, with injected Security results; returns the status and writes the step. */
int32_t zr_signature_test_update_rule(const char *installed_team, const char *installed_bundle, uint64_t installed_build,
                                      const char *staged_team, const char *staged_bundle, uint64_t staged_build,
                                      int32_t notarized, uint64_t expected_build, int32_t *step);
/* CFBundleVersion parser; -2 for a value above INT32_MAX. */
int32_t zr_signature_test_signed_build(const char *text);
/* Parser test only: it does not authenticate a peer or authorize a handoff. */
int32_t zr_signature_test_ack_frame(int32_t ack_fd, const uint8_t nonce[32], uint32_t timeout_ms);
#endif
#endif
