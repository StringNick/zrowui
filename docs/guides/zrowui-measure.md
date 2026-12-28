Is the app fast? This guide shows how to find out with numbers instead of a feeling. You write a small program that plays your interface with made-up data and reports what a frame costs.

## A benchmark

This one measures the inbox from [Long lists](/docs/guide/zrowui-lists/) with a hundred mails and with a hundred thousand:

```blood app/guide_examples/bench_app/main.blood#bench
```

A subject is a view and a function that makes its data. A scenario is a list of things a person does. No window opens, but the frames are drawn on the GPU as in the app.

```sh
blood build my_bench -o target/bench
target/bench
```

## Read the report

At 120 Hz a frame has 8.3 ms. This is scrolling through a hundred thousand mails, a little shortened:

```text
inbox/100000/scroll
            frames    p50 ms   p95 ms   max ms     p50 M
  input        101      0.01     0.03     0.04      0.01
  view          48      0.04     0.09     0.16      0.21
  mount         48      0.09     0.17     0.20      0.34
  layout       101      0.01     0.13     0.22      0.01
  draw         101      0.25     0.52     0.91      0.00
  all          101      0.44     0.79     1.13      0.02
```

`p50 ms` is the usual frame, and 95 of 100 frames are faster than `p95 ms`. `p50 M` counts millions of processor instructions. The rows are the parts of a frame:

| Part | What it is |
| --- | --- |
| `input` | your `update` |
| `view` | your `view` |
| `mount` | comparing it with the interface before |
| `layout` | sizes and places |
| `draw` | everything for the GPU |

Two sizes tell you the most. If a hundred thousand rows cost as much as a hundred, the list is fine. If `view` grows with the data, you build rows that nobody sees.

Lines that begin with `!` are findings: a jump, a needless build, an animation that never ends. [Diagnosing](/docs/guide/zrowui-diagnose/) explains them.

## Before and after

```sh
target/bench --out target/before
target/bench --against target/before
```

The second command fails when something got more than 5 % more expensive, so it works in CI. Compare the instructions rather than the time. They hardly change when the computer is busy with something else.

## On a phone

`zrowui bench ios` and `zrowui bench android` run the same scenarios on a device. Use a real phone for speed, because a simulator has the processor of your Mac.

## If something is off

- **The numbers are huge.** The program was built with `--dev`.
- **Two runs differ.** The data must depend only on its size. No clock, no random numbers.
