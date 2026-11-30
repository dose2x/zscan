// ZScan -- surveillance detector for the ESP32-2432S028R ("Cheap Yellow Display").
//
// Detection engine: SquachWatch-CYD (https://github.com/skizzophrenic/SquachWatch-CYD),
// GPL-3.0. UI, boot art and this file: Zephyr Dynamics, also GPL-3.0.

#include <Arduino.h>
#include <TFT_eSPI.h>
#include "detection.h"
#include "ignore_list.h"
#include "places.h"
#include "zs_config.h"
#include "zs_settings.h"
#include "zs_ui.h"

TFT_eSPI        tft;
DetectionEngine engine;

// Runs the boot radar for `ms` with a status line.
static void bootFor(uint32_t ms, const char* status, float from, float to) {
    uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        float p = from + (to - from) * (float)(millis() - t0) / (float)ms;
        ZUI::bootFrame(status, p);
        delay(50);
    }
}

void setup() {
    Serial.begin(SERIAL_BAUD);
    Serial.printf("\n%s %s\n", ZS_DEVICE_NAME, FIRMWARE_VERSION);

    ZSettings::begin();
    IgnoreList::begin();
    Places::begin();              // stops, by the WiFi around: what FOLLOWING counts

    tft.init();
    tft.setRotation(1);           // landscape, 320x240
    ZUI::begin(tft, engine);

    // ~5 s in all (3x the first cut), so the name and credit can be read.
    bootFor(ZS_BOOT_MS_WIFI, "starting WiFi", 0.0f, 0.35f);
    ZUI::bootFrame("starting WiFi and Bluetooth", 0.4f);
    if (!engine.init()) Serial.println("engine init reported a problem");
    bootFor(ZS_BOOT_MS_BT, "starting Bluetooth", 0.4f, 0.8f);
    bootFor(ZS_BOOT_MS_READY, "ready", 0.8f, 1.0f);
}

void loop() {
    engine.loop();
    ZUI::loop();
    delay(2);
}
