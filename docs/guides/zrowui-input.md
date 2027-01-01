This guide covers what a person does with a hand: scroll, press keys, open a menu, carry something from one place to another. The engine does most of it. You say what should happen.

## A menu and a shortcut

```blood app/guide_examples/input.blood#menu
```

- `anchored_to` puts the menu under the button with that id, and keeps it inside the window.
- `on_top` draws it over everything, even when the parent cuts off its children.
- `on_dismiss` sends its message when somebody presses outside or hits Escape.
- `on_key("Mod+S", …)` is Command on a Mac and Control elsewhere.

The menu exists only while `s.open` is true. That is all there is to opening and closing it.

## Scrolling

`scroll_area` scrolls by itself, with momentum and a scroll bar. Do not keep the position in your state.

```blood app/guide_examples/input.blood#scroll
```

The area needs a limit, or it grows as tall as its content and there is nothing to scroll. `flex_grow(1.0f32).flex_basis(0.0f32).min_height(0.0f32)` means "the room that is left". A fixed `height` works too.

| You want | Add |
| --- | --- |
| Stay at the end while text comes in | `follow_end()` on the area |
| Keep the chosen row in sight | `keep_in_view(chosen)` on every row |
| Fade the edge where there is more | `edge_fade(…)` in the style |
| Know where the reader is | `on_scroll(message)` |

A trackpad gesture normally stays with one area until the momentum stops. If your host moves a list itself, call `sess.take_wheel(list_id, ev)` before handling the wheel. When it returns true, move the list and call `sess.note_wheel()`. Otherwise call `sess.feed(ev)`. Inside this list the next movement at an edge goes to the nearest parent that can scroll in that direction.

## Drag and drop

The source says what it carries, and the target says what it takes. The word `"card"` is yours.

```blood app/guide_examples/input.blood#drag
```

The data of the source arrives in `ev.value`. A press that moves less than four points stays a click. Files dragged in from Finder, Explorer or Wayland arrive at `.drop_target(zrowui_ui.OS_FILES)` with newline-separated paths in `ev.drag_data`.

## Integrated title bar

Set `.with_integrated_titlebar(46.0f32)` on `AppConfig` or `Window` so your view draws behind transparent window controls. Pad by `screen.caption.left` and `screen.caption.right`, and put `.window_drag(true)` on the bar so empty space moves the window.

```blood app/guide_examples/input.blood#titlebar
```

To get the event next to the message, start the app with `run_events`. The `true` at the end of `update` means that the event was taken and goes no further.

## Keyboard only

Buttons and fields are reached with Tab without any work. `autofocus()` puts the cursor into a field when it appears, `with_focus_trap(true)` keeps Tab inside a dialog, and `roving` makes a group of tabs one stop with the arrow keys inside.

A terminal or a code editor wants Tab for itself. Put `takes_tab()` on it, and Tab comes to `on_key_down` like any other key. Return `true` to keep it. Return `false` and the focus moves on as usual. Leave people a way out, for example Escape and then Tab, or someone without a mouse is stuck there.

## If something is off

- **It does not scroll.** The area has no limit, see above.
- **A list flickers under the pointer.** `on_hover_end` of one row can come after `on_hover` of the next. Clear only the row that the message names.
- **Typing triggers a shortcut.** A key that `update` takes types no text. Return `false` for keys you do not want.
