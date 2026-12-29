---
name: zrowui-tray
description: Menu bar (tray) icon of a zrowui app in Blood, the window of its own views that hangs from it, and the badge on the app icon and on the tray icon. Use when an app should have a tray icon, a tray menu, a custom tray window, a Dock or home screen badge, or an unread count. For the views inside the window see zrowui-style.
---

# Tray, its window, and badges

## Icon and menu

```blood
let tray = zrowui_ui.Tray.create(zrowui_ui.TrayConfig.new()
    .tooltip("Acme").icon(zrowui_services.TrayIcon.rgba(36u32, 36u32, pixels, true))   // true: a template, the menu bar colours it
    .menu([zrowui_services.TrayMenuEntry.action(1u32, "Quit")])
    .click_mode(.Flyout))?                                                              // needs { zrowui_platform_macos.MacosC }
```

| `click_mode` | A left click |
| --- | --- |
| `.Menu` | opens the menu |
| `.Flyout`, `.Custom` | comes as `TrayEvent.Click { kind, bounds, .. }`; so does a right click, answer that with `tray.popup(0u64)` |

Drain `tray.poll_event()` once per turn. `Tray.mock(config)` is the same thing without a window server, for tests.

## A window of your own views

`TrayPanel<Msg>` has a session of its own beside the one of the main window:

```blood
let panel = zrowui_ui.TrayPanel.create<Msg>(zrowui_ui.FlyoutConfig.default(340.0f32, 200.0f32), view(state))?   // once, nothing shows yet
// a left click:
let _ = panel.toggle(bounds, height, view(state))
// every turn of the loop:
let told = panel.poll { move msg, move _event => { update(mut state, move msg); true } }
if told || changed { panel.show(view(state), height) }
panel.draw()
// the end:
panel.close()
```

- It is a panel that does not make the app active. A press outside, Escape and a second click on the icon put it away: ask `is_open()` after `poll`.
- The window is clear and the system's shadow follows what is drawn. The root view draws the ground and its corners, and no shadow of its own.
- You give the height. Take it from the state, or from `panel.sess.box_of_test_id("...")` after a frame.
- While `panel.wants_frame()` the loop must not sleep longer than a frame.
- It needs a loop you run yourself (`loop_pump_step`); `run` has one window, and `run_windows` shows no tray yet.

## Notification clicks on macOS

Call `zrowui_ui.desktop_notify_listen()` before `desktop_loop_pump_begin` to receive clicks on earlier notifications. Listening does not ask for permission.
After authorization, use `desktop_notify_post_to(title, body, destination, token)`. Put a stable destination in the notification (1 to 4096 UTF-8 bytes), not an index into a window or a list.
Drain `desktop_app_event()` each turn. `.Notified { token, answer }` reports the post. Only a click produces `.NotificationOpened(destination)`. A dismissal does not.

## Badges

One value for both icons. Say what it means, and each system shows the closest it can:

```blood
let badge: zrowui_window.Badge = if waiting > 0u32 { .Count(waiting) } else if news { .Dot } else { .None }
let _ = zrowui_ui.set_app_badge(badge)   // the icon of the app
let _ = tray.set_badge(badge)            // the icon in the menu bar: a number beside it, a dot at its corner
```

`Badge` is `.None`, `.Dot`, `.Count(n)` (0 is none, over 99 is "99+") or `.Text(str)`. A number may become a dot; a dot never becomes a number.

| Package | Shows | `app_badge_set` |
| --- | --- | --- |
| `zrowui_platform_macos` | dot, number, text | `(badge)` |
| `zrowui_platform_windows` | dot, number (`ITaskbarList3::SetOverlayIcon`) | `(badge)` |
| `zrowui_platform_ios` | number, after the person allowed badges | `(badge)`, iOS 16 |
| `zrowui_platform_wasm` | dot, number, for an installed app | `(mut host, badge)`; the page implements `set_app_badge` |
| `zrowui_platform_linux` | number | `LinuxBadgeState.set(badge)` keeps the state; sending it over D-Bus is the host's |
| `zrowui_platform_android` | nothing by itself: the launcher counts notifications | none |

`APP_BADGE_CAPS` of a package is this table in code. What one system alone has stays in its package: `zrowui_platform_macos.dock_bounce`, the progress in `LinuxBadgeState`.
