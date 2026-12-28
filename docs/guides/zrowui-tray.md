An app can put an icon in the menu bar, with a menu or a small window of its own, and show a number on its Dock icon.

## An icon with a menu

```blood app/guide_examples/tray.blood#tray
```

The picture is raw pixels, here 36 by 36, which is 18 points on a sharp screen. The `true` after the pixels makes it a template: the system colors it for a light or a dark menu bar.

The tray does not call you. You ask it with `poll_event` once in each turn of your loop. `run` has no place for that, so an app with a tray runs its own loop with `loop_pump_step`.

## A window under the icon

With `click_mode(.Flyout)` a click arrives as an event, and you show a `TrayPanel`. It is a window made of the same views as the rest of your app. You give it a height and open it with `toggle`. A press outside, Escape or a second click on the icon closes it.

The panel has no background. Your view draws it, with its round corners, and the system adds the shadow.

## A number on the icon

```blood app/guide_examples/tray.blood#badge
```

`Badge` can be a number, a dot or a short text. Systems differ in what they show, so each shows the closest it can. `tray.set_badge` does the same for the icon in the menu bar.

| System | On the app icon |
| --- | --- |
| macOS | a dot, a number or text |
| Windows | a dot or a number |
| iOS | a number, once the person has allowed it |
| Android | nothing by itself, the launcher counts notices |

## Test it

`Tray.mock` takes the same config and needs no menu bar, so a test can check your menu and your events.
