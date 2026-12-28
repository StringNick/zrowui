A phone knows how it is held, how fast it turns, where north is, and how many steps its owner took. You can use that for a level, a game or a compass.

## Say why

```json
"uses": { "motion": "Counts your steps while you walk." }
```

Only the steps bring up a question. How the phone is held needs the entry, but no permission.

## A level

```blood app/guide_examples/device.blood#motion
```

`hz` is how many readings you want in a second. Take 60 for something that is drawn, and 10 for "which way up". Stop when the page is closed, because it uses the battery.

## What a reading has

| Field | What it says |
| --- | --- |
| `gravity` | which way is down. The best one for a level |
| `pitch`, `roll` | how far it is tilted forward and sideways |
| `push` | how the hand moves it. A shake is a large push |
| `spin` | how fast it turns |
| `heading` | degrees from north, if there is a compass |

`x` points right, `y` up and `z` out of the screen, in portrait and in landscape.

## Steps

Ask `WatchSteps`. Each `Steps` event has the number since you asked, not since the last event. On iOS `CountSteps` also tells about the past seven days.

## Without a phone

The iOS simulator has no sensors, but it can play a made-up movement:

```sh
SIMCTL_CHILD_ZROWUI_TEST_MOTION=1 xcrun simctl launch <device> <app>
```

## If something is off

- **The compass is wrong.** Magnets, laptops and cars disturb it.
- **No steps at first.** The first event comes a few seconds after the first steps. Show 0 until then.
- **It does not work on some Android phones.** Cheap ones have no gyroscope. Check `desk.can(.Motion)`.
