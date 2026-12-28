There are two ways to work with the calendar of a phone. In the first the person adds an event in a window of the system, and your app needs no permission. In the second your app reads and changes the calendar itself, and has to ask.

Take the first one if it is enough.

## Say why

Both need an entry in `zrowui.pack.json`:

```json
"uses": { "calendar": "Puts the time of a release into your calendar." }
```

## Let the person add an event

```blood app/guide_examples/device.blood#calendar-add
```

The editor of the system opens with your event in it. The person can change it and choose a calendar. The answer is `Done` or `Cancelled`.

Times are milliseconds since 1970. `desk.unix_ms` is now.

## Read the calendar

```blood app/guide_examples/device.blood#calendar-read
```

The first request brings up the question. `CalendarChanged` comes when something in the calendar changed, so you read it again.

`SaveEvent` changes an event or adds one, and `DeleteEvent` removes it.

## Events that repeat

A weekly meeting comes as one entry for each week, and each has an id of its own. If you change one, only that week changes. The id from `series()` stands for all of them. Ask the person which of the two they mean.

## Whole days

Set `all_day` and give any time of that day. Do not count days by dividing by 24 hours, because some days have 23 or 25.

## If something is off

- **`Missing` for an event you had.** The calendar was synced and gave it another id. Read again.
- **`Failed` on a save.** The calendar can only be read, like one with birthdays.
- **`Missing` for a new event on Android.** The phone has no calendar yet. The person has to add an account.
