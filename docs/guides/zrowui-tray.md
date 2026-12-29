An app can put an icon in the menu bar, with a menu or a small window of its own, and show a number on its Dock icon.

## An app that lives in the menu bar

You say what the icon looks like the same way you say what is in a window: `tray` returns it from the state. When the state changes, the icon and its menu change with it.

```blood app/guide_examples/tray.blood#tray
```

Show it with `run_windows<Timer, TimerWin, TimerMsg>(timer)`. The picture is raw pixels. The `true` after them makes it a template: the system colors it for a light or a dark menu bar.

An app with an icon goes on when its last window closes. It ends when you call `desk.quit()`, so give the menu an item that does. Linux and Windows show no icon in `run_windows` yet, and there such an app ends with its last window.

## A window under the icon

`under_tray` hangs a window from the icon. It has no frame and does not take the place of the app the person works in. A press outside and Escape come to `closed`, where you take it out of the state. A click on the icon sends the message you gave to `on_click`, so the same click opens and closes it.

The window has no background. Your view draws it, with its round corners, and the system adds the shadow. Another size in `windows` makes the open window larger or smaller.

Without `on_click` a click opens the menu. With it, the menu comes with the other button of the mouse.

## A number on the icon

```blood app/guide_examples/tray.blood#badge
```

`Badge` can be a number, a dot or a short text. Systems differ in what they show, so each shows the closest it can. `TrayLook.badge` does the same for the icon in the menu bar.

| System | On the app icon |
| --- | --- |
| macOS | a dot, a number or text |
| Windows | a dot or a number |
| iOS | a number, once the person has allowed it |
| Android | nothing by itself, the launcher counts notices |

## Test it

`WindowStage` plays the app without a screen, with an icon that is made up.

```blood app/guide_examples/guide_tests.blood#tray
```
