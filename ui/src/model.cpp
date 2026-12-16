// SPDX-License-Identifier: MIT
#include "ui/model.h"
#include <cstring>

namespace ui {

using namespace opz;

TrackKind trackKind(int t) {
  static const TrackKind k[16] = {TrackKind::Drum, TrackKind::Drum, TrackKind::Drum, TrackKind::Sample,
                                  TrackKind::Synth, TrackKind::Synth, TrackKind::Arp, TrackKind::Chord,
                                  TrackKind::Fx, TrackKind::Fx, TrackKind::Tape, TrackKind::Master,
                                  TrackKind::Perform, TrackKind::Module, TrackKind::Lights, TrackKind::Motion};
  return (t >= 0 && t < 16) ? k[t] : TrackKind::Synth;
}
const char* trackLabel(int t) {
  static const char* n[16] = {"KICK", "SNARE", "PERC", "SAMPLE", "BASS", "LEAD", "ARP", "CHORD",
                              "FX1", "FX2", "TAPE", "MASTER", "PERFORM", "MODULE", "LIGHTS", "MOTION"};
  return (t >= 0 && t < 16) ? n[t] : "---";
}

namespace {
// Base mapping from the Galax-z Palette (page -> 4 sound indices). Pages follow SHIFT order.
const uint8_t kPageIdx[4][4] = {{0, 1, 8, 9}, {2, 3, 4, 5}, {13, 14, 15, 16}, {6, 7, 10, 11}};
const char* const kPageNames[4] = {"SOUND", "ENVELOPE", "LFO", "SEND"};
const char* const kBaseNames[4][4] = {{"P1", "P2", "FILTER", "RESO"},
                                      {"ATTACK", "DECAY", "SUSTAIN", "RELEASE"},
                                      {"DEPTH", "RATE", "DEST", "SHAPE"},
                                      {"FX1", "FX2", "PAN", "LEVEL"}};

int mappedPage(int track, int page) {
  if (page < 0 || page > 3) return -1;
  if (track == 10 && page == 1) return 3;  // Tape follows Galax-z's Sound, Send order.
  if (track == 10 || track == 11 || track == 8 || track == 9) return page == 0 ? 0 : -1;
  if (track == 12 || track == 14 || track == 15) return -1;
  return page;
}
}  // namespace

const char* pageNameFor(int track, int page) {
  page = mappedPage(track, page);
  if (page < 0) return "PAGE --";
  if (page == 2 && track == 6) return "ARP";  // upstream-derived relabel
  return kPageNames[page];
}

void mapParams(int track, int page, const uint8_t* sound, bool known, ParamView out[4]) {
  page = mappedPage(track, page);
  for (int i = 0; i < 4; i++) {
    ParamView& p = out[i];
    p = ParamView();
    if (page < 0) continue;
    p.index = kPageIdx[page][i];
    p.name = kBaseNames[page][i];
    p.bipolar = p.index == kPan;
    p.valid = known && sound;
    p.value = p.valid ? sound[p.index] : 0;
  }
  // Per-track relabels: all taken from Galax-z Palette.swift (upstream), not verified on a unit.
  auto rename = [&](int i, const char* n) { out[i].name = n; out[i].derived = true; };
  if (page == 0) {
    if (track >= 0 && track <= 3) { rename(0, "PITCH"); rename(1, "REVERSE"); }
    else if (track == 10) { rename(0, "SPEED"); rename(1, "FINE"); }
    else if (track == 11) { rename(0, "CHORUS"); rename(1, "DRIVE"); }
  } else if (page == 2 && track == 6) {
    rename(0, "SPEED"); rename(1, "PATTERN"); rename(2, "STYLE"); rename(3, "RANGE");
    // shortcut: six equal bands of the raw byte (OP-Z guide order), unverified on a unit.
    static const char* const kArp[6] = {"MANUAL", "UP", "DOWN", "UP/DOWN", "DOWN/UP", "RANDOM"};
    if (out[1].valid) out[1].text = kArp[out[1].value * 6 / 256];
  }
}

namespace {
int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
}

void buildModel(UiModel& m, const OpzState& s, double now) {
  // The model hash includes padding, so clear the entire object representation.
  memset(static_cast<void*>(&m), 0, sizeof m);
  m.syncPercent = -1;
  m.touched = -1;
  m.project = -1;
  m.pattern = -1;
  m.track = -1;
  m.pageName = "PAGE --";
  m.phase = s.phase;
  const PanelState& pn = s.panel;
  const bool linked = s.phase == ConnectionPhase::Connected && s.sessionLive;
  m.live = linked;

  // project / pattern: playing pattern first, else the address the bank came with.
  const bool haveAddr = s.hasPlayAddress || s.bankValid;
  PatternAddress addr = s.hasPlayAddress ? s.playAddress : s.bankAddress;
  int pat = 0;
  if (haveAddr) {
    m.project = (int8_t)(addr.project() + 1);
    m.pattern = (int8_t)(addr.pattern() + 1);
    pat = addr.pattern();
  }
  m.hasPattern = s.bankValid && s.bank.attached() && (!s.hasPlayAddress || s.playAddress.project() == s.bankAddress.project());

  // connection details
  if (s.partsIncoming >= 0 && s.partsExpected > 0) m.syncPercent = (int8_t)clampi(s.partsIncoming * 100 / s.partsExpected, 0, 100);
  m.syncAnswered = s.sessionLive;
  m.receivingBank = s.partsIncoming > 0;
  if (s.phase == ConnectionPhase::Synchronizing && !m.receivingBank && s.stats.connectedAt >= 0 &&
      now - s.stats.connectedAt > 20.0) m.syncStalled = true;
  m.justConnected = linked && s.stats.syncedAt >= 0 && now - s.stats.syncedAt < 1.2 && now >= s.stats.syncedAt;

  m.levelsStale = s.levelsStale;
  m.playing = s.playhead.playing();
  m.recording = pn.recording;
  if (s.global.valid) {
    m.tempoKnown = true;
    m.tempo = (uint16_t)clampi(s.global.tempo(), 0, 999);
    m.swingKnown = true;
    m.swing = (uint8_t)clampi(s.global.swing(), 0, 255);
  }
  m.patternStep = s.playhead.patternStep();

  m.track = pn.track;
  // The OP-Z reports the page ($06) only when a key or the page changes, and its opening burst does not include
  // it. It resets to the first page on every track change, so assume SOUND until told (a dial turn corrects it).
  m.page = !pn.pageKnown ? 0 : pn.page < 4 ? static_cast<int8_t>(pn.page) : -1;
  m.mixerKey = pn.mixerKey;
  m.projectKey = pn.projectKey;
  m.tempoKey = pn.tempoKey;
  m.trackKey = pn.trackKey;
  m.screenKey = pn.screenKey;
  m.shift = pn.shift;

  // tracks
  for (int t = 0; t < 16; t++) {
    TrackView& tv = m.tracks[t];
    tv.kind = trackKind(t);
    tv.noteAge = 255;
    tv.stepCount = 16;
    tv.stepLength = 1;
    const NoteActivity& na = s.notes[t];
    const double age = now - na.lastOn;
    if (age >= 0 && age < 3.0) {
      tv.noteAge = (uint8_t)clampi((int)(age * 20.0), 0, 59);
      tv.noteVelocity = na.velocity;
      tv.noteValue = na.note;
      if (tv.noteAge <= 40) m.activity = true;
    }
    tv.heldNotes = na.held;
    if (s.soundValid[t]) {
      tv.soundKnown = true;
      memcpy(tv.sound, s.sound[t], kSoundParams);
    } else if (m.hasPattern) {
      s.bank.sound(pat, t, tv.sound);
      tv.soundKnown = true;
    }
    // Mixer level: the track's LEVEL parameter (page 4, the SEND page), from the bank or live $0E/CC updates.
    // The OP-Z's own $12 "mixer gain" stays at full on a real unit, so it is not used.
    bool hasLevelPage = false;  // the SEND page, wherever the track puts it (TAPE has it second)
    for (int pg = 0; pg < 4; ++pg) hasLevelPage |= mappedPage(t, pg) == 3;
    if (tv.soundKnown && hasLevelPage) { tv.levelKnown = true; tv.level = tv.sound[kLevel]; }
    if (m.hasPattern) {
      const TrackRecord r = s.bank.track(pat, t);
      tv.stepCount = (uint8_t)clampi(r.stepCount ? r.stepCount : 16, 1, 16);
      tv.stepLength = r.stepLength;
      tv.quantize = r.quantize;
      tv.noteLength = r.noteLength;
      tv.muted = s.bank.muted(pat, t);
      tv.audioMuted = s.bank.audioMuted(pat, t);
      for (int st = 0; st < 16; st++) {
        const StepBrief b = s.bank.brief(pat, t, st);
        StepView& sv = tv.steps[st];
        sv.notes = b.notes;
        sv.velocity = b.velocity;
        sv.low = b.notes ? b.low : 0;
        sv.high = b.notes ? b.high : 0;
        sv.component = b.component;
        sv.lock = b.lock;
      }
    }
    tv.playStep = s.playhead.trackStep(t);
  }
  if (m.hasPattern) {
    for (int p = 0; p < 16; p++) {
      m.patternInUse[p] = s.bank.patternInUse(p);
      m.patternHasNotes[p] = s.bank.patternHasNotes(p);
    }
  }

  // selected track page + params
  if (m.track >= 0 && m.track < 16 && m.page >= 0) {
    m.pageName = pageNameFor(m.track, m.page);
    mapParams(m.track, m.page, m.tracks[m.track].sound, m.tracks[m.track].soundKnown, m.params);
  } else if (m.page >= 0) {
    m.pageName = kPageNames[static_cast<unsigned>(m.page)];
    mapParams(-1, m.page, nullptr, false, m.params);
  }

  // TRACK held: the OP-Z's track settings on the four dials (note length, note style, quantize, portamento).
  if (m.trackKey && m.track >= 0 && m.track < 16) {
    const TrackView& tv = m.tracks[m.track];
    m.pageName = "TRACK";
    const char* const names[4] = {"NOTE LENGTH", "NOTE STYLE", "QUANTIZE", "PORTAMENTO"};
    const uint8_t idx[4] = {kNotSound, kNoteStyle, kNotSound, kPortamento};
    const uint8_t raw[4] = {tv.noteLength, tv.sound[kNoteStyle], tv.quantize, tv.sound[kPortamento]};
    for (int i = 0; i < 4; i++) {
      ParamView& p = m.params[i];
      p = ParamView();
      p.name = names[i];
      p.index = idx[i];
      p.valid = idx[i] == kNotSound ? m.hasPattern : tv.soundKnown;
      p.value = p.valid ? raw[i] : 0;
    }
    if (m.track == 10 || m.track == 13) { m.params[3].name = "DRY LEVEL"; m.params[3].derived = true; }  // guide 5.1: tape, module
  }

  if (m.track >= 0 && s.lastParamTrack == m.track && now - s.lastParamChange[m.track] < 1.2 && now >= s.lastParamChange[m.track])
    for (int i = 0; i < 4; i++) if (m.params[i].valid && m.params[i].index == s.lastParamChanged) m.touched = (int8_t)i;

  // held step (needs the bank; reading the lock block is protocol layout knowledge kept here)
  if (pn.heldStep >= 0 && pn.heldStep < 16 && m.track >= 0 && m.track < 16 && m.hasPattern) {
    HeldStepView& h = m.held;
    h.active = true;
    h.step = (uint8_t)pn.heldStep;
    NoteSlot slots[8];
    const size_t n = s.bank.notes(pat, m.track, pn.heldStep, slots, 8);
    for (size_t i = 0; i < n && i < 8; i++) {
      if (slots[i].note == 0xFF) continue;
      h.note[h.noteCount] = slots[i].note;
      h.velocity[h.noteCount] = slots[i].velocity;
      h.noteCount++;
    }
    h.componentMask = s.bank.stepComponentMask(pat, m.track, pn.heldStep) & 0x3FFF;
    const uint8_t* b = s.bank.pattern(pat);
    if (b) {
      const size_t rec = 7232 + ((size_t)m.track * 16 + pn.heldStep) * 54;
      for (int i = 0; i < 14; i++) h.componentValue[i] = b[rec + 2 + i];
      for (size_t i = 0; i < kSoundParams; i++)
        if (b[rec + 36 + i]) { h.lockMask |= 1u << i; h.lockValue[i] = b[rec + 18 + i]; }
    }
  }
}

uint32_t hashModel(const UiModel& m) {
  const uint8_t* p = (const uint8_t*)&m;
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < sizeof m; i++) { h ^= p[i]; h *= 16777619u; }
  return h;
}

}  // namespace ui
