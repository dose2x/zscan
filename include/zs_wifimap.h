#pragma once
// WiFi map: how strong one chosen network is at each spot of a home.
// This is the part with no screen in it: scanning, the saved map, and the
// page a phone opens. The C5's own screens are in src/zs_ui_map.inc.
//
// While it is active the detection engine is parked (startUpdateRadio()):
// one radio cannot hop for surveillance gear and time a router's beacons.
//
// Positions are 0..10000 across and down the floor's picture, so the C5
// screen, the phone and any later plan size all mean the same spot.

#include <math.h>
#include <stdint.h>

class DetectionEngine;

namespace WifiMap {
    constexpr int     FLOORS = 3, MAX_POINTS = 120, MAX_NETS = 40;
    constexpr int8_t  NOT_HEARD = 0;            // no reading is ever 0 dBm
    constexpr int     THUMB_W = 304, THUMB_H = 164;   // the C5's map area
    constexpr int     GRID_X = 16, GRID_Y = 9;        // a floor without a plan

    struct Floor { uint16_t w, h; uint8_t plan, thumb; uint16_t rev; };
    struct Point { uint16_t id; uint8_t floor; int8_t r24, r5; uint16_t x, y; };
    struct Net   { char ssid[33]; int8_t r24, r5; };

    enum Job : uint8_t { IDLE, SWEEP, MEASURE };

    void begin(DetectionEngine& e);             // parks detection, starts a sweep
    void end();                                 // phone off, detection back on
    bool active();
    void tick();                                // every pass of loop()

    Job         job();
    int         progress();                     // 0..100
    const char* error();                        // "" or why the last job gave nothing
    uint32_t    revision();                     // changes whenever the map does

    int         netCount();
    const Net&  net(int i);
    bool        sweep();
    const char* ssid();                         // "" until one is chosen
    void        chooseNet(int i);               // another network clears the readings

    const Floor& floorAt(int f);
    int          pointCount();
    const Point& point(int i);
    int          pointsOn(int f);
    bool         measure(int f, int x, int y, uint16_t redoId = 0);
    bool         measuring(int& f, int& x, int& y);
    void         removePoint(uint16_t id);
    void         clearFloor(int f);

    // The floor plan as grey rows, THUMB size or smaller; see fitThumb().
    bool thumbOpen(int f);
    bool thumbRow(uint8_t* row, int w);
    void thumbClose();

    bool        phoneStart();
    void        phoneStop();
    bool        phoneOn();
    int         phoneClients();
    const char* apName();
    const char* apPass();
    const char* phoneUrl();
    // One QR code as size*size cells of 0/1. false = does not fit.
    constexpr int QR_MAX = 45;
    bool        qr(const char* text, uint8_t* cells, int& size);

    // ---- shared by the C5's drawing and the page's sizes
    inline void fitThumb(int w, int h, int& tw, int& th) {
        if (w < 1) w = 1;
        if (h < 1) h = 1;
        tw = THUMB_W; th = THUMB_W * h / w;
        if (th > THUMB_H) { th = THUMB_H; tw = THUMB_H * w / h; }
        if (tw < 1) tw = 1;
        if (th < 1) th = 1;
    }

    inline float levelOf(const Point& p, bool five) {
        const int8_t r = five ? p.r5 : p.r24;
        return r == NOT_HEARD ? -95.0f : (float)r;
    }

    // Signal estimated at (x, y) on a floor: the average of its readings,
    // nearer ones counting more. `cover` is 0..1, how close the nearest
    // reading is; past about a fifth of the plan nothing is claimed.
    // web/wifimap.html does the same sum.
    inline float estimate(int f, bool five, float x, float y, float& cover) {
        const float asp = (float)floorAt(f).h / (float)(floorAt(f).w ? floorAt(f).w : 1);
        float sum = 0, wt = 0, near2 = 1e9f;
        for (int i = 0; i < pointCount(); i++) {
            const Point& p = point(i);
            if (p.floor != f) continue;
            const float dx = (p.x - x) / 10000.0f, dy = (p.y - y) / 10000.0f * asp;
            const float d2 = dx * dx + dy * dy, w = 1.0f / (d2 + 0.0004f);
            sum += w * levelOf(p, five); wt += w;
            if (d2 < near2) near2 = d2;
        }
        const float d = sqrtf(near2);
        cover = d < 0.12f ? 1.0f : d > 0.22f ? 0.0f : (0.22f - d) / 0.10f;
        return wt > 0 ? sum / wt : -95.0f;
    }

    inline const char* wordFor(int8_t r) {
        return r == NOT_HEARD ? "no signal" : r >= -60 ? "strong" : r >= -70 ? "good" : r >= -80 ? "weak" : "very weak";
    }
}
