// Every pin/constant of the supported boards lives here, selected by Kconfig (OP-Z Companion -> Display board).
// display.c/battery.c and app_main.cpp only use these names.
#pragma once
#include "sdkconfig.h"

#if CONFIG_OPZ_BOARD_XIAO_ST7789
// Seeed Studio XIAO ESP32-S3 (8 MB flash, 8 MB octal PSRAM) + 1.9" IPS module, ST7789, 170x320, 4-wire SPI.
#if CONFIG_IDF_TARGET_ESP32C6
#define BOARD_NAME "XIAO ESP32-C6 + ST7789 1.9in"
#else
#define BOARD_NAME "XIAO ESP32-S3 + ST7789 1.9in"
#endif
#define BOARD_LCD_ST7789 1

// Landscape panel. The UI renders at 1.5x (480x255) and is box-filtered down: this panel has about the
// physical size of the 536x240 reference at 62 % of its pixel density, so the layout keeps its real size.
#define BOARD_LCD_W 320
#define BOARD_LCD_H 170
#if CONFIG_IDF_TARGET_ESP32C6
// C6 rasterizes directly into one native framebuffer.
#define BOARD_UI_W BOARD_LCD_W
#define BOARD_UI_H BOARD_LCD_H
#else
#define BOARD_UI_W 480
#define BOARD_UI_H 255
#endif

// Module pin -> XIAO pad (GPIO). VCC -> 3V3, GND -> GND.
#define BOARD_LCD_HOST       SPI2_HOST
#if CONFIG_IDF_TARGET_ESP32C6
#define BOARD_LCD_PIN_SCLK 19
#define BOARD_LCD_PIN_MOSI 18
#define BOARD_LCD_PIN_RST  2   // RES -> D2
#define BOARD_LCD_PIN_DC   20
#define BOARD_LCD_PIN_CS   1
#define BOARD_LCD_PIN_BL   0
#else
#define BOARD_LCD_PIN_SCLK   7   // SCL -> D8
#define BOARD_LCD_PIN_MOSI   9   // SDA -> D10
#define BOARD_LCD_PIN_RST    4   // RES -> D3
#define BOARD_LCD_PIN_DC     8   // DC  -> D9 (not D2: GPIO3 is a strapping pin)
#define BOARD_LCD_PIN_CS     2   // CS  -> D1
#define BOARD_LCD_PIN_BL     1   // BLK -> D0 (PWM into the module's Q1 transistor, not LED current)
#endif
#define BOARD_LCD_CLK_HZ     (40 * 1000 * 1000)  // ST7789 writes are rated to ~62 MHz; short wires may allow 60-80 MHz
// The 170 visible columns sit in the middle of the controller's 240: offset 35 on the short axis.
#define BOARD_LCD_GAP_X      0
#define BOARD_LCD_GAP_Y      35
#define BOARD_LCD_FLIP_GAP_X 0
#define BOARD_LCD_FLIP_GAP_Y 35
#define BOARD_LCD_INVERT     1   // IPS panels need colour inversion on
#define BOARD_LCD_BGR        0   // set to 1 if red and blue are swapped
#define BOARD_LCD_BOUNCE_ROWS 16 // rows per DMA bounce chunk (even)
// No battery sense on the XIAO: BOARD_BAT_* left undefined, battery_millivolts() returns -1.
#if CONFIG_IDF_TARGET_ESP32C6
#define BOARD_FLASH_BANK     1   // no PSRAM: banks live in the "banks" flash partition
#define BOARD_XIAO_C6_ANTENNA 1  // GPIO3/GPIO14 select the onboard ceramic antenna
#endif

#elif CONFIG_OPZ_BOARD_CARDPUTER_ADV
// M5Stack Cardputer ADV: Stamp-S3A (ESP32-S3FN8, 8 MB flash, NO PSRAM) + built-in 1.14" ST7789V2 IPS, 135x240.
// Without PSRAM it uses the same flash-backed bank and native-density renderer as the XIAO C6.
#define BOARD_NAME "M5Stack Cardputer ADV"
#define BOARD_LCD_ST7789 1
#define BOARD_FLASH_BANK 1

#define BOARD_LCD_W 240
#define BOARD_LCD_H 135
#define BOARD_UI_W BOARD_LCD_W
#define BOARD_UI_H BOARD_LCD_H

// Internal wiring (same display pins as the original Cardputer).
#define BOARD_LCD_HOST       SPI2_HOST
#define BOARD_LCD_PIN_SCLK   36
#define BOARD_LCD_PIN_MOSI   35
#define BOARD_LCD_PIN_CS     37
#define BOARD_LCD_PIN_DC     34
#define BOARD_LCD_PIN_RST    33
#define BOARD_LCD_PIN_BL     38
#define BOARD_LCD_CLK_HZ     (40 * 1000 * 1000)
// The 135x240 glass sits inside the controller's 240x320 RAM: 40 on the long axis, 52/53 on the short one
// (53 when that axis is mirrored). Values as used by M5GFX for this panel.
#define BOARD_LCD_GAP_X      40
#define BOARD_LCD_GAP_Y      53
#define BOARD_LCD_FLIP_GAP_X 40
#define BOARD_LCD_FLIP_GAP_Y 52
#define BOARD_LCD_INVERT     1
#define BOARD_LCD_BGR        0
#define BOARD_LCD_BOUNCE_ROWS 16
#define BOARD_LCD_BL_HZ      256  // as M5GFX drives this backlight
// #define BOARD_LCD_SELF_TEST 1  // colour test at boot (red, green, blue, white) for display bring-up

// Grove port: M5 Unit MIDI (SAM2695) with its switch on BYPASS sends its MIDI IN to G1 at 31250 baud.
#define BOARD_MIDI_IN_PIN    1

// Battery: GPIO10 (ADC1_CH9) through a 1:2 divider. PROVISIONAL: check against a multimeter.
#define BOARD_BAT_ADC_UNIT   ADC_UNIT_1
#define BOARD_BAT_ADC_CH     ADC_CHANNEL_9
#define BOARD_BAT_DIVIDER    2.0f

#elif CONFIG_OPZ_BOARD_WAVESHARE_AMOLED_191
// PROVISIONAL reference board: Waveshare ESP32-S3-AMOLED-1.91 (non-touch), RM67162 536x240 QSPI.
#define BOARD_NAME "Waveshare ESP32-S3-AMOLED-1.91"
#define BOARD_LCD_RM67162 1

// Landscape logical size (panel native is 240x536, rotated by MADCTL in the init table).
#define BOARD_LCD_W 536
#define BOARD_LCD_H 240
#define BOARD_UI_W BOARD_LCD_W
#define BOARD_UI_H BOARD_LCD_H

#define BOARD_LCD_HOST       SPI2_HOST
#define BOARD_LCD_PIN_CS     6
#define BOARD_LCD_PIN_SCLK   47
#define BOARD_LCD_PIN_D0     18
#define BOARD_LCD_PIN_D1     7
#define BOARD_LCD_PIN_D2     48
#define BOARD_LCD_PIN_D3     5
#define BOARD_LCD_PIN_RST    17
#define BOARD_LCD_CLK_HZ     (40 * 1000 * 1000)  // Waveshare value; try 60-80 MHz on hardware
#define BOARD_LCD_MADCTL     0xF0                // landscape; other orientations: 0x30/0x50/0xA0 [HW]
#define BOARD_LCD_BOUNCE_ROWS 16                 // rows per DMA bounce chunk (even)

// Battery: divider on GPIO1 (ADC1_CH0), ratio PROVISIONAL (100k/100k per schematic).
#define BOARD_BAT_ADC_UNIT   ADC_UNIT_1
#define BOARD_BAT_ADC_CH     ADC_CHANNEL_0
#define BOARD_BAT_DIVIDER    2.0f
#else
#error "Select a display board in menuconfig: OP-Z Companion -> Display board"
#endif
