// SPDX-License-Identifier: MIT
// StateSync replica: C++ port of Galax-z OPZLink/OPFree/StateSync.swift (StateSyncClient;
// Copyright (c) 2026 Luis Tosado, MIT; derived from OP-FREE core/src/session.ts, Copyright (c) 2026 Lourens Smit and
// the op-z-engines contributors, MIT) plus the glue that builds OpzState. Read-only: see opz/outgoing.h.
#include "opz/companion.h"
#include <algorithm>
#include <cstring>
#include <new>
#include "opz/inflate.h"
#include "opz/outgoing.h"
#include "opz/sysex.h"

namespace opz {

namespace {
constexpr double kHelloEvery = 1.0, kPartWait = 1.0, kBurstWait = 1.5, kAckLost = 3.0;
constexpr double kEditQuiet = 0.15, kEditMax = 0.6, kAskAgain = 2.0;
constexpr double kRequestRetry = 3.0;    // deviation: after requestsPerBank is used up, try again after this long
constexpr double kMidiQueryEvery = 20.0;
constexpr int kRequestsPerBank = 3;
constexpr size_t kChunk = 178;
constexpr size_t kPendingBytes = 8 * 1024;
constexpr uint8_t kPendEdit = 1, kPendSound = 2;

// Parameter index -> CC (Galax-z Control.swift soundCC). Used inverted for incoming parameter CCs.
constexpr uint8_t kSoundCC[kSoundParams] = {1, 2, 5, 6, 7, 8, 13, 14, 3, 4, 15, 16, 17, 9, 10, 11, 12, 18};
int paramForCC(uint8_t cc) {
  for (size_t i = 0; i < kSoundParams; i++)
    if (kSoundCC[i] == cc) return static_cast<int>(i);
  return -1;
}
inline uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
}  // namespace

const char* phaseName(ConnectionPhase p) {
  switch (p) {
    case ConnectionPhase::Searching: return "searching";
    case ConnectionPhase::Connecting: return "connecting";
    case ConnectionPhase::Synchronizing: return "synchronizing";
    case ConnectionPhase::Connected: return "connected";
    case ConnectionPhase::Reconnecting: return "reconnecting";
    case ConnectionPhase::Disconnected: return "disconnected";
  }
  return "?";
}

struct Companion::Impl {
  Companion& c;
  OpzState& st;
  // session
  double lastHello = -1e18, lastAck = -1e18, firstAck = 0, lastPart = -1e18, lastRequestAt = -1e18;
  int requests = 0;
  bool edited = false;
  double editedFirst = 0, editedLast = 0;
  bool haveLastEdit = false;
  uint16_t lastEdit = 0;
  bool collecting = false, asked = false, wasConnected = false;
  double askedAt = 0;
  bool midiQueried = false;
  double nextMidiQuery = 0;
  // transfer in progress
  bool receiving() const { return st.partsIncoming >= 0; }
  uint16_t rxAddress = 0, rxTransfer = 0, rxCount = 0;
  size_t rxBytes = 0;
  double rxStart = 0;
  int lastPartsTotal = -1;
  // edits and sounds made while a bank was on its way
  size_t pendLen = 0;
  uint8_t pend[kPendingBytes];
  uint8_t payload[kSysexMax];

  explicit Impl(Companion& comp) : c(comp), st(comp.st_) {}

  void touch() { st.revision++; }

  bool send(uint8_t id, const uint8_t* p, size_t n) {
    return sendAudited(c.sink_, id, p, n, &st.stats.framesOut, &st.stats.refusedOut);
  }

  uint8_t savedLevels[kTracks] = {};
  bool haveSavedLevels = false;

  // ---- session lifecycle -------------------------------------------------------------------------------------
  void resetSession() {
    st.partsIncoming = -1;
    st.partsExpected = -1;
    edited = false;
    haveLastEdit = false;
    pendLen = 0;
    collecting = false;
    asked = false;
    lastAck = lastHello = lastPart = lastRequestAt = -1e18;
    requests = 0;
    midiQueried = false;
    st.sessionLive = false;
    st.bankValid = false;
    st.hasPlayAddress = false;
    st.panel = PanelState();
    if (haveSavedLevels) {  // the OP-Z will not send them again until one changes
      std::memcpy(st.panel.levels, savedLevels, sizeof savedLevels);
      st.panel.hasLevels = true;
      st.levelsStale = true;
    }
    st.playhead = Playhead();
    st.global = GlobalBlock();
    st.midi = MidiSettings();
    for (size_t t = 0; t < kTracks; t++) {
      st.soundValid[t] = false;
      st.notes[t] = NoteActivity();
      st.lastParamChange[t] = 0;
    }
    st.lastParamTrack = -1;
    st.lastParamChanged = 0xFF;
    st.stats.syncedAt = -1;
    touch();
  }

  void updatePhase() {
    ConnectionPhase p = st.phase;
    switch (c.link_) {
      case LinkState::Idle: p = ConnectionPhase::Disconnected; wasConnected = false; break;
      case LinkState::Searching:
      case LinkState::Lost: p = wasConnected ? ConnectionPhase::Reconnecting : ConnectionPhase::Searching; break;
      case LinkState::Connecting: p = wasConnected ? ConnectionPhase::Reconnecting : ConnectionPhase::Connecting; break;
      case LinkState::Linked:
        if (st.bankValid && st.sessionLive) { p = ConnectionPhase::Connected; wasConnected = true; }
        else p = ConnectionPhase::Synchronizing;
        break;
    }
    if (p != st.phase) { st.phase = p; touch(); }
  }

  // ---- bank requests -----------------------------------------------------------------------------------------
  void requestBank(double now) {
    st.partsIncoming = -1;
    lastPart = now;
    if (requests >= kRequestsPerBank) return;
    requests++;
    lastRequestAt = now;
    if (!collecting) { collecting = true; pendLen = 0; }
    if (send(kOutBankRequest, kBankRequestPayload, sizeof kBankRequestPayload)) st.stats.bankRequests++;
    touch();
  }

  void refetch(double now) {
    if (!edited) { edited = true; editedFirst = now; }
    editedLast = now;
  }

  void keep(uint8_t kind, const uint8_t* data, size_t n, double now) {
    if (!collecting) return;
    if (pendLen + 3 + n > kPendingBytes) { pendLen = 0; refetch(now); return; }
    pend[pendLen++] = kind;
    pend[pendLen++] = static_cast<uint8_t>(n & 0xFF);
    pend[pendLen++] = static_cast<uint8_t>(n >> 8);
    std::memcpy(pend + pendLen, data, n);
    pendLen += n;
  }

  // ---- incoming ----------------------------------------------------------------------------------------------
  void onSysEx(const uint8_t* data, size_t len, double now) {
    st.stats.framesIn++;
    uint8_t id = 0;
    size_t n = 0;
    if (len > kSysexMax || !sysex::decode(data, len, payload, sizeof payload, &id, &n)) {
      st.stats.malformedFrames++;
      return;
    }
    const uint8_t* p = payload;
    switch (id) {
      case 0x01:
        if (n != 4) { st.stats.malformedFrames++; break; }
        lastAck = now;
        if (!st.sessionLive) {
          firstAck = now;
          st.sessionLive = true;
          touch();
        }
        break;
      case 0x09:
      case 0x0A:
        bankPart(id == 0x0A, p, n, now);
        break;
      case 0x02:
        edits(p, n, now);
        break;
      case 0x10: {
        uint8_t tmp[kMidiSettingsSize];
        MidiSettings m;
        if (zlibInflateExact(p, n, tmp, sizeof tmp) == InflateStatus::Ok && m.parse(tmp, sizeof tmp)) {
          if (!st.midi.valid || std::memcmp(&m, &st.midi, sizeof m) != 0) { st.midi = m; touch(); }
        }
        break;
      }
      case 0x0C: {
        GlobalBlock g;
        if (zlibInflateExact(p, n, g.bytes, sizeof g.bytes) == InflateStatus::Ok) {
          g.valid = true;
          if (!st.global.valid || std::memcmp(&g, &st.global, sizeof g) != 0) { st.global = g; touch(); }
        }
        break;
      }
      case 0x07:
        if (n == 20) playState(p[17], now);
        break;
      case 0x0E:
        if (n == 19 && p[0] <= 15) sound(p[0], p + 1, now);
        break;
      case 0x70: case 0x71: case 0x72:
        st.stats.ignoredFrames++;
        break;
      default:
        if (st.panel.receive(id, p, n)) panelMessage(id, now);
        else st.stats.unknownFrames++;
        break;
    }
  }

  void panelMessage(uint8_t id, double now) {
    if (id == 0x12) {
      std::memcpy(savedLevels, st.panel.levels, sizeof savedLevels);
      haveSavedLevels = true;
      st.levelsStale = false;
    }
    if (id == 0x03) {
      pollPlay(st.panel.playing, now);
    } else if (id == 0x05) {
      st.playhead.heardPosition(st.panel.positions, st.panel.step, now);
      advancePlayhead(now);
    }
    touch();
  }

  void pollPlay(bool on, double now) {
    if (on == st.playhead.playing()) return;
    st.playhead.play(on, now);
    if (!on) for (size_t t = 0; t < kTracks; t++) st.notes[t].held = 0;
    advancePlayhead(now);
    touch();
  }

  void playState(uint8_t raw, double now) {
    const PatternAddress a{raw};
    if (activeAddress().raw != raw) {
      for (bool& valid : st.soundValid) valid = false;
      st.lastParamTrack = -1;
    }
    st.playAddress = a;
    st.hasPlayAddress = true;
    touch();
    if (st.bankValid && st.bankAddress.project() != a.project()) {
      if (!receiving()) requestBank(now);
      else refetch(now);  // the one on its way may be the old project's
    }
  }

  PatternAddress activeAddress() const { return st.hasPlayAddress ? st.playAddress : st.bankAddress; }

  void sound(uint8_t track, const uint8_t* v, double now) {
    const PatternAddress a = activeAddress();
    const bool haveBank = st.bankValid && a.project() == st.bankAddress.project();
    uint8_t fromBank[kSoundParams];
    const uint8_t* previous = nullptr;
    if (st.soundValid[track]) previous = st.sound[track];
    else if (haveBank) {
      st.bank.sound(a.pattern(), track, fromBank);
      previous = fromBank;
    }
    int8_t changed = -1;
    int differences = 0;
    if (previous) {
      for (size_t i = 0; i < kSoundParams; i++)
        if (previous[i] != v[i]) {
          if (changed < 0) changed = static_cast<int8_t>(i);
          differences++;
        }
    }
    std::memcpy(st.sound[track], v, kSoundParams);
    st.soundValid[track] = true;
    // Exactly one parameter moved: a dial on this track. (Against the saved project many can differ.)
    if (differences == 1) adoptDialTrack(track, static_cast<size_t>(changed));
    st.lastParamChange[track] = now;
    st.lastParamTrack = static_cast<int8_t>(track);
    st.lastParamChanged = changed < 0 ? 0xFF : static_cast<uint8_t>(changed);
    if (haveBank) {
      st.bank.setSound(a.pattern(), track, v);
      st.bankRevision++;
    }
    if (collecting) {
      uint8_t rec[2 + kSoundParams];
      rec[0] = a.raw;
      rec[1] = track;
      std::memcpy(rec + 2, v, kSoundParams);
      keep(kPendSound, rec, sizeof rec, now);
    }
    touch();
  }

  struct EditCtx {
    Impl* im;
    double now;
    Bank* bank;
    int project;
    PatternAddress active;
    bool replay;
  };

  void updateSoundOverlay(const PatternChange& ch, PatternAddress active) {
    if (ch.kind != PatternChange::Kind::Write || ch.address.raw != active.raw) return;
    const size_t first = std::max<size_t>(ch.offset, kPatternSoundOffset);
    const size_t end = std::min<size_t>(ch.offset + ch.length, kPatternSoundOffset + kTracks * kSoundParams);
    for (size_t offset = first; offset < end; ++offset) {
      const size_t i = offset - kPatternSoundOffset;
      const size_t track = i / kSoundParams;
      if (st.soundValid[track]) st.sound[track][i % kSoundParams] = ch.data[offset - ch.offset];
    }
  }

  static void editCb(void* ctx, const PatternChange& ch) {
    EditCtx& e = *static_cast<EditCtx*>(ctx);
    Impl& im = *e.im;
    if (!e.replay) {
      if (im.haveLastEdit && ch.timestamp != static_cast<uint16_t>(im.lastEdit + 1)) im.refetch(e.now);
      im.haveLastEdit = true;
      im.lastEdit = ch.timestamp;
    }
    if (!e.bank) return;
    if (ch.address.project() != e.project) {
      if (!e.replay) im.refetch(e.now);
      return;
    }
    if (!e.bank->apply(ch)) return im.refetch(e.now);
    im.updateSoundOverlay(ch, e.active);
    if (!e.replay) {
      im.st.stats.editsApplied++;
      im.st.bankRevision++;
      im.touch();
    }
  }

  void edits(const uint8_t* p, size_t n, double now) {
    if (!parsePatternChanges(p, n, nullptr, nullptr)) { refetch(now); return; }
    keep(kPendEdit, p, n, now);
    EditCtx e{this, now, st.bankValid ? &st.bank : nullptr, st.bankAddress.project(), activeAddress(), false};
    parsePatternChanges(p, n, editCb, &e);
  }

  void bankPart(bool final, const uint8_t* p, size_t n, double now) {
    if (n < 7 || n - 6 > kChunk || (!final && n - 6 != kChunk)) { requestBank(now); return; }
    st.stats.partsReceived++;
    uint16_t address = rd16(p), transfer = rd16(p + 2), index = rd16(p + 4);
    if (index == 0) {
      rxAddress = address; rxTransfer = transfer; rxCount = 0; rxBytes = 0; rxStart = now;
      if (!collecting) { collecting = true; pendLen = 0; }
    } else if (!receiving() || rxTransfer != transfer || rxCount != index) {
      requestBank(now);
      return;
    }
    if (c.storage_.stream) {
      if (rxBytes + n - 6 > kCompressedBankMax || !c.storage_.stream->append(rxBytes, p + 6, n - 6, final)) {
        requestBank(now);
        return;
      }
    } else {
      if (rxBytes + (n - 6) > c.storage_.compressedCapacity) { requestBank(now); return; }
      std::memcpy(c.storage_.compressed + rxBytes, p + 6, n - 6);
    }
    rxBytes += n - 6;
    rxCount++;
    lastPart = now;
    st.partsIncoming = rxCount;
    st.partsExpected = lastPartsTotal;
    touch();
    if (!final) {
      uint8_t ack[8];
      std::memcpy(ack, kBankAckPrefix, sizeof kBankAckPrefix);
      std::memcpy(ack + 4, p + 2, 4);  // echo transfer and index, little-endian
      send(kOutBankAck, ack, sizeof ack);
      return;
    }
    st.partsIncoming = -1;
    if (!c.storage_.stream && zlibInflateExact(c.storage_.compressed, rxBytes, c.storage_.bankScratch, kBankSize) != InflateStatus::Ok) {
      requestBank(now);
      return;
    }
    commitBank(now);
  }

  void commitBank(double now) {
    Bank scratch = c.storage_.stream ? st.bank : Bank(c.storage_.bankScratch);
    const PatternAddress addr{static_cast<uint8_t>(rxAddress)};  // ignore high byte as upstream
    const PatternAddress active = st.hasPlayAddress ? st.playAddress : addr;
    if (asked && edited && editedLast <= askedAt) edited = false;
    asked = false;
    for (size_t t = 0; t < kTracks; t++) st.soundValid[t] = false;
    // Edits and sounds made since it was asked for may not be in it: make them again, on the scratch copy.
    for (size_t i = 0; i + 3 <= pendLen;) {
      uint8_t kind = pend[i];
      size_t len = pend[i + 1] | (pend[i + 2] << 8);
      const uint8_t* d = pend + i + 3;
      if (i + 3 + len > pendLen) break;
      if (kind == kPendEdit) {
        EditCtx r{this, now, &scratch, addr.project(), active, true};
        parsePatternChanges(d, len, editCb, &r);
      } else if (kind == kPendSound && len == 2 + kSoundParams) {
        const PatternAddress a{d[0]};
        if (a.project() == addr.project() && d[1] < kTracks) {
          scratch.setSound(a.pattern(), d[1], d + 2);
          if (a.raw == active.raw) {
            std::memcpy(st.sound[d[1]], d + 2, kSoundParams);
            st.soundValid[d[1]] = true;
          }
        }
      }
      i += 3 + len;
    }
    pendLen = 0;
    collecting = false;
    if (!c.storage_.stream) std::memcpy(c.storage_.bank, c.storage_.bankScratch, kBankSize);  // only a verified bank ever lands in the live one
    st.bankAddress = addr;
    st.bankValid = true;
    st.bankRevision++;
    st.stats.banksReceived++;
    st.stats.lastBankSeconds = now - rxStart;
    if (st.stats.syncedAt < 0) st.stats.syncedAt = now;
    lastPartsTotal = rxCount;
    if (st.hasPlayAddress && st.playAddress.project() != addr.project()) refetch(now);
    requests = 0;
    if (!midiQueried) queryMidi(now);
    touch();
  }

  void queryMidi(double now) {
    midiQueried = true;
    nextMidiQuery = now + kMidiQueryEvery;
    if (send(kOutMidiQuery, nullptr, 0)) st.stats.midiQueries++;
  }

  // ---- MIDI channel/realtime ---------------------------------------------------------------------------------
  int trackForChannel(uint8_t ch) const {
    if (st.midi.valid) {
      int sel = st.panel.track;
      if (sel >= 0 && sel < static_cast<int>(kTracks) && st.midi.trackChannel[sel] == ch) return sel;
      for (size_t t = 0; t < kTracks; t++)
        if (st.midi.trackChannel[t] == ch) return static_cast<int>(t);
      return -1;
    }
    return ch;
  }

  void channelMessage(uint8_t status, uint8_t d1, uint8_t d2, double now) {
    uint8_t ch = status & 0x0F, kind = status & 0xF0;
    if (kind == 0xB0 && ch == 15 && d1 >= 105 && d1 <= 108) { st.stats.screenDialCcs++; return; }
    const int t = trackForChannel(ch);
    if (t < 0) return;
    NoteActivity& n = st.notes[t];
    if (kind == 0x90 && d2 > 0) {
      n.lastOn = now; n.note = d1; n.velocity = d2;
      if (n.held < 255) n.held++;
      touch();
    } else if (kind == 0x80 || kind == 0x90) {
      if (n.held) n.held--;
      touch();
    } else if (kind == 0xB0) {
      if (d1 == 123 && n.held) { n.held = 0; touch(); }  // all notes off
      int param = paramForCC(d1);
      if (param >= 0) paramCc(t, param, d2 & 0x7F, now);
    }
  }

  // Assumption (docs/protocol.md): the OP-Z sends a parameter's 7-bit value on the track's channel; scaled to 0-255.
  void paramCc(size_t t, size_t param, uint8_t v, double now) {
    if (!st.soundValid[t]) {  // no full row to put a single value into: seed from the bank's active pattern
      PatternAddress a = activeAddress();
      if (!st.bankValid || a.project() != st.bankAddress.project()) return;
      st.bank.sound(a.pattern(), static_cast<int>(t), st.sound[t]);
      st.soundValid[t] = true;
    }
    if ((st.sound[t][param] >> 1) == v) return;  // same 7-bit value: keep the exact 8-bit one
    st.sound[t][param] = static_cast<uint8_t>(v * 2 + (v >> 6));
    st.lastParamChange[t] = now;
    st.lastParamTrack = static_cast<int8_t>(t);
    st.lastParamChanged = static_cast<uint8_t>(param);
    st.stats.paramCcs++;
    adoptDialTrack(t, param);
    touch();
  }

  // The OP-Z reports its selected track ($03) and page ($06) only when a key is pressed, so after connecting
  // both can stay unknown. The dials only change the selected track, on its current page: the parameter a dial
  // moved (a CC, or the changed byte of a $0E sound message) tells both.
  // A parameter that changes on the selected track (a dial, or a CC from an external controller) also shows its
  // page, so the screen follows what is being edited. Changes on other tracks leave the page alone.
  void adoptDialTrack(size_t t, size_t param) {
    if (st.panel.track < 0) st.panel.track = static_cast<int8_t>(t);
    if (static_cast<size_t>(st.panel.track) != t) return;
    if (st.panel.pageKnown && t >= 8) return;  // FX, TAPE, MASTER...: pages map differently, keep the OP-Z's
    static constexpr int8_t kPageOfParam[kSoundParams] = {0, 0, 1, 1, 1, 1, 3, 3, 0, 0, 3, 3, -1, 2, 2, 2, 2, -1};
    if (kPageOfParam[param] >= 0) {
      st.panel.page = static_cast<uint8_t>(kPageOfParam[param]);
      st.panel.pageKnown = true;
    }
  }

  void selectTrack(int t) {
    if (t < 0 || t >= static_cast<int>(kTracks) || st.panel.track == t) return;
    st.panel.track = static_cast<int8_t>(t);
    touch();
  }

  void showControl(uint8_t ch, uint8_t cc) {
    if (cc >= 32 && cc <= 49) cc = static_cast<uint8_t>(cc - 31);
    const int param = paramForCC(cc);
    const int t = trackForChannel(ch & 0x0F);
    if (param < 0 || t < 0) return;
    const uint8_t before = st.panel.page;
    const bool knownBefore = st.panel.pageKnown;
    const int8_t trackBefore = st.panel.track;
    adoptDialTrack(static_cast<size_t>(t), static_cast<size_t>(param));
    if (st.panel.page != before || st.panel.pageKnown != knownBefore || st.panel.track != trackBefore) touch();
  }

  void realtime(uint8_t b, double now) {
    switch (b) {
      case 0xF8:
        st.playhead.clockTick(now);
        advancePlayhead(now);
        break;
      case 0xFA:
      case 0xFB: pollPlay(true, now); break;
      case 0xFC: pollPlay(false, now); break;
      default: break;
    }
  }

  void advancePlayhead(double now) {
    if (!st.playhead.playing()) return;
    PlayheadTrack tracks[kTracks];
    PatternAddress a = activeAddress();
    if (st.bankValid && a.project() == st.bankAddress.project())
      for (size_t t = 0; t < kTracks; t++) tracks[t] = playheadTrack(st.bank.track(a.pattern(), static_cast<int>(t)));
    int tempo = st.global.valid ? st.global.tempo() : 0;
    if (st.playhead.advance(now, tempo, tracks)) touch();
  }

  // ---- time --------------------------------------------------------------------------------------------------
  void tick(double now) {
    if (c.link_ != LinkState::Linked) { updatePhase(); return; }
    if (now - lastHello >= kHelloEvery) {
      send(kOutHello, kHelloPayload, sizeof kHelloPayload);
      lastHello = now;
    }
    if (st.sessionLive && now - lastAck >= kAckLost) {
      resetSession();
      c.parser_.reset();
      st.stats.connectedAt = now;
    }
    if (requests >= kRequestsPerBank && now - lastRequestAt > kRequestRetry) requests = 0;
    // Edits that could not be made here: a fresh bank once they pause, never cutting a transfer short.
    if (edited && !receiving() && (!asked || now - askedAt > kAskAgain) &&
        (now - editedLast >= kEditQuiet || now - editedFirst >= kEditMax)) {
      asked = true;
      askedAt = now;
      requests = 0;
      st.stats.refetches++;
      requestBank(now);
    }
    // A previous project's bank can still be valid when the new $08 or its reply was lost.
    const bool waiting = st.sessionLive && (collecting || (!st.bankValid && now - firstAck > kBurstWait));
    if ((receiving() || waiting) && now - lastPart > kPartWait) requestBank(now);
    if (midiQueried && st.phase == ConnectionPhase::Connected && now >= nextMidiQuery) queryMidi(now);
    advancePlayhead(now);
    updatePhase();
  }
};

Companion::Companion(const SyncStorage& storage, SysExSink& sink)
    : st_(),
      parser_(storage.sysex && storage.sysexCapacity >= kSysexMax ? storage.sysex : nullptr, storage.sysexCapacity, *this),
      sink_(sink),
      storage_(storage) {
  storageOk_ = (storage.stream || (storage.bank && storage.bankScratch && storage.compressed &&
                                  storage.compressedCapacity >= kCompressedBankMax)) &&
               storage.sysex && storage.sysexCapacity >= kSysexMax;
  static_assert(sizeof(Impl) <= sizeof(impl_), "grow Companion::impl_");
  new (impl_) Impl(*this);
  st_.bank = storage.stream ? Bank(*storage.stream) : Bank(storage.bank);
  st_.phase = ConnectionPhase::Disconnected;
}

#define OPZ_IMPL (*std::launder(reinterpret_cast<Impl*>(impl_)))

void Companion::seedLevels(const uint8_t levels[kTracks]) {
  Impl& im = OPZ_IMPL;
  if (im.haveSavedLevels) return;  // something newer already arrived
  std::memcpy(im.savedLevels, levels, kTracks);
  im.haveSavedLevels = true;
  if (!st_.panel.hasLevels) {
    std::memcpy(st_.panel.levels, levels, kTracks);
    st_.panel.hasLevels = true;
    st_.levelsStale = true;
  }
}

void Companion::setLinkState(LinkState s, double now) {
  now_ = now;
  Impl& im = OPZ_IMPL;
  LinkState prev = link_;
  link_ = s;
  if (storageOk_ && s != prev && (s == LinkState::Linked || prev == LinkState::Linked)) {
    im.resetSession();
    parser_.reset();
    if (s == LinkState::Linked) st_.stats.connectedAt = now;
  }
  im.updatePhase();
}

void Companion::onMidiBytes(const uint8_t* data, size_t len, double now) {
  now_ = now;
  if (!storageOk_ || link_ != LinkState::Linked) return;
  parser_.feed(data, len);
  OPZ_IMPL.updatePhase();
}

void Companion::tick(double now) {
  now_ = now;
  if (!storageOk_) return;
  OPZ_IMPL.tick(now);
}

void Companion::selectTrack(int track) { OPZ_IMPL.selectTrack(track); }
void Companion::showControl(uint8_t channel, uint8_t cc) { OPZ_IMPL.showControl(channel, cc); }
void Companion::onSysEx(const uint8_t* data, size_t len) { OPZ_IMPL.onSysEx(data, len, now_); }
void Companion::onChannelMessage(uint8_t status, uint8_t d1, uint8_t d2) { OPZ_IMPL.channelMessage(status, d1, d2, now_); }
void Companion::onRealtime(uint8_t byte) { OPZ_IMPL.realtime(byte, now_); }

}  // namespace opz
