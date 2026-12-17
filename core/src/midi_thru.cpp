// SPDX-License-Identifier: MIT
#include "opz/midi_thru.h"

#include <cstring>

namespace opz {

MidiThru::MidiThru(Send send, void* ctx) : send_(send), ctx_(ctx) { std::memset(noteChannel_, 0xFF, sizeof noteChannel_); }

void MidiThru::setTarget(int track, const uint8_t channels[16]) {
  track_ = track >= 0 && track < 16 ? track : -1;
  for (int i = 0; i < 16; ++i) channels_[i] = channels ? static_cast<uint8_t>(channels[i] & 0x0F) : static_cast<uint8_t>(i);
  // The reported selection caught up with a track select we passed on, or changed some other way: follow it.
  if (requested_ >= 0 && (track_ == requested_ || track_ != requestedFrom_)) requested_ = -1;
}

int MidiThru::activeChannel() const {
  const int t = track();
  return t >= 0 ? channels_[t] : -1;
}

// Channel 1 message: where it goes (msg[0]'s channel is rewritten in place).
void MidiThru::route(uint8_t msg[3]) {
  const uint8_t type = msg[0] & 0xF0;
  const int active = activeChannel();
  int out = -1;
  if (type == 0x90 && msg[2] > 0) {
    if (route_ && active >= 0) out = active;
    noteChannel_[msg[1] & 0x7F] = static_cast<uint8_t>(out >= 0 ? out : 0);
  } else if (type == 0x80 || type == 0x90 || type == 0xA0) {
    // Note-off and poly aftertouch follow the note-on, in either mode (the mode may have changed in between).
    uint8_t& n = noteChannel_[msg[1] & 0x7F];
    if (n != 0xFF) out = n;
    else if (route_ && active >= 0) out = active;
    if (type != 0xA0) n = 0xFF;
  } else if (route_ && active >= 0 && (type == 0xD0 || type == 0xE0 || (type == 0xB0 && isParameterCc(msg[1])))) {
    out = active;
  }
  if (out > 0) {
    msg[0] = static_cast<uint8_t>(type | out);
    stats_.routed++;
  }
}

int MidiThru::offsetToTwosComplement(uint8_t v) {
  int delta = static_cast<int>(v & 0x7F) - 64;
  if (delta == 0) return -1;
  if (delta > 63) delta = 63;
  if (delta < -63) delta = -63;
  return delta > 0 ? delta : 128 + delta;
}

size_t MidiThru::usbEventBytes(const uint8_t p[4], uint8_t out[3]) {
  // Code Index Number -> MIDI bytes in the packet (USB-MIDI 1.0, table 4-1).
  static const uint8_t kLength[16] = {0, 0, 2, 3, 3, 1, 2, 3, 3, 3, 3, 3, 2, 2, 3, 1};
  const size_t n = kLength[p[0] & 0x0F];
  for (size_t i = 0; i < n; ++i) out[i] = p[1 + i];
  return n;
}

bool MidiThru::emit(const uint8_t* msg, size_t len) {
  if (!send_ || !send_(ctx_, msg, len)) {
    stats_.failed++;
    return false;
  }
  stats_.forwarded++;
  return true;
}

void MidiThru::feed(uint8_t b) {
  if (b >= 0xF8) {  // realtime: may appear anywhere, even inside other messages; state is untouched
    if (b == 0xF8 || b == 0xFA || b == 0xFB || b == 0xFC) {
      emit(&b, 1);
    } else {
      stats_.dropped++;  // F9/FD undefined, FE active sensing, FF system reset
    }
    return;
  }
  if (b & 0x80) {  // a status byte ends any message or SysEx in progress
    if (sysex_) {
      sysex_ = false;
      stats_.dropped++;  // one count per SysEx message
    }
    count_ = 0;
    switch (b) {
      case 0xF0:
        sysex_ = true;
        status_ = 0;
        return;
      case 0xF7:  // end of SysEx (already dropped) or stray
        status_ = 0;
        return;
      case 0xF1:  // MIDI time code quarter frame
      case 0xF3:  // song select
        status_ = b;
        need_ = 1;
        return;
      case 0xF2:  // song position
        status_ = b;
        need_ = 2;
        return;
      case 0xF6:  // tune request
        status_ = 0;
        emit(&b, 1);
        return;
      case 0xF4:
      case 0xF5:  // undefined
        status_ = 0;
        stats_.dropped++;
        return;
      default: {  // channel message: becomes the running status
        status_ = b;
        const uint8_t type = b & 0xF0;
        need_ = (type == 0xC0 || type == 0xD0) ? 1 : 2;
        return;
      }
    }
  }
  // Data byte.
  if (sysex_) return;
  if (!status_) {
    stats_.dropped++;  // no status to attach it to
    return;
  }
  data_[count_++] = b;
  if (count_ < need_) return;
  count_ = 0;
  uint8_t msg[3] = {status_, data_[0], data_[1]};
  const size_t len = 1u + need_;
  if (status_ >= 0xF0) status_ = 0;  // system common has no running status
  const bool relative = (msg[0] & 0xF0) == 0xB0 && msg[1] >= kFirstRelativeCc && msg[1] <= kLastRelativeCc;
  if (relative) {
    stats_.relativeSeen++;
    stats_.lastCc = msg[1];
    stats_.lastIn = msg[2];
    stats_.lastOut = msg[2];
  }
  if (relative && convert_) {
    const int v = offsetToTwosComplement(msg[2]);
    if (v < 0) {
      stats_.dropped++;
      stats_.lastOut = -1;
      return;
    }
    msg[2] = static_cast<uint8_t>(v);
    stats_.lastOut = static_cast<int16_t>(v);
    stats_.converted++;
  }
  const bool trackSelect = msg[0] == 0xB0 && msg[1] == kSelectTrackCc && msg[2] >= 1 && msg[2] <= 16;
  if (msg[0] < 0xF0 && (msg[0] & 0x0F) == 0 && !trackSelect) route(msg);
  if (relative) stats_.lastChannel = msg[0] & 0x0F;
  if (!emit(msg, len)) return;
  if (trackSelect) {
    const int t = msg[2] - 1;
    if (t != track()) {
      requestedFrom_ = track_;
      requested_ = t;
    }
    stats_.trackSelects++;
    stats_.lastTrackSelect = static_cast<int8_t>(t);
  } else if ((msg[0] & 0xF0) == 0xB0 && isParameterCc(msg[1])) {
    stats_.paramTouches++;
    stats_.lastParamCc = msg[1];
    stats_.lastParamChannel = msg[0] & 0x0F;
  }
}

}  // namespace opz
