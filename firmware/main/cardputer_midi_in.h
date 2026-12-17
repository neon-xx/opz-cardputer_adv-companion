// SPDX-License-Identifier: MIT
// External MIDI in on the Cardputer ADV, forwarded to the OP-Z over BLE:
//  - M5 Unit MIDI (SAM2695) on the Grove port, switch on BYPASS: its MIDI IN reaches Grove G1 at 31250 baud.
//  - A USB MIDI keyboard (cardputer_usb_midi.h), through the same rules.
// Parsing, filtering, the relative-CC conversion and the channel-1 redirect are in core (opz::MidiThru, host-tested).
// The \ key switches the CC 32-49 conversion (cardkeys::shared.view bit 24); the ] key switches channel-1 routing
// between the Cardputer's shown track and the OP-Z's own active track (bit 26).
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
// Last parameter CC forwarded from any input, for the page to follow: counter << 16 | channel << 8 | cc.
inline std::atomic<uint32_t> paramTouch{0};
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
  const uint32_t view = cardkeys::shared.view.load();
  thru.setConvert((view >> 24) & 1);
  thru.setRouteNotes((view >> 26) & 1);
  uint8_t channels[16];
  for (int i = 0; i < 16; ++i) channels[i] = cardkeys::shared.channel[i].load();
  thru.setTarget(cardkeys::shared.selectedTrack.load(), cardkeys::shared.channelsKnown.load() ? channels : nullptr);
}

// Per input: what report() already published.
struct Reported {
  uint32_t relative = 0, trackSelects = 0, paramTouches = 0;
};

// After feeding: tell the app about a track select passed on, a parameter CC (its page), and a new relative CC
// (the on-screen monitor).
inline void report(const opz::MidiThru::Stats& s, Reported& r) {
  if (s.trackSelects != r.trackSelects) {
    r.trackSelects = s.trackSelects;
    cardkeys::requestTrack(s.lastTrackSelect);
  }
  if (s.paramTouches != r.paramTouches) {
    r.paramTouches = s.paramTouches;
    detail::paramTouch.store(((detail::paramTouch.load() >> 16) + 1) << 16 | uint32_t(s.lastParamChannel) << 8 |
                             s.lastParamCc);
  }
  if (s.relativeSeen == r.relative) return;
  r.relative = s.relativeSeen;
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
  Reported seen;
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

// Last parameter CC forwarded: counter (0: none yet), channel 0-15, CC.
struct Touch {
  uint32_t seen;
  uint8_t channel, cc;
};
inline Touch lastTouch() {
  const uint32_t v = detail::paramTouch.load();
  return {v >> 16, uint8_t((v >> 8) & 0x0F), uint8_t(v)};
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
  ESP_LOGI(detail::TAG, "grove: %u bytes, forwarded %u, converted %u, routed %u, dropped %u, failed %u",
           unsigned(detail::bytes.load()), unsigned(s.forwarded), unsigned(s.converted), unsigned(s.routed),
           unsigned(s.dropped), unsigned(s.failed));
}

}  // namespace midiin
