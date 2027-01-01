#!/usr/bin/python3
"""Checks what the file dialogs of Linux (pkg/zrowui_ui/c/linux_desktop.c) ask of the desktop portal. No dialog opens.

    /usr/bin/python3 tools/linux/chooser_check.py

It makes a bus of its own and plays the portal on it, so it never reaches the desktop of whoever is logged in. Needs gcc, dbus-run-session and
python3 with dbus and gi."""
import ctypes as C, json, os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SRC, HOST = ROOT + "/pkg/zrowui_ui/c", ROOT + "/pkg/host/c"
PORTAL = "org.freedesktop.portal."
BUS = """<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN" "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>session</type><listen>unix:dir=%s</listen>
<policy context="default"><allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/></policy></busconfig>"""
GLOB, MIME = 0, 1

MANY_EXTS = [f".t{i:02d}" for i in range(33)]
MANY_GLOBS = [(GLOB, f"*.[tT]{i:02d}") for i in range(33)]

# What the app asks, the method of the portal, expected filter (None: no filters at all), and expected extra options.
CASES = [
    ("a type and an ending", {"PickFile": {"types": ["video/mp4", ".json"], "many": False}}, "OpenFile", ("video/mp4, *.json", [(MIME, "video/mp4"), (GLOB, "*.[jJ][sS][oO][nN]")]), {"multiple": False}),
    ("a family of types, and many files", {"PickFile": {"types": ["image/*"], "many": True}}, "OpenFile", ("image/*", [(MIME, "image/*")]), {"multiple": True}),
    ("an ending with two dots and a digit", {"PickFile": {"types": [".tar.7z"], "many": False}}, "OpenFile", ("*.tar.7z", [(GLOB, "*.[tT][aA][rR].7[zZ]")]), {}),
    ("letters that are no ASCII", {"PickFile": {"types": [".фon"], "many": False}}, "OpenFile", ("*.фon", [(GLOB, "*.ф[oO][nN]")]), {}),
    ("where to save", {"SaveFile": {"name": "out.mp4", "start": "/tmp", "types": [".mp4"]}}, "SaveFile", ("*.mp4", [(GLOB, "*.[mM][pP]4")]), {"current_name": "out.mp4", "current_folder": b"/tmp\0"}),
    ("what is no type is left out", {"PickFile": {"types": ["", ".", "json", ".md"], "many": False}}, "OpenFile", ("*.md", [(GLOB, "*.[mM][dD]")]), {}),
    ("malformed MIME and glob metacharacters are left out", {"PickFile": {"types": ["/", "image/", "/png", "a/b/c", "*/png", "!/png", "image/.", "a" * 128 + "/png", "text/plain; charset=utf-8", "bad type/x", ".*", "..", ".a[b]", ".a?", ".a b", "image/svg+xml", ".md"], "many": False}}, "OpenFile", ("image/svg+xml, *.md", [(MIME, "image/svg+xml"), (GLOB, "*.[mM][dD]")]), {}),
    ("embedded NUL in any-file token does not disable filters", {"PickFile": {"types": [".md", "*/*\u0000junk"], "many": False}}, "OpenFile", ("*.md", [(GLOB, "*.[mM][dD]")]), {}),
    ("any file after 32 entries still disables filters", {"PickFile": {"types": [".md"] * 32 + ["*/*"], "many": False}}, "OpenFile", None, {}),
    ("more than 32 types are all kept", {"PickFile": {"types": MANY_EXTS, "many": False}}, "OpenFile", (", ".join("*" + e for e in MANY_EXTS), MANY_GLOBS), {}),
    ("nothing that is a type", {"PickFile": {"types": ["", "json"], "many": False}}, "OpenFile", None, {}),
    ("any file", {"PickFile": {"types": [], "many": False}}, "OpenFile", None, {}),
    ("any file beside a type", {"PickFile": {"types": [".md", "*/*"], "many": False}}, "OpenFile", None, {}),
    ("any place to save", {"SaveFile": {"name": "a", "start": "", "types": []}}, "SaveFile", None, {"current_name": "a"}),
    ("a folder", {"PickFolder": {"start": "/tmp", "can_create": True}}, "OpenFile", None, {"directory": True, "current_folder": b"/tmp\0"}),
    ("a file with start, prompt, message and window_id", {"PickFile": {"types": [".md"], "many": True, "start": "/tmp", "window_id": 7, "prompt": "Attach", "message": "Choose files"}}, "OpenFile", ("*.md", [(GLOB, "*.[mM][dD]")]), {"multiple": True, "current_folder": b"/tmp\0", "accept_label": "Attach", "_title": "Choose files"}),
    ("a folder with prompt, message and window_id", {"PickFolder": {"start": "/tmp", "can_create": True, "window_id": 7, "prompt": "Open", "message": "Choose folder"}}, "OpenFile", None, {"directory": True, "current_folder": b"/tmp\0", "accept_label": "Open", "_title": "Choose folder"}),
]


def inside(tmp):
    import dbus, dbus.mainloop.glib, dbus.service
    from gi.repository import GLib

    assert os.environ["DBUS_SESSION_BUS_ADDRESS"].startswith(f"unix:path={tmp}/"), "not our bus"
    dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    name = dbus.service.BusName(PORTAL + "Desktop", bus)
    loop, asked = GLib.MainLoop(), []

    class Request(dbus.service.Object):
        @dbus.service.signal(PORTAL + "Request", signature="ua{sv}")
        def Response(self, status, results): pass

    class Desktop(dbus.service.Object):
        def take(self, method, title, options):
            asked.append((method, title, options))
            request = Request(bus, f"/request/{len(asked)}")
            if len(asked) == 1:
                # 0: picked a file with a percent-encoded space.
                results = dbus.Dictionary({"uris": dbus.Array(["file:///tmp/a%20b.md"], signature="s")}, signature="sv")
                GLib.timeout_add(20, lambda: request.Response(0, results))
            else:
                # 1: the person left the dialog.
                GLib.timeout_add(20, lambda: request.Response(1, dbus.Dictionary({}, signature="sv")))
            return dbus.ObjectPath(f"/request/{len(asked)}")

        @dbus.service.method(PORTAL + "FileChooser", in_signature="ssa{sv}", out_signature="o")
        def OpenFile(self, parent, title, options): return self.take("OpenFile", title, options)

        @dbus.service.method(PORTAL + "FileChooser", in_signature="ssa{sv}", out_signature="o")
        def SaveFile(self, parent, title, options): return self.take("SaveFile", title, options)

    desktop = Desktop(bus, "/org/freedesktop/portal/desktop")
    lib = C.CDLL(tmp + "/chooser.so")
    lib.zlx_desktop_ask.restype, lib.zlx_desktop_ask.argtypes = C.c_int32, [C.c_uint64, C.c_char_p, C.c_size_t]
    lib.zh_poll.restype = C.c_int32
    lib.zh_poll.argtypes = [C.POINTER(C.c_uint32), C.POINTER(C.c_uint32), C.c_size_t, C.POINTER(C.c_float), C.c_size_t, C.POINTER(C.c_uint64), C.c_char_p, C.c_size_t, C.POINTER(C.c_uint32)]
    lib.zh_text.restype = C.c_int32
    lib.zh_text.argtypes = [C.c_char_p, C.c_size_t, C.POINTER(C.c_uint32)]
    def pop_answer():
        win, u, f, ts, chars, clen = C.c_uint32(), (C.c_uint32 * 8)(), (C.c_float * 4)(), C.c_uint64(), C.create_string_buffer(16), C.c_uint32()
        ev = lib.zh_poll(C.byref(win), u, 8, f, 4, C.byref(ts), chars, 16, C.byref(clen))
        buf, tlen = C.create_string_buffer(4096), C.c_uint32()
        lib.zh_text(buf, len(buf), C.byref(tlen))
        return ev, u[0] | (u[1] << 32), u[2], buf.raw[:tlen.value].decode()
    bad = 0
    for i, (what, ask, method, wanted, extra) in enumerate(CASES):
        text = json.dumps(ask, ensure_ascii=False).encode()
        before = len(asked)
        answer, timed_out = [], []
        def poll_until_answered():
            while True:
                ev, aid, status, body = pop_answer()
                if ev != 26:
                    return True
                if aid != i + 1:
                    continue
                answer.append((ev, aid, status, body))
                loop.quit()
                return False
        def on_timeout():
            timed_out.append(True)
            loop.quit()
            return False
        poller = GLib.timeout_add(10, poll_until_answered)
        late = GLib.timeout_add(5000, on_timeout)
        if lib.zlx_desktop_ask(i + 1, text, len(text)) == 0:
            loop.run()
        if not answer:
            GLib.source_remove(poller)
        if not timed_out:
            GLib.source_remove(late)
        got = "the portal was not asked"
        if len(asked) > before:
            used, title, options = asked[-1]
            got = None
            if "filters" in options:
                f = options["filters"]
                got = f"{len(f)} filters of {f.signature}"
                if len(f) == 1 and f.signature == "(sa(us))": got = (str(f[0][0]), [(int(k), str(v)) for k, v in f[0][1]])
            if used != method: got = f"{used} with {got}"
            for k, expected in extra.items():
                if k == "_title":
                    if str(title) != expected:
                        got = f"title={str(title)!r} (wanted {expected!r})"
                        break
                    continue
                if k not in options:
                    got = f"missing {k}"
                    break
                actual = bytes(options[k]) if isinstance(expected, bytes) else bool(options[k]) if isinstance(expected, bool) else str(options[k])
                if actual != expected:
                    got = f"{k}={actual!r} (wanted {expected!r})"
                    break
            if got == wanted:
                if not answer:
                    got = "timed out waiting for answer"
                else:
                    ev, aid, status, body = answer[0]
                    want_status = 0 if i == 0 else 2
                    if ev != 26 or aid != i + 1 or status != want_status:
                        got = f"answer ev={ev} id={aid} status={status} body={body!r}"
                    elif i == 0 and json.loads(body)["Files"]["files"][0]["path"] != "/tmp/a b.md":
                        got = f"bad decoded path in {body!r}"
        good = got == wanted
        bad += not good
        print(f"ok    {what}" if good else f"FAIL  {what}: wanted {wanted}, got {got}")
    print(f"{len(CASES) - bad} of {len(CASES)} are right")
    return 1 if bad else 0


if len(sys.argv) == 3 and sys.argv[1] == "inside":
    sys.exit(inside(sys.argv[2]))
tmp = tempfile.mkdtemp(prefix="zrowui-chooser-check-")
try:
    names = ["host_linux", "linux_input", "linux_frame", "linux_desktop", "linux_windows", "ui_host_shim"]
    subprocess.run(["gcc", "-std=gnu11", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-o", tmp + "/chooser.so", "-I", SRC, "-I", HOST,
                    *[f"{SRC}/{n}.c" for n in names], *[f"{HOST}/{n}.c" for n in ("zh_core", "zh_motion", "zh_cpu_boot")], "-ldl", "-lm", "-lpthread"], check=True)
    with open(tmp + "/bus.conf", "w") as f:
        f.write(BUS % tmp)
    env = {"PATH": os.environ["PATH"], "HOME": tmp, "XDG_RUNTIME_DIR": tmp, "LANG": "C.UTF-8", "PYTHONDONTWRITEBYTECODE": "1"}
    sys.exit(subprocess.run(["dbus-run-session", "--config-file=" + tmp + "/bus.conf", "--", sys.executable, os.path.abspath(__file__), "inside", tmp], env=env, timeout=90).returncode)
finally:
    shutil.rmtree(tmp, True)
