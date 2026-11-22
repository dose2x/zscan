#pragma once
#include <TFT_eSPI.h>
#include "detection.h"

// ZScan's screens. One namespace, one draw loop: the engine is only ever
// read from, never driven, so nothing here can change what gets detected.
namespace ZUI {
    void begin(TFT_eSPI& tft, DetectionEngine& eng);

    // Boot screen. Call bootFrame() as often as you like while the radios
    // start; each call advances the radar sweep one step (~20 fps at 50 ms).
    void bootFrame(const char* status, float progress01);

    // Touch, alerts and redraws. Call every pass of loop().
    void loop();
}
