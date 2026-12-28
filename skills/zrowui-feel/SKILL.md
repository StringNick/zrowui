---
name: zrowui-feel
description: Sounds and haptics of a zrowui interface in Blood. Covers which control sounds like what, silencing or changing a cue, volume levels and the trackpad. Use when an app should be heard or felt, or a click sounds wrong. For the sound of a video see zrowui-film-sound.
---

# Sound and haptics

Every control is heard and felt without a word at the call site; the cue comes from its role, its state and the gesture.

For standard apps, use `zrowui_ui.run_with_feel` inside `provide { zrowui_ui.Desktop, std.sys.Host }`: it enables `sess.set_feel(true)`, plays cues after input and mount, and warms recordings on idle turns.

With a custom `AppSession` loop:

```blood
// Inside `provide { zrowui_ui.Desktop, std.sys.Host }` (or `MacosC`, `Win32C`, `HapticsC`):
sess.set_feel(true)
let player = zrowui_ui.FeelPlayer.new()
defer player.close()
// each turn, after `next_delivery` ran dry and again after `mount`:
let _ = player.play(sess.take_cues().view_of(), now_ms, zrowui_ui.FeelLevel.full(), sess.cue_side())
let _ = player.warm(1u32)                        // in idle turns: makes one more recording
```

- `view.with_cue("copied")` on a control replaces the cue of its click; on a page, palette or card it is heard when that appears (give it a key that changes). `CUE_NONE` is silence.
- `FeelLevel { volume, sounds, haptics, notices }`: `zrowui_feel.Amount` `.Off`, `.Minimal` (only what changes something), `.More`.
- `zrowui_haptics.perform(.Selection)` works on every target: trackpad on macOS, UIKit generators on iOS, `set_performer_fn(fn)` (or raw `set_performer(addr)`) elsewhere, otherwise nothing. `device()` says which.
- A click alone rings on; a row of clicks is short and soft (`Mixer.pace`), for the ear and the finger alike.
