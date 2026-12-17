// SPDX-License-Identifier: MIT
// Cardputer ADV keyboard -> MIDI notes to the OP-Z (layout in core/include/opz/note_keys.h).
// The ADV keyboard is a TCA8418 keypad controller on the internal I2C bus (SDA 8, SCL 9, INT 11, address 0x34).
// Register setup follows M5Stack's M5Cardputer library (Adafruit_TCA8418 begin + matrix(7, 8) + flush + interrupts),
// including its mapping from TCA8418 events to the 4x14 key grid.
//
// A dedicated task reads key events and sends notes directly, so a key press never waits for a frame.
// The app task publishes where notes go (selected track, channels) and reads back what the UI should show.
#pragma once
#include <atomic>

#include "ble_midi_central.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "opz/note_keys.h"

namespace cardkeys {

struct Shared {
  // App task -> keyboard task.
  std::atomic<int8_t> selectedTrack{-1};
  std::atomic<bool> channelsKnown{false};
  std::atomic<uint8_t> channel[16] = {};
  std::atomic<bool> playing{false};
  std::atomic<bool> backtickHeld{false};  // ` is down (held while starting: USB host stays off)
  // Keyboard / MIDI-in tasks -> app task: a track this side selected (1-8 keys, CC 102 passed on), to show at
  // once. counter << 8 | track.
  std::atomic<uint32_t> trackRequest{0};
  // Keyboard task -> app task (UI).
  // octave | velocity << 8 | track << 16 | convert << 24 | convertChanged << 25 | routeCardputer << 26 |
  // routeChanged << 27
  std::atomic<uint32_t> view{0};
  std::atomic<uint32_t> changes{0};  // bumps on octave / velocity / track choice changes
  std::atomic<uint32_t> events{0};   // key events read, for the log
};
inline Shared shared;

inline void requestTrack(int track) {
  uint32_t old = shared.trackRequest.load(), next;
  do {
    next = (((old >> 8) + 1) << 8) | static_cast<uint8_t>(track);
  } while (!shared.trackRequest.compare_exchange_weak(old, next));
}

namespace detail {
constexpr const char* TAG = "keys";
constexpr gpio_num_t kSda = GPIO_NUM_8, kScl = GPIO_NUM_9, kInt = GPIO_NUM_11;
constexpr uint8_t kAddress = 0x34;
enum : uint8_t {
  REG_CFG = 0x01, REG_INT_STAT = 0x02, REG_KEY_LCK_EC = 0x03, REG_KEY_EVENT_A = 0x04,
  REG_GPIO_INT_STAT_1 = 0x11, REG_GPIO_INT_EN_1 = 0x1A, REG_KP_GPIO_1 = 0x1D, REG_KP_GPIO_2 = 0x1E,
  REG_GPI_EM_1 = 0x20, REG_GPIO_DIR_1 = 0x23, REG_GPIO_INT_LVL_1 = 0x26,
  CFG_KE_IEN = 0x01, CFG_GPI_IEN = 0x02,
};

inline i2c_master_dev_handle_t dev;
inline SemaphoreHandle_t irq;

inline bool write(uint8_t reg, uint8_t value) {
  const uint8_t b[2] = {reg, value};
  return i2c_master_transmit(dev, b, sizeof b, 50) == ESP_OK;
}
inline bool read(uint8_t reg, uint8_t& value) {
  return i2c_master_transmit_receive(dev, &reg, 1, &value, 1, 50) == ESP_OK;
}

// Not inline: an inline function cannot be placed in IRAM.
static void IRAM_ATTR onInterrupt(void*) {
  BaseType_t woken = pdFALSE;
  xSemaphoreGiveFromISR(irq, &woken);
  if (woken) portYIELD_FROM_ISR();
}

inline bool setup() {
  i2c_master_bus_config_t bus{};
  bus.i2c_port = -1;
  bus.sda_io_num = kSda;
  bus.scl_io_num = kScl;
  bus.clk_source = I2C_CLK_SRC_DEFAULT;
  bus.glitch_ignore_cnt = 7;
  bus.flags.enable_internal_pullup = true;
  i2c_master_bus_handle_t handle;
  if (i2c_new_master_bus(&bus, &handle) != ESP_OK) return false;
  i2c_device_config_t device{};
  device.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  device.device_address = kAddress;
  device.scl_speed_hz = 400000;
  if (i2c_master_bus_add_device(handle, &device, &dev) != ESP_OK) return false;

  bool ok = true;
  for (uint8_t i = 0; i < 3; ++i) {
    ok &= write(REG_GPIO_DIR_1 + i, 0x00);      // inputs
    ok &= write(REG_GPI_EM_1 + i, 0xFF);        // GPI events into the FIFO
    ok &= write(REG_GPIO_INT_LVL_1 + i, 0x00);  // falling edge
    ok &= write(REG_GPIO_INT_EN_1 + i, 0xFF);
  }
  ok &= write(REG_KP_GPIO_1, 0x7F);  // keypad matrix: 7 rows
  ok &= write(REG_KP_GPIO_2, 0xFF);  //                8 columns
  if (!ok) return false;
  uint8_t v;
  for (int i = 0; i < 16 && read(REG_KEY_EVENT_A, v) && v; ++i) {}  // flush
  for (uint8_t i = 0; i < 3; ++i) read(REG_GPIO_INT_STAT_1 + i, v);
  write(REG_INT_STAT, 0x03);
  if (!read(REG_CFG, v) || !write(REG_CFG, v | CFG_KE_IEN | CFG_GPI_IEN)) return false;

  irq = xSemaphoreCreateBinary();
  if (!irq) return false;
  gpio_config_t pin{};
  pin.pin_bit_mask = 1ULL << kInt;
  pin.mode = GPIO_MODE_INPUT;
  pin.pull_up_en = GPIO_PULLUP_ENABLE;
  pin.intr_type = GPIO_INTR_NEGEDGE;
  if (gpio_config(&pin) != ESP_OK) return false;
  const esp_err_t isr = gpio_install_isr_service(0);
  if (isr != ESP_OK && isr != ESP_ERR_INVALID_STATE) return false;  // already installed is fine
  return gpio_isr_handler_add(kInt, onInterrupt, nullptr) == ESP_OK;
}

inline opz::NoteTarget target() {
  opz::NoteTarget t;
  t.selectedTrack = shared.selectedTrack.load();
  t.channelsKnown = shared.channelsKnown.load();
  t.playing = shared.playing.load();
  for (int i = 0; i < 16; ++i) t.channel[i] = shared.channel[i].load();
  return t;
}

inline void publish(const opz::NoteKeys& keys) {
  const auto& v = keys.view();
  shared.view.store(uint32_t(uint8_t(v.octave)) | uint32_t(v.velocity) << 8 | uint32_t(uint8_t(v.track)) << 16 |
                    uint32_t(v.convertRelative) << 24 | uint32_t(v.convertChanged) << 25 |
                    uint32_t(v.routeCardputer) << 26 | uint32_t(v.routeChanged) << 27);
  shared.changes.store(v.changes);
}

inline bool sendMidi(void*, const uint8_t* msg, size_t len) { return blemidi::send(msg, len); }

inline void task(void*) {
  static opz::NoteKeys keys(sendMidi, nullptr);
  bool wasLinked = false;
  publish(keys);
  for (;;) {
    // The interrupt wakes us at once; the timeout also polls, in case an edge was missed.
    xSemaphoreTake(irq, pdMS_TO_TICKS(100));
    const bool linked = blemidi::linked();
    if (wasLinked && !linked) keys.forget();
    wasLinked = linked;
    for (int i = 0; i < 16; ++i) {
      uint8_t count = 0, event = 0;
      if (!read(REG_KEY_LCK_EC, count) || !(count & 0x0F)) break;
      if (!read(REG_KEY_EVENT_A, event) || !event) break;
      const int code = (event & 0x7F) - 1, r = code / 10, c = code % 10;
      if (code < 0 || r >= 7 || c >= 8) continue;  // not a keypad matrix event
      const int row = c % 4, col = r * 2 + (c > 3 ? 1 : 0);
      if (row == 0 && col == 0) shared.backtickHeld.store((event & 0x80) != 0);
      keys.key(row, col, (event & 0x80) != 0, target(), linked);
      const opz::KeyBinding b = opz::cardputerBinding(row, col);
      if ((event & 0x80) && linked && b.action == opz::KeyAction::SelectTrack) requestTrack(b.value);
      shared.events.fetch_add(1);
    }
    write(REG_INT_STAT, 0x01);  // clear the key-event interrupt
    keys.retarget(target());
    publish(keys);
  }
}
}  // namespace detail

// Starts the keyboard task. Without a working keyboard the companion still runs as a display.
inline bool start() {
  if (!detail::setup()) {
    ESP_LOGW(detail::TAG, "TCA8418 keyboard not found: notes from the keyboard are off");
    return false;
  }
  if (xTaskCreatePinnedToCore(detail::task, "opz_keys", 4096, nullptr, 6, nullptr, 0) != pdPASS) return false;
  ESP_LOGI(detail::TAG, "keyboard ready: A-' play, Z/X octave, C/V velocity, 1-8 select track, ENTER all off, SPACE play/stop, \\ MIDI IN CC mode, ] MIDI IN routing");
  return true;
}

}  // namespace cardkeys
