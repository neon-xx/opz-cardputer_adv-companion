// SPDX-License-Identifier: MIT
// External MIDI in on the Cardputer ADV, forwarded to the OP-Z over BLE:
//  - M5 Unit MIDI (SAM2695) on the Grove port, switch on BYPASS: its MIDI IN reaches Grove G1 at 31250 baud.
//  - A USB MIDI keyboard (cardputer_usb_midi.h), through the same rules.
// Parsing, filtering, the relative-CC conversion and the channel-1 redirect are in core (opz::MidiThru, host-tested).
// The \ key switches conversion and redirect off (straight thru) or on (cardkeys::shared.view bit 24).
#pragma once
#include <atomic>

#include "ble_midi_central.h"
#include "board_config.h"
#include "cardputer_keys.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "opz/midi_thru.h"

namespace midiin {

namespace detail {
constexpr const char* TAG = "midi-in";
constexpr uart_port_t kUart = UART_NUM_1;
constexpr int kBaud = 31250;

inline std::atomic<uint32_t> bytes{0};
// Last relative CC from any input: counter, and cc | in << 8 | (out + 1) << 16 | channel << 24 (out + 1 = 0: dropped).
inline std::atomic<uint32_t> relativeSeen{0}, relativeLast{0};

// A note-off must not get lost when BLE buffers are briefly full: retry a few times, 1 ms apart.
inline bool sendToOpz(void*, const uint8_t* msg, size_t len) {
  if (!blemidi::linked()) return false;
  for (int attempt = 0; attempt < 4; ++attempt) {
    if (blemidi::send(msg, len)) return true;
    vTaskDelay(pdMS_TO_TICKS(1));
  }
  return false;
}
}  // namespace detail

// Same settings for every input: the \ mode and the OP-Z's selected track's channel.
inline void configure(opz::MidiThru& thru) {
  thru.setConvert((cardkeys::shared.view.load() >> 24) & 1);
  const int track = cardkeys::shared.selectedTrack.load();
  thru.setActiveChannel(track < 0 || track > 15 ? -1
                        : cardkeys::shared.channelsKnown.load() ? cardkeys::shared.channel[track].load() & 0x0F
                                                                 : track);
}

// After feeding: publish a new relative CC to the on-screen monitor. seenBefore is per input.
inline void report(const opz::MidiThru::Stats& s, uint32_t& seenBefore) {
  if (s.relativeSeen == seenBefore) return;
  seenBefore = s.relativeSeen;
  detail::relativeLast.store(uint32_t(s.lastCc) | uint32_t(s.lastIn) << 8 | uint32_t(s.lastOut + 1) << 16 |
                             uint32_t(s.lastChannel) << 24);
  detail::relativeSeen.fetch_add(1);
}

namespace detail {
inline opz::MidiThru& uartThru() {
  static opz::MidiThru thru(sendToOpz, nullptr);
  return thru;
}

inline void task(void*) {
  opz::MidiThru& thru = uartThru();
  uint32_t seen = 0;
  uint8_t buf[64];
  for (;;) {
    const int n = uart_read_bytes(kUart, buf, sizeof buf, pdMS_TO_TICKS(20));
    if (n <= 0) continue;
    configure(thru);
    thru.feed(buf, static_cast<size_t>(n));
    bytes.fetch_add(static_cast<uint32_t>(n));
    report(thru.stats(), seen);
  }
}
}  // namespace detail

// Starts the Grove MIDI IN reader. Without a Unit MIDI the pin just stays idle.
inline bool start() {
  uart_config_t cfg{};
  cfg.baud_rate = detail::kBaud;
  cfg.data_bits = UART_DATA_8_BITS;
  cfg.parity = UART_PARITY_DISABLE;
  cfg.stop_bits = UART_STOP_BITS_1;
  cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
  cfg.source_clk = UART_SCLK_DEFAULT;
  if (uart_driver_install(detail::kUart, 512, 0, 0, nullptr, 0) != ESP_OK ||
      uart_param_config(detail::kUart, &cfg) != ESP_OK ||
      uart_set_pin(detail::kUart, UART_PIN_NO_CHANGE, BOARD_MIDI_IN_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) !=
          ESP_OK) {
    ESP_LOGW(detail::TAG, "UART setup failed: Grove MIDI IN is off");
    return false;
  }
  // Pull-up keeps an unplugged Grove port reading idle (high) instead of noise.
  gpio_pullup_en(static_cast<gpio_num_t>(BOARD_MIDI_IN_PIN));
  if (xTaskCreatePinnedToCore(detail::task, "opz_midi_in", 3072, nullptr, 6, nullptr, 0) != pdPASS) return false;
  ESP_LOGI(detail::TAG, "Grove MIDI IN on G%d at %d baud (Unit MIDI switch: BYPASS)", BOARD_MIDI_IN_PIN,
           detail::kBaud);
  return true;
}

struct Relative {
  uint32_t seen;
  uint8_t cc, in;
  int16_t out;      // -1: dropped
  uint8_t channel;  // 0-15, as sent
};
inline Relative lastRelative() {
  const uint32_t v = detail::relativeLast.load();
  return {detail::relativeSeen.load(), uint8_t(v), uint8_t(v >> 8), int16_t(int((v >> 16) & 0xFF) - 1),
          uint8_t((v >> 24) & 0x0F)};
}

inline void logStats() {
  const auto& s = detail::uartThru().stats();
  ESP_LOGI(detail::TAG, "grove: %u bytes, forwarded %u, converted %u, redirected %u, dropped %u, failed %u",
           unsigned(detail::bytes.load()), unsigned(s.forwarded), unsigned(s.converted), unsigned(s.redirected),
           unsigned(s.dropped), unsigned(s.failed));
}

}  // namespace midiin
