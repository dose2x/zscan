// WiFi map screens: the map, the network list and the phone page's QR codes.
// Included by zs_ui.cpp inside its namespace, so it draws with the same
// colours and helpers as every other screen.

constexpr int MAP_X = 8, MAP_Y = 24;            // the map area: THUMB_W x THUMB_H
constexpr int MNET_Y = 24, MNET_ROWS = 6;
int      mapFloor = 0;
bool     map5 = false;                          // which band is shown
uint16_t mapSel = 0;                            // a reading picked for redo / delete
uint32_t mapRev = 0;                            // WifiMap::revision() at the last paint
int      mnetOff = 0;
int      mnetArmed = -1;                        // row whose tap would clear readings
uint32_t mnetArmedUntil = 0;

bool isMap(Screen s) { return s == S_MAP || s == S_MAPNET || s == S_MAPPHONE; }

// The four steps of the legend. The number is always drawn too, so the map
// does not lean on telling red from green.
uint16_t blend565(uint16_t a, uint16_t b, float t) {
    const int ar = a >> 11, ag = (a >> 5) & 63, ab = a & 31, br = b >> 11, bg = (b >> 5) & 63, bb = b & 31;
    return (uint16_t)(((int)(ar + (br - ar) * t) << 11) | ((int)(ag + (bg - ag) * t) << 5) | (int)(ab + (bb - ab) * t));
}
uint16_t heatColour(float dbm) {
    static const float    at[] = { -90, -78, -67, -55 };
    static const uint16_t c[]  = { C(214, 58, 62), C(240, 140, 50), C(235, 205, 70), C(60, 190, 110) };
    if (dbm <= at[0]) return c[0];
    for (int i = 1; i < 4; i++)
        if (dbm < at[i]) return blend565(c[i - 1], c[i], (dbm - at[i - 1]) / (at[i] - at[i - 1]));
    return c[3];
}

void mapBox(int& x, int& y, int& w, int& h) {
    const WifiMap::Floor& f = WifiMap::floorAt(mapFloor);
    WifiMap::fitThumb(f.w, f.h, w, h);
    x = MAP_X + (WifiMap::THUMB_W - w) / 2; y = MAP_Y + (WifiMap::THUMB_H - h) / 2;
}

void mapToScreen(int px, int py, int& sx, int& sy) {
    int x, y, w, h; mapBox(x, y, w, h);
    sx = x + px * (w - 1) / 10000; sy = y + py * (h - 1) / 10000;
}

void drawReading(const WifiMap::Point& p, bool picked) {
    int sx, sy; mapToScreen(p.x, p.y, sx, sy);
    const int8_t r = map5 ? p.r5 : p.r24;
    const uint16_t c = heatColour(WifiMap::levelOf(p, map5));
    if (picked) T->fillCircle(sx, sy, 12, TXT);
    T->fillCircle(sx, sy, 10, BG);
    T->fillCircle(sx, sy, 9, c);
    char t[6];
    if (r == WifiMap::NOT_HEARD) snprintf(t, sizeof t, "X"); else snprintf(t, sizeof t, "%d", -r);
    T->setTextDatum(MC_DATUM); T->setTextColor(BG, c);
    T->drawString(t, sx + 1, sy + 1, 1);
}

// The plan (or a grid) with the estimate over it, a 28-row band at a time
// through the row sprite, so nothing is cleared first. The estimate is worked
// out per 8 px cell: at 60 readings that is what keeps a paint well under a
// second.
void paintHeat() {
    int bx, by, bw, bh; mapBox(bx, by, bw, bh);
    constexpr int CELL = 8, COLS = WifiMap::THUMB_W / CELL + 1;
    static uint8_t  grey[WifiMap::THUMB_W];
    static uint16_t heat[COLS];
    static float    cover[COLS];
    const bool plan = WifiMap::thumbOpen(mapFloor);
    for (int top = MAP_Y; top < MAP_Y + WifiMap::THUMB_H; top += ROW_H) {
        int h = MAP_Y + WifiMap::THUMB_H - top; if (h > ROW_H) h = ROW_H;
        TFT_eSPI& g = rowSpr ? *(TFT_eSPI*)rowSpr : *T;
        const int off = rowSpr ? top : 0;       // screen row of the target's row 0
        if (rowSpr) rowSpr->fillSprite(BG); else T->fillRect(0, top, 320, h, BG);
        for (int y = top; y < top + h; y++) {
            const int my = y - by;
            if (my < 0 || my >= bh) continue;
            if (my % CELL == 0)
                for (int c = 0; c * CELL < bw; c++) {
                    const float px = (c * CELL + CELL / 2) * 10000.0f / bw, py = (my + CELL / 2) * 10000.0f / bh;
                    heat[c] = heatColour(WifiMap::estimate(mapFloor, map5, px, py, cover[c]));
                }
            const bool row = plan && WifiMap::thumbRow(grey, bw);
            for (int mx = 0; mx < bw; mx++) {
                uint16_t base = PANEL;
                if (row) { const uint8_t v = (uint8_t)(24 + grey[mx] * 5 / 8); base = C(v, v, v); }
                else if (!plan && (mx * WifiMap::GRID_X % bw < WifiMap::GRID_X ||
                                   my * WifiMap::GRID_Y % bh < WifiMap::GRID_Y)) base = SEL;
                const float cv = cover[mx / CELL];
                g.drawPixel(bx + mx, y - off, cv > 0 ? blend565(base, heat[mx / CELL], cv * 0.5f) : base);
            }
        }
        if (rowSpr) rowSpr->pushSprite(0, top, 0, 0, 320, h);
    }
    WifiMap::thumbClose();
    for (int i = 0; i < WifiMap::pointCount(); i++) {
        const WifiMap::Point& p = WifiMap::point(i);
        if (p.floor == mapFloor && p.id != mapSel) drawReading(p, false);
    }
    for (int i = 0; i < WifiMap::pointCount(); i++)              // the picked one on top
        if (WifiMap::point(i).id == mapSel && WifiMap::point(i).floor == mapFloor) drawReading(WifiMap::point(i), true);
}

const WifiMap::Point* pickedReading() {
    for (int i = 0; mapSel && i < WifiMap::pointCount(); i++)
        if (WifiMap::point(i).id == mapSel) return &WifiMap::point(i);
    mapSel = 0;
    return nullptr;
}

void bandText(char* o, size_t n, int8_t r) {
    if (r == WifiMap::NOT_HEARD) snprintf(o, n, "none"); else snprintf(o, n, "%d", r);
}

void mapStatus() {
    char s[64]; uint16_t col = DIM;
    const WifiMap::Point* p = pickedReading();
    int f, x, y;
    if (WifiMap::measuring(f, x, y)) {
        snprintf(s, sizeof s, "Hold still here...  %d%%", WifiMap::progress()); col = TEAL;
    } else if (WifiMap::error()[0]) {
        snprintf(s, sizeof s, "%s", WifiMap::error()); col = ROSE;
    } else if (p) {
        char a[8], b[8]; bandText(a, sizeof a, p->r24); bandText(b, sizeof b, p->r5);
        snprintf(s, sizeof s, "2.4 GHz %s   5 GHz %s   (%s)", a, b, WifiMap::wordFor(map5 ? p->r5 : p->r24));
        col = TXT;
    } else if (!WifiMap::ssid()[0]) {
        snprintf(s, sizeof s, "Tap here to pick your WiFi first");
        col = TEAL;
    } else {
        snprintf(s, sizeof s, "Tap where you are.  Detection is paused.");
    }
    drawPadded(s, 160, 199, MC_DATUM, 2, col, 312);
}

void mapNav() {
    if (pickedReading()) {
        const char* const L[] = { "Measure again", "Delete", "Done" };
        navBar(L, 3, -1);
        return;
    }
    char fl[12]; snprintf(fl, sizeof fl, "Floor %d", mapFloor + 1);
    const char* const L[] = { "Back", map5 ? "5 GHz" : "2.4 GHz", fl, "Phone" };
    navBar(L, 4, WifiMap::phoneOn() ? 3 : -1);
}

void mapBar(const char* title, const char* right) {
    T->fillRect(0, 0, 320, 22, PANEL);
    homeIcon();
    char t[40]; clipTo(*T, title, t, sizeof t, right[0] ? 140 : 190, 2);
    T->setTextDatum(MC_DATUM); T->setTextColor(TXT, PANEL); T->drawString(t, right[0] ? 160 : 190, 11, 2);
    T->setTextDatum(MR_DATUM); T->setTextColor(TEAL, PANEL); T->drawString(right, 312, 11, 2);
}

// A network's name is whatever its owner typed: printable ASCII only here.
void cleanName(const char* in, char* out, size_t n) {
    size_t i = 0;
    for (; i < n - 1 && in[i]; i++) out[i] = (in[i] >= 0x20 && in[i] <= 0x7E) ? in[i] : '?';
    out[i] = 0;
}

void paintMap(bool full) {
    if (full) {
        T->fillScreen(BG);
        char n[33]; cleanName(WifiMap::ssid(), n, sizeof n);
        mapBar(n[0] ? n : "WiFi map", "change");
        mapNav();
    }
    const uint32_t rev = WifiMap::revision();
    if (full || rev != mapRev) {
        mapRev = rev;
        if (mapSel && !pickedReading()) mapNav();       // it was deleted from the phone
        paintHeat();
    }
    int f, x, y;
    if (WifiMap::measuring(f, x, y) && f == mapFloor) {
        static bool on = false; on = !on;               // a slow blink where you stand
        int sx, sy; mapToScreen(x, y, sx, sy);
        T->fillCircle(sx, sy, 9, on ? TEAL : BG);
        T->drawCircle(sx, sy, 9, TEAL);
    }
    mapStatus();
}

void paintMapNet(bool full) {
    const int n = WifiMap::netCount();
    if (full) {
        T->fillScreen(BG); mapBar("pick your WiFi", "");
        const char* const L[] = { "Back", "Scan again" }; navBar(L, 2, -1);
    }
    if (mnetArmed >= 0 && millis() >= mnetArmedUntil) mnetArmed = -1;
    mnetOff = clampOff(mnetOff, n, MNET_ROWS);
    for (int r = 0; r < MNET_ROWS; r++) {
        const int i = mnetOff + r, y = MNET_Y + r * ROW_H; int oy;
        TFT_eSPI& g = rowTarget(oy, y);
        if (i < n) {
            const WifiMap::Net& w = WifiMap::net(i);
            const bool mine = !strcmp(w.ssid, WifiMap::ssid());
            char nm[33], cut[40]; cleanName(w.ssid, nm, sizeof nm); clipTo(g, nm, cut, sizeof cut, 170, 2);
            g.setTextDatum(ML_DATUM);
            if (i == mnetArmed) {
                char ask[48]; snprintf(ask, sizeof ask, "Tap again: clears %d readings", WifiMap::pointCount());
                g.setTextColor(ROSE, BG); g.drawString(ask, 10, oy + 14, 2);
            } else {
                g.setTextColor(mine ? TEAL : TXT, BG); g.drawString(cut, 10, oy + 14, 2);
                char a[8], b[8], both[40]; bandText(a, sizeof a, w.r24); bandText(b, sizeof b, w.r5);
                snprintf(both, sizeof both, "2.4: %s   5: %s", a, b);
                g.setTextDatum(MR_DATUM); g.setTextColor(DIM, BG); g.drawString(both, 310, oy + 14, 1);
            }
            g.drawFastHLine(0, oy + ROW_H - 1, 320, LINE);
        } else if (i == 0 && WifiMap::job() == WifiMap::IDLE) {
            g.setTextDatum(MC_DATUM); g.setTextColor(DIM, BG);
            g.drawString("No networks heard.", 160, oy + 14, 2);
        }
        scrollSeg(g, oy, y, MNET_Y, MNET_ROWS * ROW_H, mnetOff, MNET_ROWS, n);
        rowPush(y);
    }
    char s[48] = "";
    if (WifiMap::job() == WifiMap::SWEEP) snprintf(s, sizeof s, "listening...  %d%%", WifiMap::progress());
    else if (WifiMap::error()[0])         snprintf(s, sizeof s, "%s", WifiMap::error());
    else if (n > MNET_ROWS)               rangeText(s, sizeof s, mnetOff, MNET_ROWS, n);
    drawPadded(s, 160, 201, MC_DATUM, 1, DIM, 300);
}

// Two steps, one QR code at a time: join the WiFi, then open the page.
void paintMapPhone(bool full) {
    static int shown = -1;
    const int clients = WifiMap::phoneClients(), step = clients ? 2 : 1;
    if (full) {
        T->fillScreen(BG); mapBar("phone page", "");
        const char* const L[] = { "Map", "Stop phone page" }; navBar(L, 2, -1);
    }
    if (!full && step == shown) return;
    shown = step;
    T->fillRect(0, 24, 320, 184, BG);
    char text[96];
    if (step == 1) snprintf(text, sizeof text, "WIFI:T:WPA;S:%s;P:%s;;", WifiMap::apName(), WifiMap::apPass());
    else           snprintf(text, sizeof text, "%s", WifiMap::phoneUrl());
    static uint8_t cells[WifiMap::QR_MAX * WifiMap::QR_MAX];
    int n = 0;
    if (WifiMap::qr(text, cells, n)) {
        // Black on white with the quiet margin scanners need.
        const int k = 150 / (n + 6), side = (n + 6) * k, x0 = 10, y0 = 34;
        T->fillRect(x0, y0, side, side, 0xFFFF);
        for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
            if (cells[y * n + x]) T->fillRect(x0 + (x + 3) * k, y0 + (y + 3) * k, k, k, 0x0000);
    }
    const int tx = 172;
    T->setTextDatum(TL_DATUM);
    T->setTextColor(TEAL, BG); T->drawString(step == 1 ? "1. Join" : "2. Open the page", tx, 36, 2);
    T->setTextColor(TXT, BG);
    T->drawString("Point the phone's", tx, 58, 2); T->drawString("camera at this.", tx, 74, 2);
    T->setTextColor(DIM, BG);
    if (step == 1) {
        T->drawString("or join by hand:", tx, 102, 1);
        T->setTextColor(TXT, BG);
        T->drawString(WifiMap::apName(), tx, 116, 2);
        T->drawString(WifiMap::apPass(), tx, 134, 2);
    } else {
        T->drawString("or type in the browser:", tx, 102, 1);
        T->setTextColor(TXT, BG); T->drawString("192.168.4.1", tx, 116, 2);
    }
    T->setTextColor(FAINT, BG);
    T->drawString("\"No internet\" is normal:", tx, 164, 1);
    T->drawString("stay connected.", tx, 176, 1);
}

// ---- taps. The Home corner and scrolling are handled by the shared code.
void leaveMap() { go(S_SETUP); }

void tapMapNet(int x, int y, bool inNav) {
    if (inNav) {
        if (x >= 160) { WifiMap::sweep(); mnetOff = 0; mnetArmed = -1; needFull = true; }
        else if (WifiMap::ssid()[0]) go(S_MAP);
        else leaveMap();
        return;
    }
    const int r = (y - MNET_Y) / ROW_H, i = mnetOff + r;
    if (y < MNET_Y || r >= MNET_ROWS || i >= WifiMap::netCount()) return;
    if (WifiMap::job() == WifiMap::SWEEP) return;               // rows are still moving
    if (WifiMap::pointCount() && strcmp(WifiMap::net(i).ssid, WifiMap::ssid())) {
        if (mnetArmed != i) { mnetArmed = i; mnetArmedUntil = 0; }
        if (!confirmTap(mnetArmedUntil)) { lastPaint = 0; return; }
    }
    mnetArmed = -1;
    WifiMap::chooseNet(i);
    mapSel = 0;
    go(S_MAP);
}

void tapMap(int x, int y, bool inNav) {
    if (y < 24) { if (x > 230) { mnetOff = 0; mnetArmed = -1; go(S_MAPNET); } return; }
    const bool busy = WifiMap::job() == WifiMap::MEASURE;
    if (const WifiMap::Point* p = pickedReading()) {
        if (inNav) {
            const int b = x / (320 / 3);
            const uint16_t id = p->id;
            if (b == 0) WifiMap::measure(p->floor, p->x, p->y, id);
            else if (b == 1) WifiMap::removePoint(id);
            mapSel = 0; needFull = true;
            return;
        }
    } else if (inNav) {
        switch (constrain(x / 80, 0, 3)) {
            case 0: leaveMap(); break;
            case 1: map5 = !map5; needFull = true; break;
            case 2: mapFloor = (mapFloor + 1) % WifiMap::FLOORS; needFull = true; break;
            default: if (WifiMap::phoneStart()) go(S_MAPPHONE); break;
        }
        return;
    }
    if (busy) return;
    if (!WifiMap::ssid()[0]) { mnetOff = 0; go(S_MAPNET); return; }
    int bx, by, bw, bh; mapBox(bx, by, bw, bh);
    if (x < bx || x >= bx + bw || y < by || y >= by + bh) { if (mapSel) { mapSel = 0; needFull = true; } return; }

    uint16_t hit = 0; int near2 = 13 * 13;              // on a reading: pick it
    for (int i = 0; i < WifiMap::pointCount(); i++) {
        const WifiMap::Point& p = WifiMap::point(i);
        if (p.floor != mapFloor) continue;
        int sx, sy; mapToScreen(p.x, p.y, sx, sy);
        const int d2 = (sx - x) * (sx - x) + (sy - y) * (sy - y);
        if (d2 < near2) { near2 = d2; hit = p.id; }
    }
    if (hit || mapSel) { mapSel = hit; needFull = true; return; }

    int px = (x - bx) * 10000 / bw, py = (y - by) * 10000 / bh;
    if (!WifiMap::floorAt(mapFloor).plan) {             // the grid: middle of its square
        px = (px * WifiMap::GRID_X / 10000) * 10000 / WifiMap::GRID_X + 5000 / WifiMap::GRID_X;
        py = (py * WifiMap::GRID_Y / 10000) * 10000 / WifiMap::GRID_Y + 5000 / WifiMap::GRID_Y;
    }
    WifiMap::measure(mapFloor, px, py);
    lastPaint = 0;
}

void tapMapPhone(int x, bool inNav) {
    if (!inNav) return;
    if (x >= 160) WifiMap::phoneStop();
    go(S_MAP);
}

void openMap() {
    WifiMap::begin(*E);
    mapSel = 0; mnetOff = 0; mnetArmed = -1;
    go(WifiMap::ssid()[0] ? S_MAP : S_MAPNET);
}
