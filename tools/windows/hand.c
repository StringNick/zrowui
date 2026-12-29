// Starts a program on Windows and plays a person at its window, to check the host of a window without one:
//
//     zig cc -target x86_64-windows-gnu -O1 tools/windows/hand.c -lgdi32 -luser32 -o hand.exe
//     hand.exe probe.exe probe.log  wait 800  click 100 100  type "Hi"  shot a.bmp  close
//
// The program's errors go to the log, with a line for each command. All of it goes to the window as messages, so the pointer and the keyboard of who
// sits there stay theirs. Only `real` commands move them, and those are left out when somebody has used the machine within the last minute, or uses it
// while this runs.
//
// wait MS | move X Y | down X Y | up X Y | click X Y | menu X Y | wheel X Y NOTCHES | type TEXT | key VK | size W H | max | min | restore | shot FILE.bmp | close
// real drag X Y DX DY | real drag-edge DX DY | real chord VK VK (0 for none) | real hold MS (the title bar)    places in the client area, in pixels, or in points of the app after `points`
//
// Several windows: on TITLE (the one whose title begins so is meant from now on) | list | place X Y
// The end of the session, without one: session (is the question answered with yes?) | session-ends | session-stays
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static DWORD g_pid;
static HWND g_win;
static int g_points;

static int px(int v) { return g_points ? MulDiv(v, (int)GetDpiForWindow(g_win), 96) : v; }

static BOOL CALLBACK mine(HWND w, LPARAM p) {
    (void)p;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid == g_pid && IsWindowVisible(w)) { g_win = w; return FALSE; }
    return TRUE;
}

static char g_named[128];

static BOOL CALLBACK named(HWND w, LPARAM found) {
    DWORD pid = 0;
    char title[256];
    GetWindowThreadProcessId(w, &pid);
    if (pid != g_pid || !IsWindowVisible(w)) return TRUE;
    GetWindowTextA(w, title, sizeof title);
    if (strncmp(title, g_named, strlen(g_named))) return TRUE;
    *(HWND *)found = w;
    return FALSE;
}

static BOOL CALLBACK tell(HWND w, LPARAM log) {
    DWORD pid = 0, n;
    char title[256], line[400];
    RECT c;
    POINT at = { 0, 0 };
    GetWindowThreadProcessId(w, &pid);
    if (pid != g_pid || !IsWindowVisible(w)) return TRUE;
    GetWindowTextA(w, title, sizeof title);
    GetClientRect(w, &c);
    ClientToScreen(w, &at);
    n = (DWORD)snprintf(line, sizeof line, "   '%s' %ld,%ld %ldx%ld at %u dpi%s%s\n", title, at.x, at.y, c.right, c.bottom, GetDpiForWindow(w), IsIconic(w) ? " minimized" : "",
        w == GetForegroundWindow() ? " KEYS" : "");
    WriteFile((HANDLE)log, line, n, &n, NULL);
    return TRUE;
}

static void shot(const char *path) {
    RECT r;
    GetWindowRect(g_win, &r);
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(NULL), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = { .bmiHeader = { .biSize = sizeof(BITMAPINFOHEADER), .biWidth = w, .biHeight = -h, .biPlanes = 1, .biBitCount = 32 } };
    void *px = NULL;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &px, NULL, 0);
    SelectObject(dc, bm);
    PrintWindow(g_win, dc, 2 /* PW_RENDERFULLCONTENT */);
    GdiFlush();
    BITMAPFILEHEADER head = { .bfType = 0x4D42, .bfOffBits = sizeof head + sizeof bi.bmiHeader, .bfSize = sizeof head + sizeof bi.bmiHeader + (DWORD)(w * h * 4) };
    FILE *f = fopen(path, "wb");
    if (f) { fwrite(&head, sizeof head, 1, f); fwrite(&bi.bmiHeader, sizeof bi.bmiHeader, 1, f); fwrite(px, 4, (size_t)(w * h), f); fclose(f); }
    DeleteObject(bm);
    DeleteDC(dc);
    ReleaseDC(NULL, screen);
}

static void real_mouse(DWORD flags) { INPUT i = { .type = INPUT_MOUSE, .mi = { .dwFlags = flags } }; SendInput(1, &i, sizeof i); }
static void real_key(WORD vk, DWORD flags) { INPUT i = { .type = INPUT_KEYBOARD, .ki = { .wVk = vk, .dwFlags = flags } }; if (vk) SendInput(1, &i, sizeof i); }

static void real_drag(POINT from, int dx, int dy) {
    POINT was;
    GetCursorPos(&was);
    SetForegroundWindow(g_win);
    SetCursorPos(from.x, from.y);
    Sleep(100);
    real_mouse(MOUSEEVENTF_LEFTDOWN);
    for (int k = 1; k <= 30; k++) { SetCursorPos(from.x + dx * k / 30, from.y + dy * k / 30); real_mouse(MOUSEEVENTF_MOVE); Sleep(16); if (k == 20) shot("mid-drag.bmp"); }
    real_mouse(MOUSEEVENTF_LEFTUP);
    Sleep(100);
    SetCursorPos(was.x, was.y);
}

static DWORD last_input(void) { LASTINPUTINFO i = { .cbSize = sizeof i }; GetLastInputInfo(&i); return i.dwTime; }

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int alone = GetTickCount() - last_input() > 60000u;
    DWORD ours = GetTickCount();
    SECURITY_ATTRIBUTES sa = { .nLength = sizeof sa, .bInheritHandle = TRUE };
    HANDLE log = CreateFileA(argv[2], FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS, 0, NULL);
    STARTUPINFOA si = { .cb = sizeof si, .dwFlags = STARTF_USESTDHANDLES, .hStdOutput = log, .hStdError = log };
    PROCESS_INFORMATION pi;
    char program[MAX_PATH * 2];
    snprintf(program, sizeof program, "%s", argv[1]);
    if (!CreateProcessA(NULL, program, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) { printf("cannot start %s: %lu\n", program, GetLastError()); return 1; }
    g_pid = pi.dwProcessId;
#define SAY(...) do { char s_[256]; DWORD n_ = (DWORD)snprintf(s_, sizeof s_, __VA_ARGS__), w_; WriteFile(log, s_, n_, &w_, NULL); } while (0)
    // Only the number of changes: what somebody copied is not read. A scene that copies something takes it from them, so none does.
    DWORD copied = GetClipboardSequenceNumber();
    DWORD began = GetTickCount();
    while (!g_win && GetTickCount() - began < 15000u && WaitForSingleObject(pi.hProcess, 10) == WAIT_TIMEOUT) EnumWindows(mine, 0);
    SAY("== window %s after %lu ms\n", g_win ? "is there" : "never came", GetTickCount() - began);
    for (int i = 3; g_win && i < argc; i++) {
        const char *c = argv[i];
#define NUM (i + 1 < argc ? atoi(argv[++i]) : 0)
#define TEXT_ (i + 1 < argc ? argv[++i] : "")
        SAY("== %s\n", c);
        if (!strcmp(c, "wait")) Sleep((DWORD)NUM);
        else if (!strcmp(c, "size")) { int w = NUM, h = NUM; SetWindowPos(g_win, NULL, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }
        else if (!strcmp(c, "place")) { int x = NUM, y = NUM; SetWindowPos(g_win, NULL, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE); }
        else if (!strcmp(c, "points")) g_points = 1;
        else if (!strcmp(c, "list")) EnumWindows(tell, (LPARAM)log);
        else if (!strcmp(c, "on")) {
            HWND w = NULL;
            snprintf(g_named, sizeof g_named, "%s", TEXT_);
            for (int k = 0; k < 30 && !w; k++) { EnumWindows(named, (LPARAM)&w); if (!w) Sleep(100); }
            SAY("   %s '%s'\n", w ? "on" : "FAIL: there is no", g_named);
            if (w) g_win = w;
        } else if (!strcmp(c, "session")) {
            DWORD_PTR yes = 9;
            DWORD t = GetTickCount(), n = 128;
            wchar_t why[128] = L"";
            LRESULT came = SendMessageTimeoutW(g_win, WM_QUERYENDSESSION, 0, (LPARAM)ENDSESSION_LOGOFF, SMTO_NORMAL, 20000, &yes);
            if (IsWindow(g_win)) ShutdownBlockReasonQuery(g_win, why, &n);
            SAY("   %s after %lu ms, reason '%ls'\n", !came ? "no answer" : yes ? "yes" : "no", GetTickCount() - t, why);
        } else if (!strncmp(c, "session-", 8)) SendMessageTimeoutW(g_win, WM_ENDSESSION, !strcmp(c, "session-ends"), (LPARAM)ENDSESSION_LOGOFF, SMTO_NORMAL, 5000, NULL);
        else if (!strcmp(c, "max")) ShowWindowAsync(g_win, SW_MAXIMIZE);
        else if (!strcmp(c, "min")) ShowWindowAsync(g_win, SW_MINIMIZE);
        else if (!strcmp(c, "restore")) ShowWindowAsync(g_win, SW_RESTORE);
        else if (!strcmp(c, "shot")) shot(TEXT_);
        else if (!strcmp(c, "close")) PostMessageW(g_win, WM_SYSCOMMAND, SC_CLOSE, 0);
        else if (!strcmp(c, "key")) { WPARAM vk = (WPARAM)NUM; LPARAM sc = (LPARAM)MapVirtualKeyW((UINT)vk, MAPVK_VK_TO_VSC) << 16 | 1; PostMessageW(g_win, WM_KEYDOWN, vk, sc); PostMessageW(g_win, WM_KEYUP, vk, sc | 0xC0000000); }
        else if (!strcmp(c, "type")) { wchar_t w[256]; MultiByteToWideChar(CP_UTF8, 0, TEXT_, -1, w, 256); for (wchar_t *p = w; *p; p++) PostMessageW(g_win, WM_CHAR, *p, 1); }
        else if (!strcmp(c, "wheel")) { POINT p; p.x = NUM; p.y = NUM; int n = NUM; ClientToScreen(g_win, &p); PostMessageW(g_win, WM_MOUSEWHEEL, MAKEWPARAM(0, n * WHEEL_DELTA), MAKELPARAM(p.x, p.y)); }
        else if (!strcmp(c, "real")) {
            const char *what = TEXT_;
            if (last_input() > ours) alone = 0;
            if (!strcmp(what, "chord")) {
                WORD a = (WORD)NUM, b = (WORD)NUM;
                if (alone) { SetForegroundWindow(g_win); real_key(a, 0); real_key(b, 0); real_key(b, KEYEVENTF_KEYUP); real_key(a, KEYEVENTF_KEYUP); }
            } else if (!strcmp(what, "hold")) {
                RECT r;
                POINT was;
                DWORD ms = (DWORD)NUM;
                GetWindowRect(g_win, &r);
                GetCursorPos(&was);
                if (alone) { SetForegroundWindow(g_win); SetCursorPos(r.left + 60, r.top + 12); Sleep(100); real_mouse(MOUSEEVENTF_LEFTDOWN); Sleep(ms); real_mouse(MOUSEEVENTF_LEFTUP); SetCursorPos(was.x, was.y); }
            } else {
                int edge = !strcmp(what, "drag-edge");
                POINT p;
                if (edge) { RECT r; GetWindowRect(g_win, &r); p.x = r.right - 4; p.y = r.bottom - 4; } else { p.x = px(NUM); p.y = px(NUM); ClientToScreen(g_win, &p); }
                int dx = NUM, dy = NUM;
                if (alone) real_drag(p, dx, dy);
            }
            if (!alone) SAY("== left out: somebody is at the machine\n");
            ours = GetTickCount() + 50u;
        } else {
            LPARAM at;
            { int x = NUM, y = NUM; at = MAKELPARAM(px(x), px(y)); }
            int click = !strcmp(c, "click"), menu = !strcmp(c, "menu");
            PostMessageW(g_win, WM_MOUSEMOVE, 0, at);
            if (click || !strcmp(c, "down")) PostMessageW(g_win, WM_LBUTTONDOWN, MK_LBUTTON, at);
            if (click || !strcmp(c, "up")) PostMessageW(g_win, WM_LBUTTONUP, 0, at);
            if (menu) { PostMessageW(g_win, WM_RBUTTONDOWN, MK_RBUTTON, at); PostMessageW(g_win, WM_RBUTTONUP, 0, at); }
        }
        Sleep(120);
    }
    DWORD code = 0;
    if (WaitForSingleObject(pi.hProcess, 5000) == WAIT_TIMEOUT) { SAY("== still runs, is ended\n"); TerminateProcess(pi.hProcess, 99); }
    GetExitCodeProcess(pi.hProcess, &code);
    if (copied != GetClipboardSequenceNumber()) SAY("== FAIL: the clipboard was changed\n");
    SAY("== ended with %lu\n", code);
    return 0;
}
