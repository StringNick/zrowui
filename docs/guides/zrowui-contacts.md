An app often needs one person from the address book, not all of them. For that there is a picker that needs no permission. Searching the address book from your own interface is possible too, and there the phone asks first.

## Say why

```json
"uses": { "contacts": "Finds the person you want to invite." }
```

## Pick one person

```blood app/guide_examples/device.blood#contacts-pick
```

The phone shows its own list. Your app gets only the person who was chosen, as `Contacts` with one entry. A contact has a name, phone numbers, e-mail addresses and maybe a picture.

## Search while typing

```blood app/guide_examples/device.blood#contacts-find
```

You can ask with every letter. Answers may come late, so the example keeps the number of the last search and drops older ones. Set `limit` to about as many rows as you show.

The first search brings up the question. If the answer is no, the picker still works, so keep a button for it.

## Add somebody

`AddContact` opens the editor of the phone with your fields filled in. The person decides whether to save. No permission is needed.

## If something is off

- **A number is missing.** Older Android phones give only the number that was tapped. Check that the list is not empty before you use it.
- **Only some people are found.** On iOS the person can share a part of the address book. The state is then `Limited`.
- **The picture is gone.** It lies in the cache for about a day. Copy it if you want to keep it.
