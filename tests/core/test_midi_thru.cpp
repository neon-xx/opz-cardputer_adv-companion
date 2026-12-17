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

TEST_CASE("midi thru: parameter CCs on channel 1 follow the selected track") {
  Out out;
  MidiThru t(Out::send, &out);
  t.setActiveChannel(5);  // LEAD selected
  feed(t, {0xB0, 33, 65, 1, 100, 102, 3, 0xB2, 33, 65, 0x90, 60, 100});
  REQUIRE(out.msgs.size() == 5);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0xB5, 33, 1});    // relative, converted and redirected
  CHECK(out.msgs[1] == std::vector<uint8_t>{0xB5, 1, 100});   // absolute parameter CC, redirected
  CHECK(out.msgs[2] == std::vector<uint8_t>{0xB0, 102, 3});   // track select: a system CC, stays on channel 1
  CHECK(out.msgs[3] == std::vector<uint8_t>{0xB2, 33, 1});    // other channels untouched
  CHECK(out.msgs[4] == std::vector<uint8_t>{0x90, 60, 100});  // notes: the OP-Z redirects those itself
  CHECK(t.stats().redirected == 2);
  CHECK(t.stats().lastChannel == 2);  // the last relative CC went out on channel 3
}

TEST_CASE("midi thru: no redirect when the track is unknown, is track 1, or in straight-thru mode") {
  Out out;
  MidiThru t(Out::send, &out);
  feed(t, {0xB0, 33, 65});
  CHECK(out.msgs.back()[0] == 0xB0);
  t.setActiveChannel(0);
  feed(t, {0xB0, 33, 65});
  CHECK(out.msgs.back()[0] == 0xB0);
  t.setActiveChannel(4);
  t.setConvert(false);
  feed(t, {0xB0, 33, 65});
  CHECK(out.msgs.back() == std::vector<uint8_t>{0xB0, 33, 65});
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
