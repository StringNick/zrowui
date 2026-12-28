Titles, captions, transitions and backgrounds are ordinary views with a few helpers for time.

## Words

`title_view` is a shot with only words. `caption_view` shows a line while its mark in the track lasts. A `TextLook` has the size, weight, color and spacing.

On a film 1920 wide a title is about 100 high, a caption 40, and nothing smaller than 23. On a restless background text is hard to read. Put a `shade_view` under it or take a calmer background.

## From shot to shot

| Transition | What it does |
| --- | --- |
| `cut` | changes at once |
| `fade` | mixes the two |
| `slide`, `zoom` | moves the new one in |
| `iris`, `tiles`, `dissolve`, `ripple` | opens the new one in a pattern |

Take one kind for the whole film, and give it 0.5 to 0.9 seconds. The new shot begins while the old one is still there, so leave the old one time to be read. You can see all of them on the page [Film shaders](/docs/film/).

## Motion

A scene is a function of the second, so there is no animation to start. `part(t, from, over)` gives a number from 0 to 1. Shape it with `ease_out` for what arrives, and `ease_in` for what leaves.

## A shader of your own

A shader is a small program that gives the color of each pixel. You write only its body:

```blood app/guide_examples/film_app/main.blood#shader
```

`FROM` and `TO` are the two shots, and `progress` goes from 0 to 1. This one draws the new shot over the old one from left to right. `Enter.own` takes it as the transition into the second shot.

If it has a mistake, the film stops and shows what the compiler said. Look at the middle of the transition with `--still`.

## If something is off

- **A draft and the film look different.** The shader counts in pixels. Count in parts of the size.
- **A background is missing.** A live effect over the whole canvas is left out above 4,194,304 pixels, or above 4096 pixels on one side. Take a smaller `--scale`.
