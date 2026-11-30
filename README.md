# ZScan

**Surveillance Detector** for the Cheap Yellow Display (ESP32-2432S028R) and the
RockBase NM-CYD-C5. Powered by Zephyr Dynamics.

ZScan listens for Bluetooth and WiFi surveillance gear (body cams, ALPR and Flock
cameras, trackers, drones, skimmers and more) and shows them on a touch UI:
List, Signal, Log, Setup, plus Device, Hunt and Ignored screens.

## Credit and license

The detection engine is [SquachWatch-CYD](https://github.com/skizzophrenic/SquachWatch-CYD),
used unchanged (synced with upstream `0224887`, 2026-11-29, including its
Trail and Places modules for the FOLLOWING verdict). The character animations and extras were removed and replaced
with the ZScan UI (`src/zs_ui.cpp`), boot radar and settings. GPL-3.0, see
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

## PC screenshots

`sim/build.sh` builds the real UI against SquachWatch-CYD's sim shims (expects a
clone at `../SquachWatch-CYD`) and writes one PNG per screen to `sim/out/`.

See [SECURITY.md](SECURITY.md) for what ZScan does and does not protect against.
