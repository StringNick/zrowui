An NFC tag is a sticker that a phone reads when it is held close. It has room for a short text or a link. An app can read one and write one.

## Say why

```json
"uses": { "nfc": "Reads the tag on a door to open its page." }
```

There is no question to the person. Holding the phone to a tag is the permission.

## Read and write

```blood app/guide_examples/device.blood#nfc
```

A request waits until somebody holds a tag to the phone, for up to a minute. iOS shows a sheet with your hint. Android shows nothing, so say on the screen what to do, and offer a way to cancel with `NfcStop`.

A tag holds a list of records: a link, a text, data with a type, or a kind of your own. Writing replaces everything on it. To add something, read first.

## Do not trust a tag

Anybody can read, copy and rewrite it. Do not store a secret on it, and check a link before you open it.

## A real iPhone

The app has to be signed with the entitlement for reading tags, and "NFC Tag Reading" has to be switched on for it in the developer account. Without that every request fails with "Missing required entitlement".

## Without a tag

The simulator can pretend that a tag is there:

```sh
SIMCTL_CHILD_ZROWUI_TEST_NFC=1 xcrun simctl launch <device> <app>
```

## If something is off

- **`Unavailable`.** iPads and many Android tablets have no NFC. Show the button only if `desk.can(.Nfc)`.
- **`Denied`.** On Android NFC is switched off.
- **`Failed` on a write.** The tag is locked, too small, or was taken away too soon. A usual sticker holds about 140 bytes.
