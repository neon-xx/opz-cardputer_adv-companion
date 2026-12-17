// SPDX-License-Identifier: MIT
// The portable companion engine: one object owning the MIDI stream parser, the StateSync replica
// session and the OP-Z state model. No I/O, no threads, no clocks: the platform feeds bytes and the
// monotonic time (seconds) and provides a sink for outgoing SysEx. Not thread-safe: call it from one
// task only.
#pragma once
#include <cstddef>
#include <cstdint>
#include "opz/bank.h"
#include "opz/midi_stream.h"
#include "opz/panel.h"

namespace opz {

// Outgoing path. The engine only ever sends the read-only StateSync session messages audited in
// docs/protocol.md (hello $00, bank ack $0B, bank request $08, MIDI-settings query $0F).
class SysExSink {
 public:
  virtual ~SysExSink() = default;
  virtual bool sendSysEx(const uint8_t* frame, size_t len) = 0;
};

// Reported by the transport.
enum class LinkState : uint8_t { Idle, Searching, Connecting, Linked, Lost };

// What the user sees.
enum class ConnectionPhase : uint8_t { Searching, Connecting, Synchronizing, Connected, Reconnecting, Disconnected };
const char* phaseName(ConnectionPhase p);

// Offset zero starts a new transfer. Only a successful final part may publish
// the exact, checksum-verified bank. Pending edits replay before readers run.
struct StreamingBank : PatternStore {
  virtual bool append(size_t offset, const uint8_t* bytes, size_t length, bool final) = 0;
};

// Buffers the platform provides once at boot (PSRAM on ESP32). Sizes are checked by the constructor.
struct SyncStorage {
  uint8_t* bank = nullptr;         // kBankSize: the live bank
  uint8_t* bankScratch = nullptr;  // kBankSize: inflate target, swapped in when a transfer verifies
  uint8_t* compressed = nullptr;   // staging for compressed bank parts
  size_t compressedCapacity = 0;   // >= kCompressedBankMax
  uint8_t* sysex = nullptr;        // MIDI stream SysEx assembly buffer
  size_t sysexCapacity = 0;        // >= kSysexMax
  StreamingBank* stream = nullptr;  // replaces bank, bankScratch and compressed
};
constexpr size_t kCompressedBankMax = 384 * 1024;
constexpr size_t kSysexMax = 1024;

struct NoteActivity {
  double lastOn = -1e9;  // time of last note-on heard on this track's channel
  uint8_t note = 0, velocity = 0;
  uint8_t held = 0;      // notes currently held (bounded counter)
};

struct SyncStats {
  uint32_t framesIn = 0, framesOut = 0, unknownFrames = 0, malformedFrames = 0;
  uint32_t banksReceived = 0, bankRequests = 0, refetches = 0, editsApplied = 0;
  uint32_t partsReceived = 0;
  // Added by the engine (appended: source compatible).
  uint32_t refusedOut = 0;       // outgoing frames refused by the allow-list audit (must stay 0)
  uint32_t ignoredFrames = 0;    // known but unused ids: $70-$72 (patched OS only)
  uint32_t screenDialCcs = 0;    // CC 105-108 on channel 16 (SCREEN + dial), counted, not used
  uint32_t paramCcs = 0;         // parameter CCs that updated sound[] (assumed mapping, see docs/protocol.md)
  uint32_t midiQueries = 0;      // $0F sent
  double lastBankSeconds = 0;     // duration of last complete transfer
  double connectedAt = -1, syncedAt = -1;
};

// Everything the UI may read. Read-only outside the engine.
struct OpzState {
  ConnectionPhase phase = ConnectionPhase::Searching;
  bool sessionLive = false;        // OP-Z answered a hello within the last 3 s
  // Mixer levels ($12) come once after the OP-Z boots, then only on change. panel.levels may hold the last ones
  // seen (earlier session, or seedLevels) until the OP-Z sends fresh ones: levelsStale says so.
  bool levelsStale = false;
  bool bankValid = false;          // a verified bank is present
  PatternAddress bankAddress;      // address the bank was sent with
  bool hasPlayAddress = false;
  PatternAddress playAddress;      // $07 byte 17: active pattern
  int partsIncoming = -1;          // >=0 while a bank transfer is in progress
  int partsExpected = -1;          // estimate, -1 unknown
  Bank bank;                       // view over SyncStorage::bank (valid only if bankValid)
  PanelState panel;
  Playhead playhead;
  GlobalBlock global;
  MidiSettings midi;
  bool soundValid[kTracks] = {};
  uint8_t sound[kTracks][kSoundParams] = {};  // latest $0E per track (else from bank)
  NoteActivity notes[kTracks];
  double lastParamChange[kTracks] = {};       // time of last $0E for that track
  int8_t lastParamTrack = -1;
  uint8_t lastParamChanged = 0xFF;            // index of the sound byte that changed last, 0xFF unknown
  uint32_t revision = 0;          // bumps on any change the UI could show
  uint32_t bankRevision = 0;
  SyncStats stats;
};

class Companion : private MidiHandler {
 public:
  Companion(const SyncStorage& storage, SysExSink& sink);
  bool storageOk() const { return storageOk_; }

  void setLinkState(LinkState s, double now);
  void onMidiBytes(const uint8_t* data, size_t len, double now);  // plain MIDI byte stream
  void tick(double now);  // call >= 10 Hz: hellos, retries, playhead, timeouts
  // Last mixer levels known from an earlier run (e.g. saved by the platform); shown as stale until fresh ones come.
  void seedLevels(const uint8_t levels[kTracks]);

  // The track the Cardputer selected itself (its 1-8 keys, or a track select it passed on from MIDI in), shown at
  // once instead of when the OP-Z next reports its selection.
  void selectTrack(int track);
  // A parameter CC sent to the OP-Z from here (MIDI in), on a MIDI channel 0-15: shows that parameter's page when
  // it is on the selected track, as for the OP-Z's own dials. Relative CCs 32-49 count as 1-18.
  void showControl(uint8_t channel, uint8_t cc);

  const OpzState& state() const { return st_; }
  const MidiStreamStats& midiStats() const { return parser_.stats(); }
  MidiStreamParser& midiParser() { return parser_; }  // for transport decoders (e.g. BleMidiDecoder)

 private:
  void onSysEx(const uint8_t* data, size_t len) override;
  void onChannelMessage(uint8_t status, uint8_t d1, uint8_t d2) override;
  void onRealtime(uint8_t byte) override;
  struct Impl;  // session details live in companion.cpp
  OpzState st_;
  MidiStreamParser parser_;
  SysExSink& sink_;
  SyncStorage storage_;
  bool storageOk_ = false;
  LinkState link_ = LinkState::Idle;
  double now_ = 0;
  alignas(8) uint8_t impl_[12 * 1024];  // placement storage for Impl (static_assert in .cpp)
};

}  // namespace opz
