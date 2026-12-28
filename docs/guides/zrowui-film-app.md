To be filmed, your app needs a mode in which it plays by itself: it moves the pointer, clicks and types as you wrote it down, and draws every step without a window.

## Two things to write out

Your app plays the same script twice.

1. **The frames.** Raw pixels to standard output, one frame after another, and nothing else.
2. **The track.** Lines of text that say what happened in which frame. The parts of a line are separated by tabs.

| Kind | Text | What it is for |
| --- | --- | --- |
| `size` | `1440 810` | the size of the window |
| `pointer` | `x y` | where the pointer is |
| `caption` | `drag` | a mark, so that the film knows this moment |
| `key` | `cmd+z` | a key that was pressed |
| `sound` | `press` | a sound of the interface |
| `end` | | the end |

The film draws the pointer itself, so leave it out of the frames.

`app/showcase_reel` in the repository is a whole program of this kind.

## Move like a hand

- Take 25 to 35 frames to cross a list, and rest for 10 to 25 frames after something happened.
- Use the same frame rate for the app and the film.
- Set a date for everything that shows one, or it says 1970.

If something looks wrong in the film, it is mostly wrong in the app too. Fix it there.

## The pointer

`PointerLook.arrow(1.25f32)` is a pointer a quarter larger than usual. You can choose how a press looks, let it leave a trail, or hide it when it rests.

## The camera

A `CameraMove` zooms to a point of the app at a given second. Take that second from the track with `time_of`, not from a stopwatch. Then the camera still fits when the script gets longer.

Zoom in by 1.3 to 1.6, take about a second, and move once for each caption at most.

## A phone

An app for a phone goes on `phone_view`, which draws the device around it. `finger_view` shows where it is touched.
