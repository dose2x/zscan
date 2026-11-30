#include <Preferences.h>
#include "zs_settings.h"

namespace {
Preferences prefs;
uint8_t s_alert = ZSettings::ALERT_HIGH;
bool    s_led   = true;
uint8_t s_bri   = 70;
bool    s_ib    = false;     // retail beacons are noise for most people
bool    s_spk   = false;     // so are the speakers in most kitchens
uint8_t s_sleep = 2;
}

namespace ZSettings {

void begin() {
    prefs.begin("zscan", true);
    s_alert = prefs.getUChar("alert", s_alert);
    s_led   = prefs.getBool("led", s_led);
    s_bri   = prefs.getUChar("bri", s_bri);
    s_ib    = prefs.getBool("ib", s_ib);
    s_spk   = prefs.getBool("spk", s_spk);
    s_sleep = prefs.getUChar("sleep", s_sleep);
    prefs.end();
    if (s_alert > 2) s_alert = ALERT_HIGH;
    if (s_bri < 20 || s_bri > 100) s_bri = 70;
}

void save() {
    prefs.begin("zscan", false);
    prefs.putUChar("alert", s_alert);
    prefs.putBool("led", s_led);
    prefs.putUChar("bri", s_bri);
    prefs.putBool("ib", s_ib);
    prefs.putBool("spk", s_spk);
    prefs.putUChar("sleep", s_sleep);
    prefs.end();
}

uint8_t alertLevel()   { return s_alert; }   void setAlertLevel(uint8_t v)  { s_alert = v % 3; }
bool    ledFlash()     { return s_led; }     void setLedFlash(bool v)       { s_led = v; }
uint8_t brightness()   { return s_bri; }     void setBrightness(uint8_t p)  { s_bri = p; }
bool    iBeacons()     { return s_ib; }      void setIBeacons(bool v)       { s_ib = v; }
bool    listeners()    { return s_spk; }     void setListeners(bool v)      { s_spk = v; }
uint8_t sleepMinutes() { return s_sleep; }   void setSleepMinutes(uint8_t m){ s_sleep = m; }

bool loadTouchCal(float c[6]) {
    prefs.begin("zscan", true);
    size_t n = prefs.getBytes("tcal", c, sizeof(float) * 6);
    prefs.end();
    return n == sizeof(float) * 6;
}

void saveTouchCal(const float c[6]) {
    prefs.begin("zscan", false);
    prefs.putBytes("tcal", c, sizeof(float) * 6);
    prefs.end();
}

}
