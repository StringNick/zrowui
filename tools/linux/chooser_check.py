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

# What the app asks, the method of the portal, and the rules that have to come with it. None: no filters at all.
CASES = [
    ("a type and an ending", {"PickFile": {"types": ["video/mp4", ".json"], "many": False}}, "OpenFile", ("video/mp4, *.json", [(MIME, "video/mp4"), (GLOB, "*.[jJ][sS][oO][nN]")])),
    ("a family of types, and many files", {"PickFile": {"types": ["image/*"], "many": True}}, "OpenFile", ("image/*", [(MIME, "image/*")])),
    ("an ending with two dots and a digit", {"PickFile": {"types": [".tar.7z"], "many": False}}, "OpenFile", ("*.tar.7z", [(GLOB, "*.[tT][aA][rR].7[zZ]")])),
    ("letters that are no ASCII", {"PickFile": {"types": [".фon"], "many": False}}, "OpenFile", ("*.фon", [(GLOB, "*.ф[oO][nN]")])),
    ("where to save", {"SaveFile": {"name": "out.mp4", "start": "/tmp", "types": [".mp4"]}}, "SaveFile", ("*.mp4", [(GLOB, "*.[mM][pP]4")])),
    ("what is no type is left out", {"PickFile": {"types": ["", ".", "json", ".md"], "many": False}}, "OpenFile", ("*.md", [(GLOB, "*.[mM][dD]")])),
    ("nothing that is a type", {"PickFile": {"types": ["", "json"], "many": False}}, "OpenFile", None),
    ("any file", {"PickFile": {"types": [], "many": False}}, "OpenFile", None),
    ("any file beside a type", {"PickFile": {"types": [".md", "*/*"], "many": False}}, "OpenFile", None),
    ("any place to save", {"SaveFile": {"name": "a", "start": "", "types": []}}, "SaveFile", None),
    ("a folder", {"PickFolder": {"start": "/tmp", "can_create": True}}, "OpenFile", None),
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
        def take(self, method, options):
            asked.append((method, options))
            request = Request(bus, f"/request/{len(asked)}")
            # 1: the person left the dialog.
            GLib.timeout_add(20, lambda: request.Response(1, dbus.Dictionary({}, signature="sv")))
            GLib.timeout_add(60, loop.quit)
            return dbus.ObjectPath(f"/request/{len(asked)}")

        @dbus.service.method(PORTAL + "FileChooser", in_signature="ssa{sv}", out_signature="o")
        def OpenFile(self, parent, title, options): return self.take("OpenFile", options)

        @dbus.service.method(PORTAL + "FileChooser", in_signature="ssa{sv}", out_signature="o")
        def SaveFile(self, parent, title, options): return self.take("SaveFile", options)

    desktop = Desktop(bus, "/org/freedesktop/portal/desktop")
    lib = C.CDLL(tmp + "/chooser.so")
    lib.zlx_desktop_ask.restype, lib.zlx_desktop_ask.argtypes = C.c_int32, [C.c_uint64, C.c_char_p, C.c_size_t]
    bad = 0
    for i, (what, ask, method, wanted) in enumerate(CASES):
        text = json.dumps(ask, ensure_ascii=False).encode()
        before = len(asked)
        late = GLib.timeout_add(5000, loop.quit)
        if lib.zlx_desktop_ask(i + 1, text, len(text)) == 0:
            loop.run()
        if len(asked) > before:
            GLib.source_remove(late)
        got = "the portal was not asked"
        if len(asked) > before:
            used, options = asked[-1]
            got = None
            if "filters" in options:
                f = options["filters"]
                got = f"{len(f)} filters of {f.signature}"
                if len(f) == 1 and f.signature == "(sa(us))": got = (str(f[0][0]), [(int(k), str(v)) for k, v in f[0][1]])
            if used != method: got = f"{used} with {got}"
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
