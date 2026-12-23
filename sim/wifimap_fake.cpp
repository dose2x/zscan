// The WiFi map's back end for the PC renderer: made-up networks and signals,
// a measurement that takes a second, and no radio, storage or phone.
#include "Arduino.h"
#include "zs_wifimap.h"
#include <cstring>
#include <cstdio>

namespace {
using namespace WifiMap;
bool on = false, phone = false; int clients = 0;
uint32_t rev = 1, startAt = 0;
Job jobNow = IDLE;
char ssidNow[33] = "";
Net nets[8] = { { "Kitchen Router", -48, -55 }, { "A very long network name upstair", -61, 0 }, { "Neighbor 5G", 0, -74 },
                { "Caf\xC3\xA9 Guest", -80, -84 }, { "HP-Print-22", -82, 0 }, { "TV", -85, 0 }, { "xfinitywifi", -88, -90 }, { "Far", -91, 0 } };
Floor floors[FLOORS] = { { 1600, 900, 0, 0, 1 }, { 1600, 900, 0, 0, 1 }, { 1200, 1500, 1, 1, 1 } };
Point pts[MAX_POINTS]; int n = 0; uint16_t nextId = 1; Point todo; int row = 0;
}
void simMapClients(int c) { clients = c; }
bool simMapActive() { return on; }

namespace WifiMap {
void begin(DetectionEngine&) { on = true; sweep(); }
void end() { on = false; phone = false; jobNow = IDLE; }
bool active() { return on; }
void tick() {
    if (jobNow == IDLE || millis() - startAt < 1000) return;
    if (jobNow == MEASURE) {
        const float d = hypotf(todo.x - 2500.0f, todo.y - 3000.0f) / 10000.0f;
        todo.r24 = (int8_t)(-42 - d * 45); todo.r5 = d > 0.6f ? 0 : (int8_t)(-45 - d * 62);
        int i = 0; while (i < n && pts[i].id != todo.id) i++;
        if (i == n) { todo.id = nextId++; n++; }
        pts[i] = todo;
    }
    jobNow = IDLE; rev++;
}
Job job() { return jobNow; }
int progress() { return jobNow == IDLE ? 0 : (int)((millis() - startAt) / 10); }
const char* error() { return ""; }
uint32_t revision() { return rev; }
int netCount() { return 8; }
const Net& net(int i) { return nets[i]; }
bool sweep() { jobNow = SWEEP; startAt = millis(); rev++; return true; }
const char* ssid() { return ssidNow; }
void chooseNet(int i) { if (strcmp(ssidNow, nets[i].ssid)) n = 0; snprintf(ssidNow, sizeof ssidNow, "%s", nets[i].ssid); rev++; }
const Floor& floorAt(int f) { return floors[f]; }
int pointCount() { return n; }
const Point& point(int i) { return pts[i]; }
int pointsOn(int f) { int k = 0; for (int i = 0; i < n; i++) k += pts[i].floor == f; return k; }
bool measure(int f, int x, int y, uint16_t redo) {
    todo = Point{ redo, (uint8_t)f, 0, 0, (uint16_t)x, (uint16_t)y };
    jobNow = MEASURE; startAt = millis(); rev++; return true;
}
bool measuring(int& f, int& x, int& y) { if (jobNow != MEASURE) return false; f = todo.floor; x = todo.x; y = todo.y; return true; }
void removePoint(uint16_t id) { int k = 0; for (int i = 0; i < n; i++) if (pts[i].id != id) pts[k++] = pts[i]; n = k; rev++; }
void clearFloor(int) {}
bool thumbOpen(int f) { row = 0; return floors[f].thumb; }
bool thumbRow(uint8_t* o, int w) {               // white paper, black walls
    for (int x = 0; x < w; x++) o[x] = (row < 4 || x < 4 || x > w - 5 || row > 159 || (x > w / 2 && x < w / 2 + 4 && row % 60 > 18) || (row > 80 && row < 84)) ? 20 : 245;
    row++; return true;
}
void thumbClose() {}
bool phoneStart() { phone = true; return true; }
void phoneStop() { phone = false; clients = 0; }
bool phoneOn() { return phone; }
int phoneClients() { return clients; }
const char* apName() { return "ZScan-Map"; }
const char* apPass() { return "wmwmwmwmwmwm"; }  // the widest a password gets
const char* phoneUrl() { return "http://192.168.4.1"; }
bool qr(const char* t, uint8_t* c, int& size) {  // not a real code: right size, right density
    size = strlen(t) > 26 ? 33 : 25;
    for (int i = 0; i < size * size; i++) c[i] = (i * 7919 >> 4) & 1;
    return true;
}
}
