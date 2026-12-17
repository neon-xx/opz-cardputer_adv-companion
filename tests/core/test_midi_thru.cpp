// SPDX-License-Identifier: MIT
#include <vector>

#include "doctest.h"
#include "opz/midi_thru.h"

using namespace opz;
using Msgs = std::vector<std::vector<uint8_t>>;

namespace {
struct Out {
  Msgs msgs;
  bool ok = true;
  static bool send(void* ctx, const uint8_t* m, size_t n) {
    auto* self = static_cast<Out*>(ctx);
    if (self->ok) self->msgs.emplace_back(m, m + n);
    return self->ok;
  }
};
void feed(MidiThru& t, std::initializer_list<int> bytes) {
  for (int b : bytes) t.feed(static_cast<uint8_t>(b));
}
}  // namespace

TEST_CASE("midi thru: channel messages pass, running status is expanded") {
  Out out;
  MidiThru t(Out::send, &out);
  feed(t, {0x92, 60, 100, 62, 90, 0x82, 60, 0, 0xC5, 7, 0xE0, 0, 64});
  REQUIRE(out.msgs.size() == 5);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0x92, 60, 100});
  CHECK(out.msgs[1] == std::vector<uint8_t>{0x92, 62, 90});  // running status
  CHECK(out.msgs[2] == std::vector<uint8_t>{0x82, 60, 0});
  CHECK(out.msgs[3] == std::vector<uint8_t>{0xC5, 7});
  CHECK(out.msgs[4] == std::vector<uint8_t>{0xE0, 0, 64});
}

TEST_CASE("midi thru: realtime passes even inside a message; sensing and reset are dropped") {
  Out out;
  MidiThru t(Out::send, &out);
  feed(t, {0x90, 60, 0xF8, 100, 0xFE, 0xFA, 0xFF, 0xFC});
  REQUIRE(out.msgs.size() == 4);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0xF8});
  CHECK(out.msgs[1] == std::vector<uint8_t>{0x90, 60, 100});
  CHECK(out.msgs[2] == std::vector<uint8_t>{0xFA});
  CHECK(out.msgs[3] == std::vector<uint8_t>{0xFC});
  CHECK(t.stats().dropped == 2);
}

TEST_CASE("midi thru: SysEx is dropped, and cancels running status") {
  Out out;
  MidiThru t(Out::send, &out);
  feed(t, {0x90, 60, 100, 0xF0, 0x00, 0x20, 0x76, 0xF8, 0x01, 0xF7, 61, 100});
  REQUIRE(out.msgs.size() == 2);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0x90, 60, 100});
  CHECK(out.msgs[1] == std::vector<uint8_t>{0xF8});  // realtime inside SysEx still passes
  CHECK(t.stats().dropped >= 2);                     // the SysEx and the orphan data bytes
}

TEST_CASE("midi thru: system common messages pass whole") {
  Out out;
  MidiThru t(Out::send, &out);
  feed(t, {0xF2, 0x10, 0x02, 0xF3, 5, 0xF1, 0x23, 0xF6});
  REQUIRE(out.msgs.size() == 4);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0xF2, 0x10, 0x02});
  CHECK(out.msgs[1] == std::vector<uint8_t>{0xF3, 5});
  CHECK(out.msgs[2] == std::vector<uint8_t>{0xF1, 0x23});
  CHECK(out.msgs[3] == std::vector<uint8_t>{0xF6});
}

TEST_CASE("midi thru: binary offset to two's complement for CCs 32-49 only") {
  CHECK(MidiThru::offsetToTwosComplement(65) == 1);
  CHECK(MidiThru::offsetToTwosComplement(63) == 127);
  CHECK(MidiThru::offsetToTwosComplement(70) == 6);
  CHECK(MidiThru::offsetToTwosComplement(58) == 122);
  CHECK(MidiThru::offsetToTwosComplement(127) == 63);
  CHECK(MidiThru::offsetToTwosComplement(1) == 65);  // -63
  CHECK(MidiThru::offsetToTwosComplement(0) == 65);  // -64 clamps to -63
  CHECK(MidiThru::offsetToTwosComplement(64) == -1);

  Out out;
  MidiThru t(Out::send, &out);
  feed(t, {0xB3, 32, 65, 49, 63, 50, 65, 31, 63, 40, 64});
  REQUIRE(out.msgs.size() == 4);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0xB3, 32, 1});
  CHECK(out.msgs[1] == std::vector<uint8_t>{0xB3, 49, 127});
  CHECK(out.msgs[2] == std::vector<uint8_t>{0xB3, 50, 65});  // outside 32-49: untouched
  CHECK(out.msgs[3] == std::vector<uint8_t>{0xB3, 31, 63});
  CHECK(t.stats().converted == 2);
}

TEST_CASE("midi thru: with convert off, CCs 32-49 pass unchanged") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setConvert(false);
  feed(t, {0xB0, 33, 65, 33, 64});
  REQUIRE(out.msgs.size() == 2);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0xB0, 33, 65});
  CHECK(out.msgs[1] == std::vector<uint8_t>{0xB0, 33, 64});
}

TEST_CASE("midi thru: failed sends are counted, parsing goes on") {
  Out out;
  MidiThru t(Out::send, &out);
  out.ok = false;
  feed(t, {0x90, 60, 100});
  CHECK(t.stats().failed == 1);
  out.ok = true;
  feed(t, {61, 100});
  REQUIRE(out.msgs.size() == 1);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0x90, 61, 100});
}

TEST_CASE("midi thru: the last relative CC is reported for the monitor") {
  Out out;
  MidiThru t(Out::send, &out);
  feed(t, {0xB0, 33, 63});
  CHECK(t.stats().relativeSeen == 1);
  CHECK(t.stats().lastCc == 33);
  CHECK(t.stats().lastIn == 63);
  CHECK(t.stats().lastOut == 127);
  feed(t, {0xB0, 34, 64});
  CHECK(t.stats().lastOut == -1);  // dropped
  t.setConvert(false);
  feed(t, {0xB0, 35, 65});
  CHECK(t.stats().lastOut == 65);
  feed(t, {0xB0, 7, 100});  // not relative: monitor unchanged
  CHECK(t.stats().relativeSeen == 3);
  CHECK(t.stats().lastCc == 35);
}

TEST_CASE("midi thru: routing on, channel 1 follows the selected track") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setRouteNotes(true);
  t.setActiveChannel(5);  // LEAD selected
  feed(t, {0xB0, 33, 65, 1, 100, 102, 3, 64, 127, 0xB2, 33, 65, 0x90, 60, 100, 0xE0, 0, 64, 0xD0, 50, 0xC0, 4});
  REQUIRE(out.msgs.size() == 9);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0xB5, 33, 1});    // relative, converted and routed
  CHECK(out.msgs[1] == std::vector<uint8_t>{0xB5, 1, 100});   // absolute parameter CC, routed
  CHECK(out.msgs[2] == std::vector<uint8_t>{0xB0, 102, 3});   // track select: a system CC, stays on channel 1
  CHECK(out.msgs[3] == std::vector<uint8_t>{0xB0, 64, 127});  // other CCs stay
  CHECK(out.msgs[4] == std::vector<uint8_t>{0xB2, 33, 1});    // other channels untouched
  CHECK(out.msgs[5] == std::vector<uint8_t>{0x92, 60, 100});  // track select 3 followed at once
  CHECK(out.msgs[6] == std::vector<uint8_t>{0xE2, 0, 64});    // pitch bend
  CHECK(out.msgs[7] == std::vector<uint8_t>{0xD2, 50});       // channel pressure
  CHECK(out.msgs[8] == std::vector<uint8_t>{0xC0, 4});        // program change stays
  CHECK(t.stats().routed == 5);
  CHECK(t.stats().trackSelects == 1);
  CHECK(t.stats().lastTrackSelect == 2);
  CHECK(t.stats().paramTouches == 3);
  CHECK(t.stats().lastParamChannel == 2);
  CHECK(t.stats().lastChannel == 2);  // the last relative CC went out on channel 3
}

TEST_CASE("midi thru: a passed-on track select holds until the reported selection catches up") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setRouteNotes(true);
  t.setActiveChannel(0);
  feed(t, {0xB0, 102, 6});
  CHECK(t.track() == 5);
  t.setActiveChannel(0);  // not reported yet
  feed(t, {0x90, 60, 100});
  CHECK(out.msgs.back()[0] == 0x95);
  t.setActiveChannel(5);  // caught up
  t.setActiveChannel(2);  // then changed on the OP-Z
  feed(t, {0x90, 61, 100});
  CHECK(out.msgs.back()[0] == 0x92);
}

TEST_CASE("midi thru: track channels from the OP-Z's MIDI settings") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setRouteNotes(true);
  uint8_t channels[16];
  for (int i = 0; i < 16; ++i) channels[i] = static_cast<uint8_t>(15 - i);
  t.setTarget(1, channels);
  feed(t, {0x90, 60, 100});
  CHECK(out.msgs.back()[0] == 0x9E);
}

TEST_CASE("midi thru: a note-off goes where its note-on went") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setRouteNotes(true);
  t.setActiveChannel(4);
  feed(t, {0x90, 60, 100});
  t.setActiveChannel(6);
  feed(t, {0xA0, 60, 30, 0x80, 60, 0, 0x90, 62, 100, 0x90, 62, 0});
  REQUIRE(out.msgs.size() == 5);
  CHECK(out.msgs[0][0] == 0x94);
  CHECK(out.msgs[1][0] == 0xA4);  // aftertouch for the held note
  CHECK(out.msgs[2][0] == 0x84);  // note-off follows the note-on, not the new track
  CHECK(out.msgs[3][0] == 0x96);
  CHECK(out.msgs[4][0] == 0x96);  // note-on velocity 0 is a note-off
  // Routing switched off while a note is held: its note-off still goes to where it went.
  feed(t, {0x90, 64, 100});
  t.setRouteNotes(false);
  feed(t, {0x80, 64, 0, 0x90, 65, 100});
  CHECK(out.msgs[6][0] == 0x86);
  CHECK(out.msgs[7][0] == 0x90);
}

TEST_CASE("midi thru: routing off, or the track unknown: channel 1 passes unchanged") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setRouteNotes(true);
  feed(t, {0xB0, 33, 65, 0x90, 60, 100});
  CHECK(out.msgs[0][0] == 0xB0);
  CHECK(out.msgs[1][0] == 0x90);
  t.setRouteNotes(false);
  t.setActiveChannel(4);
  feed(t, {0xB0, 33, 65, 0x90, 61, 100, 0xE0, 0, 64});
  CHECK(out.msgs[2] == std::vector<uint8_t>{0xB0, 33, 1});  // still converted
  CHECK(out.msgs[3][0] == 0x90);
  CHECK(out.msgs[4][0] == 0xE0);
  CHECK(t.stats().routed == 0);
}

TEST_CASE("midi thru: straight thru (convert off) still routes") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setRouteNotes(true);
  t.setConvert(false);
  t.setActiveChannel(4);
  feed(t, {0xB0, 33, 65});
  CHECK(out.msgs.back() == std::vector<uint8_t>{0xB4, 33, 65});
}

TEST_CASE("midi thru: USB-MIDI event packets become MIDI bytes") {
  uint8_t out[3];
  const uint8_t noteOn[4] = {0x09, 0x92, 60, 100};
  REQUIRE(MidiThru::usbEventBytes(noteOn, out) == 3);
  CHECK(out[0] == 0x92);
  CHECK(out[2] == 100);
  const uint8_t program[4] = {0x0C, 0xC1, 5, 0};
  CHECK(MidiThru::usbEventBytes(program, out) == 2);
  const uint8_t clock[4] = {0x0F, 0xF8, 0, 0};
  CHECK(MidiThru::usbEventBytes(clock, out) == 1);
  const uint8_t empty[4] = {0x00, 0, 0, 0};
  CHECK(MidiThru::usbEventBytes(empty, out) == 0);
  const uint8_t sysexEnd2[4] = {0x06, 0x01, 0xF7, 0};
  CHECK(MidiThru::usbEventBytes(sysexEnd2, out) == 2);

  // A SysEx split over packets is dropped; the CC after it passes and is converted.
  Out o;
  MidiThru t(Out::send, &o);
  const uint8_t packets[][4] = {{0x24, 0xF0, 0x00, 0x20}, {0x26, 0x29, 0xF7, 0}, {0x2B, 0xB0, 33, 65}};
  for (const auto& p : packets) {
    const size_t n = MidiThru::usbEventBytes(p, out);
    t.feed(out, n);
  }
  REQUIRE(o.msgs.size() == 1);
  CHECK(o.msgs[0] == std::vector<uint8_t>{0xB0, 33, 1});
}
