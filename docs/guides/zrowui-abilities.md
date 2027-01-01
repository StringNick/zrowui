The camera, the microphone, the location and the photos belong to the person who holds the phone. An app has to say why it wants them, and it has to work when the answer is no.

## Say why

List what you need in `zrowui.pack.json`, with a reason. The phone shows this sentence when it asks.

```json
"mobile": { "uses": { "camera": "Reads the code that pairs this phone." } }
```

Without the entry every request is answered `Unavailable`. The log says which entry is missing.

## Show the camera

`camera_view` is a view like any other. It can have round corners, and other views can lie over it. The camera runs while it is on the screen, and the permission is asked for by itself.

```blood app/guide_examples/device.blood#camera-view
```

The answers arrive in `system`. With `codes: true` a QR code comes as `Code`.

```blood app/guide_examples/device.blood#camera-update
```

`desk.ask` always works this way. You ask, the app goes on, and the answer comes later.

## When the answer is no

| State | What to do |
| --- | --- |
| `Unasked` | say what it is for, then ask |
| `Allowed`, `Limited` | go on. `Limited` means some photos, or only roughly where |
| `Blocked` | only the settings can change it, so offer a button that opens them |
| `Forbidden`, `Unavailable` | do not show the feature |

Ask at the moment when the reason is clear, not when the app starts.

## Files and folders

On macOS, Windows and Linux, `desk.ask` also opens native file and folder dialogs (`PickFile`, `PickFolder`, `SaveFile`) and highlights files in the file manager (`RevealFile`). `PickFile` and `PickFolder` work on iOS too.

`types` says which files the dialog shows, as `.md` or `image/png`. Leave it empty for any file. `start` picks the opening folder, `window_id` attaches the sheet to a specific desktop window (`0` uses the active window), and `prompt` and `message` override the confirm button and explanatory text where supported. Windows shows every file for now, and Linux desktop portals may not enforce filters either, so check the name you get before you read the file.

A custom desktop host that does not run `zrowui_ui.run` can send asks with `zrowui_host.send_ask(id, ask, zrowui_host.host_caps())` and drain replies with `zrowui_host.poll_answer()` without touching other system or window events. `desktop_panels_cancel_all()` cancels open macOS sheets right away. On Windows, cancellation stops dialogs that have not opened yet.

```blood app/guide_examples/device.blood#files-desktop
```

## More to ask for

| You want | Ask |
| --- | --- |
| A photo from the library | `PickPhoto`, no permission needed |
| A photo with the camera screen of the phone | `TakePhoto` |
| A sound recording | `RecordSound` |
| Speech as text | `Listen` |
| Where the phone is, once | `Locate` |
| A folder from the system dialog | `PickFolder` |
| A save path on desktop | `SaveFile` |
| Show a file in Finder or Explorer | `RevealFile` |

## Test the no

`PretendHost` answers like a phone (`PretendHost.phone()`) or a desktop (`PretendHost.desktop()`), so you can test what happens when somebody refuses or picks a folder:

```blood app/guide_examples/guide_tests.blood#pretend
```
