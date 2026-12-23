// ZScan UI -- boot radar, List, Signal, Log, Setup, Detail, Hunt, Alert, WiFi map.
//
// Draws straight to the panel, with one 320x28 sprite for list rows so a
// refresh repaints a row in one push instead of flickering through a clear.
// 320x240 at 16 bits would be 150 KB, which the plain ESP32 cannot spare
// alongside WiFi and Bluetooth; the row sprite is 18 KB.

#include <Arduino.h>
#include <SPI.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>
#include <math.h>

#include "zs_config.h"
#include "zs_settings.h"
#include "zs_ui.h"
#include "zs_wifimap.h"
#include "detection.h"
#include "ignore_list.h"
#include "state.h"
#include "trail.h"

namespace {

// ---------------------------------------------------------------- colours
constexpr uint16_t C(uint8_t r, uint8_t g, uint8_t b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
constexpr uint16_t BG    = C(11, 13, 16);
constexpr uint16_t PANEL = C(22, 25, 30);
constexpr uint16_t LINE  = C(28, 32, 38);
constexpr uint16_t SEL   = C(35, 40, 48);
constexpr uint16_t TXT   = C(230, 232, 235);
constexpr uint16_t DIM   = C(154, 163, 173);
constexpr uint16_t FAINT = C(95, 102, 112);
constexpr uint16_t TEAL  = C(93, 202, 165);
constexpr uint16_t ROSE  = C(240, 149, 149);

struct Group { uint16_t bg, fg, bar, deep; };
const Group G_RED   = { C(80, 19, 19),  C(247, 193, 193), C(240, 149, 149), C(121, 31, 31) };
const Group G_AMBER = { C(65, 36, 2),   C(250, 199, 117), C(239, 159, 39),  C(99, 56, 6)   };
const Group G_BLUE  = { C(4, 44, 83),   C(181, 212, 244), C(133, 183, 235), C(12, 68, 124) };
const Group G_TEAL  = { C(4, 52, 44),   C(159, 225, 203), C(93, 202, 165),  C(8, 80, 65)   };

const Group& groupOf(DetectionType t) {
    switch (t) {
        case DetectionType::FLOCK: case DetectionType::AXON:
        case DetectionType::ALPR:  case DetectionType::RAVEN:
            return G_RED;
        case DetectionType::AIRTAG: case DetectionType::SAMSUNG_TAG:
        case DetectionType::GOOGLE_TAG: case DetectionType::TILE:
        case DetectionType::META:
            return G_AMBER;
        case DetectionType::CAMERA: case DetectionType::RING:
        case DetectionType::IBEACON: case DetectionType::LISTENER:
            return G_BLUE;
        default:
            return G_TEAL;
    }
}

// Worth a full-screen interruption under "high only".
bool highRisk(DetectionType t) {
    switch (t) {
        case DetectionType::FLOCK: case DetectionType::AXON:
        case DetectionType::ALPR:  case DetectionType::RAVEN:
        case DetectionType::SKIMMER: case DetectionType::HACKER:
        case DetectionType::DEAUTH: case DetectionType::EVILTWIN:
        case DetectionType::MINE:
            return true;
        default:
            return false;
    }
}

const char* tagText(DetectionType t) {
    switch (t) {
        case DetectionType::META:        return "GLASSES";
        case DetectionType::SAMSUNG_TAG: return "S-TAG";
        case DetectionType::GOOGLE_TAG:  return "G-TAG";
        case DetectionType::EVILTWIN:    return "FAKE AP";
        case DetectionType::MINE:        return "MINE";
        case DetectionType::LISTENER:    return "SPEAKER";
        case DetectionType::UNKNOWN:     return "?";
        default:                         return detectionTypeName(t);
    }
}

// What the alert card calls it, in words.
const char* kindText(DetectionType t) {
    switch (t) {
        case DetectionType::FLOCK:   return "FLOCK camera";
        case DetectionType::AXON:    return "Axon body cam";
        case DetectionType::ALPR:    return "Plate reader";
        case DetectionType::RAVEN:   return "Gunshot sensor";
        case DetectionType::SKIMMER: return "Card skimmer";
        case DetectionType::HACKER:  return "Hacking tool";
        case DetectionType::DEAUTH:  return "WiFi attack";
        case DetectionType::EVILTWIN:return "Fake WiFi AP";
        case DetectionType::META:    return "Camera glasses";
        case DetectionType::AIRTAG:  return "AirTag";
        case DetectionType::SAMSUNG_TAG: return "SmartTag";
        case DetectionType::GOOGLE_TAG:  return "Find My tag";
        case DetectionType::TILE:    return "Tile tracker";
        case DetectionType::DRONE:   return "Drone";
        case DetectionType::CAMERA:  return "IP camera";
        case DetectionType::RING:    return "Ring camera";
        case DetectionType::IBEACON: return "iBeacon";
        case DetectionType::LISTENER:return "Smart speaker";
        case DetectionType::MINE:    return "Your alert";
        default:                     return "Device";
    }
}

const char* confText(Confidence c) {
    switch (c) {
        case Confidence::HIGH_CONF: return "high";
        case Confidence::MED_CONF:  return "medium";
        default:                    return "low";
    }
}

// ---------------------------------------------------------------- state
TFT_eSPI*        T = nullptr;
DetectionEngine* E = nullptr;
TFT_eSprite*     rowSpr = nullptr;     // nullptr if the heap said no

#if !defined(ZS_TOUCH_SHARED_BUS)
SPIClass            tsSpi(HSPI);
XPT2046_Touchscreen ts(ZS_TOUCH_CS, ZS_TOUCH_IRQ);
#endif

enum Screen : uint8_t { S_BOOT, S_LIST, S_SIGNAL, S_LOG, S_SETUP, S_DETAIL, S_HUNT, S_ALERT, S_IGNORED,
                        S_MAP, S_MAPNET, S_MAPPHONE,    // the WiFi map (zs_ui_map.inc)
                        S_REPLAY };     // the boot screen again, from a tap on the logo

uint32_t replayAt = 0;
Screen   replayFrom = S_LIST;          // the tab to go back to

// SECURITY FIX (vibeguard #1): ignoring a device silences its alerts for
// good, so it takes two deliberate taps, and Setup > Ignored devices lists
// every entry with a way to take it back.
uint32_t ignoreArmedUntil = 0, ignClearArmedUntil = 0;


// Two-tap confirm: the first tap arms for 3 s, the second must come at least
// 400 ms later so a single bouncy or long press can never be both.
bool confirmTap(uint32_t& armedUntil) {
    uint32_t now = millis();
    if (now < armedUntil && now + 3000 - armedUntil >= 400) { armedUntil = 0; return true; }
    if (now >= armedUntil) armedUntil = now + 3000;
    return false;
}
Screen   cur = S_BOOT;
Screen   lastTab = S_LIST;
bool     needFull = true;
uint32_t lastPaint = 0, lastStatus = 0, lastIcon = 0;

uint8_t  selMac[6] = {0};
bool     selValid = false;

bool     eggOpen = false;
uint32_t clearArmedUntil = 0;

uint32_t alertSeq = 0;
uint32_t alertShownAt = 0;
uint32_t alertScanMs = 0;              // rows first seen after this are unjudged
Detection alertCopy;                   // a copy: the row can move under us
bool     alertNew = true;              // "new" vs "back again", taken with the copy
Detection pendingAlert;                // held while hunting, shown after
bool     pendingValid = false, pendingNew = true;

uint32_t lastTouchMs = 0;
float    fit[6];                       // raw touch -> screen, see defaultFit()/calibrate()
bool     fitSaved = false;
bool     asleep = false;
bool     wasTouched = false;
uint32_t ledUntil = 0;

// Signal history for Detail/Hunt, one sample a second.
constexpr int HIST = 150;
int8_t   hist[HIST];
int      histN = 0;
uint32_t lastHist = 0;

// Smoothed signal per device, for the Signal tab.
struct Smooth { uint8_t mac[6]; float ema; uint32_t seen; uint8_t rank; bool used; };
constexpr int SMN = 24;
Smooth sm[SMN];

// ---------------------------------------------------------------- helpers
inline bool sameMac(const uint8_t* a, const uint8_t* b) { return memcmp(a, b, 6) == 0; }

const Detection* findByMac(const uint8_t* mac) {
    for (uint8_t i = 0; i < E->logCount(); i++) {
        const Detection* d = E->logAt(i);
        if (d && sameMac(d->mac, mac)) return d;
    }
    return nullptr;
}

// SECURITY FIX (vibeguard #5): a device's advertised name is whatever its
// sender chose. Only printable ASCII reaches the screen; anything else shows
// as '?'. Done here, not in the engine, so signature matching still sees the
// raw name. Returns a buffer that the next call overwrites -- callers copy or
// draw it at once.
const char* labelOf(const Detection& d) {
    if (d.name[0]) {
        static char clean[sizeof d.name];
        size_t i = 0;
        for (; i < sizeof clean - 1 && d.name[i]; i++) {
            unsigned char c = (unsigned char)d.name[i];
            clean[i] = (c >= 0x20 && c <= 0x7E) ? (char)c : '?';
        }
        clean[i] = 0;
        return clean;
    }
    const char* v = vendorText(d);
    return v[0] ? v : kindText(d.type);
}

// The one thing worth flagging on a row, if any. FOLLOWING (Trail: heard at
// three or more of your stops, over 15 min or more, and at every one between)
// outranks AWAY (a tracker's own advert saying its owner is not near it),
// being the stronger claim. AWAY alone is common -- lost keys on a bus.
enum Flag : uint8_t { FLAG_NONE, FLAG_AWAY, FLAG_FOLLOW };
Flag flagOf(const Detection& d) {
    if (Trail::following(d)) return FLAG_FOLLOW;
    if (d.owner == OWNER_AWAY) return FLAG_AWAY;
    return FLAG_NONE;
}
uint16_t flagColour(Flag f);           // after the colours' groups, below
const char* flagShort(Flag f) { return f == FLAG_FOLLOW ? "FOLLOWING" : f == FLAG_AWAY ? "AWAY" : ""; }

int trendOf(const Detection& d) {
    if (d.prevRssi == 0) return 0;
    int diff = (int)d.rssi - (int)d.prevRssi;
    return diff >= 4 ? 1 : diff <= -4 ? -1 : 0;
}

float pctOf(float rssi) {
    float p = (rssi + 95.0f) / 55.0f;
    return p < 0 ? 0 : p > 1 ? 1 : p;
}

uint32_t secsAgo(const Detection& d) {
    if (d.restored || d.lastSeen == 0) return UINT32_MAX;
    return (millis() - d.lastSeen) / 1000;
}

void fmtAgo(char* out, size_t n, uint32_t s) {
    if (s == UINT32_MAX)   snprintf(out, n, "earlier");
    else if (s < 5)        snprintf(out, n, "now");
    else if (s < 60)       snprintf(out, n, "%lus", (unsigned long)s);
    else if (s < 3600)     snprintf(out, n, "%lum", (unsigned long)(s / 60));
    else                   snprintf(out, n, "%luh", (unsigned long)(s / 3600));
}

void fmtMac(char* out, size_t n, const uint8_t* m) {
    snprintf(out, n, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

// Clip a string to a pixel width in a font, with "..".
void clipTo(TFT_eSPI& g, const char* in, char* out, size_t n, int maxW, uint8_t font) {
    strncpy(out, in, n - 1); out[n - 1] = 0;
    if (g.textWidth(out, font) <= maxW) return;
    size_t len = strlen(out);
    while (len > 1) {
        out[--len] = 0;
        char tmp[48]; snprintf(tmp, sizeof tmp, "%s..", out);
        if (g.textWidth(tmp, font) <= maxW) { strncpy(out, tmp, n - 1); out[n - 1] = 0; return; }
    }
}

#if defined(NM_CYD_C5)
// Arduino core 3: LEDC is addressed by pin, the channel is allocated inside.
void backlight(uint8_t pct) { ledcWrite(ZS_BL_PIN, (uint32_t)pct * 255 / 100); }

// The WS2812 is written over RMT, so only when the colour actually changes.
void led(bool r, bool g, bool b) {
    static int8_t last = -1;
    int8_t now = (int8_t)((r ? 4 : 0) | (g ? 2 : 0) | (b ? 1 : 0));
    if (now == last) return;
    last = now;
    rgbLedWrite(ZS_LED_WS2812, r ? 64 : 0, g ? 64 : 0, b ? 64 : 0);
}
#else
void backlight(uint8_t pct) { ledcWrite(ZS_BL_CHANNEL, (uint32_t)pct * 255 / 100); }

void led(bool r, bool g, bool b) {      // active LOW
    digitalWrite(ZS_LED_R, r ? LOW : HIGH);
    digitalWrite(ZS_LED_G, g ? LOW : HIGH);
    digitalWrite(ZS_LED_B, b ? LOW : HIGH);
}
#endif

uint16_t flagColour(Flag f) { return f == FLAG_FOLLOW ? ROSE : G_AMBER.bar; }

// Ends the alert blink for good; led(false...) alone is undone by the
// blink timer on the next pass.
void stopLed() { ledUntil = 0; led(false, false, false); }

// ---------------------------------------------------------------- primitives
void drawTag(TFT_eSPI& g, int x, int y, DetectionType t) {
    const Group& gr = groupOf(t);
    g.fillRoundRect(x, y, 58, 15, 3, gr.bg);
    g.setTextDatum(MC_DATUM);
    g.setTextColor(gr.fg, gr.bg);
    g.drawString(tagText(t), x + 29, y + 8, 1);
}

void drawTrend(TFT_eSPI& g, int x, int y, int tr) {
    if (tr > 0)      g.fillTriangle(x, y + 4, x + 8, y + 4, x + 4, y - 3, TEAL);
    else if (tr < 0) g.fillTriangle(x, y - 3, x + 8, y - 3, x + 4, y + 4, ROSE);
    else             g.fillCircle(x + 4, y, 1, DIM);
}

// "A · B" with a drawn middle dot, centred. The GLCD font has no "·".
void drawDotPair(int y, const char* a, uint16_t ca, const char* b, uint16_t cb) {
    int wa = T->textWidth(a, 1), wb = T->textWidth(b, 1);
    int x = 160 - (wa + 13 + wb) / 2;
    T->setTextDatum(TL_DATUM);
    T->setTextColor(ca, BG); T->drawString(a, x, y, 1);
    T->fillCircle(x + wa + 6, y + 3, 1, FAINT);
    T->setTextColor(cb, BG); T->drawString(b, x + wa + 13, y, 1);
}

// Text drawn over its own old value: the padding paints background only
// around the new glyphs, so nothing is ever cleared to black first. That
// clear-then-draw was the flashing.
void drawPadded(const char* s, int x, int y, uint8_t datum, uint8_t font, uint16_t fg, int padW,
                uint16_t bg = BG) {
    T->setTextDatum(datum); T->setTextColor(fg, bg);
    T->setTextPadding(padW);
    T->drawString(s, x, y, font);
    T->setTextPadding(0);
}

// A meter as two plain rects, filled part and rest, so neither half is ever
// wiped before it is redrawn.
void drawMeter(int x, int y, int w, int h, float p, uint16_t on, uint16_t off) {
    int f = (int)(w * (p < 0 ? 0 : p > 1 ? 1 : p));
    if (f > 0) T->fillRect(x, y, f, h, on);
    if (f < w) T->fillRect(x + f, y, w - f, h, off);
}

void statusIcon() {
    // A tiny radar: the same sweep as the boot logo, at 15 px.
    static float a = 0;
    a += 0.35f; if (a > TWO_PI) a -= TWO_PI;
    T->fillRect(2, 2, 19, 19, PANEL);
    T->drawCircle(11, 11, 7, C(47, 122, 99));
    T->drawCircle(11, 11, 3, C(47, 122, 99));
    T->drawLine(11, 11, 11 + (int)lroundf(7 * cosf(a)), 11 + (int)lroundf(7 * sinf(a)), TEAL);
    T->fillCircle(11, 11, 1, TEAL);
}

void statusUptime();
void statusBar() {
    T->fillRect(0, 0, 320, 22, PANEL);
    statusIcon();
    T->setTextDatum(ML_DATUM);
    T->setTextColor(TXT, PANEL);
    T->drawString(ZS_DEVICE_NAME, 26, 11, 2);
    T->setTextColor(DIM, PANEL);
    T->setTextDatum(MC_DATUM);
    T->drawString("WiFi + BLE scanning", 170, 11, 1);
    statusUptime();
}

// Just the clock, over its own old text; the once-a-second refresh.
void statusUptime() {
    uint32_t m = millis() / 60000;
    char up[16]; snprintf(up, sizeof up, "up %lu:%02lu", (unsigned long)(m / 60), (unsigned long)(m % 60));
    drawPadded(up, 314, 11, MR_DATUM, 1, DIM, 60, PANEL);
}

// Home lives in the top-left corner of every screen but Alert (HOME_W x HOME_H).
// On the tabs the ZScan logo sits there; sub-screens draw a house + "Home" so it
// never reads as a second Back (Back stays in the bottom bar).
constexpr int HOME_W = 110, HOME_H = 24;

void homeIcon() {
    T->fillTriangle(5, 11, 13, 4, 21, 11, TEAL);    // roof
    T->fillRect(8, 11, 11, 7, TEAL);                // walls
    T->fillRect(12, 14, 3, 4, PANEL);               // door
    T->setTextDatum(ML_DATUM);
    T->setTextColor(TXT, PANEL);
    T->drawString("Home", 26, 11, 2);
}

void subBar(const char* title) {
    T->fillRect(0, 0, 320, 22, PANEL);
    homeIcon();
    T->setTextColor(DIM, PANEL);
    T->setTextDatum(MC_DATUM); T->drawString(title, 160, 11, 2);
}

void navBar(const char* const labels[], int n, int on, uint16_t bg = PANEL, uint16_t onBg = SEL,
            uint16_t fg = DIM, uint16_t onFg = TXT) {
    int w = 320 / n;
    for (int i = 0; i < n; i++) {
        bool a = (i == on);
        T->fillRect(i * w, 210, w - (i < n - 1 ? 1 : 0), 30, a ? onBg : bg);
        T->setTextDatum(MC_DATUM);
        T->setTextColor(a ? onFg : fg, a ? onBg : bg);
        T->drawString(labels[i], i * w + w / 2, 225, 2);
    }
}

const char* const TABS[] = { "List", "Signal", "Log", "Setup" };
int tabIndex(Screen s) { return s == S_LIST ? 0 : s == S_SIGNAL ? 1 : s == S_LOG ? 2 : s == S_SETUP ? 3 : -1; }

// Rows go through the sprite when there is one, else straight to the panel.
TFT_eSPI& rowTarget(int& yOff, int y) {
    if (rowSpr) { yOff = 0; rowSpr->fillSprite(BG); return *rowSpr; }
    yOff = y; T->fillRect(0, y, 320, 28, BG); return *T;
}
void rowPush(int y) { if (rowSpr) rowSpr->pushSprite(0, y); }

// ---------------------------------------------------------------- active set
int collectActive(const Detection** out, int max) {
    int n = 0;
    for (uint8_t i = 0; i < E->logCount() && n < max; i++) {
        const Detection* d = E->logAt(i);
        if (d && d->active) out[n++] = d;
    }
    return n;
}

// ================================================================ LIST
constexpr int LIST_Y = 62, ROW_H = 28, LIST_ROWS = 5;
uint8_t listMac[LIST_ROWS][6];      // MACs, not pointers: the ring reuses slots
int listN = 0;

// Scroll positions, in rows from the top, one per scrolling screen. Dragging
// moves them (onScroll); each paint clamps its own to what exists.
int listOff = 0, sigOff = 0, logOff = 0, ignOff = 0;

int clampOff(int off, int total, int vis) {
    int mx = total > vis ? total - vis : 0;
    return off < 0 ? 0 : off > mx ? mx : off;
}

// One row's slice of the scrollbar: a 2 px track at the right edge with the
// thumb wherever it overlaps this row. Drawn into the row itself, so the
// sprite push that repaints the row never wipes it.
void scrollSeg(TFT_eSPI& g, int oy, int rowY, int areaY, int areaH, int off, int vis, int total) {
    if (total <= vis) return;
    int thumbH = areaH * vis / total; if (thumbH < 12) thumbH = 12;
    int thumbY = areaY + (areaH - thumbH) * off / (total - vis);
    g.fillRect(317, oy, 2, ROW_H, LINE);
    int a = thumbY > rowY ? thumbY : rowY;
    int b = (thumbY + thumbH) < (rowY + ROW_H) ? (thumbY + thumbH) : (rowY + ROW_H);
    if (b > a) g.fillRect(317, oy + (a - rowY), 2, b - a, DIM);
}

// "3-7 of 12" when there is more than fits, else nothing.
void rangeText(char* out, size_t n, int off, int vis, int total) {
    if (total <= vis) { out[0] = 0; return; }
    snprintf(out, n, "%d-%d of %d", off + 1, off + vis, total);
}

void paintList(bool full) {
    const Detection* act[64];
    int n = collectActive(act, 64);
    // Closest first.
    for (int i = 1; i < n; i++) {
        const Detection* k = act[i]; int j = i - 1;
        while (j >= 0 && act[j]->rssi < k->rssi) { act[j + 1] = act[j]; j--; }
        act[j + 1] = k;
    }
    int high = 0;
    for (int i = 0; i < n; i++) if (highRisk(act[i]->type)) high++;

    // Counters.
    const char* lab[3] = { "active", "high risk", "seen" };
    int val[3] = { n, high, E->logCount() };
    for (int i = 0; i < 3; i++) {
        int x = 8 + i * 104;
        if (full) T->fillRoundRect(x, 26, 96, 34, 4, PANEL);
        if (full) {
            T->setTextDatum(TL_DATUM);
            T->setTextColor(DIM, PANEL);
            T->drawString(lab[i], x + 6, 30, 1);
        }
        char b[8]; snprintf(b, sizeof b, "%d", val[i]);
        drawPadded(b, x + 6, 40, TL_DATUM, 2, i == 1 && high ? ROSE : TXT, 84, PANEL);
    }

    listOff = clampOff(listOff, n, LIST_ROWS);
    listN = (n - listOff) < LIST_ROWS ? (n - listOff) : LIST_ROWS;
    for (int r = 0; r < LIST_ROWS; r++) {
        int y = LIST_Y + r * ROW_H, oy;
        TFT_eSPI& g = rowTarget(oy, y);
        if (r < listN) {
            const Detection& d = *act[listOff + r];
            memcpy(listMac[r], d.mac, 6);
            drawTag(g, 8, oy + 6, d.type);
            Flag fl = flagOf(d);
            char nm[40]; clipTo(g, labelOf(d), nm, sizeof nm, fl ? 126 : 180, 2);
            g.setTextDatum(ML_DATUM); g.setTextColor(TXT, BG);
            g.drawString(nm, 74, oy + 14, 2);
            if (fl) {                                   // FOLLOWING / AWAY, before the signal
                g.setTextColor(flagColour(fl), BG);
                g.drawString(flagShort(fl), 206, oy + 14, 1);
            }
            char rs[8]; snprintf(rs, sizeof rs, "%d", d.rssi);
            g.setTextDatum(MR_DATUM); g.setTextColor(DIM, BG);
            g.drawString(rs, 298, oy + 14, 1);
            drawTrend(g, 303, oy + 14, trendOf(d));
            g.drawFastHLine(0, oy + ROW_H - 1, 320, LINE);
        } else if (r == 0) {
            g.setTextDatum(MC_DATUM); g.setTextColor(DIM, BG);
            g.drawString("Listening. Nothing nearby yet.", 160, oy + 14, 2);
        }
        scrollSeg(g, oy, y, LIST_Y, LIST_ROWS * ROW_H, listOff, LIST_ROWS, n);
        rowPush(y);
    }
    char more[24];
    rangeText(more, sizeof more, listOff, LIST_ROWS, n);
    drawPadded(more, 314, 206, MR_DATUM, 1, FAINT, 120);
}

// ================================================================ SIGNAL
constexpr int SIG_Y = 38, SIG_ROWS = 6;
uint8_t sigMac[SIG_ROWS][6]; int sigN = 0;

void updateSmooth() {
    uint32_t now = millis();
    const Detection* act[64];
    int n = collectActive(act, 64);
    for (int i = 0; i < n; i++) {
        int slot = -1, freeSlot = -1, oldest = 0;
        for (int s = 0; s < SMN; s++) {
            if (sm[s].used && sameMac(sm[s].mac, act[i]->mac)) { slot = s; break; }
            if (!sm[s].used && freeSlot < 0) freeSlot = s;
            if (sm[s].seen < sm[oldest].seen) oldest = s;
        }
        if (slot < 0) {
            slot = freeSlot >= 0 ? freeSlot : oldest;
            memcpy(sm[slot].mac, act[i]->mac, 6);
            sm[slot].ema = act[i]->rssi; sm[slot].rank = 255; sm[slot].used = true;
        }
        sm[slot].ema  = sm[slot].ema * 0.6f + act[i]->rssi * 0.4f;
        sm[slot].seen = now;
    }
    // Forget anything the engine stopped calling active.
    for (int s = 0; s < SMN; s++) {
        if (!sm[s].used) continue;
        const Detection* d = findByMac(sm[s].mac);
        if (!d || !d->active) sm[s].used = false;
    }
}

void paintSignal(bool full) {
    updateSmooth();
    // Order by 5 dB bucket, then by last order: the bars only change places
    // when the gap is real, not every time a signal wobbles.
    int idx[SMN], n = 0;
    for (int s = 0; s < SMN; s++) if (sm[s].used) idx[n++] = s;
    auto bucket = [](float e) { return (int)floorf((e + 100.0f) / 5.0f); };
    for (int i = 1; i < n; i++) {
        int k = idx[i], j = i - 1;
        while (j >= 0) {
            int bj = bucket(sm[idx[j]].ema), bk = bucket(sm[k].ema);
            bool before = bk > bj || (bk == bj && sm[k].rank < sm[idx[j]].rank);
            if (!before) break;
            idx[j + 1] = idx[j]; j--;
        }
        idx[j + 1] = k;
    }
    for (int i = 0; i < n; i++) sm[idx[i]].rank = (uint8_t)i;

    if (full) {
        T->setTextColor(FAINT, BG);
        T->setTextDatum(TL_DATUM); T->drawString("far", 74, 26, 1);
        T->setTextDatum(TC_DATUM); T->drawString("near", 163, 26, 1);
        T->setTextDatum(TR_DATUM); T->drawString("close", 252, 26, 1);
        T->setTextDatum(TR_DATUM); T->setTextColor(DIM, BG);
    }
    char cnt[16]; snprintf(cnt, sizeof cnt, "%d in range", n);
    drawPadded(cnt, 8, 26, TL_DATUM, 1, DIM, 62);

    sigOff = clampOff(sigOff, n, SIG_ROWS);
    sigN = (n - sigOff) < SIG_ROWS ? (n - sigOff) : SIG_ROWS;
    for (int r = 0; r < SIG_ROWS; r++) {
        int y = SIG_Y + r * ROW_H, oy;
        TFT_eSPI& g = rowTarget(oy, y);
        if (r < sigN) {
            const Smooth& s = sm[idx[sigOff + r]];
            memcpy(sigMac[r], s.mac, 6);
            const Detection* d = findByMac(s.mac);
            DetectionType t = d ? d->type : DetectionType::UNKNOWN;
            drawTag(g, 8, oy + 7, t);
            g.fillRoundRect(74, oy + 10, 178, 10, 2, LINE);
            int w = (int)(178 * pctOf(s.ema));
            if (w > 0) g.fillRoundRect(74, oy + 10, w, 10, 2, groupOf(t).bar);
            char rs[8]; snprintf(rs, sizeof rs, "%d", (int)lroundf(s.ema));
            g.setTextDatum(MR_DATUM); g.setTextColor(TXT, BG);
            g.drawString(rs, 292, oy + 15, 2);
            if (d) drawTrend(g, 300, oy + 15, trendOf(*d));
        } else if (r == 0) {
            g.setTextDatum(MC_DATUM); g.setTextColor(DIM, BG);
            g.drawString("No signals in range yet.", 160, oy + 14, 2);
        }
        scrollSeg(g, oy, y, SIG_Y, SIG_ROWS * ROW_H, sigOff, SIG_ROWS, n);
        rowPush(y);
    }
}

// ================================================================ LOG
constexpr int LOG_Y = 24, LOG_ROWS = 6;
// MACs as painted, like listMac: the log is newest-first, so one new catch
// moves every index down a row between a paint and the tap that follows.
uint8_t logMac[LOG_ROWS][6]; int logN = 0;

void paintLog(bool full) {
    int total = E->logCount();
    logOff = clampOff(logOff, total, LOG_ROWS);
    logN = 0;
    for (int r = 0; r < LOG_ROWS; r++) {
        int i = logOff + r;
        int y = LOG_Y + r * ROW_H, oy;
        TFT_eSPI& g = rowTarget(oy, y);
        const Detection* d = i < E->logCount() ? E->logAt(i) : nullptr;
        if (d) {
            memcpy(logMac[r], d->mac, 6); logN = r + 1;
            drawTag(g, 8, oy + 6, d->type);
            char nm[40]; clipTo(g, labelOf(*d), nm, sizeof nm, 180, 2);
            g.setTextDatum(ML_DATUM); g.setTextColor(d->active ? TXT : DIM, BG);
            g.drawString(nm, 74, oy + 14, 2);
            char ago[12]; fmtAgo(ago, sizeof ago, secsAgo(*d));
            g.setTextDatum(MR_DATUM); g.setTextColor(DIM, BG);
            g.drawString(ago, 312, oy + 14, 1);
            g.drawFastHLine(0, oy + ROW_H - 1, 320, LINE);
        } else if (i == 0) {
            g.setTextDatum(MC_DATUM); g.setTextColor(DIM, BG);
            g.drawString("The log is empty.", 160, oy + 14, 2);
        }
        scrollSeg(g, oy, y, LOG_Y, LOG_ROWS * ROW_H, logOff, LOG_ROWS, total);
        rowPush(y);
    }
    // Bar under the rows: only when it can have changed.
    static int shownOff = -1, shownTotal = -1;
    if (!full && shownOff == logOff && shownTotal == total) return;
    shownOff = logOff; shownTotal = total;
    T->fillRect(0, 192, 320, 18, BG);
    if (total <= LOG_ROWS) return;
    T->setTextColor(logOff > 0 ? TXT : FAINT, BG);
    T->setTextDatum(ML_DATUM); T->drawString("< up", 10, 201, 1);
    T->setTextColor(logOff < total - LOG_ROWS ? TXT : FAINT, BG);
    T->setTextDatum(MR_DATUM); T->drawString("down >", 310, 201, 1);
    char pg[24]; rangeText(pg, sizeof pg, logOff, LOG_ROWS, total);
    T->setTextColor(DIM, BG); T->setTextDatum(MC_DATUM); T->drawString(pg, 160, 201, 1);
}

// ================================================================ SETUP
// Boards with the WiFi map have a ninth row, first on the screen; the rows
// are 2 px shorter there to fit it. Row numbers in the code never change:
// setRowAt() says which one is drawn at each place.
#if defined(ZS_WIFIMAP)
constexpr int SET_Y = 24, SET_H = 17, SET_ROWS = 9;
int setRowAt(int place) { return place == 0 ? 8 : place - 1; }
#else
constexpr int SET_Y = 24, SET_H = 19, SET_ROWS = 8;
int setRowAt(int place) { return place; }
#endif
const char* const SET_LABELS[SET_ROWS] = { "Alerts for", "LED flash", "Brightness", "Also show",
                                           "Screen sleep", "Clear log", "Ignored devices",
                                           "Calibrate touch",
#if defined(ZS_WIFIMAP)
                                           "WiFi map",
#endif
};

void setValue(int r, char* out, size_t n, uint16_t& col) {
    col = TXT;
    switch (r) {
        case 0: { static const char* v[] = { "high only", "all", "off" };
                  snprintf(out, n, "%s >", v[ZSettings::alertLevel() % 3]); break; }
        case 1: snprintf(out, n, ZSettings::ledFlash() ? "on" : "off"); col = ZSettings::ledFlash() ? TEAL : DIM; break;
        case 2: snprintf(out, n, "%u%%", ZSettings::brightness()); break;
        // The kinds that ship off (iBeacons, smart speakers): one row, four steps.
        case 3: { bool ib = ZSettings::iBeacons(), sp = ZSettings::listeners();
                  snprintf(out, n, "%s >", ib && sp ? "both" : ib ? "iBeacons" : sp ? "speakers" : "neither");
                  col = (ib || sp) ? TEAL : DIM; break; }
        case 4: if (ZSettings::sleepMinutes()) snprintf(out, n, "%u min", ZSettings::sleepMinutes());
                else snprintf(out, n, "never");
                break;
        case 5: if (millis() < clearArmedUntil) { snprintf(out, n, "tap again"); col = ROSE; }
                else { snprintf(out, n, ">"); col = DIM; } break;
        case 6: snprintf(out, n, "%u >", IgnoreList::count());
                col = IgnoreList::count() ? TXT : DIM; break;
        case 7: snprintf(out, n, fitSaved ? "saved >" : "not yet >"); col = fitSaved ? DIM : ROSE; break;
        case 8: snprintf(out, n, "open >"); col = TEAL; break;
    }
}

// "ZS . 10^21 S", or spelled out once tapped. Superscripts drawn by hand:
// the GLCD font has no small digits, so "21" sits 4 px higher.
void paintEgg() {
    T->fillRect(0, 190, 320, 14, BG);
    const char* a = eggOpen ? "ZS = zettasiemens = 10" : "ZS";
    const char* b = eggOpen ? " siemens" : " S";
    int wa = T->textWidth(a, 1), wsup = T->textWidth("21", 1), wb = T->textWidth(b, 1);
    int dotW = eggOpen ? 0 : 9, tenW = eggOpen ? 0 : T->textWidth("10", 1);
    int total = wa + dotW + tenW + wsup + wb;
    int x = 160 - total / 2, y = 194;
    T->setTextDatum(TL_DATUM); T->setTextColor(FAINT, BG);
    T->drawString(a, x, y, 1); x += wa;
    if (!eggOpen) { T->fillCircle(x + 4, y + 3, 1, FAINT); x += dotW; T->drawString("10", x, y, 1); x += tenW; }
    T->drawString("21", x, y - 4, 1); x += wsup;
    T->drawString(b, x, y, 1);
}

// Each row's value as last drawn: a refresh repaints only a row whose value
// changed (a tap, or "tap again" timing out), never the whole list.
char setShown[SET_ROWS][20];

void paintSetup(bool full) {
    for (int place = 0; place < SET_ROWS; place++) {
        const int r = setRowAt(place), y = SET_Y + place * SET_H;
        char v[20]; uint16_t col; setValue(r, v, sizeof v, col);
        if (full) {
            T->setTextDatum(ML_DATUM); T->setTextColor(TXT, BG);
            T->drawString(SET_LABELS[r], 10, y + SET_H / 2, 2);
            T->drawFastHLine(0, y + SET_H - 1, 320, LINE);
        } else if (strcmp(v, setShown[r]) == 0) {
            continue;
        }
        strncpy(setShown[r], v, sizeof setShown[r] - 1);
        drawPadded(v, 310, y + SET_H / 2, MR_DATUM, 2, col, 120);
    }
    if (full) {
        char ver[16]; snprintf(ver, sizeof ver, "v%s", FIRMWARE_VERSION);
        T->fillRect(0, 177, 320, 11, BG);
        char pb[40]; snprintf(pb, sizeof pb, "Powered by %s", ZS_POWERED_BY);
        drawDotPair(179, ver, FAINT, pb, FAINT);
        paintEgg();
    }
}

// ================================================================ DETAIL / HUNT
void histReset() { histN = 0; lastHist = 0; }

void histSample() {
    if (!selValid || millis() - lastHist < 1000) return;
    lastHist = millis();
    const Detection* d = findByMac(selMac);
    int8_t v = (d && d->active) ? d->rssi : -100;
    if (histN < HIST) hist[histN++] = v;
    else { memmove(hist, hist + 1, HIST - 1); hist[HIST - 1] = v; }
}

bool detailHad = false;
int  detailGraphN = -1;                // samples already on the graph

// The graph box (border included) and its inside, 44 rows tall.
constexpr int GX = 10, GY = 134, GW = 300, GH = 46;
constexpr int GIN_Y = GY + 1, GIN_H = GH - 2;

// Segments `from`..histN-1 onto `g`, whose row 0 is screen row `top`. Points
// stay inside the box so the border is never drawn over.
void graphLines(TFT_eSPI& g, int top, int from, uint16_t col) {
    auto px = [](int i) { return GX + 1 + i * (GW - 3) / (HIST - 1); };
    auto py = [](int8_t v) { return GIN_Y + GIN_H - 1 - (int)(pctOf(v) * (GIN_H - 1)); };
    for (int i = from < 1 ? 1 : from; i < histN; i++)
        g.drawLine(px(i - 1), py(hist[i - 1]) - top, px(i), py(hist[i]) - top, col);
}

// The whole inside at once. Through the row sprite in two bands (28 + 16
// rows), each pushed whole, so the panel never shows the box empty: a scroll
// once the history is full changes every segment, and clear-then-draw there
// was a blink every second.
void graphFull(uint16_t col) {
    if (!rowSpr) {
        T->fillRect(GX + 1, GIN_Y, GW - 2, GIN_H, BG);
        graphLines(*T, 0, 1, col);
        return;
    }
    for (int top = GIN_Y; top < GIN_Y + GIN_H; top += ROW_H) {
        int h = GIN_Y + GIN_H - top; if (h > ROW_H) h = ROW_H;
        rowSpr->fillSprite(BG);
        rowSpr->drawFastVLine(GX, 0, ROW_H, LINE);             // the border's sides,
        rowSpr->drawFastVLine(GX + GW - 1, 0, ROW_H, LINE);    // which this row covers
        graphLines(*rowSpr, top, 1, col);
        rowSpr->pushSprite(0, top, 0, 0, 320, h);
    }
}

void paintDetail(bool full) {
    const Detection* d = findByMac(selMac);
    const int gx = GX, gy = GY, gw = GW, gh = GH;
    static Flag detailFlag = FLAG_NONE;  // the chip on screen: a change redraws all
    Flag fl = d ? flagOf(*d) : FLAG_NONE;
    if (full || (d != nullptr) != detailHad || fl != detailFlag) {
        detailHad = d != nullptr;
        detailFlag = fl;
        detailGraphN = -1;
        T->fillScreen(BG); subBar("device");
        bool armed = millis() < ignoreArmedUntil;
        const char* const L[] = { "Hunt", armed ? "Sure? tap" : "Ignore", "Back" };
        navBar(L, 3, armed ? 1 : -1, PANEL, G_RED.deep, DIM, TXT);
        if (!d) {
            T->setTextDatum(MC_DATUM); T->setTextColor(DIM, BG);
            T->drawString("This device left the log.", 160, 110, 2);
            return;
        }
        drawTag(*T, 10, 30, d->type);
        char nm[40]; clipTo(*T, labelOf(*d), nm, sizeof nm, fl ? 128 : 230, 2);
        T->setTextDatum(ML_DATUM); T->setTextColor(TXT, BG); T->drawString(nm, 76, 38, 2);
        if (fl) {
            // FOLLOWING with how much of the way; AWAY spelled out.
            char chip[32];
            if (fl == FLAG_FOLLOW) snprintf(chip, sizeof chip, "FOLLOWING YOU");
            else                   snprintf(chip, sizeof chip, "AWAY FROM OWNER");
            T->setTextDatum(MR_DATUM); T->setTextColor(flagColour(fl), BG);
            T->drawString(chip, 310, 38, 1);
        }
        char mac[20]; fmtMac(mac, sizeof mac, d->mac);
        const char* keys[4] = { "mac", "last heard", "matched", "signal" };
        T->setTextDatum(TL_DATUM); T->setTextColor(DIM, BG);
        for (int i = 0; i < 4; i++) T->drawString(keys[i], 10, 56 + i * 18, 2);
        T->setTextColor(TXT, BG); T->drawString(mac, 110, 56, 2);
        T->drawRect(gx, gy, gw, gh, LINE);
        T->setTextColor(FAINT, BG);
        T->drawString("signal since opened, 1 sample/s", 10, 186, 1);
    }
    if (!d) return;

    // The three values that change, each over its own old text.
    char line[48], ago[12];
    fmtAgo(ago, sizeof ago, secsAgo(*d));
    snprintf(line, sizeof line, "%s%s", ago, d->active ? "" : " (gone quiet)");
    drawPadded(line, 110, 74, TL_DATUM, 2, TXT, 205);
    snprintf(line, sizeof line, "%u hits, %s confidence", d->hits, confText(d->conf));
    drawPadded(line, 110, 92, TL_DATUM, 2, TXT, 205);
    snprintf(line, sizeof line, "%d dBm  ch %u", d->rssi, d->channel);
    drawPadded(line, 110, 110, TL_DATUM, 2, TXT, 205);

    // Graph: add just the new segment while it grows; once the history is
    // full every sample shifts left, so the whole inside is repainted -- in
    // one go per band (graphFull), and only when a sample was added.
    uint16_t col = groupOf(d->type).bar;
    static uint32_t graphAt = 0;           // lastHist at the last full repaint
    if (detailGraphN < 0 || histN < detailGraphN) {
        graphFull(col);
    } else if (histN >= HIST) {
        if (lastHist != graphAt) graphFull(col);
    } else {
        graphLines(*T, 0, detailGraphN, col);
    }
    graphAt = lastHist;
    detailGraphN = histN;
}

bool huntHad = false;                  // was the device there at the last paint?

void paintHunt(bool full) {
    const Detection* d = findByMac(selMac);
    if (full || (d != nullptr) != huntHad) {
        huntHad = d != nullptr;
        T->fillScreen(BG); subBar("hunt");
        const char* const L[] = { "Back" }; navBar(L, 1, -1);
        if (!d) {
            T->setTextDatum(MC_DATUM); T->setTextColor(DIM, BG);
            T->drawString("Lost it. It left the log.", 160, 110, 2);
            return;
        }
        drawTag(*T, 10, 30, d->type);
        char nm[40]; clipTo(*T, labelOf(*d), nm, sizeof nm, 230, 2);
        T->setTextDatum(ML_DATUM); T->setTextColor(TXT, BG); T->drawString(nm, 76, 38, 2);
        T->setTextDatum(MC_DATUM); T->setTextColor(DIM, BG); T->drawString("dBm", 160, 120, 1);
    }
    if (!d) return;

    char rs[8]; snprintf(rs, sizeof rs, "%d", d->active ? d->rssi : -100);
    T->setTextSize(3);
    drawPadded(rs, 160, 90, MC_DATUM, 2, TXT, 200);
    T->setTextSize(1);

    drawMeter(20, 136, 280, 20, d->active ? pctOf(d->rssi) : 0, groupOf(d->type).bar, LINE);

    int tr = trendOf(*d);
    const char* words = !d->active ? "gone quiet" : tr > 0 ? "getting closer" : tr < 0 ? "getting further" : "holding steady";
    drawPadded(words, 160, 176, MC_DATUM, 2, tr > 0 ? TEAL : tr < 0 ? ROSE : DIM, 240);
}

// ================================================================ IGNORED
constexpr int IGN_Y = 24, IGN_ROWS = 6;

void paintIgnored(bool full) {
    uint8_t n = IgnoreList::count();
    if (full) {
        T->fillScreen(BG);
        subBar("ignored devices");
        bool armed = millis() < ignClearArmedUntil;
        const char* const L[] = { "Back", armed ? "Sure? tap" : "Clear all" };
        navBar(L, 2, armed ? 1 : -1, PANEL, G_RED.deep, DIM, TXT);
    }
    ignOff = clampOff(ignOff, n, IGN_ROWS);
    for (int r = 0; r < IGN_ROWS; r++) {
        int i = ignOff + r, y = IGN_Y + r * ROW_H, oy;
        TFT_eSPI& g = rowTarget(oy, y);
        if (i < n) {
            drawTag(g, 8, oy + 6, IgnoreList::typeAt((uint8_t)i));
            char mac[20]; fmtMac(mac, sizeof mac, IgnoreList::macAt((uint8_t)i));
            g.setTextDatum(ML_DATUM); g.setTextColor(TXT, BG);
            g.drawString(mac, 74, oy + 14, 2);
            g.setTextDatum(MR_DATUM); g.setTextColor(ROSE, BG);
            g.drawString("remove", 312, oy + 14, 1);
            g.drawFastHLine(0, oy + ROW_H - 1, 320, LINE);
        } else if (i == 0) {
            g.setTextDatum(MC_DATUM); g.setTextColor(DIM, BG);
            g.drawString("Nothing ignored. Every device can alert.", 160, oy + 14, 2);
        }
        scrollSeg(g, oy, y, IGN_Y, IGN_ROWS * ROW_H, ignOff, IGN_ROWS, n);
        rowPush(y);
    }
    char pg[48] = "";
    if (n > IGN_ROWS) {
        char r[24]; rangeText(r, sizeof r, ignOff, IGN_ROWS, n);
        snprintf(pg, sizeof pg, "%s  -  drag to scroll", r);
    } else if (n) {
        snprintf(pg, sizeof pg, "tap a row to let it alert again");
    }
    drawPadded(pg, 160, 201, MC_DATUM, 1, FAINT, 300);
}

// ================================================================ ALERT
void paintAlert() {
    const Detection& d = alertCopy;
    const Group& g = groupOf(d.type);
    T->fillScreen(g.bg);
    T->setTextDatum(TL_DATUM);
    T->setTextColor(g.bar, g.bg);
    char top[40]; snprintf(top, sizeof top, "%s confidence  -  %s", confText(d.conf),
                           alertNew ? "new" : "back again");
    // A device on your trail says so instead: that is why the card is up.
    // Trail keeps only the last STOPS_N stops, so the count and the minutes
    // are a floor ("your last 3 stops"), never the whole story.
    if (Trail::following(d)) {
        snprintf(top, sizeof top, "FOLLOWING: your last %u stops, %u min", d.stops, Trail::spanMin(d));
        T->setTextColor(ROSE, g.bg);
    }
    T->drawString(top, 14, 14, 1);
    T->setTextColor(TXT, g.bg);
    T->setTextSize(2); T->drawString(kindText(d.type), 14, 28, 2); T->setTextSize(1);
    char nm[40]; clipTo(*T, labelOf(d), nm, sizeof nm, 290, 2);
    T->setTextColor(g.fg, g.bg); T->drawString(nm, 14, 66, 2);

    T->setTextColor(g.bar, g.bg);
    T->drawString("signal", 14, 96, 1); T->drawString("type", 130, 96, 1);
    T->setTextColor(g.fg, g.bg);
    char rs[16]; snprintf(rs, sizeof rs, "%d dBm", d.rssi);
    T->drawString(rs, 14, 108, 2); T->drawString(tagText(d.type), 130, 108, 2);
    if (d.owner) {                                     // trackers only: their own word
        T->setTextColor(g.bar, g.bg); T->drawString("owner", 230, 96, 1);
        T->setTextColor(d.owner == OWNER_AWAY ? G_AMBER.bar : g.fg, g.bg);
        T->drawString(d.owner == OWNER_AWAY ? "away" : "nearby", 230, 108, 2);
    }

    T->fillRoundRect(14, 140, 292, 8, 4, g.deep);
    int w = (int)(292 * pctOf(d.rssi));
    if (w > 0) T->fillRoundRect(14, 140, w, 8, 4, g.bar);

    bool armed = millis() < ignoreArmedUntil;
    const char* const L[] = { "Dismiss", "Hunt", armed ? "Sure? tap" : "Ignore" };
    navBar(L, 3, armed ? 2 : -1, g.deep, g.bg, TXT, TXT);
}

bool shouldAlert(const Detection& d) {
    uint8_t lvl = ZSettings::alertLevel();
    if (lvl == ZSettings::ALERT_OFF) return false;
    if (IgnoreList::contains(d.mac)) return false;
    if (lvl == ZSettings::ALERT_ALL) return true;
    return highRisk(d.type) && d.conf != Confidence::LOW_CONF;
}

// ================================================================ navigation
#if defined(ZS_WIFIMAP)
bool isMap(Screen s);
#else
bool isMap(Screen) { return false; }
#endif
// Screens an alert must not cover: it waits, and shows when they are done.
bool holdsAlerts(Screen s) { return s == S_HUNT || isMap(s); }

void go(Screen s) {
#if defined(ZS_WIFIMAP)
    // Every way out of the map comes through here, so detection always resumes.
    if (isMap(cur) && !isMap(s)) WifiMap::end();
#endif
    if (s == S_LIST || s == S_SIGNAL || s == S_LOG || s == S_SETUP) lastTab = s;
    cur = s; needFull = true;
    ignoreArmedUntil = 0; ignClearArmedUntil = 0;   // a confirm never carries across screens
    clearArmedUntil = 0;
}

void openDevice(const uint8_t* mac, Screen s) {
    memcpy(selMac, mac, 6); selValid = true; histReset(); go(s);
}

// Devices whose FOLLOWING card has been on screen (once per power-on each).
// Written by showAlert() itself, never before: a FOLLOWING alert that had to
// wait, or lost its place in the queue, is not marked, so checkFollowing()
// offers it again on its next pass instead of it being lost.
constexpr int FOLLOW_KNOWN_N = 16;
uint8_t followKnown[FOLLOW_KNOWN_N][6];
uint8_t followKnownN = 0, followKnownNext = 0;

bool followAlerted(const uint8_t* mac) {
    for (int i = 0; i < followKnownN; i++) if (sameMac(followKnown[i], mac)) return true;
    return false;
}

void showAlert(const Detection& d, bool isNew) {
    uint32_t now = millis();
    if (Trail::following(d) && !followAlerted(d.mac)) {
        memcpy(followKnown[followKnownNext], d.mac, 6);          // oldest drops off
        followKnownNext = (followKnownNext + 1) % FOLLOW_KNOWN_N;
        if (followKnownN < FOLLOW_KNOWN_N) followKnownN++;
    }
    alertCopy = d; alertNew = isNew; alertShownAt = now;
    if (asleep) { asleep = false; backlight(ZSettings::brightness()); }
    lastTouchMs = now;
    go(S_ALERT);
    if (ZSettings::ledFlash()) ledUntil = now + 3000;
}

// ---- FOLLOWING alerts. A device turns FOLLOWING while it is already being
// heard -- no new sighting, so the seq check in loop() never sees it. Every
// few seconds the active rows are looked over instead, and each device that
// has turned FOLLOWING alerts once (per power-on), whatever its kind, unless
// alerts are off or it is ignored.
bool pendingFollow = false;            // the pending alert came from here (so it can be retried)

void checkFollowing() {
    if (ZSettings::alertLevel() == ZSettings::ALERT_OFF) return;
    const Detection* best = nullptr;
    for (uint8_t i = 0; i < E->logCount(); i++) {
        const Detection* d = E->logAt(i);
        if (!d || !d->active || d->restored || !Trail::following(*d)) continue;
        if (IgnoreList::contains(d->mac) || followAlerted(d->mac)) continue;
        if (!best || d->rssi > best->rssi) best = d;
    }
    if (!best) return;
    if (holdsAlerts(cur) || cur == S_ALERT) {
        // Shown when the hunt or the card on screen is done with. A slot
        // already taken is left alone: this one is asked again in 5 s.
        if (!pendingValid) { pendingAlert = *best; pendingNew = false; pendingValid = true; pendingFollow = true; }
    } else {
        showAlert(*best, false);
    }
}

#if defined(ZS_WIFIMAP)
#include "zs_ui_map.inc"
#endif

// ---- logo replay: the boot screen on a timer, while scanning carries on.
void bootRestart();                     // with the boot art, below

void startReplay() {
    bootRestart();
    replayAt = millis(); replayFrom = cur;
    go(S_REPLAY);
}

// Same steps and timings as power-on (main.cpp), minus the moment the radios
// actually start -- they are already running.
void paintReplay() {
    uint32_t t = millis() - replayAt;
    const uint32_t a = ZS_BOOT_MS_WIFI, b = a + ZS_BOOT_MS_BT, end = b + ZS_BOOT_MS_READY;
    if (t >= end) { go(replayFrom); return; }
    if (t < a)      ZUI::bootFrame("starting WiFi", 0.35f * t / a);
    else if (t < b) ZUI::bootFrame("starting Bluetooth", 0.4f + 0.4f * (t - a) / ZS_BOOT_MS_BT);
    else            ZUI::bootFrame("ready", 0.8f + 0.2f * (t - b) / ZS_BOOT_MS_READY);
}

void paint() {
    bool full = needFull; needFull = false;
    uint32_t now = millis();
    if (cur == S_ALERT) { if (full) paintAlert(); return; }
    if (cur == S_REPLAY) { paintReplay(); return; }

    if (cur == S_DETAIL) { paintDetail(full); return; }
    if (cur == S_HUNT)   { paintHunt(full);   return; }
    if (cur == S_IGNORED) { paintIgnored(full); return; }
#if defined(ZS_WIFIMAP)
    if (cur == S_MAP)      { paintMap(full);      return; }
    if (cur == S_MAPNET)   { paintMapNet(full);   return; }
    if (cur == S_MAPPHONE) { paintMapPhone(full); return; }
#endif

    if (full) {
        T->fillScreen(BG);
        statusBar();
        navBar(TABS, 4, tabIndex(cur));
        lastStatus = now;
    } else if (now - lastStatus > 1000) {
        statusUptime(); lastStatus = now;
    }
    switch (cur) {
        case S_LIST:   paintList(full);   break;
        case S_SIGNAL: paintSignal(full); break;
        case S_LOG:    paintLog(full);    break;
        case S_SETUP:  paintSetup(full);  break;
        default: break;
    }
}

uint32_t paintInterval() {
    switch (cur) {
        case S_REPLAY: return 50;          // the boot loop's own frame rate
        case S_HUNT:   return 200;
        case S_SIGNAL: return 250;
        case S_LIST:   return 500;
        case S_DETAIL: return 1000;
        case S_LOG:    return 1000;
        default:       return 400;
    }
}

// ---------------------------------------------------------------- touch
// One tap per press. A resistive panel's contact flickers for a few ms
// mid-press, so a release only counts once the panel has read untouched
// for RELEASE_MS straight, and a new tap needs TAP_GAP_MS since the last.
constexpr uint32_t RELEASE_MS = 40, TAP_GAP_MS = 150;
uint32_t releasedAt = 0, lastTapMs = 0;

// Is a finger down, and what does the panel read? Raw ADC values, before any
// mapping to the screen. Three answers: no touch, a steady reading, or a
// finger that is down but read badly (pressing in or lifting off) -- that
// one still holds the press but must not move it.
enum RawSt : uint8_t { RAW_NONE = 0, RAW_GOOD = 1, RAW_SHAKY = 2 };

#if defined(ZS_TOUCH_SHARED_BUS)
// Through TFT_eSPI's raw calls on the display's own bus. getTouchRaw() is a
// single unfiltered sample taken after the pressure check, so a lifting
// finger can read anywhere. Two samples that agree, with pressure still up
// after them, is a reading to trust -- TFT_eSPI's validTouch() test.
constexpr int RAW_JITTER = 40;          // raw units, about 3-4 px
RawSt rawTouch(uint16_t& a, uint16_t& b) {
    if (T->getTouchRawZ() < ZS_TOUCH_ZMIN) return RAW_NONE;
    uint16_t a2, b2;
    T->getTouchRaw(&a, &b);
    T->getTouchRaw(&a2, &b2);
    if (abs((int)a - (int)a2) > RAW_JITTER || abs((int)b - (int)b2) > RAW_JITTER) return RAW_SHAKY;
    if (T->getTouchRawZ() < ZS_TOUCH_ZMIN) return RAW_SHAKY;
    a = (uint16_t)((a + a2) / 2); b = (uint16_t)((b + b2) / 2);
    return RAW_GOOD;
}
#else
RawSt rawTouch(uint16_t& a, uint16_t& b) {     // the library filters already
    if (!ts.touched()) return RAW_NONE;
    TS_Point p = ts.getPoint();
    a = (uint16_t)p.x; b = (uint16_t)p.y;
    return RAW_GOOD;
}
#endif

// Raw -> screen: screen = linear fit of (a, b). Each panel batch is wired and
// trimmed a little differently, so the real fit comes from tapping four
// crosses (calibrate(), saved in NVS). Until then, a factory-typical guess.

void defaultFit() {
#if defined(ZS_TOUCH_SHARED_BUS)
    // a across the 240 side, b across the 320 side, rotated to landscape.
    const float ka = 240.0f / (ZS_TOUCH_XMAX - ZS_TOUCH_XMIN), kb = 320.0f / (ZS_TOUCH_YMAX - ZS_TOUCH_YMIN);
    float f[6] = { 0, kb, -ZS_TOUCH_YMIN * kb,  -ka, 0, 240 + ZS_TOUCH_XMIN * ka };
#else
    const float ka = 320.0f / (ZS_TOUCH_XMAX - ZS_TOUCH_XMIN), kb = 240.0f / (ZS_TOUCH_YMAX - ZS_TOUCH_YMIN);
    float f[6] = { ka, 0, -ZS_TOUCH_XMIN * ka,  0, kb, -ZS_TOUCH_YMIN * kb };
#endif
    memcpy(fit, f, sizeof fit);
}

RawSt touchNow(int& x, int& y) {
    uint16_t a, b;
    RawSt st = rawTouch(a, b);
    if (st == RAW_NONE) return st;
    x = constrain((int)lroundf(fit[0] * a + fit[1] * b + fit[2]), 0, 319);
    y = constrain((int)lroundf(fit[3] * a + fit[4] * b + fit[5]), 0, 239);
    return st;
}

// ---------------------------------------------------------------- calibration
// Four crosses near the corners. Each is averaged over up to 16 samples while
// the finger is down, then the six numbers are a least-squares fit. A fit that
// misses any cross by more than 30 px is thrown away and the round repeats.
const int16_t CAL_X[4] = { 32, 288, 288, 32 }, CAL_Y[4] = { 32, 32, 208, 208 };

void drawCross(int x, int y, uint16_t c) {
    T->drawFastHLine(x - 12, y, 25, c);
    T->drawFastVLine(x, y - 12, 25, c);
    T->drawCircle(x, y, 5, c);
}

void calScreen(const char* line2) {
    T->fillScreen(BG);
    T->setTextDatum(MC_DATUM);
    T->setTextColor(TXT, BG); T->drawString("Touch calibration", 160, 96, 2);
    T->setTextColor(DIM, BG); T->drawString(line2, 160, 118, 2);
    T->setTextColor(FAINT, BG); T->drawString("Use a fingertip or stylus, press firmly.", 160, 140, 1);
    T->drawString("Scanning is paused until this is done.", 160, 154, 1);
}

// Calibration holds the main loop, and with it the engine: no scanning and
// no alerts. A cross left untouched this long gives up and goes back.
constexpr uint32_t CAL_WAIT_MS = 20000;

void waitRelease() {
    uint16_t a, b; uint32_t freeSince = millis();
    while (millis() - freeSince < 120) { if (rawTouch(a, b)) freeSince = millis(); delay(5); }
}

// Solves the 3x3 normal equations for one output axis.
bool solve3(const double m[3][3], const double r[3], double out[3]) {
    double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
               - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
               + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    if (fabs(det) < 1e-6) return false;
    for (int k = 0; k < 3; k++) {
        double t[3][3];
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) t[i][j] = (j == k) ? r[i] : m[i][j];
        out[k] = (t[0][0] * (t[1][1] * t[2][2] - t[1][2] * t[2][1])
                - t[0][1] * (t[1][0] * t[2][2] - t[1][2] * t[2][0])
                + t[0][2] * (t[1][0] * t[2][1] - t[1][1] * t[2][0])) / det;
    }
    return true;
}

bool calibrate() {
    for (int attempt = 0; attempt < 3; attempt++) {
        calScreen(attempt ? "That didn't line up. Once more." : "Tap the centre of each cross.");
        float A[4], B[4];
        for (int i = 0; i < 4; i++) {
            drawCross(CAL_X[i], CAL_Y[i], TEAL);
            waitRelease();
            uint16_t a, b; uint32_t t0 = millis();
            while (!rawTouch(a, b)) { delay(5); if (millis() - t0 > CAL_WAIT_MS) return false; }
            delay(30);                                  // let the contact settle
            uint32_t sa = 0, sb = 0; int n = 0;
            for (int k = 0; n < 16 && k < 64; k++) {   // steady samples only
                RawSt st = rawTouch(a, b);
                if (st == RAW_NONE) break;
                if (st == RAW_GOOD) { sa += a; sb += b; n++; }
                delay(8);
            }
            if (n < 4) { i--; continue; }               // a brush, not a press
            A[i] = (float)sa / n; B[i] = (float)sb / n;
            drawCross(CAL_X[i], CAL_Y[i], BG);
            T->fillCircle(CAL_X[i], CAL_Y[i], 3, FAINT);
            waitRelease();
        }
        double m[3][3] = {{0}}, rx[3] = {0}, ry[3] = {0};
        for (int i = 0; i < 4; i++) {
            double v[3] = { A[i], B[i], 1 };
            for (int r = 0; r < 3; r++) {
                for (int c = 0; c < 3; c++) m[r][c] += v[r] * v[c];
                rx[r] += v[r] * CAL_X[i]; ry[r] += v[r] * CAL_Y[i];
            }
        }
        double fx[3], fy[3];
        if (!solve3(m, rx, fx) || !solve3(m, ry, fy)) continue;
        float f[6] = { (float)fx[0], (float)fx[1], (float)fx[2], (float)fy[0], (float)fy[1], (float)fy[2] };
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) {
            float sx = f[0] * A[i] + f[1] * B[i] + f[2], sy = f[3] * A[i] + f[4] * B[i] + f[5];
            if (fabsf(sx - CAL_X[i]) > 30 || fabsf(sy - CAL_Y[i]) > 30) ok = false;
        }
        if (!ok) continue;
        memcpy(fit, f, sizeof fit);
        fitSaved = true;
        ZSettings::saveTouchCal(fit);
        calScreen("Saved. Taps now land where you touch.");
        delay(900);
        return true;
    }
    return false;
}

// A press is a TAP or a DRAG, decided by how far it travels. A press that
// moves more than DRAG_START px up or down becomes a drag: the rows follow
// the finger a whole row (ROW_H) at a time, and lifting it does nothing more.
// One that stays put is a tap, delivered on release at the point it began --
// so a scroll never also opens whatever row it started on.
enum TouchEv : uint8_t { EV_NONE, EV_TAP, EV_SCROLL };
// A press turns into a drag only after two readings in a row sit more than
// DRAG_START px from where it settled: one bad reading (a finger rolling or
// lifting) used to make a tap a "drag" that did nothing -- the ignored taps.
// The press point is the last steady reading in its first SETTLE_MS, not the
// first one, which is often taken while the finger is still pressing in.
constexpr int DRAG_START = 14;
constexpr uint32_t SETTLE_MS = 50;
bool touchDragging = false;
int  pressX = 0, pressY = 0, dragLastY = 0, dragAcc = 0;
uint32_t pressAt = 0;
bool pressGood = false;                // a steady reading has set the point
bool shakyOnly = false;                // only shaky readings so far: a fallback point
int  farN = 0;
bool swallowed = false;                // the rest of this press does nothing

bool scrollable(Screen s) { return s == S_LIST || s == S_SIGNAL || s == S_LOG || s == S_IGNORED || s == S_MAPNET; }

TouchEv readTouch(int& x, int& y, int& rows) {
    uint32_t now = millis();
    int px = 0, py = 0;
    RawSt st = touchNow(px, py);
    if (st == RAW_NONE) {
        if (wasTouched) {
            if (!releasedAt) releasedAt = now;
            else if (now - releasedAt >= RELEASE_MS) {
                wasTouched = false; releasedAt = 0; lastTapMs = now; swallowed = false;
                if (!touchDragging && (pressGood || shakyOnly)) {
                    shakyOnly = false; x = pressX; y = pressY; return EV_TAP;
                }
                shakyOnly = false;
            }
        }
        return EV_NONE;
    }
    releasedAt = 0;
    if (!wasTouched) {                                  // a new press
        if (now - lastTapMs < TAP_GAP_MS) return EV_NONE;
        wasTouched = true; touchDragging = false;
        pressAt = now; pressGood = false; shakyOnly = false; farN = 0; dragAcc = 0;
    }
    if (swallowed) return EV_NONE;
    if (st != RAW_GOOD) {
        // Shaky: holds the press, moves nothing. Only a press that has had no
        // steady reading at all (a quick light tap) takes it as its point.
        if (!pressGood) { pressX = px; pressY = py; dragLastY = py; shakyOnly = true; }
        return EV_NONE;
    }
    if (!pressGood || shakyOnly || now - pressAt < SETTLE_MS) {
        shakyOnly = false;
        pressX = px; pressY = py; dragLastY = py; pressGood = true;
        return EV_NONE;
    }
    if (!scrollable(cur)) return EV_NONE;               // nothing to scroll: always a tap
    if (!touchDragging) {
        if (abs(py - pressY) <= DRAG_START) { farN = 0; return EV_NONE; }
        if (++farN < 2) return EV_NONE;
        touchDragging = true; dragLastY = pressY;
    }
    dragAcc += py - dragLastY; dragLastY = py;
    int r = dragAcc / ROW_H;
    if (!r) return EV_NONE;
    dragAcc -= r * ROW_H;
    rows = -r;                                          // finger up = content up = further down the list
    return EV_SCROLL;
}

// Swallows the rest of a press that was used for something else (the
// calibration taps, a wake from sleep): its release is not a tap.
void swallowPress() { wasTouched = true; touchDragging = true; swallowed = true; releasedAt = 0; }

void onScroll(int rows) {
    switch (cur) {
        case S_LIST:    listOff += rows; break;
        case S_SIGNAL:  sigOff  += rows; break;
        case S_LOG:     logOff  += rows; break;
        case S_IGNORED: ignOff  += rows; break;
#if defined(ZS_WIFIMAP)
        case S_MAPNET:  mnetOff += rows; break;
#endif
        default: return;
    }
    lastPaint = 0;                                      // repaint on this pass, not at the next tick
}

void onTap(int x, int y) {
    bool inNav = y >= 210;

    // Replaying the boot screen: any tap skips back to the tab.
    if (cur == S_REPLAY) { go(replayFrom); return; }

    // Top-left corner. On a tab it is the ZScan logo, and replays the boot
    // screen; on Device, Hunt and Ignored it is the house: Home -> List,
    // scrolled to the top. Not on Alert, which wants a real Dismiss / Hunt /
    // Ignore.
    if (cur != S_ALERT && y < HOME_H && x < HOME_W) {
        if (tabIndex(cur) >= 0) { startReplay(); return; }
        listOff = 0;
        go(S_LIST);
        return;
    }

    switch (cur) {
        case S_ALERT: {
            if (!inNav) return;
            int b = x / (320 / 3);
            if (b == 2) {
                if (!confirmTap(ignoreArmedUntil)) { needFull = true; return; }
                IgnoreList::add(alertCopy.mac, alertCopy.type);
                go(lastTab);
            }
            else if (b == 1) openDevice(alertCopy.mac, S_HUNT);
            else go(lastTab);
            stopLed();
            return;
        }
        case S_DETAIL: {

            if (!inNav) return;
            int b = x / (320 / 3);
            if (b == 0) go(S_HUNT);
            else if (b == 1) {
                if (!confirmTap(ignoreArmedUntil)) { needFull = true; return; }
                const Detection* d = findByMac(selMac);
                IgnoreList::add(selMac, d ? d->type : DetectionType::UNKNOWN);
                go(lastTab);
            } else go(lastTab);
            return;
        }
        case S_HUNT:
            if (inNav) go(lastTab);
            return;
        case S_IGNORED: {

            if (inNav) {
                if (x < 160) go(S_SETUP);
                else if (IgnoreList::count() && confirmTap(ignClearArmedUntil)) { IgnoreList::clear(); needFull = true; }
                else needFull = true;
                return;
            }
            int r = (y - IGN_Y) / ROW_H, i = ignOff + r;
            if (y >= IGN_Y && r >= 0 && r < IGN_ROWS && i < IgnoreList::count()) {
                // Un-ignoring is the safe direction (alerts come back), so one tap.
                uint8_t mac[6]; memcpy(mac, IgnoreList::macAt((uint8_t)i), 6);
                IgnoreList::remove(mac);
                needFull = true;
            }
            return;
        }
#if defined(ZS_WIFIMAP)
        case S_MAP:      tapMap(x, y, inNav);    return;
        case S_MAPNET:   tapMapNet(x, y, inNav); return;
        case S_MAPPHONE: tapMapPhone(x, inNav);  return;
#endif
        default: break;
    }

    if (inNav) {
        static const Screen tabs[] = { S_LIST, S_SIGNAL, S_LOG, S_SETUP };
        go(tabs[constrain(x / 80, 0, 3)]);
        return;
    }

    switch (cur) {
        case S_LIST: {
            int r = (y - LIST_Y) / ROW_H;
            if (y >= LIST_Y && r >= 0 && r < listN) openDevice(listMac[r], S_DETAIL);
            break;
        }
        case S_SIGNAL: {
            int r = (y - SIG_Y) / ROW_H;
            if (y >= SIG_Y && r >= 0 && r < sigN) openDevice(sigMac[r], S_HUNT);
            break;
        }
        case S_LOG: {
            if (y >= 192) {                             // "< up" / "down >": a screenful
                if (x < 100) logOff -= LOG_ROWS;
                else if (x > 220) logOff += LOG_ROWS;
                lastPaint = 0;
                break;
            }
            int r = (y - LOG_Y) / ROW_H;
            if (y >= LOG_Y && r >= 0 && r < logN) openDevice(logMac[r], S_DETAIL);
            break;
        }
        case S_SETUP: {
            if (y >= 177) { if (y >= 188) { eggOpen = !eggOpen; paintEgg(); } break; }
            if (y < SET_Y) break;
            int r = setRowAt((y - SET_Y) / SET_H);
#if defined(ZS_WIFIMAP)
            if (r == 8) { openMap(); break; }
#endif
            if (r == 6) { ignOff = 0; go(S_IGNORED); break; }
            if (r == 7) { calibrate(); swallowPress(); lastTouchMs = millis(); go(S_SETUP); break; }
            switch (r) {
                case 0: ZSettings::setAlertLevel((ZSettings::alertLevel() + 1) % 3); break;
                case 1: ZSettings::setLedFlash(!ZSettings::ledFlash()); break;
                case 2: { uint8_t b = ZSettings::brightness();
                          b = b >= 100 ? 70 : b >= 70 ? 40 : b >= 40 ? 20 : 100;
                          ZSettings::setBrightness(b); backlight(b); break; }
                case 3: { // neither -> iBeacons -> speakers -> both -> neither
                          uint8_t s = (ZSettings::iBeacons() ? 1 : 0) | (ZSettings::listeners() ? 2 : 0);
                          s = (s + 1) & 3;
                          ZSettings::setIBeacons(s & 1); ZSettings::setListeners(s & 2); break; }
                case 4: { static const uint8_t m[] = { 0, 1, 2, 5, 10 };
                          uint8_t c = ZSettings::sleepMinutes(), nx = 0;
                          for (int i = 0; i < 5; i++) if (m[i] == c) nx = m[(i + 1) % 5];
                          ZSettings::setSleepMinutes(nx); break; }
                // The second tap must come at least 400 ms after the first, so
                // one long or bouncy press can never be both.
                case 5: if (millis() < clearArmedUntil && millis() + 3000 - clearArmedUntil >= 400) {
                            E->clearLog(); clearArmedUntil = 0;
                        }
                        else if (millis() >= clearArmedUntil) clearArmedUntil = millis() + 3000;
                        break;
                default: return;
            }
            ZSettings::save();
            paintSetup(false);
            break;
        }
        default: break;
    }
}

// ---------------------------------------------------------------- boot art
constexpr int LN = 17, LC = 8, LSP = 6, LOX = 160 - (LN - 1) * LSP / 2, LOY = 10;
uint16_t bootPrev[LN * LN];
float    bootTh = 0;
float    blipT[3] = { 0, 0, 0 };
const int8_t BLIP[3][2] = { { 4, 11 }, { 12, 4 }, { 13, 11 } };
char     bootStatus[32] = "";
bool     bootFirst = true;

// The next bootFrame() starts from a clean screen, as at power-on.
void bootRestart() {
    bootFirst = true; bootStatus[0] = 0;
    for (float& b : blipT) b = 0;
}

const uint8_t OFF_RGB[3] = { 20, 26, 25 }, ON_RGB[3] = { 93, 202, 165 }, RED_RGB[3] = { 240, 149, 149 };
uint16_t mix(const uint8_t* a, const uint8_t* b, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    return C((uint8_t)(a[0] + (b[0] - a[0]) * t), (uint8_t)(a[1] + (b[1] - a[1]) * t),
             (uint8_t)(a[2] + (b[2] - a[2]) * t));
}

// 5x7 dot font, only the letters the name needs.
const char* glyph(char ch) {
    switch (ch) {
        case 'Z': return "11111" "00001" "00010" "00100" "01000" "10000" "11111";
        case 'S': return "01111" "10000" "10000" "01110" "00001" "00001" "11110";
        case 'c': return "00000" "00000" "01110" "10000" "10000" "10001" "01110";
        case 'a': return "00000" "00000" "01110" "00001" "01111" "10001" "01111";
        case 'n': return "00000" "00000" "10110" "11001" "10001" "10001" "10001";
        default:  return "00000" "00000" "00000" "00000" "00000" "00000" "00000";
    }
}

void drawWordmark() {
    const char* w = ZS_DEVICE_NAME;
    int len = strlen(w), sp = 5;
    int x0 = 160 - (len * 6 - 2) * sp / 2, y0 = 120;
    uint16_t on = mix(OFF_RGB, ON_RGB, 1), off = mix(OFF_RGB, OFF_RGB, 0);
    for (int i = 0; i < len; i++) {
        const char* g = glyph(w[i]);
        for (int y = 0; y < 7; y++)
            for (int x = 0; x < 5; x++)
                T->fillCircle(x0 + (i * 6 + x) * sp, y0 + y * sp, 2, g[y * 5 + x] == '1' ? on : off);
    }
}

} // namespace

// ================================================================ public
namespace ZUI {

void begin(TFT_eSPI& tft, DetectionEngine& eng) {
    T = &tft; E = &eng;
#if defined(NM_CYD_C5)
    led(false, false, false);
    ledcAttach(ZS_BL_PIN, 5000, 8);
    backlight(ZSettings::brightness());
    // Touch needs no setup: TFT_eSPI owns the shared bus and TOUCH_CS.
#else
    pinMode(ZS_LED_R, OUTPUT); pinMode(ZS_LED_G, OUTPUT); pinMode(ZS_LED_B, OUTPUT);
    led(false, false, false);
    ledcSetup(ZS_BL_CHANNEL, 5000, 8);
    ledcAttachPin(ZS_BL_PIN, ZS_BL_CHANNEL);
    backlight(ZSettings::brightness());

    tsSpi.begin(ZS_TOUCH_SCK, ZS_TOUCH_MISO, ZS_TOUCH_MOSI, ZS_TOUCH_CS);
    ts.begin(tsSpi);
    ts.setRotation(1);
#endif

    defaultFit();
    if (ZSettings::loadTouchCal(fit)) fitSaved = true; else defaultFit();

    rowSpr = new TFT_eSprite(&tft);
    // TFT_eSPI 2.5.43's constructor never sets gfxFont. The global `tft` is
    // in zeroed static memory so it starts null, but this sprite comes from
    // the heap and gets whatever bytes were there -- and on a build with
    // LOAD_GFXFF (the C5's setup) textWidth() then follows that garbage
    // pointer as a font and faults. setTextFont() is the call that nulls it.
    rowSpr->setTextFont(1);
    tft.setTextFont(1);
    if (!rowSpr->createSprite(320, 28)) { delete rowSpr; rowSpr = nullptr; }
    for (int i = 0; i < SMN; i++) sm[i].used = false;
    lastTouchMs = millis();
}

void bootFrame(const char* status, float progress) {
    if (bootFirst) {
        bootFirst = false;
        T->fillScreen(BG);
        for (int i = 0; i < LN * LN; i++) bootPrev[i] = 0xFFFF;
        drawWordmark();
        T->setTextDatum(MC_DATUM); T->setTextColor(DIM, BG);
        T->drawString(ZS_SUBTITLE, 160, 165, 1);
        T->fillRoundRect(70, 178, 180, 6, 3, LINE);
        char pb[40]; snprintf(pb, sizeof pb, "%s", ZS_POWERED_BY);
        int wa = T->textWidth("Powered by ", 1), wb = T->textWidth(pb, 1);
        int x = 160 - (wa + wb) / 2;
        T->setTextDatum(TL_DATUM);
        T->setTextColor(DIM, BG); T->drawString("Powered by ", x, 224, 1);
        T->setTextColor(TXT, BG); T->drawString(pb, x + wa, 224, 1);
    }

    bootTh += TWO_PI / 40; if (bootTh > TWO_PI) bootTh -= TWO_PI;
    for (int y = 0; y < LN; y++) for (int x = 0; x < LN; x++) {
        float dx = x - LC, dy = y - LC, d = sqrtf(dx * dx + dy * dy);
        uint16_t col = mix(OFF_RGB, OFF_RGB, 0);
        if (d <= 8.5f) {
            float a = atan2f(dy, dx);
            float dl = fmodf(bootTh - a, TWO_PI); if (dl < 0) dl += TWO_PI;
            float v = dl < 0.2f ? 1.0f : dl < 1.2f ? 0.75f * (1.0f - (dl - 0.2f)) : 0.0f;
            bool ring = fabsf(d - 3) < 0.5f || fabsf(d - 5.5f) < 0.5f || fabsf(d - 8) < 0.5f;
            if (ring && v < 0.45f) v = 0.45f;
            if (d < 0.5f) v = 1;
            col = mix(OFF_RGB, ON_RGB, v);
        }
        for (int b = 0; b < 3; b++) if (BLIP[b][0] == x && BLIP[b][1] == y) {
            float a = atan2f(dy, dx);
            float dl = fmodf(bootTh - a, TWO_PI); if (dl < 0) dl += TWO_PI;
            if (dl < 0.2f) blipT[b] = 1; else blipT[b] = blipT[b] > 0.025f ? blipT[b] - 0.025f : 0;
            if (blipT[b] > 0) col = mix(OFF_RGB, RED_RGB, blipT[b]);
        }
        int i = y * LN + x;
        if (col != bootPrev[i]) { bootPrev[i] = col; T->fillCircle(LOX + x * LSP, LOY + y * LSP, 2, col); }
    }

    progress = progress < 0 ? 0 : progress > 1 ? 1 : progress;
    int w = (int)(180 * progress);
    if (w > 0) T->fillRoundRect(70, 178, w, 6, 3, TEAL);

    if (strcmp(status, bootStatus) != 0) {
        strncpy(bootStatus, status, sizeof bootStatus - 1);
        T->fillRect(40, 190, 240, 12, BG);
        T->setTextDatum(MC_DATUM); T->setTextColor(DIM, BG);
        T->drawString(status, 160, 196, 1);
    }
}

void loop() {
#if defined(ZS_WIFIMAP)
    WifiMap::tick();
#endif
    uint32_t now = millis();
    if (cur == S_BOOT) {
        // First boot, or a finger held on the screen as it finishes booting
        // (the way back from a bad calibration): calibrate before anything.
        uint16_t a, b;
#if !defined(ZS_SIM)
        if (!fitSaved || rawTouch(a, b)) calibrate();
#endif
        (void)a; (void)b;
        go(S_LIST); lastTouchMs = millis();
        // Judge everything caught while the boot screen (and any calibration)
        // was up: a device already beside you at power-on is the first thing
        // worth knowing. A seq that differs forces this pass's check, and
        // scan time 0 lets every row since the engine started count as new.
        alertSeq = E->latestSeq() - 1; alertScanMs = 0;
        swallowPress();                                 // the calibration press is not a tap
        now = millis();
    }

    // New catches worth interrupting for? latestSeq() can jump by more than
    // one between passes, so judge every row announced since the last check,
    // not just latest(), and pick the one most worth showing.
    uint32_t seq = E->latestSeq();
    if (seq != alertSeq) {
        alertSeq = seq;
        const Detection* lat = E->latest();
        const Detection* best = nullptr;
        auto better = [](const Detection* a, const Detection* b) {
            if (!b) return true;
            bool ha = highRisk(a->type), hb = highRisk(b->type);
            return ha != hb ? ha : a->rssi > b->rssi;
        };
        if (lat && !lat->restored && shouldAlert(*lat)) best = lat;
        for (uint8_t i = 0; i < E->logCount(); i++) {
            const Detection* d = E->logAt(i);
            if (!d || !d->active || d->restored) continue;
            if ((int32_t)(d->firstSeen - alertScanMs) < 0) continue;   // judged already
            if (shouldAlert(*d) && better(d, best)) best = d;
        }
        alertScanMs = now;
        if (best) {
            bool isNew = (best == lat) ? E->latestIsNew() : true;
            // Don't pull someone off a hunt, and don't cover a FOLLOWING card
            // (it shows once per power-on): wait, and show it the moment
            // they are done. A FOLLOWING alert that is only waiting gives up
            // its place -- checkFollowing() asks again -- while a catch has
            // no second chance.
            const bool followCardUp = cur == S_ALERT && Trail::following(alertCopy);
            if (holdsAlerts(cur) || followCardUp) {
                if (!pendingValid || pendingFollow || better(best, &pendingAlert)) {
                    pendingAlert = *best; pendingNew = isNew; pendingValid = true; pendingFollow = false;
                }
            } else {
                showAlert(*best, isNew);
            }
        }
    }
    static uint32_t lastFollowCheck = 0;
    if (now - lastFollowCheck >= 5000) { lastFollowCheck = now; checkFollowing(); }

    if (pendingValid && !holdsAlerts(cur) && cur != S_ALERT) {
        pendingValid = false; pendingFollow = false;
        showAlert(pendingAlert, pendingNew);
    }
    if (cur == S_ALERT && now - alertShownAt > 20000) { go(lastTab); stopLed(); }

    // An armed "Sure? tap" that wasn't confirmed goes back to its plain label.
    if (ignoreArmedUntil && now >= ignoreArmedUntil) { ignoreArmedUntil = 0; needFull = true; }
    if (ignClearArmedUntil && now >= ignClearArmedUntil) { ignClearArmedUntil = 0; needFull = true; }

    // LED: red blink while an alert is fresh.
    if (ledUntil) {
        if (now >= ledUntil) { ledUntil = 0; led(false, false, false); }
        else led(((ledUntil - now) / 250) % 2 == 0, false, false);
    }

    int x, y, rows = 0;
    TouchEv ev = readTouch(x, y, rows);
    if (wasTouched) lastTouchMs = now;                  // a held or dragging finger counts as use
    if (asleep && wasTouched) {
        // Wake on the press itself, and spend the whole press on waking:
        // nothing taps or scrolls on a screen you could not see.
        asleep = false; backlight(ZSettings::brightness()); swallowPress();
        needFull = true;
    } else if (ev == EV_TAP) {
        onTap(x, y);
    } else if (ev == EV_SCROLL) {
        onScroll(rows);
    }
    uint8_t sl = ZSettings::sleepMinutes();
    // Alert, Hunt and Detail are watched, not touched: never sleep on them.
    bool watched = cur == S_ALERT || cur == S_HUNT || cur == S_DETAIL || cur == S_REPLAY || isMap(cur);
    if (!asleep && sl && !watched && now - lastTouchMs > (uint32_t)sl * 60000UL) {
        asleep = true; backlight(0);
    }

    if (cur == S_DETAIL || cur == S_HUNT) histSample();

    if (tabIndex(cur) >= 0 && now - lastIcon > 100) {       // the tabs' status bar only
        lastIcon = now; if (!needFull && !asleep) statusIcon();
    }
    if (!asleep && (needFull || now - lastPaint >= paintInterval())) {
        lastPaint = now; paint();
    }
}

} // namespace ZUI
