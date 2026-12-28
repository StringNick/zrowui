# zrowui_measure

Benchmarks, diagnosis, and stateful fuzzing for a component or a whole app. Pass the component, a function that makes data, and scenarios or `beside` events.
Read `zrowui-measure` for timings, memory, comparison, and profiling, and `zrowui-diagnose` for stale and needless views, motion jerks, and fuzzing.
`app/bench_demo` is a full example program.

| | |
| --- | --- |
| `Subject.new(name, make)` | `.sizes`, `.window`, `.meanwhile(name, every_ms, fn)`, `.happens(name, fn)` |
| `Scenario.new(name, steps)` | `.endless_motion`, `.may_jump(names)`, `.expect_returns(ids)`, `.suppress_diag(code, prefix)`, `again(times, steps)` |
| `Bench.start(name)` | reads CLI flags including `--fuzz`, `--fuzz-no-kept`, `--fuzz-no-identity`, `--fuzz-no-invariants`, `run`, `run_with`, `run_app`, `finish` |
| `run_shown`, `run_shown_with` | with `--window` also in the real window: missed ticks, touch to picture, start (`InWindow`) |
| `Bench.on_device(name)`, `finish_on_device` | the same on a phone, for `zrowui bench ios` and `bench android` |
| `play(...)` | one scenario without a report: ticks, motion, `Memory`, pictures, non-mutating kept checks, identity/anchor/focus checks, interaction invariants, contracts, and `diags` |
| `fuzz`, `fuzz_with`, `fuzz_app` | DOM-guided stateful fuzzer with round-trip bursts (`PointerLeave`, `HoverNeutral`, `PressDown`, `PressUpAt`, `PointerCancel`), interaction invariants, identity/anchor checks, and shrunk `FuzzFailure` with structured `Diag` |
| `compare_ref_view`, `audit_identity`, `check_interaction_invariants` | read-only reference comparator (never mutates live `AppSession`), key/test_id/anchor/focus auditor, and engine/UI interaction invariant checker |

Files: `subject` (scenarios, `Step` incl. `PointerLeave`/`HoverAt`/`HoverNeutral`/`PointerCancel`/`PressDown`/`PressUpAt`, data), `play` (tick, build, layout, and draw loop), `motion` (jerks), `retained` (kept views and `Face`), `diagnostics` (`Severity`, `Diag`, `DiagSuppress`, grouping, safe redaction), `ref_compare` (read-only reference diffing), `identity` (keys, `test_id`, anchors, focus continuity), `invariants` (engine/UI interaction lifecycle checks), `contracts` (`expect_returns` and `conflicting-hover-style`), `window` (the scenario in the real window), `report` (numbers, `Memory`, findings, and comparison), `fuzz` (stateful fuzzer, round-trips, and delta shrinker), `bench` (CLI runner).

| Counted on | instructions | memory | heat | when a picture is seen |
| --- | --- | --- | --- | --- |
| macOS, iOS | yes | footprint | yes | yes |
| iOS simulator | yes, of the Mac | footprint | no | no |
| Linux | where `perf_event_open` is allowed, not in Docker | resident | from the trip points of the kernel | there is no window yet |
| Android (tried on an emulator) | mostly refused | resident | Android 11 and newer | no |

The start is one sample of one launch: start the program a few times before you trust it.

What a system does not count is 0 in the report (heat: -1) and is left out of the comparison.
