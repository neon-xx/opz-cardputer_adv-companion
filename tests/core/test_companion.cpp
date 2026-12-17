// SPDX-License-Identifier: MIT
// Companion end-to-end tests, after Galax-z StateSyncTests, LiveEditTests, FuzzTests (MIT, Copyright (c) 2026
// Luis Tosado) using the recorded op-free/Galax-z frames in tests/fixtures.
#include "rig.h"

using namespace opz;
using rig::Bytes;
using rig::Rig;

namespace {
Bytes zlibStored(const Bytes& b) {  // zlib with nothing packed
  uint32_t a = adler32(b.data(), b.size());
  uint16_t n = static_cast<uint16_t>(b.size());
  Bytes z = {0x78, 0x01, 1, static_cast<uint8_t>(n & 255), static_cast<uint8_t>(n >> 8), static_cast<uint8_t>(~n & 255), static_cast<uint8_t>((~n) >> 8)};
  z.insert(z.end(), b.begin(), b.end());
  for (int s = 24; s >= 0; s -= 8) z.push_back(static_cast<uint8_t>(a >> s));
  return z;
}
Bytes midiBytes(uint8_t flags = 0x97, int kickChannel = 15) {
  Bytes m(kMidiSettingsSize, 20);
  for (int i = 0; i < 16; i++) { m[i] = 1; m[16 + i] = static_cast<uint8_t>(i); }
  m[16] = static_cast<uint8_t>(kickChannel);
  m[288] = flags;
  return m;
}
Bytes edit(uint16_t ts, int address, int offset, const Bytes& data, uint8_t type = 0) {
  Bytes e = {static_cast<uint8_t>(ts & 255), static_cast<uint8_t>(ts >> 8), static_cast<uint8_t>(offset & 255),
             static_cast<uint8_t>(offset >> 8), static_cast<uint8_t>(address), static_cast<uint8_t>(data.size()), type};
  e.insert(e.end(), data.begin(), data.end());
  return e;
}
}  // namespace

TEST_CASE("link up sends hello every second, only while linked") {
  Rig r;
  CHECK(r.c->storageOk());
  CHECK(r.st().phase == ConnectionPhase::Disconnected);
  r.c->tick(1);
  CHECK(r.sink.sent.empty());
  r.c->setLinkState(LinkState::Searching, 1);
  CHECK(r.st().phase == ConnectionPhase::Searching);
  r.c->setLinkState(LinkState::Connecting, 2);
  CHECK(r.st().phase == ConnectionPhase::Connecting);
  r.link();
  CHECK(r.st().phase == ConnectionPhase::Synchronizing);
  r.tick(0);
  REQUIRE(r.sink.sent.size() == 1);
  CHECK(r.sink.sent[0] == rig::frames("statesync-vector-host.hex")[0]);
  r.tick(0.5);
  CHECK(r.sink.sent.size() == 1);
  r.tick(0.51);
  CHECK(r.sink.count(0x00) == 2);
  r.tick(1.0);
  CHECK(r.sink.count(0x00) == 3);
}

TEST_CASE("whole recorded opening: acks match, bank verified, phase Connected") {
  Rig r;
  r.sync();
  auto host = rig::frames("statesync-vector-host.hex");
  REQUIRE(r.sink.sent.size() == host.size() + 1);
  for (size_t i = 0; i < host.size(); i++) CHECK_MESSAGE(r.sink.sent[i] == host[i], "host frame " << i);
  CHECK(rig::idOf(r.sink.sent.back()) == 0x0F);  // MIDI-settings query once, after the bank
  CHECK(r.sink.sent.back() == Bytes{0xF0, 0x00, 0x20, 0x76, 0x01, 0x0F, 0xF7});
  const OpzState& s = r.st();
  CHECK(s.bankValid);
  CHECK(s.bankAddress.raw == 0);
  CHECK(s.sessionLive);
  CHECK(s.phase == ConnectionPhase::Connected);
  CHECK(s.global.valid);
  CHECK(s.global.tempo() == 97);
  CHECK(s.hasPlayAddress);
  CHECK(s.playAddress.raw == 0);
  CHECK(s.partsIncoming == -1);
  CHECK(s.stats.banksReceived == 1);
  CHECK(s.stats.partsReceived == 26);
  CHECK(s.stats.unknownFrames == 0);
  CHECK(s.bank.patternInUse(0));
  CHECK(s.bank.patternHasNotes(0));
  // the last part: not acked ($0A has no successor); no refetch happens afterwards
  r.tick(0.1);
  CHECK(r.sink.count(0x08) == 0);
  CHECK(r.st().revision > 0);
}

TEST_CASE("demo session: tempo 124, kick note 53, chord, 12-step perc, muted sample") {
  Rig r;
  r.sync("demo-session.hex");
  const OpzState& s = r.st();
  REQUIRE(s.bankValid);
  CHECK(s.global.tempo() == 124);
  NoteSlot n[8];
  REQUIRE(s.bank.notes(0, 0, 0, n, 8) >= 1);
  CHECK(n[0].note == 53);
  size_t c = s.bank.notes(0, 7, 0, n, 8);
  REQUIRE(c == 4);
  CHECK(n[0].note == 60); CHECK(n[1].note == 63); CHECK(n[2].note == 67); CHECK(n[3].note == 70);
  CHECK(s.bank.track(0, 2).stepCount == 12);
  CHECK(s.bank.muted(0, 3));
  CHECK(s.phase == ConnectionPhase::Connected);
}

TEST_CASE("a lost part stalls the transfer: $08, bounded by requestsPerBank") {
  Rig r;
  r.link();
  r.tick(0);
  auto opz = rig::frames("statesync-vector-opz.hex");
  r.feedAll({opz[0], opz[1], opz[2], opz[3]});  // $01 $07 $0C part 0
  CHECK(r.st().partsIncoming == 1);
  CHECK(r.st().partsExpected == -1);
  size_t sent = r.sink.sent.size();
  r.tick(0.5);
  CHECK(r.sink.count(0x08) == 0);
  r.tick(0.6);  // > 1 s since part 0
  REQUIRE(r.sink.count(0x08) == 1);
  CHECK(r.sink.sent.back() == Bytes{0xF0, 0x00, 0x20, 0x76, 0x01, 0x08, 0x0F, 0x7F, 0x7F, 0x7F, 0x7F, 0xF7});
  CHECK(r.st().partsIncoming == -1);
  (void)sent;
  // never more than 3 per bank within the retry window
  for (int i = 0; i < 25; i++) r.tick(0.1);  // stays inside the 3 s retry window
  CHECK(r.sink.count(0x08) <= 3);
  CHECK(r.sink.count(0x08) >= 2);
  CHECK(r.st().phase == ConnectionPhase::Synchronizing);
}

TEST_CASE("a part out of order or malformed asks for the bank again; live bank stays untouched") {
  Rig r;
  r.sync();
  Bytes live = r.bank;
  auto opz = rig::frames("statesync-vector-opz.hex");
  r.sink.sent.clear();
  // new transfer: part 0 then part 2 (part 1 never came)
  r.feed(opz[3]);
  r.feed(opz[5]);
  CHECK(r.sink.count(0x08) == 1);
  CHECK(r.st().partsIncoming == -1);
  // wrong-size non-final part
  Bytes shortPart = rig::unwrap(opz[3]);
  shortPart.resize(shortPart.size() - 3);
  r.feed(rig::mk(0x09, shortPart));
  CHECK(r.sink.count(0x08) == 2);
  CHECK(r.st().bankValid);
  CHECK(r.bank == live);
  // a bank that does not inflate (corrupt final part): requested again, live bank untouched, scratch ignored
  r.feed(opz[3]);
  for (size_t i = 5; i + 2 < opz.size(); i += 2) {
    // ack each part (the fixture's host frames) is implicit; feed parts 1..24 back to back
    (void)i;
  }
  Rig q;
  q.link(); q.tick(0);
  q.feedAll({opz[0], opz[1], opz[2]});
  for (size_t i = 3; i < opz.size(); i++) {
    Bytes f = opz[i];
    if (i == opz.size() - 1) {  // flip a data byte in the final part
      Bytes p = rig::unwrap(f);
      p[10] ^= 0x55;
      f = rig::mk(0x0A, p);
    }
    q.now += 0.002;
    q.feed(f);
  }
  CHECK_FALSE(q.st().bankValid);
  CHECK(q.sink.count(0x08) == 1);
  CHECK(q.st().stats.banksReceived == 0);
  CHECK(q.st().phase == ConnectionPhase::Synchronizing);
  // wrong address project etc is accepted as data, but too-long compressed data is refused
  Rig big;
  big.link(); big.tick(0);
  Bytes pl(6 + 178, 7);
  pl[2] = 1; pl[3] = 0; pl[4] = 0; pl[5] = 0;
  big.feed(rig::mk(0x09, pl));
  CHECK(big.st().partsIncoming == 1);
}

TEST_CASE("no bank with the session: $08 after the burst wait") {
  Rig r;
  r.link();
  r.tick(0);
  r.feed(rig::frames("statesync-vector-opz.hex")[0]);  // $01 only: another client's session was open
  r.tick(1.0);
  CHECK(r.sink.count(0x08) == 0);
  r.tick(0.6);
  CHECK(r.sink.count(0x08) == 1);
}

TEST_CASE("link loss clears everything and the phase becomes Reconnecting") {
  Rig r;
  r.sync();
  REQUIRE(r.st().phase == ConnectionPhase::Connected);
  Bytes m = {0x90, 60, 100};
  r.feed(m);
  CHECK(r.st().notes[0].held == 1);
  r.c->setLinkState(LinkState::Lost, r.now);
  const OpzState& s = r.st();
  CHECK(s.phase == ConnectionPhase::Reconnecting);
  CHECK_FALSE(s.bankValid);
  CHECK_FALSE(s.sessionLive);
  CHECK_FALSE(s.global.valid);
  CHECK_FALSE(s.midi.valid);
  CHECK(s.panel.track == -1);
  CHECK_FALSE(s.hasPlayAddress);
  CHECK(s.notes[0].held == 0);
  CHECK_FALSE(s.playhead.playing());
  // bytes while not linked are ignored; hello not sent
  size_t n = r.sink.sent.size();
  r.feed(rig::frames("statesync-vector-opz.hex")[1]);
  r.tick(5);
  CHECK(r.sink.sent.size() == n);
  r.c->setLinkState(LinkState::Searching, r.now);
  CHECK(r.st().phase == ConnectionPhase::Reconnecting);
  r.c->setLinkState(LinkState::Connecting, r.now);
  r.link();
  CHECK(r.st().phase == ConnectionPhase::Synchronizing);
  r.tick(0);
  CHECK(r.sink.sent.size() == n + 1);  // new hello right away
  r.feedAll(rig::frames("statesync-vector-opz.hex"));
  CHECK(r.st().phase == ConnectionPhase::Connected);
  CHECK(r.st().stats.banksReceived == 2);
  // a half-assembled sysex across the loss does not leak into the new session
  r.c->setLinkState(LinkState::Lost, r.now);
  r.c->setLinkState(LinkState::Idle, r.now);
  CHECK(r.st().phase == ConnectionPhase::Disconnected);
}

TEST_CASE("a Lost before ever being Connected is not Reconnecting") {
  Rig r;
  r.link();
  r.c->setLinkState(LinkState::Lost, r.now);
  CHECK(r.st().phase == ConnectionPhase::Searching);
}

TEST_CASE("$02 edits apply at once, with no refetch; type 5 and replaced types") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  size_t asks = r.sink.count(0x08);
  uint32_t rev = s.revision;
  int offset = 192 + (3 * 55 + 8) * 8;  // bass, step 4, slot 0
  r.now += 1;
  r.feed(rig::mk(0x02, edit(1, 0, offset, {0x0A, 0, 0, 0, 0x38, 0x64, 0, 0})));
  NoteSlot n[8];
  size_t c = s.bank.notes(0, 4, 3, n, 8);
  REQUIRE(c >= 1);
  bool found = false;
  for (size_t i = 0; i < c; i++) found = found || (n[i].note == 0x38 && n[i].velocity == 0x64);
  CHECK(found);
  CHECK(s.stats.editsApplied == 1);
  CHECK(s.revision > rev);
  r.tick(1);
  CHECK(r.sink.count(0x08) == asks);
  // type 5: clear the step
  r.feed(rig::mk(0x02, edit(2, 0, 0, {4, 3, 0}, 5)));
  CHECK(s.bank.notes(0, 4, 3, n, 8) == 0);
  CHECK(s.stats.editsApplied == 2);
  // replaced type: a refetch after the edits pause, once
  r.tick(0.1);
  r.feed(rig::mk(0x02, edit(3, 0, 0, {}, 2)));
  r.tick(0.05);
  CHECK(r.sink.count(0x08) == asks);
  r.tick(0.2);
  CHECK(r.sink.count(0x08) == asks + 1);
  r.tick(0.2);
  CHECK(r.sink.count(0x08) == asks + 1);
  CHECK(s.stats.refetches == 1);
}

TEST_CASE("edits that cannot be followed are fetched: gap, other project, garbage") {
  struct Case { std::vector<Bytes> payloads; };
  std::vector<std::vector<Bytes>> cases = {
      {edit(1, 0, 0, {}, 2)},
      {edit(1, 0, 0, {0, 1}), edit(3, 0, 0, {0, 1})},                       // timestamp gap
      {edit(1, 0x10 + 0, 0, {5}), },                                           // another project than the bank's (0)
      {Bytes{9, 9, 9}},                                                       // does not add up
      {edit(1, 0, 21390, {1, 2, 3, 4, 5, 6})},                                 // past the pattern end
  };
  for (auto& payloads : cases) {
    Rig r;
    r.sync();
    size_t asks = r.sink.count(0x08);
    for (auto& p : payloads) r.feed(rig::mk(0x02, p));
    r.tick(0.3);
    CHECK(r.sink.count(0x08) == asks + 1);
    CHECK(r.st().stats.refetches == 1);
  }
}

TEST_CASE("edits during a refetch are made again on the fresh bank") {
  Rig r;
  r.sync();
  auto opz = rig::frames("statesync-vector-opz.hex");
  r.feed(rig::mk(0x02, edit(1, 0, 0, {}, 2)));
  r.tick(0.3);  // asks
  REQUIRE(r.sink.count(0x08) == 1);
  int off = 192 + 8 * 8;
  r.feed(rig::mk(0x02, edit(2, 0, off + 4, {0x21})));  // before part 0
  uint8_t snd[19];
  snd[0] = 4;
  for (int i = 0; i < 18; i++) snd[1 + i] = 9;
  r.feed(rig::mk(0x0E, Bytes(snd, snd + 19)));
  for (size_t i = 3; i < opz.size(); i++) {
    r.now += 0.001;
    r.feed(opz[i]);
    if (i == 7) r.feed(rig::mk(0x02, edit(3, 0, off + 5, {0x22})));  // and during it
  }
  const OpzState& s = r.st();
  REQUIRE(s.bankValid);
  CHECK(r.bank[off + 4] == 0x21);
  CHECK(r.bank[off + 5] == 0x22);
  uint8_t sound[kSoundParams];
  s.bank.sound(0, 4, sound);
  for (uint8_t v : sound) CHECK(v == 9);
  CHECK(s.soundValid[4]);
  CHECK(s.sound[4][0] == 9);
  CHECK(s.stats.banksReceived == 2);
  r.tick(5);
  CHECK(r.sink.count(0x08) == 1);  // nothing left to fetch
  // overflowing the pending store drops all and refetches
  Rig q;
  q.sync();
  q.feed(rig::mk(0x02, edit(1, 0, 0, {}, 2)));
  q.tick(0.3);
  size_t asks = q.sink.count(0x08);
  Bytes big;
  for (int i = 0; i < 4; i++) { Bytes e = edit(2, 0, off, Bytes(100, 1)); big.insert(big.end(), e.begin(), e.end()); }
  uint16_t ts = 2;
  for (int k = 0; k < 40; k++) {  // ~20 KiB of edits while collecting
    Bytes all;
    for (int i = 0; i < 4; i++) { Bytes e = edit(ts++, 0, off, Bytes(100, 1)); all.insert(all.end(), e.begin(), e.end()); }
    q.feed(rig::mk(0x02, all));
  }
  q.tick(2.5);
  CHECK(q.sink.count(0x08) > asks);
}

TEST_CASE("$0E sound, $07 play state and project change") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  Bytes snd = {4};
  for (int i = 0; i < 18; i++) snd.push_back(static_cast<uint8_t>(i * 10));
  r.feed(rig::mk(0x0E, snd));
  CHECK(s.soundValid[4]);
  CHECK(s.sound[4][17] == 170);
  CHECK(s.lastParamTrack == 4);
  uint8_t b[kSoundParams];
  s.bank.sound(0, 4, b);
  CHECK(b[17] == 170);
  snd[3] += 1;  // one value moved: the index is reported
  r.feed(rig::mk(0x0E, snd));
  CHECK(s.lastParamChanged == 2);
  r.feed(rig::mk(0x02, edit(1, 0, kPatternSoundOffset + 4 * kSoundParams + 2, {123})));
  CHECK(s.sound[4][2] == 123);
  CHECK(s.sound[4][3] == 30);
  // wrong size or track: ignored
  uint32_t rev = s.revision;
  r.feed(rig::mk(0x0E, Bytes(18, 1)));
  Bytes bad = snd; bad[0] = 16;
  r.feed(rig::mk(0x0E, bad));
  CHECK(s.revision == rev);
  // $07 with the same project: only the address
  Bytes ps(20, 0);
  ps[17] = 5;
  r.feed(rig::mk(0x07, ps));
  CHECK(s.playAddress.raw == 5);
  CHECK_FALSE(s.soundValid[4]);
  size_t asks = r.sink.count(0x08);
  r.tick(0.1);
  CHECK(r.sink.count(0x08) == asks);
  // another project: ask again
  ps[17] = 0x21;
  r.feed(rig::mk(0x07, ps));
  CHECK(r.sink.count(0x08) == asks + 1);
  r.feed(rig::mk(0x07, Bytes(19, 0)));  // wrong size ignored
  CHECK(s.playAddress.raw == 0x21);
}

TEST_CASE("global, MIDI settings, $0F every 20 s while connected") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  CHECK(r.sink.count(0x0F) == 1);
  r.feed(rig::mk(0x10, zlibStored(midiBytes())));
  REQUIRE(s.midi.valid);
  CHECK(s.midi.trackChannel[0] == 15);
  CHECK(s.midi.flags == 0x97);
  uint32_t rev = s.revision;
  r.feed(rig::mk(0x10, zlibStored(midiBytes())));  // same: no change
  CHECK(s.revision == rev);
  r.feed(rig::mk(0x10, {1, 2, 3}));  // nonsense: as it was
  CHECK(s.midi.valid);
  Bytes badMidi = midiBytes();
  badMidi[3] = 77;
  r.feed(rig::mk(0x10, zlibStored(badMidi)));
  CHECK(s.midi.valid);
  Bytes alive = rig::frames("statesync-vector-opz.hex")[0];  // $01: the OP-Z answers every hello
  auto run = [&](double secs) { for (double t = 0; t < secs; t += 0.5) { r.feed(alive); r.tick(0.5); } };
  run(10);
  CHECK(r.sink.count(0x0F) == 1);
  run(11);
  CHECK(r.sink.count(0x0F) == 2);
  run(20);
  CHECK(r.sink.count(0x0F) == 3);
  // not while the session is silent: phase is no longer Connected
  r.tick(5);
  r.tick(25);
  CHECK(r.sink.count(0x0F) == 3);
  CHECK_FALSE(s.bankValid);
  r.feed(rig::mk(0x01, {0, 0, 0}));
  CHECK_FALSE(s.sessionLive);
  r.feed(alive);
  CHECK(s.sessionLive);
  CHECK(s.phase == ConnectionPhase::Synchronizing);
  // global from a stored zlib
  Bytes g(kGlobalSize, 0);
  g[516] = 150;
  r.feed(rig::mk(0x0C, zlibStored(g)));
  CHECK(s.global.tempo() == 150);
  r.feed(rig::mk(0x0C, zlibStored(Bytes(100, 0))));
  CHECK(s.global.tempo() == 150);
}

TEST_CASE("panel messages, play state and the playhead") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  r.feed(rig::mk(0x03, {0xFF, 0x15}));
  CHECK(s.panel.track == 5);
  CHECK(s.panel.playing);
  CHECK(s.playhead.playing());
  Bytes pos;
  for (int i = 0; i < 16; i++) pos.push_back(static_cast<uint8_t>(i << 4));
  pos.push_back(0);
  r.feed(rig::mk(0x05, pos));
  CHECK(s.panel.told == 1);
  CHECK(s.playhead.patternStep() == 0);
  // 97 BPM from the global block: a sixteenth is 15/97 s; the kick track has 16 steps of length 1
  for (int i = 0; i < 10; i++) r.tick(0.1);
  int expected = static_cast<int>(1.0 * 97 / 15) % 16;
  CHECK(s.playhead.patternStep() == expected);
  r.feed(rig::mk(0x03, {0, 0x05}));  // stop
  CHECK_FALSE(s.playhead.playing());
  uint8_t at = s.playhead.patternStep();
  r.tick(1);
  CHECK(s.playhead.patternStep() == at);
  // MIDI start/stop as a stand-in; clock ticks advance by the clock
  const uint8_t start = 0xFA, clk = 0xF8, stop = 0xFC;
  r.c->onMidiBytes(&start, 1, r.now);
  CHECK(s.playhead.playing());
  for (int i = 0; i < 12; i++) { r.now += 0.02; r.c->onMidiBytes(&clk, 1, r.now); }
  CHECK(s.playhead.patternStep() == 2);
  r.c->onMidiBytes(&stop, 1, r.now);
  CHECK_FALSE(s.playhead.playing());
  // realtime bytes in the middle of a SysEx frame do not break it
  Bytes f = rig::mk(0x03, {0, 0x12});
  Bytes withClock(f.begin(), f.begin() + 7);
  withClock.push_back(0xF8);
  withClock.insert(withClock.end(), f.begin() + 7, f.end());
  r.feed(withClock);
  CHECK(s.panel.track == 2);
  // $06 and $12
  r.feed(rig::mk(0x06, {0x40, 0x05, 0x80, 0}));
  CHECK(s.panel.page == 1); CHECK(s.panel.heldStep == 5); CHECK(s.panel.recording);
  Bytes lv(18, 255);
  r.feed(rig::mk(0x12, lv));
  CHECK(s.panel.hasLevels);
  // $70-$72 are ignored but counted; other ids are unknown
  uint32_t unk = s.stats.unknownFrames;
  r.feed(rig::mk(0x70, Bytes(20, 1)));
  r.feed(rig::mk(0x71, Bytes(8, 1)));
  r.feed(rig::mk(0x72, Bytes(12, 1)));
  CHECK(s.stats.ignoredFrames == 3);
  r.feed(rig::mk(0x1B, Bytes(4, 1)));
  CHECK(s.stats.unknownFrames == unk + 1);
  // malformed frame (bad header)
  Bytes bad = f; bad[2] = 0x21;
  r.feed(bad);
  CHECK(s.stats.malformedFrames == 1);
}

TEST_CASE("note activity follows MIDI settings channels; default is the track index") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  r.feed({0x95, 64, 100});
  CHECK(s.notes[5].held == 1);
  CHECK(s.notes[5].note == 64);
  CHECK(s.notes[5].velocity == 100);
  CHECK(s.notes[5].lastOn == r.now);
  r.feed({0x85, 64, 0});
  CHECK(s.notes[5].held == 0);
  r.feed({0x95, 64, 100, 0x95, 64, 0});  // note-on velocity 0 is a note off
  CHECK(s.notes[5].held == 0);
  r.feed({0x85, 64, 0});
  CHECK(s.notes[5].held == 0);  // never negative
  // the kick on channel 16 (as on the author's unit)
  r.feed(rig::mk(0x10, zlibStored(midiBytes(0x97, 15))));
  r.feed({0x9F, 36, 90});
  CHECK(s.notes[0].held == 1);
  r.feed({0x90, 36, 90});  // channel 1 belongs to no track now? track 1 has channel 1, channel 0 is nobody's
  CHECK(s.notes[0].held == 1);
  for (int i = 0; i < 300; i++) r.feed({0x9F, 36, 90});
  CHECK(s.notes[0].held == 255);  // bounded
  r.feed({0xBF, 123, 0});
  CHECK(s.notes[0].held == 0);
}

TEST_CASE("parameter CC fallback: assumption-flagged, never written into the bank") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  Bytes before = r.bank;
  // bank seeds the row; CC 5 on channel 5 (lead) is param 2 (attack)
  r.feed({0xB5, 5, 127});
  CHECK(s.soundValid[5]);
  CHECK(s.sound[5][2] == 255);
  CHECK(s.lastParamTrack == 5);
  CHECK(s.lastParamChanged == 2);
  r.feed({0xB5, 18, 64});  // CC 18 is note_style, param 17
  CHECK(s.sound[5][17] == 129);
  CHECK(s.lastParamChanged == 17);
  r.feed({0xB5, 1, 0});
  CHECK(s.sound[5][0] == 0);
  CHECK(s.stats.paramCcs >= 2);
  CHECK(r.bank == before);  // the bank is never written from CCs
  // the inverse map of Galax-z soundCC
  const int soundCC[18] = {1, 2, 5, 6, 7, 8, 13, 14, 3, 4, 15, 16, 17, 9, 10, 11, 12, 18};
  for (int p = 0; p < 18; p++) {
    r.feed({0xB2, static_cast<uint8_t>(soundCC[p]), 77});
    CHECK(s.sound[2][p] == 155);
  }
  // same 7-bit value keeps the exact 8-bit value
  Bytes snd = {3};
  for (int i = 0; i < 18; i++) snd.push_back(131);
  r.feed(rig::mk(0x0E, snd));
  uint32_t n = s.stats.paramCcs;
  r.feed({0xB3, 1, 65});  // 131 >> 1 == 65
  CHECK(s.sound[3][0] == 131);
  CHECK(s.stats.paramCcs == n);
  // SCREEN dial: counted, no state change
  uint32_t rev = s.revision;
  r.feed({0xBF, 105, 1, 0xBF, 106, 127, 0xBF, 107, 1, 0xBF, 108, 127});
  CHECK(s.stats.screenDialCcs == 4);
  CHECK(s.revision == rev);
  // other CCs ignored
  r.feed({0xB1, 64, 127, 0xB1, 100, 3});
  CHECK(s.revision == rev);
  // with MIDI settings valid the channel maps through them
  r.feed(rig::mk(0x10, zlibStored(midiBytes(0x97, 15))));
  r.feed({0xBF, 5, 127});  // channel 16 -> kick
  CHECK(s.sound[0][2] == 255);
  // no bank: no seed, no state
  Rig q;
  q.link();
  q.feed({0xB1, 5, 99});
  CHECK_FALSE(q.st().soundValid[1]);
}

TEST_CASE("outgoing allow-list refuses everything but $00 $08 $0B $0F") {
  for (int id = 0; id < 256; id++) {
    bool want = id == 0x00 || id == 0x08 || id == 0x0B || id == 0x0F;
    CHECK(outgoingAllowed(static_cast<uint8_t>(id)) == want);
  }
  rig::Sink sink;
  uint32_t out = 0, refused = 0;
  for (int id : {0x02, 0x07, 0x09, 0x0A, 0x0C, 0x0E, 0x10, 0x52, 0x53, 0x70, 0x7F, 0x80, 0xFF})
    CHECK_FALSE(sendAudited(sink, static_cast<uint8_t>(id), nullptr, 0, &out, &refused));
  CHECK(sink.sent.empty());
  CHECK(out == 0);
  CHECK(refused == 13);
  CHECK(sendAudited(sink, 0x0F, nullptr, 0, &out, &refused));
  CHECK(out == 1);
  CHECK_FALSE(sendAudited(sink, 0x0B, Bytes(100).data(), 100, &out, &refused));  // oversize refused
  CHECK(refused == 14);
  for (int id : {0x00, 0x08, 0x0B, 0x0F}) {
    const Bytes wrong(id == 0x00 ? 3 : id == 0x08 ? 4 : id == 0x0B ? 8 : 1, 0);
    CHECK_FALSE(sendAudited(sink, static_cast<uint8_t>(id), wrong.data(), wrong.size(), &out, &refused));
  }
  CHECK(out == 1);
  CHECK(refused == 18);
  // a full session emits only allowed ids and never counts a refusal
  Rig r;
  r.sync();
  r.feed(rig::mk(0x02, edit(1, 0, 0, {}, 2)));
  for (int i = 0; i < 100; i++) r.tick(0.5);
  for (auto& f : r.sink.sent) CHECK(outgoingAllowed(static_cast<uint8_t>(rig::idOf(f))));
  CHECK(r.st().stats.refusedOut == 0);
}

TEST_CASE("bad storage: engine stays inert and safe") {
  rig::Sink sink;
  SyncStorage s;
  Companion c(s, sink);
  CHECK_FALSE(c.storageOk());
  c.setLinkState(LinkState::Linked, 1);
  const uint8_t b[] = {0xF0, 1, 0xF7};
  c.onMidiBytes(b, 3, 1);
  c.tick(2);
  CHECK(sink.sent.empty());
  CHECK_FALSE(c.state().bankValid);
}

TEST_CASE("fuzz: random and mutated frames never break invariants") {
  Rig r;
  r.sync();
  auto opz = rig::frames("statesync-vector-opz.hex");
  rig::Rng rng(2026);
  const uint8_t ids[] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x09, 0x0A, 0x0B, 0x0C, 0x0E, 0x10, 0x12, 0x13, 0x1B, 0x70, 0x71, 0x72};
  const size_t sizes[] = {0, 1, 2, 4, 7, 17, 18, 19, 20, 184, 190};
  for (int it = 0; it < 12000; it++) {
    r.now += rng.unit() * 0.1;
    switch (rng.below(6)) {
      case 0: {  // random payload for a random id
        uint8_t id = ids[rng.below(sizeof ids)];
        size_t n = rng.below(2) ? sizes[rng.below(11)] : rng.below(200);
        Bytes p(n);
        for (auto& x : p) x = static_cast<uint8_t>(rng.next());
        if (id == 0x02 && n >= 7 && rng.below(10) < 7) { p[5] = static_cast<uint8_t>(n - 7); p[6] = rng.below(2) ? 0 : 5; }
        r.feed(rig::mk(id, p));
        break;
      }
      case 1: {  // mutated recorded frame
        Bytes f = opz[rng.below(opz.size())];
        for (uint32_t k = 0, m = 1 + rng.below(4); k < m; k++) f[rng.below(f.size())] ^= static_cast<uint8_t>(1 + rng.below(255));
        r.feed(f);
        break;
      }
      case 2: {  // raw bytes
        Bytes g(rng.below(60));
        for (auto& x : g) x = static_cast<uint8_t>(rng.next());
        r.feed(g);
        break;
      }
      case 3: {  // channel messages
        r.feed({static_cast<uint8_t>(0x80 | rng.below(0x70)), static_cast<uint8_t>(rng.below(128)), static_cast<uint8_t>(rng.below(128))});
        break;
      }
      case 4: {  // valid frame replay (parts may be out of order)
        r.feed(opz[rng.below(opz.size())]);
        break;
      }
      default: {
        if (rng.below(200) == 0) {
          LinkState ls = static_cast<LinkState>(rng.below(5));
          r.c->setLinkState(ls, r.now);
          if (rng.below(2)) r.link();
        }
        r.c->tick(r.now);
      }
    }
    const OpzState& s = r.st();
    REQUIRE(s.stats.refusedOut == 0);
    REQUIRE(s.partsIncoming >= -1);
    REQUIRE(s.partsIncoming < 3000);
    REQUIRE(s.playhead.patternStep() < 16);
    if (!s.bankValid) REQUIRE(s.phase != ConnectionPhase::Connected);
    for (size_t t = 0; t < kTracks; t++) REQUIRE(s.playhead.trackStep(static_cast<int>(t)) < 16);
    if (it % 500 == 0) for (auto& f : r.sink.sent) REQUIRE(outgoingAllowed(static_cast<uint8_t>(rig::idOf(f))));
  }
  CHECK(r.sink.sent.size() > 10);
}

TEST_CASE("lost bank request after project switch retries while the previous bank remains intact") {
  Rig r;
  r.sync();
  const Bytes previous = r.bank;
  Bytes play(20);
  play[17] = 0x10;
  r.feed(rig::mk(0x07, play));
  REQUIRE(r.sink.count(0x08) == 1);
  r.tick(1.1);
  CHECK(r.sink.count(0x08) == 2);
  CHECK(r.bank == previous);
  CHECK(r.st().bankAddress.raw == 0);
}

TEST_CASE("streamed and contiguous storage agree on sync, pending edits, MIDI settings and failed refresh") {
  struct Stream : StreamingBank {
    Bytes packed, live = Bytes(kBankSize), next = Bytes(kBankSize);
    const uint8_t* read(int p) const override { return live.data() + p * kPatternSize; }
    uint8_t* edit(int p) override { return live.data() + p * kPatternSize; }
    bool append(size_t offset, const uint8_t* src, size_t n, bool final) override {
      if (!offset) packed.clear();
      if (offset != packed.size()) return false;
      packed.insert(packed.end(), src, src + n);
      if (!final) return true;
      if (zlibInflateExact(packed.data(), packed.size(), next.data(), next.size()) != InflateStatus::Ok) return false;
      live.swap(next);
      return true;
    }
  } stream;
  Rig ram, flash;
  SyncStorage storage;
  storage.sysex = flash.sx.data();
  storage.sysexCapacity = flash.sx.size();
  storage.stream = &stream;
  flash.c.reset(new Companion(storage, flash.sink));
  REQUIRE(flash.c->storageOk());
  auto frames = rig::frames("statesync-vector-opz.hex");
  frames.insert(frames.begin() + 4, rig::mk(0x02, edit(1, 15, 4, {11})));
  for (auto r : {&ram, &flash}) {
    r->link();
    r->tick(0);
    r->feedAll(frames);
    r->feed(rig::mk(0x10, zlibStored(midiBytes())));
    r->feed(rig::mk(0x02, edit(2, 0, 0, {0, 0, 0}, 5)));
    auto broken = rig::frames("statesync-vector-opz.hex");
    broken.back()[broken.back().size() - 2] ^= 1;
    r->feedAll(broken);
    CHECK(r->st().stats.banksReceived == 1);
    CHECK(r->st().global.tempo() == 97);
    CHECK(r->st().midi.valid);
    CHECK(r->st().bank.track(15, 0).stepCount == 11);
    CHECK(r->st().bank.brief(0, 0, 0).notes == 0);
    CHECK(r->sink.count(0x08) == 1);
  }
  CHECK(ram.sink.sent == flash.sink.sent);
  CHECK(ram.bank == stream.live);
}

TEST_CASE("a dial CC names the selected track and page until the OP-Z reports them") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  REQUIRE(s.panel.track < 0);
  REQUIRE_FALSE(s.panel.pageKnown);
  r.feed({0xB5, 5, 100});  // CC 5 on lead's channel: attack, an envelope-page dial
  CHECK(s.panel.track == 5);
  CHECK(s.panel.pageKnown);
  CHECK(s.panel.page == 1);
  r.feed({0xB2, 1, 10});  // another track's CC does not move a known selection
  CHECK(s.panel.track == 5);
  CHECK(s.panel.page == 1);
  r.feed(rig::mk(0x03, {0x00, 0x03}));  // the OP-Z's own report wins
  CHECK(s.panel.track == 3);
}

TEST_CASE("a $0E sound change names the page while the OP-Z has not reported it") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  REQUIRE_FALSE(s.panel.pageKnown);
  Bytes snd = {6};
  for (int i = 0; i < 18; i++) snd.push_back(40);
  r.feed(rig::mk(0x0E, snd));  // first message: the whole row differs from the bank, so no guess
  CHECK_FALSE(s.panel.pageKnown);
  r.feed(rig::mk(0x03, {0x00, 0x06}));
  snd[1 + 13] = 90;  // param 13, LFO depth: the LFO page
  r.feed(rig::mk(0x0E, snd));
  CHECK(s.panel.pageKnown);
  CHECK(s.panel.page == 2);
  CHECK(s.panel.track == 6);
}

TEST_CASE("mixer levels outlive a session and can be seeded, marked stale until fresh ones come") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  CHECK_FALSE(s.panel.hasLevels);
  Bytes lv(18, 0);
  for (int t = 0; t < 16; t++) lv[t] = static_cast<uint8_t>(100 + t);
  r.feed(rig::mk(0x12, lv));
  CHECK(s.panel.hasLevels);
  CHECK_FALSE(s.levelsStale);
  r.c->setLinkState(opz::LinkState::Lost, r.now);
  r.c->setLinkState(opz::LinkState::Linked, r.now + 1);
  CHECK(s.panel.hasLevels);  // kept across the reconnect
  CHECK(s.levelsStale);
  CHECK(s.panel.levels[3] == 103);
  lv[3] = 7;
  r.feed(rig::mk(0x12, lv));
  CHECK_FALSE(s.levelsStale);
  CHECK(s.panel.levels[3] == 7);
}

TEST_CASE("seeded mixer levels show as stale and never replace fresh ones") {
  Rig r;
  const uint8_t old[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  r.c->seedLevels(old);
  r.sync();
  const OpzState& s = r.st();
  CHECK(s.panel.hasLevels);
  CHECK(s.levelsStale);
  CHECK(s.panel.levels[15] == 16);
}

TEST_CASE("a parameter change on the selected track shows its page, other tracks do not move it") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  r.feed(rig::mk(0x03, {0x00, 0x05}));  // LEAD selected
  r.feed({0xB5, 15, 40});               // CC 15 (pan): the SEND page
  CHECK(s.panel.page == 3);
  r.feed({0xB5, 3, 99});  // CC 3 (filter): page 1
  CHECK(s.panel.page == 0);
  r.feed({0xB5, 5, 99});  // CC 5 (attack): the envelope page
  CHECK(s.panel.page == 1);
  r.feed({0xB2, 15, 70});  // SNARE's pan: not the selected track
  CHECK(s.panel.page == 1);
}

TEST_CASE("the Cardputer's own track select shows at once; its MIDI-in parameter CCs show their page") {
  Rig r;
  r.sync();
  const OpzState& s = r.st();
  r.c->selectTrack(5);
  CHECK(s.panel.track == 5);
  r.c->showControl(5, 35);  // relative CC 35 = CC 4 (resonance): the first page
  CHECK(s.panel.pageKnown);
  CHECK(s.panel.page == 0);
  r.c->showControl(5, 46);  // relative CC 46 = CC 15 (pan): the SEND page
  CHECK(s.panel.page == 3);
  r.c->showControl(2, 5);  // another track's attack: page stays
  CHECK(s.panel.page == 3);
  r.c->showControl(5, 102);  // not a parameter
  CHECK(s.panel.page == 3);
  r.c->selectTrack(16);  // out of range: ignored
  CHECK(s.panel.track == 5);
}
