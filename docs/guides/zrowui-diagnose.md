Something is wrong on the screen, and you do not know where to begin. Find what you see in this table.

| What you see | Look at |
| --- | --- |
| Something old stays until the next click | [Old data](#old-data-on-the-screen) |
| It jumps, or stops on the way | [Motion](#motion-that-jerks) |
| The window freezes | [Freezes](#freezes) |
| It breaks when people do odd things | [Fuzzing](#let-the-computer-try) |
| It is slow, but right | [Measuring](/docs/guide/zrowui-measure/) |

The first, second and last of these use the benchmark program from [Measuring](/docs/guide/zrowui-measure/).

## Old data on the screen

This happens only with kept parts and kept rows, where you promised the engine that nothing changed. The benchmark builds the whole window beside the kept one and compares them:

```text
! stale: "7m" in row-182-time said "6m" and should say "7m"
! needless: composer: 74 nodes built again with nothing new in them
```

`stale` is a bug. The signature of that part misses something it shows. `needless` is wasted work. The signature has something in it that changes without being shown, often a clock or a scroll position.

## Motion that jerks

The benchmark follows every named box from frame to frame and reports what does not look like one movement:

| Finding | Usual cause |
| --- | --- |
| `jump` | no transition, or a key that changed |
| `stop` | the view set the same target again in the middle |
| `back` | the app and the engine both move the same thing |
| `torn` | something opens over its neighbor instead of pushing it |
| `restless` | an animation that never ends |

With `--out DIR` you also get `sheet.png`, a picture of the frames in a row. Look at it before you change code.

## Freezes

`run` prints every stall over 250 ms, with the function that caused it. To catch shorter ones, start the app like this:

```sh
ZROWUI_STALL=stderr ZROWUI_STALL_MS=50 ./app
```

Build with `blood build --dev` to see the names. What waits or computes for long belongs [beside the interface](/docs/guide/zrowui-lane/).

## Let the computer try

```sh
target/bench --fuzz --fuzz-steps 60 --fuzz-seed 1
```

The fuzzer clicks, scrolls, types strange text and resizes the window, and checks the interface after each step. When it breaks something, it shortens the way there and prints the few steps that are left. They are Blood code, ready for a test. The same seed gives the same steps.
