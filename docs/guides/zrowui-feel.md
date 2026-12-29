Buttons, switches and menus in a zrowui app can make a quiet sound, and on a trackpad or a phone a small tap. You do not place these sounds. Each control knows its own, and you turn them on for the whole app.

## Turn it on

Start the app with `run_with_feel` instead of `run`, and provide `Desktop` instead of `Native`:

```blood app/guide_examples/sound_app/main.blood#main
```

## Change one sound

```blood app/guide_examples/feel.blood#cue
```

`with_cue` replaces the sound of one control. `CUE_NONE` makes it silent. On a card or a palette the cue plays when it appears.

You can press every cue on the page [Sound cues](/docs/feel/) and hear it.

## How loud

`FeelLevel` has a volume and three switches: sounds, haptics and notices. Each can be off, minimal or full. Minimal plays only what changes something, such as a switch, and leaves out plain clicks. Put these into the settings of your app, because some people want silence.

## On a phone

Controls make no sound there, but some are felt. A switch goes over, another tab is chosen, a slider passes a step, a long press opens a menu, a sheet is pulled far enough to close. You write nothing for that. A plain button is not felt.

Say yourself how something ended, with `desk.haptic(.Success)`, `.Warning` or `.Error`.

`desk.feels_controls = false` switches the controls off, for a person who does not want it. If haptics are off in the settings of the phone, nothing is felt at all.

Do not give a meaning to a light or a strong tap. On the Android phone we tried, all single taps felt the same. Success, warning and error could be told apart. Always show the result on the screen as well.

## If something is off

- **Nothing is heard.** The app runs with `run`, or provides `Native`.
- **No tap on the trackpad.** Only Macs with a Force Touch trackpad have one, and the system can turn it off.
