The same views run on a phone. What is different is the shape around them: pages that slide over each other, a keyboard that covers half the screen, and edges that belong to the system.

You can write and test all of it on a Mac without a simulator.

## The app

A phone app implements `App`. It has the `view` and `update` that you know, and `system` for what the phone says by itself. `screen` tells how large the screen is and what is covered.

```blood app/guide_examples/phone.blood#app
```

`desk` is how the app asks the phone for something, here for a small tap in the hand. If the app has a background worker (`zrowui_lane`), drain its answers in `App.answers(mut s, mut desk) -> bool` rather than `settle`: `answers` runs on every wake before the frame (including at rest) and can call `desk.after`, `desk.ask`, or `desk.haptic`. Return `true` only when the view must rebuild (returning `false` builds nothing unless something else already dirtied the views — input, a due timer such as `after(0)`, or a system event; `desk.after` alone builds nothing on the arming turn, while a delivered `desk.ask` answer runs `system` and marks the frame dirty).

## Pages

```blood app/guide_examples/phone.blood#pages
```

`page_stack` shows the last page and keeps the ones below. `on_back` adds the swipe from the left edge and the back button of Android. `page` keeps its content clear of the clock, the home bar and the keyboard. What must stay above the keyboard goes into the last argument, the foot.

## Make it easy to touch

- A target is at least 44 points high.
- Use `min_height` for rows, never `height`. People can make the text much larger, and a fixed row would cut it.
- Nothing may depend on hover. A finger has none.
- Look at it upright and across. You can keep a phone in one orientation with `mobile.orientations` in `zrowui.pack.json`, but a tablet with Android 16 or later turns the app anyway.

## Try it on the Mac

`PhoneStage` runs the app with a drawn status bar and keyboard. In a test you can `tap`, `swipe`, type and go `back`, and `save` a picture. Look at a small and a large phone, at dark and light, and at large text.

Then run it in a simulator or on a device:

```sh
zrowui run ios app/my_phone_app --device "iPhone 17 Pro"
zrowui run android app/my_phone_app
```

`--device` also takes the name of a real iPhone. It has to trust the Mac and have Developer Mode on, and Xcode needs a development certificate and a profile for it. If something is missing, the command says what to do.

The package that you run is a small one with a `zrowui.pack.json` and an exported `zrowui_app_main`. `app/phone_demo_mobile` in the repository shows both.

## If something is off

- **The field hides behind the keyboard.** It is in the body of the page. Put it into the foot.
- **Rows overlap with large text.** A `height` stands where `min_height` belongs.
- **The first touch after a pause does nothing.** The screen was dimmed, and the phone may use up that touch to brighten it. An app that must not dim, such as a player or a recipe, asks with `desk.ask(.KeepAwake { on: true })`, and with `on: false` when it is done.
- **A list in a sheet closes the sheet.** The list cannot scroll. Give it `flex_shrink(1.0f32)` and `min_height(0.0f32)`.
