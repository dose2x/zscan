// The detection engine still calls into parts of SquachWatch that ZScan left
// out (the mascot's collection games, the black box, SD logging, OTA). These
// are the stand-ins: each does nothing, or answers from ZScan's own settings.
// Ten functions in all -- the linker's list after the first build.

#include "state.h"
#include "bingo.h"
#include "blackbox.h"
#include "dex.h"
#include "ota_core.h"
#include "regulars.h"
#include "sd_log.h"
#include "settings.h"
#include "zs_settings.h"

// Collection games: nothing to collect.
void Bingo::note(DetectionType) {}
void Dex::note(DetectionType, int8_t) {}
void Regulars::note(const uint8_t*, DetectionType) {}

// Black box (keeps sightings across reboots): off. ready() false makes the
// engine skip its queue entirely.
bool BlackBox::ready() { return false; }
void BlackBox::noteDetection(const Detection&, bool) {}

// No over-the-air updates in ZScan: flash over USB.
bool OtaCore::restartPending() { return false; }

// No SD logging (yet).
bool SdLog::begin() { _ready = false; return false; }
void SdLog::logEvent(const Detection&) {}
void SdLog::tick() {}

// 5 GHz scanning, read only on boards that have it (the ESP32-C5): always on.
// It is that board's whole advantage over the classic CYD.
#if SQW_WIFI_5G
bool Settings::wifi5() { return true; }
#endif

// The one setting the engine reads: which kinds to report at all.
bool Settings::typeEnabled(DetectionType t) {
    if (t == DetectionType::IBEACON) return ZSettings::iBeacons();
    return true;
}
