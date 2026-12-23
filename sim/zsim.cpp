// ZScan PC renderer: runs the real src/zs_ui.cpp against SquachWatch's sim
// shims (display, touch, Arduino), with a fake engine holding made-up
// detections, taps through every screen and writes one PNG per screen.
//
//   build.sh   then   ./zsim.exe out/
//
// What this proves: layout, colours, text fitting, tap targets and screen
// flow. What it does not: anything about the radios.

#include <cstdio>
#include <cstring>
#include <string>
#include "Arduino.h"
#include "TFT_eSPI.h"
#include "sim_touch.h"
#include "png_writer.h"
#include "detection.h"
#include "ignore_list.h"
#include "zs_settings.h"
#include "zs_ui.h"
#include "places.h"

// ---- the engine: an in-memory log, newest first ---------------------
static Detection s_log[64];
static uint8_t   s_n = 0;
static uint32_t  s_seq = 0;

bool DetectionEngine::init() { return true; }
void DetectionEngine::loop() {}
void DetectionEngine::clearLog() { s_n = 0; _logCount = 0; _latest = nullptr; }
const Detection* DetectionEngine::logAt(uint8_t idx) const {
    return idx < s_n ? &s_log[s_n - 1 - idx] : nullptr;
}
void DetectionEngine::postBle(Detection d) {
    s_log[s_n++] = d;
    _logCount = s_n;
    _latest = &s_log[s_n - 1];
    _latestNew = true;
    _latestSeq = ++s_seq;
}

// ---- ignore list: in memory ------------------------------------------
static uint8_t s_ign[16][6]; static uint8_t s_ignN = 0;
static DetectionType s_ignT[16];
uint8_t IgnoreList::count() { return s_ignN; }
const uint8_t* IgnoreList::macAt(uint8_t i) { return i < s_ignN ? s_ign[i] : nullptr; }
DetectionType IgnoreList::typeAt(uint8_t i) { return i < s_ignN ? s_ignT[i] : DetectionType::UNKNOWN; }
void IgnoreList::clear() { s_ignN = 0; }
bool IgnoreList::remove(const uint8_t* m) {
    for (int i = 0; i < s_ignN; i++) if (!memcmp(s_ign[i], m, 6)) {
        for (int j = i; j + 1 < s_ignN; j++) { memcpy(s_ign[j], s_ign[j + 1], 6); s_ignT[j] = s_ignT[j + 1]; }
        s_ignN--; return true;
    }
    return false;
}
bool IgnoreList::contains(const uint8_t* m) {
    for (int i = 0; i < s_ignN; i++) if (!memcmp(s_ign[i], m, 6)) return true;
    return false;
}
bool IgnoreList::add(const uint8_t* m, DetectionType t) {
    if (s_ignN < 16) { s_ignT[s_ignN] = t; memcpy(s_ign[s_ignN++], m, 6); }
    return true;
}

extern void simMapClients(int c);
extern bool simMapActive();

// ---- harness ----------------------------------------------------------
TFT_eSPI        tft;
DetectionEngine engine;
static std::string outDir = "out/";

static void step(int ms = 50) { delay(ms); ZUI::loop(); }

static void at(int x, int y) {
    SimTouch::rawX = (uint16_t)(200 + x * 3600 / 320);
    SimTouch::rawY = (uint16_t)(200 + y * 3600 / 240);
}

// Taps are delivered on release, and a new press needs 150 ms since the last
// release -- so every tap starts with a short pause, like a real finger.
static void tap(int x, int y) {
    step(200);
    at(x, y);
    SimTouch::down = true;  step();
    SimTouch::down = false; step(); step();   // release needs 40 ms untouched
}

// Press at y0, slide to y1 a few pixels per frame, lift.
static void drag(int x, int y0, int y1) {
    step(200);
    at(x, y0); SimTouch::down = true; step(30);
    int dir = y1 > y0 ? 1 : -1;
    for (int y = y0; dir * (y1 - y) > 0; y += dir * 6) { at(x, y); step(20); }
    at(x, y1); step(20);
    SimTouch::down = false; step(); step();
}

static void shot(const char* name) {
    const auto& px = tft.pixelsRGB565();
    int w = tft.width(), h = tft.height();
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    for (size_t i = 0; i < px.size(); i++) {
        uint16_t c = px[i];
        rgb[i * 3 + 0] = (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
        rgb[i * 3 + 1] = (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
        rgb[i * 3 + 2] = (uint8_t)((c & 0x1F) * 255 / 31);
    }
    std::string p = outDir + name + ".png";
    PngWriter::write(p.c_str(), w, h, rgb.data());
    printf("wrote %s\n", p.c_str());
}

static Detection mk(uint8_t id, DetectionType t, int8_t rssi, int8_t prev, const char* vendor,
                    const char* name, Confidence c, uint32_t agoS, bool active = true) {
    Detection d{};
    uint8_t mac[6] = { 0xD4, 0x1A, 0x3F, 0x00, 0x7C, id };
    memcpy(d.mac, mac, 6);
    d.type = t; d.rssi = rssi; d.prevRssi = prev; d.channel = 6;
    d.vendor = vendor;
    if (name) strncpy(d.name, name, sizeof d.name - 1);
    d.lastSeen = millis() - agoS * 1000; d.firstSeen = d.lastSeen - 600000;
    d.hits = (uint16_t)(20 + id * 13); d.conf = c; d.active = active;
    return d;
}

int main(int argc, char** argv) {
    if (argc > 1) { outDir = argv[1]; if (outDir.back() != '/') outDir += '/'; }
    SimClock::virtualTime = true;
    SimClock::nowMs = 2000000;

    ZSettings::begin();
    Places::begin();
    tft.init(); tft.setRotation(1);
    ZUI::begin(tft, engine);

    for (int i = 0; i < 14; i++) { ZUI::bootFrame("starting Bluetooth", 0.1f + i * 0.04f); delay(50); }
    shot("01_boot");

    // A street's worth of sightings.
    engine.postBle(mk(1, DetectionType::RING,   -80, -80, "Ring LLC", nullptr, Confidence::HIGH_CONF, 2));
    engine.postBle(mk(2, DetectionType::AIRTAG, -64, -63, "Apple", "Find My", Confidence::MED_CONF, 1));
    engine.postBle(mk(3, DetectionType::AXON,   -71, -64, "Axon", "AB3-1F92", Confidence::HIGH_CONF, 3));
    engine.postBle(mk(4, DetectionType::DRONE,  -86, -92, "DJI", nullptr, Confidence::HIGH_CONF, 4));
    engine.postBle(mk(5, DetectionType::CAMERA, -77, -77, "Wyze Labs", nullptr, Confidence::LOW_CONF, 9));
    engine.postBle(mk(6, DetectionType::TILE,   -90, -90, "Tile", nullptr, Confidence::MED_CONF, 400, false));
    engine.postBle(mk(7, DetectionType::META,   -69, -74, "Luxottica", "Ray-Ban Meta", Confidence::MED_CONF, 2));
    engine.postBle(mk(8, DetectionType::FLOCK,  -58, -63, "Flock Safety", nullptr, Confidence::HIGH_CONF, 1));

    // Leaving boot judges everything caught during it: the Flock camera that
    // was already there must alert, not sit silently in the List.
    step(); step();
    shot("01b_boot_alert");
    printf("boot-time catch alerted: %s\n", tft.pixelsRGB565()[5 * 320 + 160] != tft.pixelsRGB565()[100 * 320 + 2] ? "check png" : "yes (alert card)");
    tap(53, 225);                 // Dismiss
    for (int i = 0; i < 12; i++) step(100);
    shot("02_list");

    // Drag the list up two rows: it should scroll, and open nothing.
    drag(160, 190, 190 - 2 * 28 - 14);
    step(100);
    shot("02b_list_scrolled");
    printf("after drag: screen still List = %s\n", tft.pixelsRGB565()[225 * 320 + 40] != 0 ? "yes" : "check png");
    drag(160, 80, 200);           // and back to the top
    step(100);

    // A real resistive press: the first reading is taken while still pressing
    // in (30 px off), and one wild reading lands mid-press. It must still be a
    // tap on the row under the finger, not a "drag" that does nothing.
    step(200);
    at(160, 62 + 14 + 30); SimTouch::down = true; step(5);
    at(160, 62 + 14); step(20); step(20); step(20);
    at(160, 200); step(10);
    at(160, 62 + 14); step(20);
    SimTouch::down = false; step(); step();
    step(600);
    shot("02c_noisy_tap_opens_row");
    tap(40, 11); step(600);       // Home

    tap(120, 225);                // Signal tab
    for (int i = 0; i < 20; i++) step(100);
    shot("03_signal");

    tap(200, 225);                // Log tab
    step(1100);
    shot("04_log");

    // A catch lands between the paint and the tap: the tap must still open
    // the row that was on screen (Flock Safety), not the new one.
    engine.postBle(mk(12, DetectionType::DRONE, -84, -84, "Skydio", "Skydio X10", Confidence::MED_CONF, 0));
    tap(160, 24 + 14);
    step(1100);
    shot("04b_log_tap_after_new_catch");
    tap(280, 225);                // Back -> Log
    step(1100);

    tap(280, 225);                // Setup tab
    step(500);
    shot("05_setup");
    tap(160, 196);                // the easter egg
    step(500);
    shot("06_setup_egg");

    tap(40, 225);                 // List
    step(600);
    tap(160, 62 + 14);            // first row (closest) -> detail
    for (int i = 0; i < 25; i++) {
        s_log[7].rssi = (int8_t)(-62 + (i % 7) - (i / 5));
        step(1000);
    }
    shot("07_detail");
    // Past 150 samples the graph scrolls; it must keep its line, not blank.
    for (int i = 25; i < 175; i++) {
        s_log[7].rssi = (int8_t)(-62 + (i % 9) - (i % 23) / 3);
        step(1000);
    }
    shot("07b_detail_graph_full");

    tap(53, 225);                 // Hunt
    step(400);
    shot("08_hunt");

    // Alert during a hunt: held, not shown, until the hunt ends.
    engine.postBle(mk(10, DetectionType::AXON, -66, -70, "Axon", "AB4-77C1", Confidence::HIGH_CONF, 0));
    step(); step();
    shot("08b_hunt_held_alert");
    tap(160, 225);                // Back -> the held alert should show now
    step(); step();
    shot("08c_alert_after_hunt");
    tap(53, 225);                 // Dismiss
    step(600);

    // A bouncy press on Clear log: down, 10 ms up, down again. Must NOT clear.
    tap(280, 225); step(500);
    SimTouch::rawX = (uint16_t)(200 + 160 * 3600 / 320);
    SimTouch::rawY = (uint16_t)(200 + (24 + 6 * 17 + 8) * 3600 / 240);
    SimTouch::down = true;  step(20);
    SimTouch::down = false; step(10);
    SimTouch::down = true;  step(20);
    SimTouch::down = false; step(); step();
    printf("after bouncy Clear-log press: %u rows (want 10, not 0)\n", engine.logCount());
    shot("08d_setup_armed");
    tap(40, 225); step(600);      // back to List

    // A new catch, high risk: the alert should take the screen.
    engine.postBle(mk(9, DetectionType::ALPR, -61, -70, "Motorola Solutions", nullptr, Confidence::HIGH_CONF, 0));
    step(); step();
    shot("09_alert");

    // Ignore needs two taps: one only arms it ("Sure? tap").
    tap(266, 225); step();
    shot("10_alert_ignore_armed");
    printf("after one Ignore tap: %u ignored (want 0)\n", IgnoreList::count());
    step(500);
    tap(266, 225); step(600);
    printf("after confirm: %u ignored (want 1)\n", IgnoreList::count());

    // A hostile name: control characters must show as '?'.
    Detection evil = mk(11, DetectionType::SKIMMER, -60, -60, "", "HC-05\x1b[2J\x07!", Confidence::HIGH_CONF, 0);
    engine.postBle(evil);
    step(); step();
    shot("11_alert_hostile_name");
    tap(53, 225); step(600);      // dismiss

    // Setup > Ignored devices: the list, then one tap takes it back.
    tap(280, 225); step(500);
    tap(160, 24 + 7 * 17 + 8); step(500);
    shot("12_ignored_list");
    tap(160, 24 + 14); step(500);
    printf("after tapping the row: %u ignored (want 0)\n", IgnoreList::count());
    shot("13_ignored_empty");

    // Home, top-left: from Ignored, from Detail and from Hunt, back to List.
    tap(40, 11); step(600);
    shot("14_home_from_ignored");
    tap(160, 62 + 14); step(600);  // a row -> Detail (shows the house)
    shot("15_detail_home_button");
    tap(40, 11); step(600);
    shot("16_home_from_detail");
    tap(120, 225); step(600);      // Signal tab, then a row -> Hunt
    tap(160, 62 + 14); step(600);
    tap(40, 11); step(600);
    shot("17_home_from_hunt");

    // On a tab the logo replays the boot screen, then hands back the tab.
    tap(40, 11);
    for (int i = 0; i < 50; i++) step(50);        // 2.5 s in
    shot("18_logo_replay");
    for (int i = 0; i < 60; i++) step(50);        // past the end
    shot("19_after_replay");
    // A tap during the replay skips it.
    tap(280, 225); step(300);                     // Setup tab
    tap(40, 11);
    for (int i = 0; i < 10; i++) step(50);
    tap(160, 120); step(300);
    shot("20_replay_skipped_to_setup");

    // FOLLOWING. Three stops, 20 minutes apart in all; an AirTag away from its
    // owner heard at every one of them, and a second one that is only away.
    tap(40, 225); step(600);                      // List
    uint32_t t0 = millis();
    Places::forceNew(t0 - 1200000); Places::forceNew(t0 - 600000); Places::forceNew(t0);
    Detection tail = mk(13, DetectionType::AIRTAG, -40, -40, "Apple", nullptr, Confidence::MED_CONF, 0);
    tail.owner = OWNER_AWAY; tail.stops = 3;
    for (int i = 0; i < 3; i++) {
        tail.stopPlace[i] = (uint8_t)(i + 1);
        tail.stopFirstMin[i] = (uint16_t)((t0 - 1200000 + i * 600000) / 60000);
        tail.stopLastMin[i]  = (uint16_t)(tail.stopFirstMin[i] + 1);
    }
    Detection lost = mk(14, DetectionType::AIRTAG, -42, -42, "Apple", nullptr, Confidence::MED_CONF, 0);
    lost.owner = OWNER_AWAY;
    engine.postBle(lost);
    engine.postBle(tail);
    step(); step();
    shot("21_before_follow_check");               // AirTags are not "high only": no card yet
    for (int i = 0; i < 60; i++) step(100);       // the 5 s FOLLOWING check
    shot("22_following_alert");
    tap(53, 225); step(600);                      // Dismiss
    for (int i = 0; i < 6; i++) step(100);
    shot("23_list_following_and_away");
    tap(160, 62 + 14); step(1100);                // top row: the tail
    shot("24_detail_following");

    // Two alerts for one waiting slot: during a hunt a plate reader takes it,
    // then a second tag turns FOLLOWING. Neither may be lost -- the catch
    // shows when the hunt ends, and the FOLLOWING card right after it.
    tap(53, 225); step(400);                      // Detail -> Hunt
    engine.postBle(mk(16, DetectionType::ALPR, -58, -66, "Motorola Solutions", nullptr, Confidence::HIGH_CONF, 0));
    step(); step();
    Detection tail2 = tail; tail2.mac[5] = 15; tail2.rssi = tail2.prevRssi = -48;
    engine.postBle(tail2);
    for (int i = 0; i < 60; i++) step(100);       // a FOLLOWING check comes and goes
    tap(160, 225); step(); step();                // end the hunt
    shot("25_after_hunt_the_catch");
    tap(53, 225); step(600);                      // Dismiss it
    for (int i = 0; i < 60; i++) step(100);       // the next FOLLOWING check
    shot("26_following_not_lost");
    tap(53, 225); step(400);

    // ---- the WiFi map
    tap(280, 225); step(500);                     // Setup, whose first row it is
    shot("30_setup_with_map");
    tap(160, 24 + 8); step(300);
    shot("31_map_nets_listening");
    step(1000); step(500);
    shot("32_map_nets");
    tap(100, 24 + 14); step(500);
    shot("33_map_empty");
    static const int spots[][2] = { { 80, 80 }, { 160, 60 }, { 250, 90 }, { 290, 170 }, { 60, 170 }, { 170, 150 } };
    for (auto& s : spots) {
        tap(s[0], s[1]); step(400);
        if (&s == &spots[1]) shot("34_map_measuring");
        step(700); step(500);
    }
    shot("35_map_24");
    // A new catch while mapping must wait, not cover the map.
    engine.postBle(mk(17, DetectionType::FLOCK, -50, -60, "Flock Safety", nullptr, Confidence::HIGH_CONF, 0));
    step(); step();
    tap(120, 225); step(500);
    shot("36_map_5");
    tap(80, 80); step(500);
    shot("37_map_picked");
    tap(160, 225); step(500);                     // Delete
    shot("38_map_deleted");
    tap(200, 225); step(300); tap(200, 225); step(500);
    tap(130, 70); step(700); step(700); tap(180, 150); step(700); step(700);
    shot("39_map_plan");
    tap(280, 225); step(500);
    shot("40_map_phone_join");
    simMapClients(1); step(500);
    shot("41_map_phone_open");
    tap(80, 225); step(300);
    printf("map keeps the radio while open: %s\n", simMapActive() ? "yes" : "NO");
    tap(290, 11); step(500);                      // change network: asks first
    tap(100, 24 + 28 + 14); step(500);
    shot("42_map_change_asks");
    tap(40, 11); step(); step();                  // Home, by the corner
    printf("detection resumes on leaving: %s\n", simMapActive() ? "NO" : "yes");
    step(100);
    shot("43_waiting_alert_after_map");
    return 0;
}
