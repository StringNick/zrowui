You say where things are. The engine moves them there. There is no progress value to keep and no timer to run. You add a transition to a node, and when the node changes, it glides.

## A panel that opens

```blood app/guide_examples/motion.blood#panel
```

`with_collapsible_motion` opens the panel to whatever height its text has, and closes it the same way. What stands below follows. `clip(true)` hides the part that does not fit yet.

## Come and go

```blood app/guide_examples/motion.blood#toast
```

`with_enter` says where a node comes from, `with_exit` how it leaves. You take the toast out of the view as usual. The engine keeps it on the screen until it has faded.

## One thing that moves between places

The line under the chosen tab is a different node in each tab, but it has the same layout id. So the engine lets it glide from one to the next.

```blood app/guide_examples/motion.blood#mark
```

## Which one to take

| It should | Add |
| --- | --- |
| Change color, size or place smoothly | `with_transition(t)` |
| Make room when its neighbors change | `with_layout_transition(t)` |
| Open and close with its height | `with_collapsible_motion(t)` |
| Loop, like a spinner | `with_keyframes(…)` |

## Timing

`Transition.spring(260u32, 0.0f32)` is a good start: about a quarter of a second without a bounce. `ease_out(ms)` suits things that leave. Make an exit shorter than an enter, and use the same few timings in the whole app.

If somebody has turned on Reduce Motion, the engine puts things in place at once and keeps only the fades. You do nothing for that.

## If something is off

- **It jumps instead of gliding.** The node has no key, or its key changed. Then it is a new node to the engine.
- **It plays its entrance again and again.** The same reason.
- **It does not enter at all.** An entrance needs `with_transition` beside it.
- **It trails behind the finger.** Something you drag should not have a transition on its place. Use `Transition.only(…)` to move only its look.

[Diagnosing](/docs/guide/zrowui-diagnose/) finds jumps and stops on its own.
