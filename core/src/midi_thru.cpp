// SPDX-License-Identifier: MIT
#include "opz/midi_thru.h"

namespace opz {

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

void MidiThru::emit(const uint8_t* msg, size_t len) {
  if (!send_ || !send_(ctx_, msg, len)) {
    stats_.failed++;
    return;
  }
  stats_.forwarded++;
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
  if (convert_ && msg[0] == 0xB0 && activeChannel_ > 0 && activeChannel_ <= 15 && isParameterCc(msg[1])) {
    msg[0] = static_cast<uint8_t>(0xB0 | activeChannel_);
    stats_.redirected++;
  }
  if (relative) stats_.lastChannel = msg[0] & 0x0F;
  emit(msg, len);
}

}  // namespace opz
