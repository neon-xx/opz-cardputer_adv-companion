// SPDX-License-Identifier: MIT
#include <vector>

#include "doctest.h"
#include "opz/note_keys.h"

using namespace opz;

namespace {
struct Out {
  std::vector<std::vector<uint8_t>> msgs;
  bool ok = true;
  static bool send(void* ctx, const uint8_t* m, size_t n) {
    auto* self = static_cast<Out*>(ctx);
    if (self->ok) self->msgs.emplace_back(m, m + n);
    return self->ok;
  }
};
// Key positions (row, col) on the Cardputer.
constexpr int kA[2] = {2, 2}, kW[2] = {1, 2}, kK[2] = {2, 9}, kQuote[2] = {2, 12};
constexpr int kZ[2] = {3, 3}, kX[2] = {3, 4}, kC[2] = {3, 5}, kV[2] = {3, 6};
constexpr int kSpace[2] = {3, 13};
constexpr int kBackslash[2] = {1, 13};
constexpr int kOne[2] = {0, 1}, kEight[2] = {0, 8}, kTick[2] = {0, 0}, kEnter[2] = {2, 13};

NoteTarget selected(int track) {
  NoteTarget t;
  t.selectedTrack = track;
  return t;
}
void press(NoteKeys& k, const int* p, const NoteTarget& t, bool linked = true) { k.key(p[0], p[1], true, t, linked); }
void release(NoteKeys& k, const int* p, const NoteTarget& t, bool linked = true) { k.key(p[0], p[1], false, t, linked); }
}  // namespace

TEST_CASE("note keys: A plays C4 on the selected track's default channel, release sends note-off") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(4);  // BASS -> channel 5 (index 4)
  press(k, kA, t);
  release(k, kA, t);
  REQUIRE(out.msgs.size() == 2);
  CHECK(out.msgs[0] == std::vector<uint8_t>{0x94, 60, 100});
  CHECK(out.msgs[1] == std::vector<uint8_t>{0x84, 60, 0});
}

TEST_CASE("note keys: piano layout covers C to F above the next C") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(0);
  press(k, kW, t);
  press(k, kK, t);
  press(k, kQuote, t);
  REQUIRE(out.msgs.size() == 3);
  CHECK(out.msgs[0][1] == 61);  // C#4
  CHECK(out.msgs[1][1] == 72);  // C5
  CHECK(out.msgs[2][1] == 77);  // F5
  CHECK(k.heldCount() == 3);
}

TEST_CASE("note keys: the channel comes from the OP-Z MIDI settings when known") {
  Out out;
  NoteKeys k(Out::send, &out);
  NoteTarget t = selected(6);
  t.channelsKnown = true;
  t.channel[6] = 11;
  press(k, kA, t);
  CHECK(out.msgs.back()[0] == (0x90 | 11));
}

TEST_CASE("note keys: release uses the pressed note and channel after octave and track changes") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(5);
  press(k, kA, t);
  press(k, kX, t);       // octave up while held
  press(k, kOne, t);     // select KICK while held
  release(k, kA, selected(2));
  CHECK(out.msgs.back() == std::vector<uint8_t>{0x85, 60, 0});
  press(k, kA, selected(0));  // the OP-Z confirmed KICK
  CHECK(out.msgs.back() == std::vector<uint8_t>{0x90, 72, 100});
}

TEST_CASE("note keys: octave and velocity are clamped and reported for the UI") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(5);
  const uint32_t before = k.view().changes;
  for (int i = 0; i < 20; ++i) press(k, kZ, t);
  CHECK(k.view().octave == NoteKeys::kMinOctave);
  press(k, kA, t);
  CHECK(out.msgs.back()[1] == 12);  // C0
  for (int i = 0; i < 20; ++i) press(k, kX, t);
  CHECK(k.view().octave == NoteKeys::kMaxOctave);
  press(k, kQuote, t);  // F9 = 125 still fits
  CHECK(out.msgs.back()[1] == 125);
  for (int i = 0; i < 10; ++i) press(k, kV, t);
  CHECK(k.view().velocity == 127);
  for (int i = 0; i < 10; ++i) press(k, kC, t);
  CHECK(k.view().velocity == 20);
  CHECK(k.view().changes > before);
}

TEST_CASE("note keys: notes follow the OP-Z's track and skip non-instrument tracks") {
  Out out;
  NoteKeys k(Out::send, &out);
  press(k, kA, selected(3));
  CHECK(out.msgs.back()[0] == 0x93);
  release(k, kA, selected(3));
  press(k, kA, selected(10));  // TAPE selected: keep the last instrument track
  CHECK(out.msgs.back()[0] == 0x93);
  release(k, kA, selected(10));
}

TEST_CASE("note keys: number keys send CC 102 on channel 1 and route notes before the OP-Z confirms") {
  Out out;
  NoteKeys k(Out::send, &out);
  press(k, kEight, selected(2));
  CHECK(out.msgs.back() == std::vector<uint8_t>{0xB0, 102, 8});  // track 8 is value 8
  CHECK(k.view().track == 7);
  press(k, kA, selected(2));  // OP-Z has not reported yet: still goes to CHORD
  CHECK(out.msgs.back()[0] == 0x97);
  release(k, kA, selected(2));
  press(k, kA, selected(7));  // confirmed
  CHECK(out.msgs.back()[0] == 0x97);
  release(k, kA, selected(7));
  press(k, kA, selected(1));  // then changed on the OP-Z itself: follow it
  CHECK(out.msgs.back()[0] == 0x91);
  release(k, kA, selected(1));
  press(k, kOne, selected(1));
  CHECK(out.msgs.back() == std::vector<uint8_t>{0xB0, 102, 1});
  press(k, kTick, selected(0));  // backtick does nothing now
  CHECK(k.view().track == 0);
}

TEST_CASE("note keys: a request the OP-Z ignores gives way when its selection changes") {
  Out out;
  NoteKeys k(Out::send, &out);
  press(k, kOne, selected(4));
  CHECK(k.view().track == 0);
  k.retarget(selected(4));
  CHECK(k.view().track == 0);  // still waiting
  k.retarget(selected(6));
  CHECK(k.view().track == 6);  // the OP-Z moved elsewhere: follow it
}

TEST_CASE("note keys: number keys while unlinked only change routing") {
  Out out;
  NoteKeys k(Out::send, &out);
  press(k, kOne, selected(4), false);
  CHECK(out.msgs.empty());
  CHECK(k.view().track == 0);
}

TEST_CASE("note keys: nothing is sent while unlinked, forget drops held notes, enter releases all") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(5);
  press(k, kA, t, false);
  CHECK(out.msgs.empty());
  CHECK(k.heldCount() == 0);
  press(k, kA, t);
  press(k, kK, t);
  k.forget();
  CHECK(k.heldCount() == 0);
  release(k, kA, t);
  CHECK(out.msgs.size() == 2);  // no note-off for a forgotten note
  press(k, kA, t);
  press(k, kW, t);
  press(k, kEnter, t);
  CHECK(k.heldCount() == 0);
  CHECK(out.msgs.size() == 6);
  CHECK((out.msgs[4][0] & 0xF0) == 0x80);
  CHECK((out.msgs[5][0] & 0xF0) == 0x80);
}

TEST_CASE("note keys: a failed send is not tracked as held, a repeated press does not stack") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(5);
  out.ok = false;
  press(k, kA, t);
  CHECK(k.heldCount() == 0);
  out.ok = true;
  press(k, kA, t);
  press(k, kA, t);
  CHECK(out.msgs.size() == 1);
}

TEST_CASE("note keys: SPACE sends MIDI start when stopped and stop when playing") {
  Out out;
  NoteKeys k(Out::send, &out);
  NoteTarget t = selected(0);
  press(k, kSpace, t);
  CHECK(out.msgs.back() == std::vector<uint8_t>{0xFA});
  t.playing = true;
  press(k, kSpace, t);
  CHECK(out.msgs.back() == std::vector<uint8_t>{0xFC});
  const size_t n = out.msgs.size();
  press(k, kSpace, t, false);
  CHECK(out.msgs.size() == n);  // nothing while unlinked
}

TEST_CASE("note keys: backslash toggles MIDI IN conversion, on by default, and says so in the toast") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(5);
  CHECK(k.view().convertRelative);
  const uint32_t before = k.view().changes;
  press(k, kBackslash, t);
  CHECK_FALSE(k.view().convertRelative);
  CHECK(k.view().convertChanged);
  CHECK(k.view().changes == before + 1);
  CHECK(out.msgs.empty());  // nothing sent to the OP-Z
  press(k, kBackslash, t);
  CHECK(k.view().convertRelative);
  press(k, kX, t);  // another setting: the toast goes back to octave / velocity
  CHECK_FALSE(k.view().convertChanged);
}

TEST_CASE("note keys: ] toggles MIDI IN track routing, Cardputer by default") {
  Out out;
  NoteKeys k(Out::send, &out);
  const auto t = selected(5);
  CHECK(k.view().routeCardputer);
  CHECK(cardputerBinding(1, 12).action == KeyAction::ToggleRoute);
  const int bracket[2] = {1, 12};
  press(k, bracket, t);
  CHECK_FALSE(k.view().routeCardputer);
  CHECK(k.view().routeChanged);
  CHECK_FALSE(k.view().convertChanged);
  CHECK(out.msgs.empty());
  press(k, kBackslash, t);  // the other toggle takes over the toast
  CHECK_FALSE(k.view().routeChanged);
  CHECK(k.view().convertChanged);
  CHECK_FALSE(k.view().routeCardputer);  // the backslash key left it alone
}
