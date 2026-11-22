# ZScan security notes

ZScan only listens. It never joins a WiFi network, never opens a Bluetooth
connection, runs no network service, and takes no over-the-air updates. The
parts that read radio packets from strangers (WiFi names, drone Remote ID,
Pwnagotchi beacons, Bluetooth names) check every length before reading.

## Physical access (VibeGuard #3)

There is no PIN or screen lock, by choice. Anyone holding the device can:

- see what it has caught since it was switched on (the log lives in RAM and
  is gone after a restart);
- change settings, and ignore or un-ignore devices.

Ignoring a device silences its alerts until it is removed, and the list
survives restarts. Check **Setup > Ignored devices** now and then, and
especially if the device was out of your hands: anything there that you did
not put there could be a tracker someone wants you not to see. One tap on a
row lets it alert again.

With a USB cable, anyone can also read the stored settings and ignore list,
or flash other firmware. The ESP32's flash encryption and secure boot would
stop that, but turning them on burns one-time fuses in the chip and cannot be
undone, so ZScan leaves them off.

## Serial output (VibeGuard #4)

The CYD build prints startup and radio status over USB, and short flood
notices that name a device type only. It never prints MAC addresses: the
engine's per-device line is compiled only for the Tab5 (`SQW_WIFI_HOSTED`),
and its log dump (`logDump()`) belonged to the serial console ZScan removed,
so nothing calls it.

## Spoofing (VibeGuard #5)

Bluetooth and WiFi names and addresses are whatever the sender claims, so a
nearby person can fake a "Flock" or hide a real one behind a harmless name.
That is true of every passive detector. The engine limits floods to one
alert; names are reduced to printable characters before they reach the screen.
