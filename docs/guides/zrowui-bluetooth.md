With Bluetooth Low Energy an app talks to devices nearby: a sensor, a lamp, a lock. The order is always the same. You look for the device, connect to it, and read or write its values.

Headphones and keyboards use the older kind of Bluetooth, which is not here.

## Say why

```json
"mobile": { "uses": { "bluetooth": "Finds the lamps in this room." } }
```

## Read a value

A device offers **services**, and each service has **values**. Both have an id that you find in the manual of the device. Many devices have a battery service with the id `180f`, and its value `2a19` is the charge in percent. This example finds such a device and reads it:

```blood app/guide_examples/device.blood#bluetooth
```

You can ask for several things at once. They go to the device one after the other, and each gets an answer.

## Write and watch

`BleWrite` sends bytes to the device. `BleWatch` tells you whenever a value changes, as a `BleValue` event. For large amounts write with `quiet: true`. That is faster, but the device does not confirm each piece.

## Connections end

People walk away and batteries run out. When a connection ends you get `BleLost`, whatever the reason. Keep the device in your state until then. After a new connection, start watching again.

## Try it without a device

The iOS simulator has no Bluetooth, but it can pretend to have three devices:

```sh
SIMCTL_CHILD_ZROWUI_TEST_BLUETOOTH=1 xcrun simctl launch <device> <app>
```

## If something is off

- **`Denied`.** The person said no. Offer a button that opens the settings.
- **`Failed`.** Bluetooth is off, or the device did not answer in time.
- **Nothing is found on Android.** After five scans within 30 seconds the system finds nothing for a while. Do not start a new scan for each device.
- **The id of a device changed.** Many devices change their address about every 15 minutes. Do not store it for strangers.
