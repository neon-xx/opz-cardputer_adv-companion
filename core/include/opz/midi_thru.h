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
// Track routing (setRouteNotes, the ] key), for channel 1 only; other channels always pass unchanged:
//  - on (the default in the firmware): the Cardputer is the active track. Notes, poly / channel aftertouch, pitch
//    bend and parameter CCs (absolute 1-18, relative 32-49) on channel 1 go to the channel of the track the
//    Cardputer shows. A note-off goes where its note-on went, so changing track while holding a key can't leave a
//    note hanging. Set the OP-Z's "channel one to active" off for this.
//  - off: channel 1 passes unchanged and the OP-Z's own "channel one to active" setting does the routing.
// Track select (CC 102 on channel 1, value = track counted from 1) always passes, and is followed at once.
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
    uint32_t routed = 0;     // channel 1 messages moved to the selected track's channel
    uint32_t dropped = 0;    // SysEx, active sensing, reset, centred relative CCs, stray bytes
    uint32_t failed = 0;     // send returned false
    // The last relative CC (32-49) seen, for an on-screen monitor: number, value received, value sent (-1 none).
    uint32_t relativeSeen = 0;
    uint8_t lastCc = 0, lastIn = 0, lastChannel = 0;  // lastChannel: 0-15, as sent
    int16_t lastOut = -1;
    // Track select (CC 102) forwarded: counter and track (0-based).
    uint32_t trackSelects = 0;
    int8_t lastTrackSelect = -1;
    // Parameter CC (1-18, 32-49) forwarded, on any channel: counter, CC number and channel (0-15) as sent.
    uint32_t paramTouches = 0;
    uint8_t lastParamCc = 0, lastParamChannel = 0;
  };
  static constexpr uint8_t kSelectTrackCc = 102;

  MidiThru(Send send, void* ctx);

  void feed(uint8_t b);
  void feed(const uint8_t* data, size_t len) {
    for (size_t i = 0; i < len; ++i) feed(data[i]);
  }
  void setConvert(bool on) { convert_ = on; }
  void setRouteNotes(bool on) { route_ = on; }
  // The selected track (0-15, -1 unknown) and each track's channel (nullptr: track N on channel N, the OP-Z
  // default). A track select passed through is used until the selection reported here catches up with it.
  void setTarget(int track, const uint8_t channels[16]);
  void setActiveChannel(int channel) { setTarget(channel, nullptr); }  // tests: track N on channel N
  int track() const { return requested_ >= 0 ? requested_ : track_; }
  bool routeNotes() const { return route_; }
  static bool isParameterCc(uint8_t cc) { return (cc >= 1 && cc <= 18) || (cc >= kFirstRelativeCc && cc <= kLastRelativeCc); }
  bool convert() const { return convert_; }
  const Stats& stats() const { return stats_; }

  // Binary offset (64 = no change) to two's complement; returns -1 for "no change".
  static int offsetToTwosComplement(uint8_t v);

  // USB-MIDI 1.0 event packet (4 bytes: cable/CIN, then up to 3 MIDI bytes) to its MIDI bytes; returns how many
  // (0 for reserved/empty packets). Feed the result to feed(): SysEx and the rest are handled as for DIN.
  static size_t usbEventBytes(const uint8_t packet[4], uint8_t out[3]);

 private:
  bool emit(const uint8_t* msg, size_t len);
  int activeChannel() const;
  void route(uint8_t msg[3]);

  Send send_;
  void* ctx_;
  bool convert_ = true;
  bool route_ = false;
  int track_ = -1, requested_ = -1, requestedFrom_ = -1;
  uint8_t channels_[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
  uint8_t noteChannel_[128];  // channel each sounding channel-1 note went to, 0xFF: none
  bool sysex_ = false;
  uint8_t status_ = 0;  // running status (channel) or pending system common
  uint8_t data_[2] = {};
  uint8_t count_ = 0, need_ = 0;
  Stats stats_;
};

}  // namespace opz
