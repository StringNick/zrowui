A password or a token does not belong in a settings file, where every program can read it. Each system has a place for them. `zrowui_secrets` puts a secret there, gets it back and deletes it, the same way everywhere.

| System | Where it lies |
| --- | --- |
| macOS, iOS | the Keychain |
| Windows | the Credential Manager |
| Linux | the keyring of the desktop: GNOME Keyring, KWallet, KeePassXC |
| Android | a file of the app, sealed with a key of the Keystore |

This guide keeps the key of a server.

## Name the work

The system may ask the person to unlock the keyring, or on macOS whether this program may use an entry that one with another signature made, and that takes as long as it takes. So this is work for a [worker](/docs/guide/zrowui-lane/), never for `update`.

```blood app/guide_examples/secrets.blood#types
```

## Do the work

`com.example.words` says whose secrets these are. Take the id of your app.

```blood app/guide_examples/secrets.blood#work
```

`main` starts `beside_keys` beside the interface, as in the guide on slow work, and has `zrowui_secrets.SecretsC` in its `provide`.

## Ask for it

Send `Find` at the moment the key is needed, as when the person opens the page that talks to the server. The answer comes back as a message.

Do not ask at the start of the app. On Linux a locked keyring has to be opened even to say that nothing is there, so people who never kept a key would be asked for a password.

```blood app/guide_examples/secrets.blood#update
```

## When it does not work

- **Nothing there** is `.None`, not an error. After the files of an app were moved to another Android phone it is `.None` too, because the key that sealed them stayed behind. Ask for the password again.
- **`Denied`** means the secret is there and the person did not open the keyring, or did not let the app use the entry. Do not write a new one over it.
- **`Unavailable`** means there is no keyring, as on a small Linux without a desktop. Nothing is written to a file instead. Say so, and ask again next time.

In a test use `Secrets.Memory(.None)`. It touches nothing of the system.

## What was tried

It ran on macOS, on Linux with GNOME Keyring, and on one Android phone.

Not run yet, only written and built or checked by the compiler:

- Windows
- an iPhone, or its simulator
- KWallet and KeePassXC
- macOS: the question of the system, and what follows when the person refuses
- on Android: a lost key of the Keystore, a restore to another phone, and the time between a start of the phone and its first unlock

What this guide says about these comes from the code and the documents of the systems. Try them before you rely on them.
