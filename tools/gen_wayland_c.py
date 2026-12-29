#!/usr/bin/env python3
"""Writes pkg/zrowui_ui/c/wl_tables.h: the Wayland protocols that the window of Linux speaks, as the tables libwayland-client wants them.

With them in the package an app builds on a machine without the headers of Wayland. Needs the XML files of the packages libwayland-dev and wayland-protocols:

  python3 tools/gen_wayland_c.py /usr/share
"""
import os
import sys
import xml.etree.ElementTree as ET

FILES = [
    "wayland/wayland.xml", "wayland-protocols/stable/xdg-shell/xdg-shell.xml", "wayland-protocols/stable/viewporter/viewporter.xml",
    "wayland-protocols/staging/fractional-scale/fractional-scale-v1.xml", "wayland-protocols/staging/cursor-shape/cursor-shape-v1.xml",
    "wayland-protocols/unstable/xdg-decoration/xdg-decoration-unstable-v1.xml", "wayland-protocols/unstable/text-input/text-input-unstable-v3.xml",
    "wayland-protocols/staging/xdg-activation/xdg-activation-v1.xml",
]
WANTED = [
    "wl_registry", "wl_callback", "wl_compositor", "wl_surface", "wl_region", "wl_subcompositor", "wl_subsurface", "wl_shm", "wl_shm_pool", "wl_buffer", "wl_output",
    "wl_seat", "wl_pointer", "wl_keyboard", "wl_touch", "wl_data_device_manager", "wl_data_device", "wl_data_source", "wl_data_offer",
    "xdg_wm_base", "xdg_surface", "xdg_toplevel", "wp_viewporter", "wp_viewport", "wp_fractional_scale_manager_v1", "wp_fractional_scale_v1",
    "wp_cursor_shape_manager_v1", "wp_cursor_shape_device_v1", "zxdg_decoration_manager_v1", "zxdg_toplevel_decoration_v1",
    "zwp_text_input_manager_v3", "zwp_text_input_v3", "xdg_activation_v1", "xdg_activation_token_v1",
]
LETTER = {"int": "i", "uint": "u", "fixed": "f", "string": "s", "object": "o", "new_id": "n", "array": "a", "fd": "h"}


def message(m):
    since = int(m.get("since", "1"))
    sig, types = str(since) if since > 1 else "", []
    for a in m.findall("arg"):
        kind, iface = a.get("type"), a.get("interface")
        if kind == "new_id" and not iface:
            sig += "su"
            types += [None, None]
        sig += ("?" if a.get("allow-null") == "true" else "") + LETTER[kind]
        types.append(iface if iface in WANTED else None)
    return m.get("name"), sig, types


found = {}
for f in FILES:
    for i in ET.parse(os.path.join(sys.argv[1], f)).getroot().findall("interface"):
        found[i.get("name")] = i

out = ["// Written by tools/gen_wayland_c.py from the XML files of Wayland and wayland-protocols (MIT licence). Do not edit.", "#ifndef ZROWUI_WL_TABLES_H", "#define ZROWUI_WL_TABLES_H", "",
       "#include <stddef.h>", "#include <stdint.h>", "",
       "struct wl_interface;", "struct wl_message { const char *name; const char *signature; const struct wl_interface **types; };",
       "struct wl_interface { const char *name; int version; int method_count; const struct wl_message *methods; int event_count; const struct wl_message *events; };", ""]
out += [f"extern const struct wl_interface zlx_{n};" for n in WANTED] + ["", "// Requests, and events with EV.", "enum {"]
for n in WANTED:
    row = [f"{n}_{m.get('name')} = {k}" for k, m in enumerate(found[n].findall("request"))]
    row += [f"{n}_EV_{m.get('name')} = {k}" for k, m in enumerate(found[n].findall("event"))]
    if row:
        out.append("    " + ", ".join(row) + ",")
out += ["};", "", "#ifdef ZLX_TABLES"]
for n in WANTED:
    counts = {}
    for tag, label in (("request", "requests"), ("event", "events")):
        ms = [message(m) for m in found[n].findall(tag)]
        counts[label] = len(ms)
        if not ms:
            continue
        for name, sig, types in ms:
            if types:
                row = ", ".join(f"&zlx_{t}" if t else "NULL" for t in types)
                out.append(f"static const struct wl_interface *t_{n}_{label}_{name}[] = {{ {row} }};")
        out.append(f"static const struct wl_message m_{n}_{label}[] = {{")
        out += [f'    {{ "{name}", "{sig}", {f"t_{n}_{label}_{name}" if types else "NULL"} }},' for name, sig, types in ms]
        out.append("};")
    req = f"m_{n}_requests" if counts["requests"] else "NULL"
    ev = f"m_{n}_events" if counts["events"] else "NULL"
    out.append(f'const struct wl_interface zlx_{n} = {{ "{n}", {found[n].get("version")}, {counts["requests"]}, {req}, {counts["events"]}, {ev} }};')
out += ["#endif", "", "#endif", ""]
here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
open(os.path.join(here, "pkg/zrowui_ui/c/wl_tables.h"), "w").write("\n".join(out))
