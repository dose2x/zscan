#pragma once
// Everything a person reads about the device itself lives here, so a rename
// is one edit.

#define ZS_DEVICE_NAME  "ZScan"
#define ZS_SUBTITLE     "Surveillance Detector"
#define ZS_POWERED_BY   "Zephyr Dynamics"

// Boot screen steps, in ms (~5 s in all). Power-on and the logo-tap replay
// both run these, so they always match.
#define ZS_BOOT_MS_WIFI   2100
#define ZS_BOOT_MS_BT     1500
#define ZS_BOOT_MS_READY  1500

#ifndef FIRMWARE_VERSION
#define FIRMWARE_VERSION "dev"
#endif

#if defined(NM_CYD_C5)
// ---- RockBase NM-CYD-C5 (ESP32-C5) ----
// Resistive XPT2046 sharing the display's SPI bus (TOUCH_CS 1 in
// nmcydc5_user_setup.h), read through TFT_eSPI's raw-touch calls: a second
// SPI driver on the display's bus produced garbage upstream.
#define ZS_TOUCH_SHARED_BUS 1
#define ZS_TOUCH_ZMIN  350     // pressure below this = no finger
#define ZS_TOUCH_XMIN  200
#define ZS_TOUCH_XMAX  3800
#define ZS_TOUCH_YMIN  200
#define ZS_TOUCH_YMAX  3800
// One WS2812 status light, not three LED pins.
#define ZS_LED_WS2812  27
#define ZS_BL_PIN      25
// The WiFi map needs this board's 5 GHz radio and its spare flash.
#define ZS_WIFIMAP     1
#else
// ---- CYD (ESP32-2432S028R) hardware ----
// Resistive XPT2046 touch on its own SPI bus.
#define ZS_TOUCH_CS    33
#define ZS_TOUCH_IRQ   36
#define ZS_TOUCH_SCK   25
#define ZS_TOUCH_MISO  39
#define ZS_TOUCH_MOSI  32
// Raw ADC range of the panel; factory-typical values.
#define ZS_TOUCH_XMIN  200
#define ZS_TOUCH_XMAX  3800
#define ZS_TOUCH_YMIN  200
#define ZS_TOUCH_YMAX  3800

// RGB status LED on the back, active LOW.
#define ZS_LED_R  4
#define ZS_LED_G  16
#define ZS_LED_B  17

// Backlight (TFT_BL from the display setup header is 21).
#define ZS_BL_PIN      21
#define ZS_BL_CHANNEL  0
#endif
