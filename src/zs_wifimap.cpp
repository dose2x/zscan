// WiFi map: scanning, the saved map and the phone page. See zs_wifimap.h.

#include "zs_config.h"
#if defined(ZS_WIFIMAP)

#include <Arduino.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_random.h>
#include <esp_wifi.h>
#include <qrcode.h>

#include "detection.h"
#include "zs_wifimap.h"
#include "zs_page.h"            // web/wifimap.html, packed by extra_script.py

namespace {
using namespace WifiMap;

DetectionEngine* E = nullptr;
bool     s_on = false, s_fsOk = false, s_loaded = false;
uint32_t s_rev = 1;
char     s_err[48] = "";

// ---------------------------------------------------------------- the map
char     s_ssid[33] = "";
Floor    s_floor[FLOORS];
Point    s_pt[MAX_POINTS];
int      s_ptN = 0;
uint16_t s_nextId = 1;

constexpr uint32_t MAGIC = 0x314D575A;          // "ZWM1"
struct Head { uint32_t magic; uint16_t headSize, pointSize, count, nextId; char ssid[33]; Floor floor[FLOORS]; };

void blankFloor(Floor& f) { f.w = 1600; f.h = 900; f.plan = f.thumb = 0; f.rev++; }

void path(char* out, size_t n, const char* kind, int f) { snprintf(out, n, "/%s%d", kind, f); }

// Written beside the old file, then swapped in: a power cut mid-save leaves
// the last good map.
void save() {
    s_rev++;
    if (!s_fsOk) return;
    Head h; memset(&h, 0, sizeof h);
    h.magic = MAGIC; h.headSize = sizeof(Head); h.pointSize = sizeof(Point);
    h.count = (uint16_t)s_ptN; h.nextId = s_nextId;
    memcpy(h.ssid, s_ssid, sizeof h.ssid);
    memcpy(h.floor, s_floor, sizeof h.floor);
    File o = LittleFS.open("/map.new", "w");
    if (!o) { snprintf(s_err, sizeof s_err, "Could not save the map"); return; }
    const size_t want = sizeof(Point) * s_ptN;
    const bool ok = o.write((const uint8_t*)&h, sizeof h) == sizeof h && o.write((const uint8_t*)s_pt, want) == want;
    o.close();
    if (!ok || !LittleFS.rename("/map.new", "/map"))
        snprintf(s_err, sizeof s_err, "Could not save the map");
}

void load() {
    s_loaded = true;
    for (Floor& f : s_floor) { f.rev = 0; blankFloor(f); }
    s_fsOk = LittleFS.begin(true, "/littlefs", 6, "zsdata");
    if (!s_fsOk) { snprintf(s_err, sizeof s_err, "No storage: the map will not be kept"); return; }
    File i = LittleFS.open("/map", "r");
    if (!i) return;
    Head h;
    if (i.read((uint8_t*)&h, sizeof h) == sizeof h && h.magic == MAGIC && h.headSize == sizeof(Head) &&
        h.pointSize == sizeof(Point) && h.count <= MAX_POINTS) {
        const int got = i.read((uint8_t*)s_pt, sizeof(Point) * h.count);
        s_ptN = got > 0 ? got / (int)sizeof(Point) : 0;
        s_nextId = h.nextId ? h.nextId : 1;
        h.ssid[32] = 0; memcpy(s_ssid, h.ssid, sizeof s_ssid);
        memcpy(s_floor, h.floor, sizeof s_floor);
        for (Floor& f : s_floor) if (!f.w || !f.h) blankFloor(f);
    }
    i.close();
}

int indexOf(uint16_t id) {
    for (int i = 0; i < s_ptN; i++) if (s_pt[i].id == id) return i;
    return -1;
}

// ---------------------------------------------------------------- scanning
// Every scan is one channel, listen-only (nothing is transmitted), long
// enough for one beacon (they come about every 102 ms). Between channels the
// radio goes home for a moment when a phone is connected, so it stays so.
const uint8_t CH5[] = { 36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128,
                        132, 136, 140, 144, 149, 153, 157, 161, 165 };
constexpr uint32_t DWELL_MS = 130, HOME_MS = 90;
constexpr int PASSES = 4;

Net      s_net[MAX_NETS];
int      s_netN = 0;
uint8_t  s_known[10];                           // channels our network is on
int      s_knownN = 0;

Job      s_job = IDLE;
uint8_t  s_q[64];                               // channels still to visit
int      s_qN = 0, s_qAt = 0, s_heard = 0;
int      s_stage = 0;                           // of a measurement, see nextStage()
bool     s_scanning = false;
uint32_t s_gapUntil = 0;

struct Bss { uint8_t mac[6]; bool five; int16_t n; int32_t sum; };
Bss      s_bss[24];
int      s_bssN = 0;
uint8_t  s_fresh[8];                            // channels found during this measurement
int      s_freshN = 0;
Point    s_todo;                                // where, and which id if a redo

bool is5(uint8_t ch) { return ch > 14; }
bool known(uint8_t ch) { for (int i = 0; i < s_knownN; i++) if (s_known[i] == ch) return true; return false; }
bool knownBand(bool five) { for (int i = 0; i < s_knownN; i++) if (is5(s_known[i]) == five) return true; return false; }

void push(uint8_t ch) { if (s_qN < (int)sizeof s_q) s_q[s_qN++] = ch; }
void pushBand(bool five, bool skipKnown) {
    if (five) { for (uint8_t c : CH5) if (!skipKnown || !known(c)) push(c); }
    else for (uint8_t c = 1; c <= 13; c++) if (!skipKnown || !known(c)) push(c);
}
void clearQ() { s_qN = s_qAt = 0; }

void learn(uint8_t ch) {
    if (known(ch)) return;
    if (s_knownN < (int)sizeof s_known) s_known[s_knownN++] = ch;
    if (s_freshN < (int)sizeof s_fresh) s_fresh[s_freshN++] = ch;
}

void noteNet(const char* name, bool five, int8_t rssi) {
    int i = 0;
    while (i < s_netN && strcmp(s_net[i].ssid, name)) i++;
    if (i == s_netN) {
        if (s_netN == MAX_NETS) return;
        s_netN++;
        strlcpy(s_net[i].ssid, name, sizeof s_net[i].ssid);
        s_net[i].r24 = s_net[i].r5 = NOT_HEARD;
    }
    int8_t& r = five ? s_net[i].r5 : s_net[i].r24;
    if (r == NOT_HEARD || rssi > r) r = rssi;
}

void noteSample(const uint8_t* mac, bool five, int8_t rssi) {
    int i = 0;
    while (i < s_bssN && memcmp(s_bss[i].mac, mac, 6)) i++;
    if (i == s_bssN) {
        if (s_bssN == (int)(sizeof s_bss / sizeof s_bss[0])) return;
        s_bssN++;
        memcpy(s_bss[i].mac, mac, 6);
        s_bss[i].five = five; s_bss[i].n = 0; s_bss[i].sum = 0;
    }
    s_bss[i].n++; s_bss[i].sum += rssi;
}

// The strongest access point of the band, by its average. One heard only
// once counts only if nothing was heard twice: a single beacon can be a fluke.
int8_t bestOf(bool five) {
    int8_t best = NOT_HEARD; bool bestTwice = false;
    for (int i = 0; i < s_bssN; i++) {
        const Bss& b = s_bss[i];
        if (b.five != five) continue;
        int avg = (int)lroundf((float)b.sum / b.n);
        if (avg >= 0) avg = -1;
        const bool twice = b.n >= 2;
        if (best == NOT_HEARD || (twice && !bestTwice) || (twice == bestTwice && avg > best)) {
            best = (int8_t)avg; bestTwice = twice;
        }
    }
    return best;
}

int bestStrength(const Net& n) {
    const int a = n.r24 == NOT_HEARD ? -127 : n.r24, b = n.r5 == NOT_HEARD ? -127 : n.r5;
    return a > b ? a : b;
}

void collect(int n) {
    for (int i = 0; i < n; i++) {
        const wifi_ap_record_t* r = (const wifi_ap_record_t*)WiFi.getScanInfoByIndex(i);
        if (!r) break;
        char name[33]; memcpy(name, r->ssid, 32); name[32] = 0;
        if (!name[0]) continue;                 // hidden: nothing to pick it by
        const bool five = is5(r->primary);
        if (s_job == SWEEP) noteNet(name, five, r->rssi);
        if (s_ssid[0] && !strcmp(name, s_ssid)) {
            learn(r->primary);
            if (s_job == MEASURE) noteSample(r->bssid, five, r->rssi);
        }
    }
    WiFi.scanDelete();
}

void finishMeasure() {
    const int8_t a = bestOf(false), b = bestOf(true);
    int i = s_todo.id ? indexOf(s_todo.id) : -1;
    if (i < 0 && !s_todo.id && s_ptN < MAX_POINTS) {
        i = s_ptN++;
        s_pt[i] = s_todo;
        s_pt[i].id = s_nextId++;
        if (!s_nextId) s_nextId = 1;
    }
    s_job = IDLE;
    if (i < 0) { s_rev++; return; }             // deleted while being redone
    s_pt[i].r24 = a; s_pt[i].r5 = b;
    save();
}

// A measurement: 0 = the channels we know, several times over; 1 = a band
// that stayed silent, every channel once (the router may have moved, or this
// is a dead zone); 2 = whatever stage 1 found, a few more times.
void nextStage() {
    clearQ();
    if (s_stage == 0) {
        s_stage = 1;
        const bool none = s_knownN == 0;
        s_freshN = 0;
        if ((none || knownBand(false)) && bestOf(false) == NOT_HEARD) pushBand(false, true);
        if ((none || knownBand(true))  && bestOf(true)  == NOT_HEARD) pushBand(true, true);
        if (s_qN) return;
    }
    if (s_stage == 1) {
        s_stage = 2;
        for (int k = 0; k < 3; k++) for (int i = 0; i < s_freshN; i++) push(s_fresh[i]);
        if (s_qN) return;
    }
    finishMeasure();
}

void finishSweep() {
    for (int i = 1; i < s_netN; i++) {          // strongest first
        Net k = s_net[i]; int j = i - 1;
        while (j >= 0 && bestStrength(s_net[j]) < bestStrength(k)) { s_net[j + 1] = s_net[j]; j--; }
        s_net[j + 1] = k;
    }
    s_job = IDLE;
    if (!s_heard) snprintf(s_err, sizeof s_err, "The scan did not run. Try again.");
    s_rev++;
}

void scanTick() {
    if (s_job == IDLE) return;
    if (s_scanning) {
        const int n = WiFi.scanComplete();
        if (n == WIFI_SCAN_RUNNING) return;
        s_scanning = false;
        if (n >= 0) { s_heard++; collect(n); }
        s_gapUntil = millis() + (phoneOn() ? HOME_MS : 0);
    }
    if ((int32_t)(millis() - s_gapUntil) < 0) return;
    if (s_qAt >= s_qN) {
        if (s_job == SWEEP) finishSweep(); else nextStage();
        return;
    }
    // A channel this region does not allow is refused at once: move on.
    s_scanning = WiFi.scanNetworks(true, false, true, DWELL_MS, s_q[s_qAt++]) == WIFI_SCAN_RUNNING;
}

void cancelScan() {
    if (s_scanning) { esp_wifi_scan_stop(); delay(20); }
    WiFi.scanDelete();
    s_scanning = false; s_job = IDLE; clearQ();
}

// ---------------------------------------------------------------- the phone
constexpr char AP_NAME[] = "ZScan-Map";
constexpr char HOST[]    = "192.168.4.1";
constexpr size_t PLAN_MAX = 700 * 1024;
char       s_pass[13] = "";
WebServer* s_srv = nullptr;
File       s_up;
bool       s_upOk = false;
size_t     s_upMax = 0;
uint32_t   s_lastToken = 0;

void makePass() {
    if (s_pass[0]) return;
    Preferences p;
    p.begin("zswmap", false);
    p.getString("pw", s_pass, sizeof s_pass);
    if (strlen(s_pass) != sizeof s_pass - 1) {
        // No look-alikes, so it can also be typed. The radio is on by now,
        // which is what makes esp_random() truly random.
        static const char A[] = "abcdefghjkmnpqrstuvwxyz23456789";
        for (size_t i = 0; i < sizeof s_pass - 1; i++) s_pass[i] = A[esp_random() % (sizeof A - 1)];
        s_pass[sizeof s_pass - 1] = 0;
        p.putString("pw", s_pass);
    }
    p.end();
}

void reply(int code, const char* body = "{}") {
    s_srv->sendHeader("Cache-Control", "no-store");
    s_srv->send(code, "application/json", body);
}

// Only our own page may talk to this. The Host check stops a web page from
// reaching it under another name; the custom header cannot be sent by another
// site without a permission this server never gives.
bool hostOk() { return s_srv->hostHeader() == HOST; }
bool postOk() { return hostOk() && s_srv->header("X-ZScan") == "1"; }
bool guard(bool ok) { if (!ok) reply(403); return ok; }

int argInt(const char* k, int lo, int hi, int dflt) {
    if (!s_srv->hasArg(k)) return dflt;
    const long v = s_srv->arg(k).toInt();
    return v < lo ? lo : v > hi ? hi : (int)v;
}
bool floorArg(int& f) {
    f = argInt("f", -1, FLOORS, -1);
    if (f >= 0 && f < FLOORS) return true;
    reply(400); return false;
}

void jsonStr(String& o, const char* s) {
    o += '"';
    for (; *s; s++) {
        const unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char u[8]; snprintf(u, sizeof u, "\\u%04x", c); o += u; }
        else o += (char)c;
    }
    o += '"';
}

void hState() {
    if (!guard(hostOk())) return;
    String o; o.reserve(400 + s_ptN * 34);
    char b[96];
    o = "{\"ssid\":"; jsonStr(o, s_ssid);
    o += ",\"err\":";  jsonStr(o, s_err);
    snprintf(b, sizeof b, ",\"job\":%d,\"prog\":%d,\"rev\":%lu,\"max\":%d,\"floors\":[", s_job, progress(),
             (unsigned long)s_rev, MAX_POINTS);
    o += b;
    for (int f = 0; f < FLOORS; f++) {
        const Floor& q = s_floor[f];
        snprintf(b, sizeof b, "%s{\"w\":%u,\"h\":%u,\"plan\":%u,\"rev\":%u}", f ? "," : "", q.w, q.h, q.plan, q.rev);
        o += b;
    }
    o += "],\"pts\":[";
    for (int i = 0; i < s_ptN; i++) {
        const Point& p = s_pt[i];
        snprintf(b, sizeof b, "%s[%u,%u,%u,%u,%d,%d]", i ? "," : "", p.id, p.floor, p.x, p.y, p.r24, p.r5);
        o += b;
    }
    o += "]}";
    reply(200, o.c_str());
}

void hNets() {
    if (!guard(hostOk())) return;
    String o = "{\"nets\":[";
    char b[32];
    for (int i = 0; i < s_netN; i++) {
        o += i ? ",[" : "["; jsonStr(o, s_net[i].ssid);
        snprintf(b, sizeof b, ",%d,%d]", s_net[i].r24, s_net[i].r5); o += b;
    }
    o += "]}";
    reply(200, o.c_str());
}

// The phone sends a number with each measurement; the same one again is a
// retry of a request whose answer got lost while the radio was away.
void hMeasure() {
    if (!guard(postOk())) return;
    int f; if (!floorArg(f)) return;
    const uint32_t tok = (uint32_t)strtoul(s_srv->arg("t").c_str(), nullptr, 10);
    if (tok && tok == s_lastToken) { reply(200); return; }
    if (!measure(f, argInt("x", 0, 10000, 5000), argInt("y", 0, 10000, 5000), (uint16_t)argInt("id", 0, 65535, 0))) {
        reply(409); return;
    }
    s_lastToken = tok;
    reply(200);
}

void hPlanGet() {
    if (!guard(hostOk())) return;
    int f; if (!floorArg(f)) return;
    char p[16]; path(p, sizeof p, "plan", f);
    File i = s_floor[f].plan ? LittleFS.open(p, "r") : File();
    if (!i) { reply(404); return; }
    s_srv->sendHeader("Cache-Control", "no-store");
    s_srv->streamFile(i, "image/jpeg");
    i.close();
}

// A picture arrives as the raw body, straight to a file; only a complete one
// replaces what was there.
void upload(const char* kind, size_t maxBytes) {
    HTTPRaw& r = s_srv->raw();
    const int f = argInt("f", -1, FLOORS, -1);
    if (r.status == RAW_START) {
        s_upOk = postOk() && s_fsOk && f >= 0 && f < FLOORS;
        s_upMax = maxBytes;
        if (s_upOk) { s_up = LittleFS.open("/up", "w"); s_upOk = (bool)s_up; }
    } else if (r.status == RAW_WRITE) {
        if (s_upOk && (r.totalSize > s_upMax || s_up.write(r.buf, r.currentSize) != r.currentSize)) s_upOk = false;
    } else {
        const size_t got = s_up ? s_up.size() : 0;
        if (s_up) s_up.close();
        if (r.status != RAW_END || !got) s_upOk = false;
        if (s_upOk) {
            char p[16]; path(p, sizeof p, kind, f);
            s_upOk = LittleFS.rename("/up", p);
        }
        if (!s_upOk) LittleFS.remove("/up");
    }
}

void hPlanPut() {
    if (!guard(postOk())) return;
    int f; if (!floorArg(f)) return;
    if (!s_upOk) { reply(507); return; }
    s_upOk = false;
    Floor& q = s_floor[f];
    q.w = (uint16_t)argInt("w", 1, 8000, 1600); q.h = (uint16_t)argInt("h", 1, 8000, 900);
    q.plan = 1; q.thumb = 0; q.rev++;
    save();
    int tw, th; fitThumb(q.w, q.h, tw, th);
    char b[40]; snprintf(b, sizeof b, "{\"tw\":%d,\"th\":%d}", tw, th);
    reply(200, b);
}

void hThumbPut() {
    if (!guard(postOk())) return;
    int f; if (!floorArg(f)) return;
    if (!s_upOk) { reply(507); return; }
    s_upOk = false;
    int tw, th; fitThumb(s_floor[f].w, s_floor[f].h, tw, th);
    char p[16]; path(p, sizeof p, "thumb", f);
    File i = LittleFS.open(p, "r");
    s_floor[f].thumb = i && i.size() == (size_t)(tw * th);
    if (i) i.close();
    save();
    reply(s_floor[f].thumb ? 200 : 400);
}

void hPlanDel() {
    if (!guard(postOk())) return;
    int f; if (!floorArg(f)) return;
    char p[16];
    path(p, sizeof p, "plan", f);  LittleFS.remove(p);
    path(p, sizeof p, "thumb", f); LittleFS.remove(p);
    blankFloor(s_floor[f]);
    save();
    reply(200);
}

void hPage() {
    if (!guard(hostOk())) return;
    s_srv->sendHeader("Cache-Control", "no-store");
    s_srv->sendHeader("Content-Encoding", "gzip");
    s_srv->sendHeader("Content-Security-Policy",
                      "default-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; frame-ancestors 'none'");
    s_srv->send_P(200, "text/html; charset=utf-8", (const char*)ZS_PAGE_GZ, sizeof ZS_PAGE_GZ);
}

void routes() {
    static const char* H[] = { "X-ZScan" };
    s_srv->collectHeaders(H, 1);
    s_srv->on("/", HTTP_GET, hPage);
    s_srv->on("/api/state", HTTP_GET, hState);
    s_srv->on("/api/nets", HTTP_GET, hNets);
    s_srv->on("/api/sweep", HTTP_POST, [] { if (guard(postOk())) reply(sweep() ? 200 : 409); });
    s_srv->on("/api/net", HTTP_POST, [] {
        if (!guard(postOk())) return;
        // By name, not by row: a new sweep may have re-ordered the list.
        const String want = s_srv->arg("ssid");
        for (int i = 0; i < s_netN; i++) if (want == s_net[i].ssid) { chooseNet(i); reply(200); return; }
        reply(404);
    });
    s_srv->on("/api/measure", HTTP_POST, hMeasure);
    s_srv->on("/api/del", HTTP_POST, [] {
        if (!guard(postOk())) return;
        removePoint((uint16_t)argInt("id", 0, 65535, 0)); reply(200);
    });
    s_srv->on("/api/clear", HTTP_POST, [] {
        if (!guard(postOk())) return;
        int f; if (floorArg(f)) { clearFloor(f); reply(200); }
    });
    s_srv->on("/api/plandel", HTTP_POST, hPlanDel);
    s_srv->on("/plan", HTTP_GET, hPlanGet);
    s_srv->on("/plan", HTTP_POST, hPlanPut, [] { upload("plan", PLAN_MAX); });
    s_srv->on("/thumb", HTTP_POST, hThumbPut, [] { upload("thumb", (size_t)THUMB_W * THUMB_H); });
    s_srv->onNotFound([] { reply(404); });
}

File s_thumb;

// QR: the encoder hands its result to a plain function, hence the statics.
uint8_t* s_qrOut = nullptr;
int      s_qrSize = 0;
void qrCopy(esp_qrcode_handle_t q) {
    const int n = esp_qrcode_get_size(q);
    if (n > QR_MAX) return;
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++) s_qrOut[y * n + x] = esp_qrcode_get_module(q, x, y);
    s_qrSize = n;
}

} // namespace

// ================================================================ public
namespace WifiMap {

void begin(DetectionEngine& e) {
    if (s_on) return;
    E = &e;
    s_err[0] = 0;
    if (!s_loaded) load();
    E->startUpdateRadio();                      // sniffer and Bluetooth scan off
    s_on = true;
    s_knownN = 0;                               // the router may have moved since
    sweep();
}

void end() {
    if (!s_on) return;
    cancelScan();
    phoneStop();
    thumbClose();
    s_on = false;
    E->stopUpdateRadio();
}

bool active() { return s_on; }

void tick() {
    if (!s_on) return;
    if (s_srv) s_srv->handleClient();
    scanTick();
}

Job job() { return s_job; }

int progress() {
    if (s_job == IDLE) return 0;
    const int p = s_qN ? s_qAt * 100 / s_qN : 0;
    if (s_job == SWEEP) return p;
    return s_stage == 0 ? p * 60 / 100 : s_stage == 1 ? 60 + p * 30 / 100 : 90 + p / 10;
}

const char* error()    { return s_err; }
uint32_t    revision() { return s_rev; }

int         netCount() { return s_netN; }
const Net&  net(int i) { return s_net[i]; }
const char* ssid()     { return s_ssid; }

bool sweep() {
    if (!s_on || s_job != IDLE) return false;
    s_err[0] = 0;
    s_netN = 0; s_heard = 0; s_freshN = 0;
    clearQ(); pushBand(false, false); pushBand(true, false);
    s_job = SWEEP; s_rev++;
    return true;
}

void chooseNet(int i) {
    if (i < 0 || i >= s_netN) return;
    if (!strcmp(s_ssid, s_net[i].ssid)) return;
    cancelScan();
    strlcpy(s_ssid, s_net[i].ssid, sizeof s_ssid);
    s_ptN = 0; s_knownN = 0;                    // its channels are found by the first reading
    save();
}

const Floor& floorAt(int f) { return s_floor[f]; }
int          pointCount()   { return s_ptN; }
const Point& point(int i)   { return s_pt[i]; }
int pointsOn(int f) { int n = 0; for (int i = 0; i < s_ptN; i++) n += s_pt[i].floor == f; return n; }

bool measure(int f, int x, int y, uint16_t redoId) {
    if (!s_on || !s_ssid[0] || s_job == MEASURE || f < 0 || f >= FLOORS) return false;
    s_err[0] = 0;
    memset(&s_todo, 0, sizeof s_todo);
    s_todo.floor = (uint8_t)f; s_todo.x = (uint16_t)x; s_todo.y = (uint16_t)y;
    if (redoId) {
        const int i = indexOf(redoId);
        if (i < 0) return false;
        s_todo = s_pt[i];
    } else if (s_ptN >= MAX_POINTS) {
        snprintf(s_err, sizeof s_err, "The map is full (%d readings)", MAX_POINTS);
        s_rev++;
        return false;
    }
    if (s_job == SWEEP) cancelScan();           // someone is standing there waiting
    s_bssN = 0; s_freshN = 0; s_stage = 0;
    clearQ();
    for (int k = 0; k < PASSES; k++) for (int i = 0; i < s_knownN; i++) push(s_known[i]);
    s_job = MEASURE; s_rev++;
    return true;
}

bool measuring(int& f, int& x, int& y) {
    if (s_job != MEASURE) return false;
    f = s_todo.floor; x = s_todo.x; y = s_todo.y;
    return true;
}

void removePoint(uint16_t id) {
    const int i = indexOf(id);
    if (i < 0) return;
    memmove(&s_pt[i], &s_pt[i + 1], sizeof(Point) * (s_ptN - i - 1));
    s_ptN--;
    save();
}

void clearFloor(int f) {
    int n = 0;
    for (int i = 0; i < s_ptN; i++) if (s_pt[i].floor != f) s_pt[n++] = s_pt[i];
    s_ptN = n;
    save();
}

bool thumbOpen(int f) {
    thumbClose();
    if (!s_fsOk || !s_floor[f].thumb) return false;
    char p[16]; path(p, sizeof p, "thumb", f);
    s_thumb = LittleFS.open(p, "r");
    return (bool)s_thumb;
}
bool thumbRow(uint8_t* row, int w) { return s_thumb && s_thumb.read(row, w) == w; }
void thumbClose() { if (s_thumb) s_thumb.close(); }

bool phoneStart() {
    if (!s_on) return false;
    if (s_srv) return true;
    makePass();
    if (!WiFi.softAP(AP_NAME, s_pass, 1, 0, 2)) {
        WiFi.softAPdisconnect(true);
        snprintf(s_err, sizeof s_err, "Could not start the phone WiFi");
        s_rev++;
        return false;
    }
    s_srv = new WebServer(80);
    routes();
    s_srv->begin();
    s_rev++;
    return true;
}

void phoneStop() {
    if (!s_srv) return;
    s_srv->stop(); delete s_srv; s_srv = nullptr;
    WiFi.softAPdisconnect(true);                // back to station mode, as the engine had it
    s_rev++;
}

bool        phoneOn()      { return s_srv != nullptr; }
int         phoneClients() { return s_srv ? WiFi.softAPgetStationNum() : 0; }
const char* apName()       { return AP_NAME; }
const char* apPass()       { return s_pass; }
const char* phoneUrl()     { return "http://192.168.4.1"; }

bool qr(const char* text, uint8_t* cells, int& size) {
    s_qrOut = cells; s_qrSize = 0;
    esp_qrcode_config_t c = ESP_QRCODE_CONFIG_DEFAULT();
    c.display_func = qrCopy;
    c.max_qrcode_version = 7;                   // 45 cells
    c.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
    if (esp_qrcode_generate(&c, text) != ESP_OK) return false;
    size = s_qrSize;
    return size > 0;
}

} // namespace WifiMap

#endif // ZS_WIFIMAP
