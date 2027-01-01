# TSX prop -> Blood builder

For porting zrow2 components to `zrowui_ui`. Names and signatures here are final.
Status: **ok** works on main; **next** the name is reserved and does not compile yet.
A row turns to `ok` in the same commit that lands the code and its test.

`V` is a `View<Msg>` method, `S` a `Style` method. All builders take `move self` and return it.

## Events: a plain message, with the event beside it

A handler stores a message, never a closure. What happened arrives next to it as a `UiEvent`.

```blood
row<Msg>(style, kids)
    .with_test_id("row-3")
    .on_click(.Open { id: 3u64 })
    .on_context_menu(.Menu { id: 3u64 })   // position: ev.x, ev.y
    .on_key_down(.RowKey { id: 3u64 })     // key: ev.key, ev.shift, ev.meta ...

// true = handled: a key stops here. false = it goes on to the parent.
fn update(mut st: State, move msg: Msg, move ev: UiEvent) -> bool {
    match msg {
        .RowKey { id } => {
            if ev.key != "Delete" { return false }
            st.remove(id)
            true
        }
        _ => true,
    }
}

// Host loop. Ask for one at a time, the next one depends on the answer.
while sess.next_delivery() is .Some(d) {
    let zrowui_ui.Delivery { msg, event } = move d
    if update(mut st, move msg, move event) { sess.mark_handled() }
}
```

`UiEvent` is one flat struct; fields that do not apply are zero or empty:

| Fields | Set for |
|---|---|
| `kind: On`, `target_id: str` (test id of the node that owns the handler) | all |
| `x y` window, `local_x local_y` in the node, `box_x box_y box_w box_h` | pointer, click, context menu |
| `button` (0 left, 1 right, 2 middle), `buttons` held (1 left, 2 right, 4 middle, added up), `click_count`, `cancelled` | pointer, click |
| `shift ctrl alt meta` | pointer, key, wheel |
| `key` (`"Enter"`, `"ArrowDown"`, `"a"`), `code: u32`, `repeat`, `from_text_field` | key |
| `from_keyboard` (Menu key, Shift+F10: open at the node, not at `x y`) | context menu |
| `value` (whole field, or the typed text for `on_text_input`), `sel_start`, `sel_end` in UTF-8 bytes | input, text input, submit, selection change |
| `box_x box_y box_w box_h` | layout (relative to the parent), window layout |
| `scroll_x scroll_y max_x max_y view_w view_h at_start at_end` | scroll, scroll edge |
| `delta_x delta_y` in points, positive scrolls down; `precise` (trackpad), `momentum` (fingers are off it) | wheel; drag move has the deltas only |
| `drag_kind drag_data` | drag, drop |
| `first end` | list range |

`V.map` lifts a child view into the parent's message type, with every handler. The event needs no mapping: pass `ev` to the child's `update`.

```blood
composer.view(st).map<ComposerMsg, Msg>({ m => Msg.Composer { m: m.clone() } })
// A closure cannot capture locals in Blood 0.0.19; hand them in as `env`:
card.view(c).map_env<CardMsg, Msg, u64>(id, { id, m => Msg.Card { id: id, m: m.clone() } })
```

| TSX | Blood | Status |
|---|---|---|
| `onPress` | V `.on_click(msg)` | ok |
| `onPointerDown` / `onPointerUp` | V `.on_pointer_down(msg)` / `.on_pointer_up(msg)` (old names `on_press_down/up`) | ok |
| `onPointerMove` | V `.on_pointer_move(msg)` | ok |
| `onPointerEnter` / `onPointerLeave` | V `.on_hover(msg)` / `.on_hover_end(msg)` | ok |
| double click | V `.on_double_click(msg)`, or `ev.click_count` | ok |
| `onContextMenu` | V `.on_context_menu(msg)`, nearest ancestor gets it | ok |
| `onPressOutside` | V `.on_press_outside(msg)` | ok |
| `onKeyDown` / `onKeyUp` | V `.on_key_down(msg)` / `.on_key_up(msg)`, bubbles until handled | ok |
| `if (e.key === "Escape")` | V `.on_key("Escape", msg)`, `.on_key("Meta+Shift+K", msg)`: exact chord, always handled | ok |
| text typed into a view that draws its own | V `.with_focusable(true).on_text_input(msg)`: `ev.value`, any script, dead keys and long inserts whole. A key that `update` handled types nothing; Enter, Tab and arrows come as keys only | ok |
| `onFocus` / `onBlur` | V `.on_focus(msg)` / `.on_blur(msg)` | ok |
| `onInput` (TextField) | V `.on_change(msg)`, whole text in `ev.value` | ok |
| `onSubmit` | V `.on_submit(msg)` on the field or around it: `ev.value`; not while an input method composes | ok |
| `onSelectionChange` | V `.on_selection_change(msg)`: `ev.sel_start`, `ev.sel_end` | ok |
| `onLayout` / `onLayoutInWindow` | V `.on_layout(msg)` / `.on_window_layout(msg)`: once, then on change | ok |
| `onScroll` / `onScrollEdge` | V `.on_scroll(msg)` / `.on_scroll_edge(msg)` | ok |
| `onWheel` | V `.on_wheel(msg)` | ok |
| `View.map` | V `.map<A, B>(f)`, `.map_env<A, B, E>(env, f)` | ok |

## Identity and semantics

| TSX | Blood | Status |
|---|---|---|
| `testID` | V `.with_test_id("save")`, also the id used by anchors, focus and the test driver | ok |
| `key` in a list | V `.with_key("row-3")` | ok |
| `semantics={{role, label}}` | V `.with_ax_role(id)`, `.with_role("button")`, `.with_ax_label("Save")` | ok |
| `semantics={{selected, checked, expanded, busy...}}` | V `.with_state(.Selected, on)`: drives `when` and accessibility | ok |
| `disabled` | V `.with_disabled(on)` | ok |
| `focusable` | V `.with_focusable(on)` | ok |
| `vector`, `tintColor` | V `.with_vector(key, bytes, tint)`; S `.tint_color(c)` | ok |

## State styles

`When` is `Selected Checked Mixed Expanded Invalid Busy Pinned Hovered FocusWithin Focused FocusVisible Pressed Dragging Disabled`. Later in this list wins over earlier. Any style property may be used.

| TSX | Blood | Status |
|---|---|---|
| `when={{hovered: {...}}}` | V `.when(.Hovered, Style.new()...)` | ok |
| `group="row"` on the ancestor | V `.group("row")` | ok |
| `when={{group: {row: {hovered: {...}}}}}` | V `.when_group("row", .Hovered, Style.new()...)` | ok |
| colour, border, opacity only | S `.hover_bg(c)`, `.press_bg(c)`, `.focus_border(c)`, `.hover(StateOverride)` | ok |

Pointer events after a press go to the pressed node until the release, outside it and outside the window too.

### A window loop of your own

`run_events(config, state, view, update)` is the loop above in a window. A host with its own loop calls the same parts:

```blood
let bufs = zrowui_ui.NativeBuffers.new()             // once
loop () {                                            // each turn
    let ev = sess.poll_native(host_handle, mut bufs) // keys, text, pointer and wheel go into the engine
    while sess.next_delivery() is .Some(d) { ... }   // as above
    if ev == .None { break }                         // also .Close, .Resize, .Frame
}
sess.sync_native_window(host_handle, win_id)         // input method on or off, cursor
```

Do not also call `dispatch_pointer`, `dispatch_key` or write `engine.scrolls`. A wheel needs no message: the engine moves the area under the pointer, draw a frame.

## Style

Already there under the obvious name: flex, align, justify, gap, `width height min_* max_*`, `padding`, `padding_xy(x, y)`, `padding_tblr`, `margin*`, `position top right bottom left`, `z_index`, `background_color`, `border(w, c)`, `border_radius`, `shadow`, `opacity`, `overflow`, `color`, `font_*`, `text_align`, `line_height`, `letter_spacing`, `max_lines`, `ellipsis`, `no_wrap`, `cursor`, `mono`, `aspect_ratio`.

| TSX | Blood (S) | Status |
|---|---|---|
| `width: "50%"`, `minWidth: "100%"`, `left: "50%"` | `.width_pct(50.0f32)`, `.min_width_pct`, `.max_width_pct`, `.height_pct`, `.min_height_pct`, `.max_height_pct`, `.left_pct`, `.top_pct`, `.right_pct`, `.bottom_pct`, `.flex_basis_pct` | ok |
| `inset: 0` | `.inset(0.0f32)` | ok |
| `paddingLeft`, `marginTop`, ... | `.padding_left(v)` ... `.margin_top(v)` ... (keeps the other sides) | ok |
| `marginLeft: "auto"` | `.margin_left_auto()`, `.margin_right_auto()`, `.margin_top_auto()`, `.margin_bottom_auto()` | ok |
| `borderBottomWidth/Color` | `.border_top(w, c)`, `.border_right`, `.border_bottom`, `.border_left` | ok |
| `borderTopLeftRadius`, ... | `.border_radius_each(tl, tr, br, bl)` | ok |
| `outline*` | `.outline(width, offset, c)` | ok |
| `transform: [{translateX}, {scale}, {rotate}]` | `.translate(x, y)`, `.scale(v)`, `.scale_xy(x, y)`, `.rotate(degrees)`, `.transform_origin(x, y)` (0..1) | ok, but scale and rotate draw wrong until the raster fix |
| `pointerEvents` | `.pointer_events(.None)`, `.BoxNone`, `.BoxOnly`, `.Auto` | ok |
| `hitSlop` | `.hit_slop(v)` | ok |
| `userSelect`, `selectable` | `.user_select(on)`; on a container V `.selectable()`, see Selecting text | ok |
| `overflowWrap: "anywhere"` | `.overflow_wrap(.Anywhere)`, `.BreakWord`, `.Normal` | ok |
| `whiteSpace: "pre-wrap"` | `.white_space(.PreWrap)`, `.Pre`, `.Normal` | ok |
| `fontVariant: ["tabular-nums"]` | `.tabular_nums()`; others with the paint API | ok |
| `windowDrag` | `.window_drag(on)` | ok |
| `gridTemplateColumns: "repeat(3, 1fr)"` | `.grid_cols(3u32)`; mixed tracks: V `.with_grid_columns([.Fr(1.0f32), .Px(120.0f32), .Auto])` | `grid_cols` ok, mixed next |
| `containerType: "inline-size"` | V `.container()`; without one the window is asked | ok |
| container style (`@container (max-width: 480px)`) | V `.below(480.0f32, Style.new().flex_col())`, `.from(w, s)`, `.between(from, below, s)`, `.hide_below(w)`, `.hide_from(w)` | ok |
| `gridColumn: "span 2"` | `.grid_col_span(2u32)`, `.grid_row_span(2u32)` | ok |
| `textTransform`, `textDecorationLine` | `.text_transform(.Uppercase)`, `.underline(on)`, `.strikethrough(on)` | ok |
| `transition={easeOut(180)}` / in a style | V `.with_transition(Transition.ease_out(180u16))` / S `.transition(...)`; `Transition` is `zrowui_engine.Transition` (`.spring_smooth()`, `.only(MOTION_COLORS)`, `.after(40u16)`, see `pkg/engine/engine_motion_api.blood`) | ok |
| `layoutTransition` | V `.with_layout_transition(Transition.spring_smooth())` | ok |
| `enter={{opacity: 0, y: 8}}` | V `.with_enter(EnterMotion.fade().from_offset(0.0f32, 8.0f32))` (`zrowui_engine.EnterMotion`), with a transition | ok |
| `exit={{opacity: 0}}` | V `.with_exit(ExitMotion.fade(Transition.ease_out(120u16)))` (`zrowui_engine.ExitMotion`) | ok |
| gradients, shadow lists | exposed when the paint API lands; names will be added here | next |

## Font metrics

`sess.font_metrics(Style.new().mono().font_size(13.0f32)) -> Option<FontMetrics>` gives `zero_advance`, `ascent`, `descent`, `line_gap` of the font a style asks for: points, not rounded, no node needed. Ask once and keep it in the state. Status: ok.

## Focus

| TSX | Blood | Status |
|---|---|---|
| Tab, Shift+Tab | automatic over focusable nodes, in tree order | ok |
| `autoFocus` | V `.autofocus()`: when the node appears; the focus goes back when it goes. Under an open layer it waits until that closes | ok |
| `focusTrap` / dialog | V `.with_focus_trap(true)`: traps Tab, gives the focus back on unmount | ok |
| roving list (`useListNavigation`) | V `.roving(.Vertical)`, `.Horizontal`, `.Both` on the container: arrows, Home, End move the focus between focusable descendants, Tab stops once, at the `Selected` or `Checked` one. It only moves the focus: choose in `on_focus` | ok |
| `ref.focus()` | `sess.run(.Focus { id: "composer" })`, `sess.run(.Blur)` | ok |

## Layers

```blood
menu.as_layer(Layer.popover("menu-button", .BottomStart).offset(4.0f32)).on_dismiss(.CloseMenu)
```

| TSX | Blood | Status |
|---|---|---|
| `<Layer anchor placement>` | V `.as_layer(Layer.popover(anchor_test_id, placement))`; flips and stays in the window | next |
| context menu at a point | `Layer.at_point(x, y)` | next |
| `matchWidth`, offset | `Layer.match_width()`, `Layer.offset(v)` | next |
| `<Layer modal focusTrap>` | `Layer.modal()` | next |
| outside press, Escape | V `.on_dismiss(msg)`; the topmost layer only, and the press on the opener does not open it again. Handle neither by hand as well | ok |
| `tooltip="..."` | V `.tooltip("Save", AnchoredPlacement.above().align(.Center))`; the look once per theme: `sess.set_tooltip_look(TooltipLook.new(box, text))` | ok |

`Placement`: `Top TopStart TopEnd Bottom BottomStart BottomEnd Left LeftStart LeftEnd Right RightStart RightEnd`.

## Styled text

```blood
rich_text<Msg>("See the docs or run make.", [
    TextRun.new(8u32, 12u32).link("https://example.com").underline().color(blue),
    TextRun.new(20u32, 24u32).mono().chip(grey, 4.0f32, 3.0f32),
], Style.new().font_size(14.0f32)).on_link(.OpenLink)      // ev.value is the link
```

One paragraph in one text node: it wraps as if it had no runs, and a word in another colour costs no node. Offsets are UTF-8 bytes of the content. Where runs overlap the later one wins in what it sets, so nested marks need no cutting. `rich_pieces([("See the ", plain), ("docs", link)])` makes content and runs from pieces.

| TSX | Blood |
|---|---|
| nested `<Text style>` | `TextRun.new(from, to)` with `.color(c)`, `.weight(600u32)`, `.bold()`, `.italic()`, `.mono()`, `.size(pt)`, `.letter_spacing(pt)`, `.raise(pt)` |
| inline code, a mention | `.chip(background, radius, pad_x)`: the padding takes room in the line, so the words around keep their distance |
| inline file icon | `.icon(key, bytes, size, gap)`: cached `VZEC` v1 vector icon (shares `vector_icon`'s cache; empty `bytes` reuses a mounted key, layer RGBA preserved, `0 < size <= 64`, `0 <= gap <= 64`, `rich_text` only). Wrapped with its first grapheme and skipped on copy |
| `textDecorationLine` | `.underline()`, `.strike()`; `.underline_as(LineLook { color: .Some(c), thickness: 1.0f32 })` |
| `<Text onPress>`, `<a href>` | `.link(id)` on the run, V `.on_link(msg)` on the text or on any container around it; the cursor is a hand there. A press that selects text is no click on a link. `sess.link_at(x, y)` for a context menu |

Another colour, chip or line shapes nothing and lays nothing out again. A clickable node around the text gets its click too, before the link. A screen reader reads the text as one; it does not list the links.

## Selecting text

`.selectable()` on a container makes all text in it one text for the pointer: drag, double click (word), triple click (paragraph), Shift+click, scrolling at the edges, Cmd+C, and Cmd+A after a press in it. No message and no mount for a move. Fields, buttons and what is `.draggable` inside keep their presses and are left out, as is anything under `.user_select(false)` (line numbers, a toolbar).

| TSX | Blood |
|---|---|
| `getSelection().toString()` | `sess.selected_text()`: words of one line as they are written, a line feed between blocks |
| `onSelectionChange` | V `.on_selection_change(msg)` on the container: once, when the pointer lets go or a command changes it; `ev.value` is the text, empty when it is gone |
| select all, copy, clear | `sess.select_all(id)`, `sess.copy_selection()`, `sess.clear_selection()`, or `sess.run(.SelectAll { id })`, `.CopySelection`, `.ClearSelection` |
| `::selection` | V `.selection_color(c)` on the container or around it |

In a virtual list the rows that scroll away stay selected and stay in the copy, and are drawn as selected when they come back. Rows need stable keys. `sess.selection()` gives the keys of the first and the last row, and `complete: false` when the selection covers rows that were never mounted (Select All, or Shift+click after a jump): put the text together from the model then. Give the container another key when it shows another document.

A host with a loop of its own shows `sess.cursor_kind()`, not that of the engine, and draws a frame when the engine asks for one: the pointer is worked out there.

## Text fields

```blood
text_field<Msg>("composer", st.draft, "Message", style)   // key and test id, value, placeholder
    .multiline(200.0f32, .Submits)                         // grows up to 200 pt, then scrolls; `.AddsLine`: Command+Enter submits
    .on_change(.Draft)                                     // st.draft = ev.value
    .on_submit(.Send)                                      // Enter; Shift+Enter adds a line
```

`text_input(number, value, placeholder, style)` is the same field under a number. Caret, mouse and keyboard selection, clipboard, undo and input methods belong to the field.

The value: with `.on_change` the app owns it. After a change the next mount has the last word: the same text leaves caret, selection and undo alone, another text (a filter, a format, a refusal) replaces only what differs and is undone together with the change, and the caret keeps its place in the text. Without `.on_change` the field keeps what is typed and a new `value` replaces it.

| TSX | Blood |
|---|---|
| `secure`, `disabled`, `readOnly` | V `.with_secure(true)` (bullets, not copied), `.with_disabled(true)`, `.read_only(true)` (selects and copies) |
| `caretColor`, `selectionColor`, `placeholderColor` | V `.caret_color(c)`, `.selection_color(c)`, `.placeholder_color(c)`; by default the text's color, a blue wash, the text's color at 45 % |
| `ref.selection`, `ref.setSelection`, `selectAll` | `sess.field_selection(id)` = `(anchor, caret)` in UTF-8 bytes, `sess.run(.Select { id, from, to })`, `.SelectAll { id }` |
| `ref.insertText`, `insertAtom` | `sess.run(.InsertText { id, text })`, `.InsertChip { id, chip: FieldChip { id, label } }`; a picked mention: `.ReplaceText { id, from, to, text }`, `.ReplaceWithChip { id, from, to, chip }`. They come back as `.on_change` |
| `ref.value`, atoms | `sess.field_text(id)`, `sess.field_chips(id)`; a chip is one `U+FFFC` in the value |

Keys: handlers on the field itself see a key first and can take it (`ev.at_start`, `ev.at_end`: the caret stands in the first or last line, `ev.sel_start`, `ev.sel_end`). Then the field takes what it uses, so a `.on_key("Meta+A", ..)` further up does not fire while a field has the focus. Tab, Escape, and up and down in a single line go on. Tab into a single line selects it.

A view with `.on_text_input` draws its own text; nothing of the above is for it.

A host with a loop of its own: `poll_native` and `sync_native_window` do all of it. Without `poll_native`, after the messages of each event call `sess.serve_clipboard()` (or answer `sess.take_copied()` and `sess.wants_paste()` with `sess.paste(text)`). Composed text goes to `sess.set_preedit(text, from, to)`, its end to `sess.commit_preedit()` or typed text; the list of candidates opens at `sess.caret_rect()`. A loop that sleeps wakes at `sess.next_wake_ns()`: a caret blinks then.

## Scrolling and lists

| TSX | Blood | Status |
|---|---|---|
| `ScrollView` | `scroll_area<Msg>(style, kids)`: the engine owns the offset; `scroll_area_x`, `scroll_area_xy` | ok |
| `scrollTo`, `scrollIntoView` | `sess.run(.ScrollTo { id, x, y })`, `.ScrollToEnd { id }`; `.ScrollIntoView { id }` next | ok |
| `followEnd` | V `.follow_end()` on a scroll area | ok |
| `VirtualList` | below | next |

```blood
// State holds `list: ListState` (ListState.new(estimated_row_height)).
let r = st.list.range(count)
let rows: Vec<View<Msg>> = []
for i in r.first..r.end { rows.push(row_view(st, i).with_key(st.id_of(i))) }
list_view<Msg>("transcript", st.list, count, style, move rows)
    .follow_end(true)
    .on_range(.ListMoved)                            // st.list.apply(ev)
```

## Drag

| TSX | Blood | Status |
|---|---|---|
| drag source | V `.draggable("tab", data)`, `Dragging` while it is dragged. The picture is the app's: it follows `ev.x ev.y` of `.on_drag_move(msg)` and has `pointer_events(.None)` | ok |
| drop target | V `.drop_target("tab")`, `.on_drag_over(msg)`, `.on_drag_leave(msg)`, `.on_drop(msg)`: `ev.drag_data`, `ev.local_x`. Lists scroll by themselves near their edges | ok |
| start, end | V `.on_drag_start(msg)`, `.on_drag_end(msg)`: `ev.cancelled` when nothing took it. Escape cancels | ok |

## Tests

`id` in `UiCmd` is a key, a path of keys (`"editor/line-4"`), or else a test id.

By test id, through the same input path as the window.

```blood
let t = UiDriver.new<Msg>(sess)      // status: ok; settle(mut state, view, update)? runs the loop above
t.click("save")?; t.right_click("row-3")?; t.double_click("row-3")?; t.hover("row-3")?
t.press("tab-1")?; t.move_to("tab-3")?; t.release()?; t.drag("tab-1", "tab-3")?
t.wheel("transcript", 0.0f32, -120.0f32)?; t.key("Meta+K")?; t.type_text("hello")?
t.focus("composer")?; t.advance_ms(200u64)?
t.box_of("save"); t.visible_text(); t.focused_id()
```
