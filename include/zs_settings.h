#pragma once
#include <stdint.h>

// ZScan's own settings, saved in NVS under "zscan". Small on purpose: the
// six things on the Setup screen and nothing else.
namespace ZSettings {
    enum AlertLevel : uint8_t { ALERT_HIGH = 0, ALERT_ALL = 1, ALERT_OFF = 2 };

    void    begin();
    void    save();

    uint8_t alertLevel();          void setAlertLevel(uint8_t v);
    bool    ledFlash();            void setLedFlash(bool v);
    uint8_t brightness();          void setBrightness(uint8_t pct);   // 20..100
    bool    iBeacons();            void setIBeacons(bool v);
    bool    listeners();           void setListeners(bool v);         // smart speakers
    uint8_t sleepMinutes();        void setSleepMinutes(uint8_t m);   // 0 = never

    // Touch calibration: screen = c[0]*a + c[1]*b + c[2] (x) and
    // c[3]*a + c[4]*b + c[5] (y), from the panel's raw (a, b). false = none
    // saved yet. Written straight to NVS, not through save().
    bool    loadTouchCal(float c[6]);
    void    saveTouchCal(const float c[6]);
}
