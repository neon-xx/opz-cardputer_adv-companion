// SPDX-License-Identifier: MIT
#include "opz/note_keys.h"

namespace opz {

constexpr int NoteKeys::kVelocities[];

KeyBinding cardputerBinding(int row, int col) {
  // Positions follow M5Stack's Cardputer key map (rows top to bottom, 14 columns):
  //   0: ` 1 2 3 4 5 6 7 8 9 0 - = BKSP     1: TAB q w e r t y u i o p [ ] \ (backslash)
  //   2: FN SHIFT a s d f g h j k l ; ' ENTER   3: CTRL OPT ALT z x c v b n m , . / SPACE
  using A = KeyAction;
  if (row < 0 || row >= kKeyRows || col < 0 || col >= kKeyCols) return {};
  switch (row) {
    case 0:
      if (col >= 1 && col <= 8) return {A::SelectTrack, static_cast<int8_t>(col - 1)};
      return {};
    case 1: {
      // w e . t y u . o p  ->  C# D#  F# G# A#  C# D#
      static const int8_t black[kKeyCols] = {-1, -1, 1, 3, -1, 6, 8, 10, -1, 13, 15, -1, -1, -1};
      if (col == 13) return {A::ToggleConvert, 0};  // backslash
      if (col == 12) return {A::ToggleRoute, 0};    // ]
      return black[col] >= 0 ? KeyBinding{A::Note, black[col]} : KeyBinding{};
    }
    case 2: {
      // a s d f g h j k l ; '  ->  C D E F G A B C D E F
      static const int8_t white[kKeyCols] = {-1, -1, 0, 2, 4, 5, 7, 9, 11, 12, 14, 16, 17, -1};
      if (col == 13) return {A::Panic, 0};
      return white[col] >= 0 ? KeyBinding{A::Note, white[col]} : KeyBinding{};
    }
    default:
      if (col == 13) return {A::PlayStop, 0};
      if (col == 3) return {A::OctaveDown, 0};
      if (col == 4) return {A::OctaveUp, 0};
      if (col == 5) return {A::VelocityDown, 0};
      if (col == 6) return {A::VelocityUp, 0};
      return {};
  }
}

int NoteKeys::trackFor(const NoteTarget& t) const {
  if (requested_ >= 0) return requested_;
  return t.selectedTrack >= 0 && t.selectedTrack < 8 ? t.selectedTrack : lastInstrument_;
}

uint8_t NoteKeys::channelFor(const NoteTarget& t, int track) {
  return t.channelsKnown ? static_cast<uint8_t>(t.channel[track] & 0x0F) : static_cast<uint8_t>(track);
}

bool NoteKeys::sendMsg1(uint8_t a) { return send_ && send_(ctx_, &a, 1); }

bool NoteKeys::sendMsg(uint8_t a, uint8_t b, uint8_t c) {
  const uint8_t msg[3] = {a, b, c};
  return send_ && send_(ctx_, msg, sizeof msg);
}

void NoteKeys::retarget(const NoteTarget& t) {
  // The OP-Z confirmed the requested track, or its selection changed some other way: follow it again.
  if (requested_ >= 0 && (t.selectedTrack == requested_ || t.selectedTrack != requestedFrom_)) requested_ = -1;
  if (t.selectedTrack >= 0 && t.selectedTrack < 8) lastInstrument_ = t.selectedTrack;
  view_.track = static_cast<int8_t>(trackFor(t));
}

void NoteKeys::key(int row, int col, bool down, const NoteTarget& t, bool linked) {
  if (row < 0 || row >= kKeyRows || col < 0 || col >= kKeyCols) return;
  retarget(t);
  const KeyBinding b = cardputerBinding(row, col);
  Held& h = held_[row][col];
  if (b.action == KeyAction::Note) {
    if (down) {
      if (h.on) return;  // no auto-repeat from the keypad, but never stack a second note-on
      const int note = 12 * (view_.octave + 1) + b.value;
      if (note > 127) return;
      const uint8_t ch = channelFor(t, view_.track);
      if (linked && sendMsg(0x90 | ch, static_cast<uint8_t>(note), static_cast<uint8_t>(view_.velocity))) {
        h = {true, ch, static_cast<uint8_t>(note)};
      }
    } else if (h.on) {
      // Release on the channel and note that were pressed, even if octave or track changed meanwhile.
      if (linked) sendMsg(0x80 | h.channel, h.note, 0);
      h.on = false;
    }
    return;
  }
  if (!down) return;
  switch (b.action) {
    case KeyAction::OctaveDown:
      if (view_.octave > kMinOctave) view_.octave--;
      break;
    case KeyAction::OctaveUp:
      if (view_.octave < kMaxOctave) view_.octave++;
      break;
    case KeyAction::VelocityDown:
      if (velocityIndex_ > 0) velocityIndex_--;
      break;
    case KeyAction::VelocityUp:
      if (velocityIndex_ < static_cast<int>(sizeof kVelocities / sizeof kVelocities[0]) - 1) velocityIndex_++;
      break;
    case KeyAction::SelectTrack:
      // Ask the OP-Z to select the track. Route notes there at once, before it reports the change.
      if (linked) sendMsg(0xB0 | kSelectTrackChannel, kSelectTrackCC, static_cast<uint8_t>(b.value + 1));
      if (t.selectedTrack != b.value) {
        requested_ = b.value;
        requestedFrom_ = t.selectedTrack;
      }
      break;
    case KeyAction::Panic:
      allOff(linked);
      return;
    case KeyAction::PlayStop:
      if (linked) sendMsg1(t.playing ? 0xFC : 0xFA);
      return;
    case KeyAction::ToggleConvert:
      view_.convertRelative = !view_.convertRelative;
      view_.convertChanged = true;
      view_.routeChanged = false;
      view_.changes++;
      return;
    case KeyAction::ToggleRoute:
      view_.routeCardputer = !view_.routeCardputer;
      view_.routeChanged = true;
      view_.convertChanged = false;
      view_.changes++;
      return;
    default:
      return;
  }
  view_.velocity = static_cast<uint8_t>(kVelocities[velocityIndex_]);
  view_.track = static_cast<int8_t>(trackFor(t));
  view_.convertChanged = false;
  view_.routeChanged = false;
  view_.changes++;
}

void NoteKeys::allOff(bool linked) {
  for (auto& row : held_)
    for (auto& h : row) {
      if (h.on && linked) sendMsg(0x80 | h.channel, h.note, 0);
      h.on = false;
    }
}

void NoteKeys::forget() {
  for (auto& row : held_)
    for (auto& h : row) h.on = false;
}

int NoteKeys::heldCount() const {
  int n = 0;
  for (const auto& row : held_)
    for (const auto& h : row) n += h.on;
  return n;
}

}  // namespace opz
