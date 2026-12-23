# ZScan

**Surveillance Detector** for the Cheap Yellow Display (ESP32-2432S028R) and the
RockBase NM-CYD-C5. Powered by Zephyr Dynamics.

ZScan listens for Bluetooth and WiFi surveillance gear (body cams, ALPR and Flock
cameras, trackers, drones, skimmers and more) and shows them on a touch UI. On
the NM-CYD-C5 it also maps how well your own WiFi reaches each room.

| List | WiFi map | On a floor plan |
|---|---|---|
| ![Detected devices, strongest first](docs/list.png) | ![Signal readings on a grid, green to red](docs/wifi-map.png) | ![Readings over a floor plan](docs/wifi-map-plan.png) |

Drawn by the PC renderer with made-up devices and signals.

## Screens

| Screen | What it does |
|---|---|
| **List** | Devices heard now, strongest first. Tap one for its details. |
| **Signal** | Live signal bars. Tap one to hunt for it. |
| **Log** | Recent devices, including ones no longer in range. Cleared when the power goes off. |
| **Hunt** | One big number that rises as you get closer. |
| **Setup** | WiFi map (NM-CYD-C5), alerts, brightness, sleep, ignored devices, touch calibration. |

## WiFi map (NM-CYD-C5, new in 1.1)

Finds the dead zones in a home, on 2.4 and 5 GHz.

1. Open **Setup > WiFi map** and pick your network.
2. Tap where you are standing and hold still for a few seconds.
3. Move to the next spot and repeat. Tap a reading to measure it again or
   delete it.

The numbers are signal strength in dBm without the minus sign, so lower is
stronger:

| Number | Signal |
|---|---|
| 60 or less | strong |
| 61 to 70 | good |
| 71 to 80 | weak |
| over 80 | very weak |
| X | not heard |

Colours between readings are estimates; more spots make a better map. Up to 120
readings over three floors are kept when the power goes off.

**On a phone:** tap **Phone**, scan the first QR code to join the board's own
`ZScan-Map` network, then the second to open the page. There you can add a
picture of your floor plan (a photo of a sketch is fine) and save the finished
map as an image. The phone will say the network has no internet; stay connected.

**Good to know**

- All detection, WiFi and Bluetooth, is paused while the map is open. It
  starts again when you leave.
- Measuring only listens. The phone page is the one feature that transmits, and
  only while it is on. See [SECURITY.md](SECURITY.md).
- The board's antenna is not your phone's: compare rooms with it rather than
  trusting the exact numbers.

## Credit and license

The detection engine is [SquachWatch-CYD](https://github.com/skizzophrenic/SquachWatch-CYD),
used unchanged (synced with upstream `0224887`, 2026-11-29, including its Trail
and Places modules for the FOLLOWING verdict). The character animations and
extras were removed and replaced with the ZScan UI (`src/zs_ui.cpp`), boot
radar and settings. The WiFi map is ZScan's own. GPL-3.0, see
[LICENSE](LICENSE). If you share the firmware, share this source with it.

## Build and flash

PlatformIO, from PowerShell (the C5 toolchain refuses Git Bash / MSys):

```powershell
python -m platformio run -e nm-cyd-c5 -t upload --upload-port COM7
```

| Env | Board |
|---|---|
| `nm-cyd-c5` | RockBase NM-CYD-C5 (ESP32-C5, native USB) |
| `cyd` | classic CYD, ST7789 panel |
| `cyd-ili9341` | classic CYD, ILI9341 panel (use if `cyd` gives a white screen) |

On first boot ZScan asks you to tap four crosses to calibrate touch. Hold a
finger on the screen at power-on, or use Setup > Calibrate touch, to redo it.

Version 1.1 adds a storage area for the WiFi map to the NM-CYD-C5's partition
table. The command above writes it, and settings and calibration are kept.
Writing `firmware.factory.bin` instead erases them.

## Working on it without a board

- **Screens:** `sim/build.sh` builds the real UI against SquachWatch-CYD's sim
  shims (expects a clone at `../SquachWatch-CYD`) and writes one PNG per screen
  to `sim/out/`.
- **Phone page:** `node web/mock.mjs` serves `web/wifimap.html` at
  `http://localhost:4246` with made-up signals.

See [SECURITY.md](SECURITY.md) for what ZScan does and does not protect against.
