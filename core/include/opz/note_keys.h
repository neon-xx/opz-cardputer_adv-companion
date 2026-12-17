// SPDX-License-Identifier: MIT
// Computer-keyboard piano for a 4x14 Cardputer keyboard: key presses become MIDI note on/off for the OP-Z.
// Portable and host-tested; the firmware supplies key events and a send function.
//
// Layout (by key, as on the Cardputer):
//   white keys  A S D F G H J K L ; '   = C D E F G A B C D E F
//   black keys   W E   T Y U   O P      = C# D#  F# G# A#  C# D#
//   Z / X  octave down / up       C / V  velocity down / up
//   1-8    select that track on the OP-Z (CC 102, channel 1); notes always go to the OP-Z's selected track
//   ENTER  all notes off           SPACE  play / stop (MIDI start / stop)
//   \      MIDI IN (Unit MIDI / USB): convert CCs 32-49 from binary offset to two's complement (default), or pass them
//   ]      MIDI IN channel 1: the Cardputer routes it to its shown track (default), or the OP-Z's active track does
#pragma once
#include <cstddef>
#include <cstdint>

namespace opz {

constexpr int kKeyRows = 4, kKeyCols = 14;

enum class KeyAction : uint8_t { None, Note, OctaveDown, OctaveUp, VelocityDown, VelocityUp, SelectTrack, Panic, PlayStop, ToggleConvert, ToggleRoute };
struct KeyBinding {
  KeyAction action = KeyAction::None;
  int8_t value = 0;  // semitone for Note, 0-based track for SelectTrack
};
KeyBinding cardputerBinding(int row, int col);

// Where notes go: the OP-Z's selected track and each track's MIDI channel (0-15).
struct NoteTarget {
  int selectedTrack = -1;      // 0-based, -1 unknown
  bool channelsKnown = false;  // false: track N uses channel N, the OP-Z default
  bool playing = false;        // as the OP-Z reports it
  uint8_t channel[16] = {};
};

class NoteKeys {
 public:
  using Send = bool (*)(void* ctx, const uint8_t* msg, size_t len);
  static constexpr int kDefaultOctave = 4;      // A plays C4 (MIDI 60)
  static constexpr int kMinOctave = 0, kMaxOctave = 8;
  static constexpr int kVelocities[] = {20, 40, 60, 80, 100, 127};
  static constexpr int kDefaultVelocityIndex = 4;
  static constexpr int kFallbackTrack = 5;      // LEAD, when the OP-Z has a non-instrument track selected
  // OP-Z MIDI guide: "active track | 102 | 0 | 0-15". On a real OP-Z the value is the track number counted
  // from 1 (value 1 selects track 1), as confirmed with a Launchkey set up to select tracks.
  static constexpr uint8_t kSelectTrackCC = 102;
  static constexpr uint8_t kSelectTrackChannel = 0;  // MIDI channel 1

  struct View {
    int8_t octave = kDefaultOctave;
    uint8_t velocity = 100;
    int8_t track = kFallbackTrack;  // track the next note goes to
    uint32_t changes = 0;       // bumps when octave, velocity or the selected track change (UI toast)
    bool convertRelative = true;  // MIDI IN: CCs 32-49 binary offset -> two's complement
    bool convertChanged = false;  // the last change was the \ toggle (toast shows the MIDI IN mode)
    bool routeCardputer = true;   // MIDI IN channel 1 goes to the Cardputer's shown track (false: OP-Z active track)
    bool routeChanged = false;    // the last change was the ] toggle
  };

  NoteKeys(Send send, void* ctx) : send_(send), ctx_(ctx) {}

  // One key event. `linked`: notes are only sent while the OP-Z link is up.
  void key(int row, int col, bool down, const NoteTarget& target, bool linked);
  // Note-off for every held note (sent if linked), e.g. on panic.
  void allOff(bool linked);
  // The link dropped: the OP-Z already lost these notes, forget them without sending.
  void forget();
  // Refresh the destination shown in the UI (selected track can change without a key press).
  void retarget(const NoteTarget& target);

  const View& view() const { return view_; }
  int heldCount() const;

 private:
  struct Held { bool on = false; uint8_t channel = 0, note = 0; };
  int trackFor(const NoteTarget& t) const;
  static uint8_t channelFor(const NoteTarget& t, int track);
  bool sendMsg(uint8_t a, uint8_t b, uint8_t c);
  bool sendMsg1(uint8_t a);

  Send send_;
  void* ctx_;
  View view_;
  int velocityIndex_ = kDefaultVelocityIndex;
  int lastInstrument_ = kFallbackTrack;
  // A track asked for with 1-8, used for notes until the OP-Z reports a selection (it, or any other change).
  int requested_ = -1, requestedFrom_ = -1;
  Held held_[kKeyRows][kKeyCols];
};

}  // namespace opz
