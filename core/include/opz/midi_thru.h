// SPDX-License-Identifier: MIT
// MIDI pass-through from a DIN/UART input (M5 Unit MIDI on the Cardputer's Grove port) to the OP-Z.
//
// Parses a raw MIDI byte stream (running status, realtime bytes interleaved anywhere) and forwards each complete
// message with its status byte. Forwarded: channel messages, MIDI time code, song position, song select, tune
// request, clock, start, continue, stop. Dropped: SysEx (OP-Z SysEx can change or wipe project state), active
// sensing and system reset (keep-alive / reset bytes from the controller), undefined bytes.
//
// Relative CCs: the OP-Z reads CCs 32-49 as relative changes in two's complement (1 = +1, 127 = -1). Many
// controllers (e.g. the Launchkey MK4) send binary offset (65 = +1, 63 = -1). With convert on (the default),
// CCs 32-49 are converted; a centred value (64, no movement) is dropped.
//
// Active track: the OP-Z's "channel one to active" setting redirects notes on channel 1 to the selected track,
// but not parameter CCs, which always change track 1. With convert on and the active channel known, parameter
// CCs (absolute 1-18, relative 32-49) on channel 1 are moved to the selected track's channel.
// With convert off (the \ key: straight thru), everything passes exactly as received.
#pragma once
#include <cstddef>
#include <cstdint>

namespace opz {

class MidiThru {
 public:
  using Send = bool (*)(void* ctx, const uint8_t* msg, size_t len);
  static constexpr uint8_t kFirstRelativeCc = 32, kLastRelativeCc = 49;

  struct Stats {
    uint32_t forwarded = 0;  // messages handed to send
    uint32_t converted = 0;  // relative CCs rewritten to two's complement
    uint32_t redirected = 0; // parameter CCs moved from channel 1 to the selected track's channel
    uint32_t dropped = 0;    // SysEx, active sensing, reset, centred relative CCs, stray bytes
    uint32_t failed = 0;     // send returned false
    // The last relative CC (32-49) seen, for an on-screen monitor: number, value received, value sent (-1 none).
    uint32_t relativeSeen = 0;
    uint8_t lastCc = 0, lastIn = 0, lastChannel = 0;  // lastChannel: 0-15, as sent
    int16_t lastOut = -1;
  };

  MidiThru(Send send, void* ctx) : send_(send), ctx_(ctx) {}

  void feed(uint8_t b);
  void feed(const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) feed(data[i]);
  }
  void setConvert(bool on) { convert_ = on; }
  // MIDI channel (0-15) of the OP-Z's selected track, or -1 when unknown.
  void setActiveChannel(int channel) { activeChannel_ = channel; }
  static bool isParameterCc(uint8_t cc) { return (cc >= 1 && cc <= 18) || (cc >= kFirstRelativeCc && cc <= kLastRelativeCc); }
  bool convert() const { return convert_; }
  const Stats& stats() const { return stats_; }

  // Binary offset (64 = no change) to two's complement; returns -1 for "no change".
  static int offsetToTwosComplement(uint8_t v);

  // USB-MIDI 1.0 event packet (4 bytes: cable/CIN, then up to 3 MIDI bytes) to its MIDI bytes; returns how many
  // (0 for reserved/empty packets). Feed the result to feed(): SysEx and the rest are handled as for DIN.
  static size_t usbEventBytes(const uint8_t packet[4], uint8_t out[3]);

 private:
  void emit(const uint8_t* msg, size_t len);

  Send send_;
  void* ctx_;
  bool convert_ = true;
  int activeChannel_ = -1;
  bool sysex_ = false;
  uint8_t status_ = 0;  // running status (channel) or pending system common
  uint8_t data_[2] = {};
  uint8_t count_ = 0, need_ = 0;
  Stats stats_;
};

}  // namespace opz
