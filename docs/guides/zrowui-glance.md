Some things should be seen without opening the app: an upload that runs, a question that waits, the tasks of today. A phone has two places for them. A **live activity** shows work that is going on right now. A **widget** stays on the home screen.

You fill in the words and numbers. zrowui brings the design for iOS and Android, so there is no Swift or XML to write.

## Switch them on

In `zrowui.pack.json`:

```json
"mobile": {
  "live": true,
  "widgets": [{ "id": "today", "title": "Today", "about": "What is left to do.", "sizes": ["small", "medium"] }]
}
```

## Work that goes on

```blood app/guide_examples/device.blood#live
```

Show it again with the same id to change it. On an iPhone it appears on the lock screen and in the Dynamic Island, on Android as a notice that stays.

The person can swipe it away. Then the answer is `Cancelled`, and you should not bring it back.

## A widget

```blood app/guide_examples/device.blood#widget
```

It keeps what you gave it, also while the app is closed. Send it when the data changes. Do not send it on a timer, because iOS redraws a widget only so often in a day.

## Buttons

Both can have buttons that work while the app is closed. The press arrives in `system` as `Live` or `Widget`, with the name of the action. The system may have started your app a moment ago just for this, so read what you need from disk and answer within a second.

## If something is off

- **Nothing appears.** The entry in `zrowui.pack.json` is missing, or the id is another one.
- **A live activity does not start on iOS.** It can only start while the app is on the screen.
- **It is Unavailable on a computer.** Both exist only on phones. Check `desk.can(.Live)` and `desk.can(.Widgets)`.
