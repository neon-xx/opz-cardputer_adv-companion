// Panel drivers behind one flush path: RM67162 QSPI AMOLED (Waveshare) or ST7789 SPI IPS (XIAO).
// See board_config.h.
#include <string.h>
#include "board.h"
#include "board_config.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#if BOARD_LCD_RM67162
#include "esp_lcd_sh8601.h"
#else
#include "driver/ledc.h"
#include "esp_lcd_panel_vendor.h"
#endif

#define CHUNK_PIXELS (BOARD_LCD_W * BOARD_LCD_BOUNCE_ROWS)

static const char* TAG = "display";
static esp_lcd_panel_io_handle_t s_io;
static esp_lcd_panel_handle_t s_panel;
static SemaphoreHandle_t s_free;  // counts free bounce buffers (2)
static uint16_t* s_bounce[2];

static bool on_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t* ev, void* ctx) {
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(s_free, &woken);
  return woken == pdTRUE;
}

#if BOARD_LCD_RM67162
// RM67162 startup settings for this panel. Register values follow Waveshare's 90-degree example.
enum {
  SLEEP_OUT = 0x11,
  DISPLAY_ON = 0x29,
  COLUMN_RANGE = 0x2A,
  ROW_RANGE = 0x2B,
  MEMORY_ACCESS = 0x36,
  PIXEL_FORMAT = 0x3A,
  BRIGHTNESS = 0x51,
};
static const uint8_t k_orientation[] = {BOARD_LCD_MADCTL};
static const uint8_t k_rgb565[] = {0x55};
static const uint8_t k_columns[] = {0, 0, (BOARD_LCD_W - 1) >> 8, (BOARD_LCD_W - 1) & 0xFF};
static const uint8_t k_rows[] = {0, 0, (BOARD_LCD_H - 1) >> 8, (BOARD_LCD_H - 1) & 0xFF};
static const uint8_t k_dark[] = {0};
static const sh8601_lcd_init_cmd_t k_init[] = {
    {SLEEP_OUT, NULL, 0, 120},
    {MEMORY_ACCESS, k_orientation, sizeof k_orientation, 0},
    {PIXEL_FORMAT, k_rgb565, sizeof k_rgb565, 0},
    {COLUMN_RANGE, k_columns, sizeof k_columns, 0},
    {ROW_RANGE, k_rows, sizeof k_rows, 0},
    {BRIGHTNESS, k_dark, sizeof k_dark, 10},
    {DISPLAY_ON, NULL, 0, 10},
};

static esp_err_t create_panel(void) {
  const spi_bus_config_t bus = SH8601_PANEL_BUS_QSPI_CONFIG(BOARD_LCD_PIN_SCLK, BOARD_LCD_PIN_D0, BOARD_LCD_PIN_D1,
                                                            BOARD_LCD_PIN_D2, BOARD_LCD_PIN_D3, CHUNK_PIXELS * 2);
  ESP_RETURN_ON_ERROR(spi_bus_initialize(BOARD_LCD_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "bus");
  esp_lcd_panel_io_spi_config_t io = SH8601_PANEL_IO_QSPI_CONFIG(BOARD_LCD_PIN_CS, on_done, NULL);
  io.pclk_hz = BOARD_LCD_CLK_HZ;
  ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BOARD_LCD_HOST, &io, &s_io), TAG, "io");
  sh8601_vendor_config_t vendor = {
      .init_cmds = k_init, .init_cmds_size = sizeof(k_init) / sizeof(k_init[0]), .flags = {.use_qspi_interface = 1}};
  esp_lcd_panel_dev_config_t cfg = {.reset_gpio_num = BOARD_LCD_PIN_RST,
                                    .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
                                    .bits_per_pixel = 16,
                                    .vendor_config = &vendor};
  ESP_RETURN_ON_ERROR(esp_lcd_new_panel_sh8601(s_io, &cfg, &s_panel), TAG, "panel");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
  // esp_lcd_panel_disp_on_off is already done by the init table.
  return esp_lcd_panel_init(s_panel);
}

esp_err_t display_set_brightness(uint8_t level) {
  // QSPI register write framing: opcode 0x02 in bits 31..24, command in bits 15..8.
  return esp_lcd_panel_io_tx_param(s_io, (0x02u << 24) | (BRIGHTNESS << 8), &level, 1);
}

#else  // ST7789

static esp_err_t create_panel(void) {
  const spi_bus_config_t bus = {.sclk_io_num = BOARD_LCD_PIN_SCLK,
                                .mosi_io_num = BOARD_LCD_PIN_MOSI,
                                .miso_io_num = -1,
                                .quadwp_io_num = -1,
                                .quadhd_io_num = -1,
                                .max_transfer_sz = CHUNK_PIXELS * 2};
  ESP_RETURN_ON_ERROR(spi_bus_initialize(BOARD_LCD_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "bus");
  const esp_lcd_panel_io_spi_config_t io = {.cs_gpio_num = BOARD_LCD_PIN_CS,
                                            .dc_gpio_num = BOARD_LCD_PIN_DC,
                                            .spi_mode = 0,
                                            .pclk_hz = BOARD_LCD_CLK_HZ,
                                            .trans_queue_depth = 4,
                                            .on_color_trans_done = on_done,
                                            .lcd_cmd_bits = 8,
                                            .lcd_param_bits = 8};
  ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BOARD_LCD_HOST, &io, &s_io), TAG, "io");
  const esp_lcd_panel_dev_config_t cfg = {
      .reset_gpio_num = BOARD_LCD_PIN_RST,
      .rgb_ele_order = BOARD_LCD_BGR ? LCD_RGB_ELEMENT_ORDER_BGR : LCD_RGB_ELEMENT_ORDER_RGB,
      .bits_per_pixel = 16};
  ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(s_io, &cfg, &s_panel), TAG, "panel");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, BOARD_LCD_INVERT), TAG, "invert");
  // Native portrait 170x320. Landscape = swap the axes, then mirror one of them (the other for 180 degrees).
  ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, true), TAG, "swap");
#if CONFIG_OPZ_LCD_FLIP
  ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, false, true), TAG, "mirror");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, BOARD_LCD_FLIP_GAP_X, BOARD_LCD_FLIP_GAP_Y), TAG, "gap");
#else
  ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, true, false), TAG, "mirror");
  ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, BOARD_LCD_GAP_X, BOARD_LCD_GAP_Y), TAG, "gap");
#endif
  return esp_lcd_panel_disp_on_off(s_panel, true);
}

#ifndef BOARD_LCD_BL_HZ
#define BOARD_LCD_BL_HZ 20000
#endif

// Backlight PWM on BLK (high = on). Off until the app sets a level after the first black frame.
static esp_err_t backlight_init(void) {
  const ledc_timer_config_t timer = {.speed_mode = LEDC_LOW_SPEED_MODE,
                                     .duty_resolution = LEDC_TIMER_8_BIT,
                                     .timer_num = LEDC_TIMER_0,
                                     .freq_hz = BOARD_LCD_BL_HZ,
                                     .clk_cfg = LEDC_AUTO_CLK};
  ESP_RETURN_ON_ERROR(ledc_timer_config(&timer), TAG, "backlight timer");
  const ledc_channel_config_t channel = {.gpio_num = BOARD_LCD_PIN_BL,
                                         .speed_mode = LEDC_LOW_SPEED_MODE,
                                         .channel = LEDC_CHANNEL_0,
                                         .timer_sel = LEDC_TIMER_0,
                                         .duty = 0};
  return ledc_channel_config(&channel);
}

esp_err_t display_set_brightness(uint8_t level) {
  ESP_RETURN_ON_ERROR(ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, level), TAG, "duty");
  return ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

#endif

esp_err_t display_init(void) {
  s_free = xSemaphoreCreateCounting(2, 0);
  ESP_RETURN_ON_FALSE(s_free, ESP_ERR_NO_MEM, TAG, "sem");
  for (int i = 0; i < 2; i++) {
    s_bounce[i] = heap_caps_malloc(CHUNK_PIXELS * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    ESP_RETURN_ON_FALSE(s_bounce[i], ESP_ERR_NO_MEM, TAG, "bounce buffer");
  }
#if !BOARD_LCD_RM67162
  ESP_RETURN_ON_ERROR(backlight_init(), TAG, "backlight");
#endif
  ESP_RETURN_ON_ERROR(create_panel(), TAG, "panel");
  // Both buffers free.
  xSemaphoreGive(s_free);
  xSemaphoreGive(s_free);
  return ESP_OK;
}

static inline void swap_copy(uint16_t* dst, const uint16_t* src, int n_pixels) {
  for (int i = 0; i < n_pixels; i++) dst[i] = __builtin_bswap16(src[i]);
}

esp_err_t display_flush_rows(int y0, int y1, const uint16_t* fb, int width) {
  if (!s_panel || width != BOARD_LCD_W) return ESP_ERR_INVALID_STATE;
  if (y0 < 0) y0 = 0;
  if (y1 > BOARD_LCD_H) y1 = BOARD_LCD_H;
#if BOARD_LCD_RM67162
  y0 &= ~1;
  y1 = (y1 + 1) & ~1;  // RM67162 needs even ranges; its BOARD_LCD_H is even, so this stays in range
#endif
  if (y1 <= y0) return ESP_OK;
  return display_strip(y0, y1 - y0, fb + (size_t)y0 * width);
}

static esp_err_t send_rect(int x0, int y0, int width, int rows, const uint16_t* fb) {
  if (!s_panel || !fb || y0 < 0 || rows <= 0 || rows > BOARD_LCD_H - y0) return ESP_ERR_INVALID_ARG;
#if BOARD_LCD_RM67162
  if ((y0 | rows) & 1) return ESP_ERR_INVALID_ARG;  // the RM67162 only takes even row ranges
#endif
  const int y1 = y0 + rows;
  const int chunk_rows = CHUNK_PIXELS / width;
  int n = 0;
  esp_err_t err = ESP_OK;
  for (int y = y0; y < y1; y += chunk_rows, n ^= 1) {
    int ye = y + chunk_rows < y1 ? y + chunk_rows : y1;
    xSemaphoreTake(s_free, portMAX_DELAY);  // a bounce buffer is free (transfers complete in order)
    for (int row = y; row < ye; ++row)
      swap_copy(s_bounce[n] + (row - y) * width, fb + (size_t)(row - y0) * BOARD_LCD_W, width);
    err = esp_lcd_panel_draw_bitmap(s_panel, x0, y, x0 + width, ye, s_bounce[n]);
    if (err != ESP_OK) {
      xSemaphoreGive(s_free);
      break;
    }
  }
  // Drain: wait for both buffers to be idle, then hand the tokens back.
  xSemaphoreTake(s_free, portMAX_DELAY);
  xSemaphoreTake(s_free, portMAX_DELAY);
  xSemaphoreGive(s_free);
  xSemaphoreGive(s_free);
  return err;
}

esp_err_t display_strip(int y0, int rows, const uint16_t* fb) {
  return send_rect(0, y0, BOARD_LCD_W, rows, fb);
}

esp_err_t display_rect(int x0, int y0, int x1, int y1, const uint16_t* fb) {
  if (!fb || x0 < 0 || x1 > BOARD_LCD_W || x0 >= x1 || y0 < 0 || y0 >= y1 || y1 > BOARD_LCD_H)
    return ESP_ERR_INVALID_ARG;
  return send_rect(x0, y0, x1 - x0, y1 - y0, fb + (size_t)y0 * BOARD_LCD_W + x0);
}
