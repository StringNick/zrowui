// Windows: generic credentials of the Credential Manager. They stay on this machine. `parts.blood` makes a secret of one entry or of several.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <wincred.h>

#include "secrets.h"

// In the field for the name of a person, which a generic credential of ours leaves empty.
static const wchar_t MARK[] = L"zrowui.parts";

// What an entry holds, since Windows 7. The headers of MinGW, which a build on another system uses, still say 512.
enum { ENTRY_BYTES = 5 * 512 };

static int32_t answer(DWORD e, uint8_t *why, size_t cap) {
    switch (e) {
    case ERROR_SUCCESS: return ZSEC_OK;
    case ERROR_NOT_FOUND: return ZSEC_NONE;
    // A person who is not signed in, as for a service: there is no store.
    case ERROR_NO_SUCH_LOGON_SESSION: return ZSEC_UNAVAILABLE;
    case ERROR_ACCESS_DENIED: case ERROR_CANCELLED: return ZSEC_DENIED;
    default:
        if (cap) snprintf((char *)why, cap, "Windows %lu", (unsigned long)e);
        return ZSEC_FAILED;
    }
}

static wchar_t *wide(const uint8_t *p, size_t n) {
    int need = n ? MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)p, (int)n, NULL, 0) : 0;
    if (n && !need) return NULL;
    wchar_t *w = calloc((size_t)need + 1u, sizeof(wchar_t));
    if (w && n) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)p, (int)n, w, need);
    return w;
}

int32_t zsec_entry_read(const uint8_t *target, size_t target_len, uint8_t *out, size_t cap, uint64_t *len, uint32_t *mark, uint8_t *why, size_t why_cap) {
    *len = 0;
    *mark = 0;
    wchar_t *t = wide(target, target_len);
    if (!t) return answer(ERROR_NO_UNICODE_TRANSLATION, why, why_cap);
    PCREDENTIALW c = NULL;
    DWORD e = CredReadW(t, CRED_TYPE_GENERIC, 0, &c) ? ERROR_SUCCESS : GetLastError();
    free(t);
    if (e) return answer(e, why, why_cap);
    int32_t rc = c->CredentialBlobSize > cap ? ZSEC_TOO_LARGE : ZSEC_OK;
    if (!rc && c->CredentialBlobSize) memcpy(out, c->CredentialBlob, c->CredentialBlobSize);
    if (!rc) *len = c->CredentialBlobSize;
    *mark = c->UserName && !wcscmp(c->UserName, MARK);
    if (c->CredentialBlobSize) SecureZeroMemory(c->CredentialBlob, c->CredentialBlobSize);
    CredFree(c);
    return rc;
}

int32_t zsec_entry_write(const uint8_t *target, size_t target_len, const uint8_t *label, size_t label_len, const uint8_t *value, size_t value_len, uint32_t mark, uint8_t *why, size_t why_cap) {
    if (value_len > ENTRY_BYTES) return ZSEC_TOO_LARGE;
    wchar_t *t = wide(target, target_len), *shown = wide(label, label_len);
    // The system has room for so many characters, and a cut label is better than no secret.
    if (shown && wcslen(shown) > CRED_MAX_STRING_LENGTH) shown[CRED_MAX_STRING_LENGTH] = 0;
    DWORD e = ERROR_NO_UNICODE_TRANSLATION;
    if (t && shown) {
        CREDENTIALW c = {
            .Type = CRED_TYPE_GENERIC, .TargetName = t, .Comment = *shown ? shown : NULL, .CredentialBlobSize = (DWORD)value_len, .CredentialBlob = (LPBYTE)(uintptr_t)value,
            .Persist = CRED_PERSIST_LOCAL_MACHINE, .UserName = mark ? (wchar_t *)(uintptr_t)MARK : NULL,
        };
        e = CredWriteW(&c, 0) ? ERROR_SUCCESS : GetLastError();
    }
    free(t);
    free(shown);
    return answer(e, why, why_cap);
}

int32_t zsec_entry_erase(const uint8_t *target, size_t target_len, uint8_t *why, size_t why_cap) {
    wchar_t *t = wide(target, target_len);
    if (!t) return answer(ERROR_NO_UNICODE_TRANSLATION, why, why_cap);
    DWORD e = CredDeleteW(t, CRED_TYPE_GENERIC, 0) ? ERROR_SUCCESS : GetLastError();
    free(t);
    return answer(e, why, why_cap);
}

// ---- One at a time ----

static INIT_ONCE g_once = INIT_ONCE_STATIC_INIT;
static HANDLE g_turn;

static BOOL CALLBACK make_turn(PINIT_ONCE once, PVOID arg, PVOID *out) {
    (void)once; (void)arg; (void)out;
    g_turn = CreateMutexW(NULL, FALSE, L"Local\\zrowui.secrets");
    return TRUE;
}

void zsec_entries_hold(void) {
    InitOnceExecuteOnce(&g_once, make_turn, NULL, NULL);
    // A program that ended in the middle leaves the turn abandoned, which counts as given back.
    if (g_turn) WaitForSingleObject(g_turn, INFINITE);
}

void zsec_entries_release(void) { if (g_turn) ReleaseMutex(g_turn); }

int32_t zsec_available(void) {
    DWORD most[CRED_TYPE_MAXIMUM] = { 0 };
    return CredGetSessionTypes(CRED_TYPE_MAXIMUM, most) && most[CRED_TYPE_GENERIC] != CRED_PERSIST_NONE;
}

static BOOL CALLBACK first_window(HWND w, LPARAM found) { (void)w; *(int32_t *)found = 1; return FALSE; }

int32_t zsec_on_window_thread(void) {
    int32_t found = 0;
    if (ZSEC_DEBUG) EnumThreadWindows(GetCurrentThreadId(), first_window, (LPARAM)&found);
    if (found) fputs(ZSEC_WINDOW_THREAD, stderr);
    return found;
}
#else
typedef int zsec_no_credentials;
#endif
