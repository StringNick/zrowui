The interface runs on one thread. If that thread reads a large file or waits for a server, the window stands still. So slow work goes to another thread, and its result comes back as a message.

In zrowui you cannot forget this. `update` has no access to files or the network, and code that tries does not compile.

This guide counts the words in a file.

## Name the work

`Job` lists what can be asked for. The messages have one entry for the result and one for a failure.

```blood app/guide_examples/lane.blood#types
```

## Do the work

An ordinary function does the job and returns a message. It knows nothing about threads. The worker below it takes one job after another.

```blood app/guide_examples/lane.blood#work
```

## Ask for it

`update` sends the job and says so on the screen. The answer arrives later as another message.

```blood app/guide_examples/lane.blood#update
```

## Put it together

`main` makes a lane, starts the worker beside the interface, and closes the lane when the window is gone.

```blood app/guide_examples/words/main.blood#main
```

In an `App` run by `run_of` or `PhoneStage`, drain the lane in `App.answers(mut s, mut desk) -> bool`, not in `settle` (`settle` only runs on dirty, animating, or first frames and has no `Desk`). Box the `LaneDesk` with `std.hot.try_box_new`, return `true` only when state changed, stop the lane before joining the worker (`run_of` does not own the lane), and close the box before `jobs.close()`:

```blood app/guide_examples/lane.blood#app-answers
```

`app/jobs_demo` in the repository is a larger program of the same kind.

## More than one at a time

One worker does one job after another. That is what you want for saving a file, where order matters. If one slow job should not hold up the next, make the lane with `Lane.wide(4u64)` and start four workers.

## If something is off

- **An old answer overwrites a new one.** The person may have opened another file while the first was being read. Put the path into the answer, and drop it when it is no longer the current one.
- **The last save is lost.** Do not close a document until the answer says it is written.
- **It still freezes.** Run the program from a terminal. It prints every stall over a quarter of a second, and the function that caused it. Build with `blood build --dev` to see readable names.
