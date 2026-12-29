A test can press your buttons, read the state and save a picture, all without opening a window. It runs the same `view` and `update` as the app, so what passes here works there.

## A test

This one adds a task to the list from [App and views](/docs/guide/zrowui/) and marks it as done:

```blood app/guide_examples/guide_tests.blood#test
```

```sh
blood test
```

The rhythm is always the same. `mount` shows a view and `step_frame` draws it. A click returns messages, and you give them to `update`. Then you mount again, because the screen does not change by itself.

## Look at the picture

A test can pass while the layout is broken. So save a picture and look at it. Look at a narrow window, a dark and a light theme, and a list with nothing in it.

For motion one picture is not enough. `build_filmstrip_png` puts many frames on one sheet, and `GifAnimWriter` makes a GIF.

## What you can ask

| Question | Call |
| --- | --- |
| Where is it, and how large? | `box_of_test_id` |
| Is the text cut off? | `text_is_cut` |
| What color is this pixel? | `pixel_at` |
| What happens later? | `set_time_ms` before `step_frame` |

The engine clock stands still until you move it. If your app decides when to open a hover card, give its timer the same time before you mount the view. Draw a frame just before the delay and another just after it. Only the second should show the card.

## Check for common mistakes

`zrowui audit` finds buttons that overlap, text with too little contrast, controls without a name and text that does not fit. It works on the built-in scenes. The [fuzzer](/docs/guide/zrowui-diagnose/#let-the-computer-try) runs the same checks on your own views.

## If something is off

- **The click does nothing.** A missing id gives no messages and no error. Check `box_of_test_id` first.
- **The old state is on the picture.** `mount` and `step_frame` are missing after `update`.
- **A color is read from the wrong place.** Boxes are in points, `pixel_at` takes pixels. They differ when the scale is 2.
