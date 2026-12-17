// SPDX-License-Identifier: MIT
// Semantic UI model: everything the screens may know, with no protocol details. Built from the read-only
// OpzState once per frame. Plain-old-data (memset to zero before filling) so it can be hashed bytewise to
// detect visible changes. Unknown values are flagged, never replaced by a plausible number.
#pragma once
#include <cstdint>
#include "opz/companion.h"

namespace ui {

enum class TrackKind : uint8_t { Drum, Sample, Synth, Arp, Chord, Fx, Tape, Master, Perform, Module, Lights, Motion };

struct ParamView {
  const char* name = "";   // static string
  const char* text = nullptr;  // static value label shown instead of the number (e.g. arp pattern)
  uint8_t index = 0;       // index into the 18 sound values, kNotSound for a track record field
  uint8_t value = 0;       // 0-255, meaningful only if valid
  bool valid = false;
  bool bipolar = false;    // centred at 128 (pan)
  bool derived = false;    // label comes from upstream (Galax-z) conventions, not verified on a unit
};

constexpr uint8_t kNotSound = 255;

struct StepView {
  uint8_t notes = 0;       // notes in the step
  uint8_t velocity = 0;
  uint8_t low = 0, high = 0;
  bool component = false, lock = false;
  bool on() const { return notes > 0; }
};

struct TrackView {
  TrackKind kind = TrackKind::Drum;
  uint8_t stepCount = 16;       // valid only if hasPattern
  uint8_t stepLength = 1;
  uint8_t quantize = 0, noteLength = 0;  // raw track record bytes, valid only if hasPattern
  uint8_t playStep = 0;         // current step (valid if UiModel::playing)
  uint8_t noteAge = 255;        // seconds since last note-on in 1/20 s units, 255 = none recently (>3 s)
  uint8_t noteVelocity = 0;
  uint8_t noteValue = 0;
  uint8_t heldNotes = 0;
  bool muted = false, audioMuted = false;
  bool levelKnown = false;
  uint8_t level = 0;            // the track's LEVEL parameter (page 4), 255 = full (NOT an audio meter)
  bool soundKnown = false;
  uint8_t sound[opz::kSoundParams] = {};
  StepView steps[16];
};

struct HeldStepView {
  bool active = false;
  uint8_t step = 0;
  uint8_t noteCount = 0;
  uint8_t note[8] = {};
  uint8_t velocity[8] = {};
  uint16_t componentMask = 0;
  uint8_t componentValue[14] = {};
  uint32_t lockMask = 0;           // bit per sound param
  uint8_t lockValue[opz::kSoundParams] = {};
};

// Cardputer keyboard piano, filled by the platform after buildModel (zero = hidden).
struct KeysView {
  bool show = false;           // briefly, after octave / velocity / track choice changed
  int8_t octave = 0;
  uint8_t velocity = 0;
  int8_t track = -1;           // where notes go
  bool convert = true;         // MIDI IN: relative CCs 32-49 converted to two's complement
  bool convertToast = false;   // show the MIDI IN mode instead of octave / velocity
  bool routeCardputer = true;  // MIDI IN channel 1: to the Cardputer's shown track (false: OP-Z active track)
  bool routeToast = false;     // show the MIDI IN routing instead
  bool monitor = false;        // show the last relative CC from MIDI IN instead
  uint8_t monitorCc = 0, monitorIn = 0;
  int16_t monitorOut = -1;     // value sent to the OP-Z, -1: dropped
  uint8_t monitorChannel = 0;  // MIDI channel it was sent on, 0-15
  int8_t usb = -1;             // USB MIDI status to show (0 off, 1 ready, 2 connected, 3 held off), -1: none
};

struct UiModel {
  // connection
  opz::ConnectionPhase phase = opz::ConnectionPhase::Searching;
  bool live = false;               // connected with a usable bank: instrument screens allowed
  bool hasPattern = false;         // the bank matches the project that is playing
  int8_t syncPercent = -1;         // 0-100 while a bank transfer runs, -1 unknown
  bool syncStalled = false;        // long wait with no active bank transfer
  bool syncAnswered = false;
  bool receivingBank = false;
  bool justConnected = false;      // first ~1.2 s after synchronization
  bool levelsStale = false;        // mixer levels are the last ones seen, not yet confirmed this session
  // transport
  bool playing = false, recording = false;
  bool tempoKnown = false;
  uint16_t tempo = 0;
  bool swingKnown = false;
  uint8_t swing = 0;
  int8_t project = -1;             // 1-based, -1 unknown
  int8_t pattern = -1;             // 1-based
  uint8_t patternStep = 0;         // sixteenth within the pattern, for the beat pulse
  // selection
  int8_t track = -1;               // 0-based selected track, -1 unknown
  int8_t page = -1;                // 0-3, -1 unknown
  const char* pageName = "PAGE --";
  ParamView params[4];
  int8_t touched = -1;             // which of the 4 params was turned last (-1 none), shown for ~1.2 s
  // keys
  bool mixerKey = false, projectKey = false, tempoKey = false, trackKey = false, screenKey = false, shift = false;
  HeldStepView held;
  // patterns
  bool patternInUse[16] = {};
  bool patternHasNotes[16] = {};
  TrackView tracks[16];
  // activity summary for animation decisions
  bool activity = false;           // some note-age is inside its animation window
  KeysView keys;

  TrackKind kindOfSelected() const { return track >= 0 ? tracks[track].kind : TrackKind::Synth; }
};

// Static track facts.
TrackKind trackKind(int track);
const char* trackLabel(int track);   // "KICK" ...

// `now` is monotonic seconds supplied by the platform.
void buildModel(UiModel& out, const opz::OpzState& s, double now);
uint32_t hashModel(const UiModel& m);

// Parameter mapping for a track and page (0-3): fills 4 ParamViews (values from `sound` when known).
const char* pageNameFor(int track, int page);
void mapParams(int track, int page, const uint8_t* sound, bool known, ParamView out[4]);

}  // namespace ui
