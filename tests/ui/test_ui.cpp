// SPDX-License-Identifier: MIT
#include <algorithm>
#include <cstring>
#include <utility>
#include <vector>
#include "doctest.h"
#include "gfx/canvas.h"
#include "router/router.h"
#include "sample_states.h"
#include "ui/model.h"
#include "ui/ui.h"

using namespace ui;

namespace {
int scenarioIndex(const char* n) {
  for (int i = 0; i < opz_fixture::scenarioCount(); i++)
    if (!strcmp(opz_fixture::scenarioName(i), n)) return i;
  FAIL("unknown scenario ", n);
  return -1;
}
struct Built {
  opz_fixture::SampleWorld w;
  double now = 0;
  UiModel m;
  explicit Built(const char* n) {
    const opz::OpzState& st = w.build(scenarioIndex(n), &now);
    buildModel(m, st, now);
  }
};
uint32_t hashPx(const std::vector<uint16_t>& v) {
  uint32_t h = 2166136261u;
  for (uint16_t p : v) { h ^= p & 255; h *= 16777619u; h ^= p >> 8; h *= 16777619u; }
  return h;
}
}  // namespace

TEST_CASE("canvas: drawing outside the framebuffer or clip is safe and confined") {
  std::vector<uint16_t> px(64 * 48, 0);
  Canvas c({px.data(), 64, 48});
  c.fillRect(-100, -100, 400, 400, 0x1234);
  CHECK(px[0] == 0x1234);
  std::fill(px.begin(), px.end(), 0);
  c.setClip({10, 10, 20, 10});
  c.fillRect(0, 0, 64, 48, 0xFFFF);
  c.line(-20, -20, 90, 70, 4, 0xFFFF);
  c.fillCircle(5, 5, 30, 0xFFFF);
  c.ring(60, 40, 30, 3, 0xFFFF);
  c.arc(32, 24, 40, 3, 0, 3, 0xFFFF);
  c.text(-10, 12, "HELLO WORLD 123", 3, 0xFFFF, Align::Center);
  c.px(-1, -1, 1);
  c.blend(1000, 1000, 1, 128);
  for (int y = 0; y < 48; y++)
    for (int x = 0; x < 64; x++)
      if (px[y * 64 + x]) CHECK(((x >= 10 && x < 30 && y >= 10 && y < 20)));
  c.setClip({-50, -50, 1000, 1000});
  CHECK(c.clip().w == 64);
  Canvas none({nullptr, 0, 0});
  none.fillRect(0, 0, 10, 10, 1);  // no crash
}

TEST_CASE("text measure") {
  CHECK(Canvas::textWidth("", 1) == 0);
  CHECK(Canvas::textWidth("AB", 1) > Canvas::textWidth("A", 1));
  CHECK(Canvas::textWidth("AB", 2) == Canvas::textWidth("A", 2) + Canvas::textWidth("B", 2));
  CHECK(Canvas::textWidth("11", 2) == Canvas::textWidth("88", 2));
  CHECK(Canvas::displayWidth("111", 30) == Canvas::displayWidth("888", 30));
  CHECK(Canvas::textWidth("11", 1) == Canvas::textWidth("88", 1));  // tabular digits
  CHECK(Canvas::textWidth("abc", 1) == Canvas::textWidth("ABC", 1));
  CHECK(Canvas::fitChars("SYNCHRONIZING", 2, 60) < 13);
  CHECK(Canvas::fitChars("AB", 1, 1000) == 2);
}

TEST_CASE("model: page maps to the four parameters") {
  Built b("inst_bass_env");
  CHECK(b.m.track == 4);
  CHECK(b.m.page == 1);
  CHECK(!strcmp(b.m.pageName, "ENVELOPE"));
  const int idx[4] = {2, 3, 4, 5};
  const char* nm[4] = {"ATTACK", "DECAY", "SUSTAIN", "RELEASE"};
  for (int i = 0; i < 4; i++) { CHECK(b.m.params[i].index == idx[i]); CHECK(!strcmp(b.m.params[i].name, nm[i])); CHECK(b.m.params[i].valid); }
  Built s("inst_lead_send");
  CHECK(!strcmp(s.m.pageName, "SEND"));
  CHECK(s.m.params[2].index == 10);
  CHECK(s.m.params[2].bipolar);
  Built a("inst_arp_page");
  CHECK(!strcmp(a.m.pageName, "ARP"));
  CHECK(!strcmp(a.m.params[1].name, "PATTERN"));
  CHECK(a.m.params[1].derived);
  CHECK(a.m.params[1].text != nullptr);
  CHECK(a.m.params[0].text == nullptr);
  for (int v : {0, 42, 43, 255}) {
    uint8_t snd[opz::kSoundParams] = {};
    snd[a.m.params[1].index] = (uint8_t)v;
    ParamView pv[4];
    mapParams(6, 2, snd, true, pv);
    CHECK(!strcmp(pv[1].text, v == 0 || v == 42 ? "MANUAL" : v == 43 ? "UP" : "RANDOM"));
  }
  Built k("inst_kick");
  CHECK(!strcmp(k.m.params[0].name, "PITCH"));
  CHECK(k.m.params[0].derived);
  CHECK(!strcmp(k.m.params[2].name, "FILTER"));
  CHECK(!k.m.params[2].derived);
}

TEST_CASE("model: unknown values stay unknown") {
  Built n("inst_nobank");
  CHECK(!n.m.hasPattern);
  for (int i = 0; i < 4; i++) CHECK(!n.m.params[i].valid);
  CHECK(!n.m.tracks[4].steps[0].on());
  Built nt("inst_notrack");
  CHECK(nt.m.track == -1);
  for (int i = 0; i < 4; i++) CHECK(!nt.m.params[i].valid);
  Built mx("mixer_nolevels");  // no $12: the level is the LEVEL parameter, known from the bank
  CHECK(mx.m.tracks[0].levelKnown == mx.m.tracks[0].soundKnown);
  if (mx.m.tracks[0].levelKnown) CHECK(mx.m.tracks[0].level == mx.m.tracks[0].sound[opz::kLevel]);
  CHECK(!n.m.tracks[0].levelKnown);  // no bank, no sound: unknown
  Built ml("mixer");
  CHECK(ml.m.tracks[0].levelKnown);
  CHECK(ml.m.mixerKey);
  Built c("conn_sync");
  CHECK(!c.m.live);
  CHECK(c.m.syncPercent == 37);
  CHECK(!c.m.tempoKnown);
}

TEST_CASE("model: project, pattern, steps, mutes, held step") {
  Built p("playing");
  CHECK(p.m.project == 2);
  CHECK(p.m.pattern == 3);
  CHECK(p.m.tempo == 124);
  CHECK(p.m.playing);
  CHECK(p.m.tracks[0].steps[0].on());
  CHECK(!p.m.tracks[0].steps[1].on());
  CHECK(p.m.tracks[0].playStep == 5);
  CHECK(p.m.tracks[6].stepCount == 12);
  CHECK(p.m.tracks[2].muted);
  CHECK(p.m.tracks[5].audioMuted);
  CHECK(p.m.patternInUse[0]);
  CHECK(!p.m.patternInUse[4]);
  CHECK(p.m.patternHasNotes[0]);
  Built h("held_step");
  CHECK(h.m.held.active);
  CHECK(h.m.held.step == 7);
  CHECK(h.m.held.noteCount == 1);
  CHECK(h.m.held.note[0] == 38);
  CHECK((h.m.held.componentMask & 0x108) == 0x108);
  CHECK(((h.m.held.lockMask >> 8) & 1) == 1);
  CHECK(h.m.held.lockValue[8] == 200);
  Built t("param_touch");
  CHECK(t.m.touched == 2);  // FILTER is the third parameter of page 0
}

TEST_CASE("model: TRACK held shows the track settings, temporarily") {
  Built b("inst_track_settings");
  const UiModel& m = b.m;
  CHECK(!strcmp(m.pageName, "TRACK"));
  const char* nm[4] = {"NOTE LENGTH", "NOTE STYLE", "QUANTIZE", "PORTAMENTO"};
  for (int i = 0; i < 4; i++) { CHECK(!strcmp(m.params[i].name, nm[i])); CHECK(m.params[i].valid); }
  CHECK(m.params[0].value == m.tracks[4].noteLength);
  CHECK(m.params[1].index == opz::kNoteStyle);
  CHECK(m.params[3].value == m.tracks[4].sound[opz::kPortamento]);
  bool tmp = false;
  CHECK(Router::candidate(m, &tmp) == ScreenId::Instrument);
  CHECK(tmp);
}

TEST_CASE("router: priority") {
  Built b("inst_bass");
  UiModel m = b.m;
  Router r;
  CHECK(r.pick(m, 1.0) == ScreenId::Instrument);
  m.held.active = true;
  CHECK(Router::candidate(m, nullptr) == ScreenId::Step);
  m.screenKey = true;
  CHECK(Router::candidate(m, nullptr) == ScreenId::Tracks);
  m.tempoKey = true;
  CHECK(Router::candidate(m, nullptr) == ScreenId::Tempo);
  m.projectKey = true;
  CHECK(Router::candidate(m, nullptr) == ScreenId::Project);
  m.mixerKey = true;
  CHECK(Router::candidate(m, nullptr) == ScreenId::Mixer);
  m.live = false;
  Router r2;
  CHECK(r2.pick(m, 1.0) == ScreenId::Connection);
  const int tracks[] = {8, 9, 11, 12, 0, 13};
  const ScreenId want[] = {ScreenId::Effects, ScreenId::Effects, ScreenId::Master, ScreenId::Perform, ScreenId::Instrument, ScreenId::Instrument};
  for (int i = 0; i < 6; i++) {
    UiModel q = b.m;
    q.track = (int8_t)tracks[i];
    CHECK(Router::candidate(q, nullptr) == want[i]);
  }
}

TEST_CASE("router: a held step opens Step after 0.6 s and closes on release") {
  Built b("inst_bass");
  UiModel m = b.m;
  Router r;
  CHECK(r.pick(m, 1.0) == ScreenId::Instrument);
  m.held.active = true;
  m.held.step = 3;
  CHECK(r.pick(m, 1.1) == ScreenId::Instrument);  // a tap toggling a step never shows Step
  CHECK(r.busy(1.1));                             // frames keep coming until the hold matures
  CHECK(r.pick(m, 1.6) == ScreenId::Instrument);
  CHECK(r.pick(m, 1.75) == ScreenId::Step);
  m.held.step = 4;                                // another step restarts the delay
  CHECK(r.pick(m, 1.8) == ScreenId::Instrument);
  m.held.step = 3;
  CHECK(r.pick(m, 1.9) == ScreenId::Instrument);
  CHECK(r.pick(m, 2.45) == ScreenId::Instrument);
  CHECK(r.pick(m, 2.55) == ScreenId::Step);
  m.held.active = false;
  CHECK(r.pick(m, 2.6) == ScreenId::Instrument);  // no linger on a released step
}

TEST_CASE("router: temporary views linger 0.6 s, then fall back") {
  Built b("inst_bass");
  UiModel m = b.m;
  Router r;
  m.mixerKey = true;
  CHECK(r.pick(m, 10.0) == ScreenId::Mixer);
  m.mixerKey = false;
  CHECK(r.pick(m, 10.3) == ScreenId::Mixer);
  CHECK(r.busy(10.3));
  CHECK(r.pick(m, 10.59) == ScreenId::Mixer);
  CHECK(r.pick(m, 10.7) == ScreenId::Instrument);
  CHECK(r.fade(10.7) < 256);   // short fade-in after a cut
  CHECK(r.fade(11.0) == 256);
  // connection loss cuts immediately, no linger
  m.mixerKey = true;
  r.pick(m, 20.0);
  m.live = false;
  CHECK(r.pick(m, 20.1) == ScreenId::Connection);
}

TEST_CASE("ui: deterministic and quiescent") {
  opz_fixture::SampleWorld w;
  const int w0 = 536, h0 = 240;
  uint32_t first = 0;
  for (int pass = 0; pass < 2; pass++) {
    std::vector<uint16_t> px((size_t)w0 * h0, 0xABCD);
    Ui ui({px.data(), w0, h0});
    double now;
    const opz::OpzState& st = w.build(scenarioIndex("inst_kick"), &now);
    CHECK(ui.update(st, now));
    CHECK(ui.dirty().y0 == 0);
    CHECK(ui.dirty().y1 == h0);
    const uint32_t h = hashPx(px);
    if (pass == 0) first = h; else CHECK(h == first);
  }
}

TEST_CASE("ui: nothing changed means no dirty rows; a change dirties only changed bands") {
  opz_fixture::SampleWorld w;
  const int w0 = 536, h0 = 240;
  std::vector<uint16_t> px((size_t)w0 * h0, 0);
  Ui ui({px.data(), w0, h0});
  double now;
  opz::OpzState st = w.build(scenarioIndex("inst_lead_lfo"), &now);
  ui.update(st, now);
  CHECK(!ui.animating());
  CHECK(!ui.update(st, now + 0.05));
  CHECK(ui.dirty().empty());
  const std::vector<uint16_t> before = px;
  st.panel.page = 1;  // page change: params + title redraw, header/strip stay
  CHECK(ui.update(st, now + 0.1));
  const Dirty d = ui.dirty();
  CHECK(!d.empty());
  for (int y = 0; y < h0; y++)
    if (y < d.y0 || y >= d.y1)
      CHECK(memcmp(&before[(size_t)y * w0], &px[(size_t)y * w0], w0 * 2) == 0);
  CHECK(d.y1 - d.y0 < h0);
}

TEST_CASE("ui: animating while a note decays or recording, idle otherwise") {
  opz_fixture::SampleWorld w;
  std::vector<uint16_t> px(536 * 240, 0);
  Ui ui({px.data(), 536, 240});
  double now;
  const opz::OpzState& st = w.build(scenarioIndex("inst_kick"), &now);
  ui.update(st, now);
  CHECK(ui.animating());
  ui.update(st, now + 10);
  CHECK(!ui.animating());
  const opz::OpzState& rec = w.build(scenarioIndex("recording"), &now);
  ui.update(rec, now);
  CHECK(ui.animating());
}

TEST_CASE("ui: every scenario renders at tiny and odd sizes without crashing") {
  opz_fixture::SampleWorld w;
  const int sizes[][2] = {{160, 120}, {200, 600}, {536, 240}, {800, 480}};
  for (auto& s : sizes) {
    std::vector<uint16_t> px((size_t)s[0] * s[1]);
    for (int i = 0; i < opz_fixture::scenarioCount(); i++) {
      double now;
      const opz::OpzState& st = w.build(i, &now);
      Ui ui({px.data(), s[0], s[1]});
      ui.update(st, now);
    }
  }
}

TEST_CASE("ui: raw envelope, LFO and send changes move the actual diagram") {
  opz_fixture::SampleWorld world;
  constexpr int w = 536, h = 240;
  const char* const names[] = {"inst_bass_env", "inst_lead_lfo", "inst_lead_send"};
  const int track[] = {4,5,5};
  for (int page = 0; page < 3; ++page) {
    double now = 0;
    opz::OpzState st = world.build(scenarioIndex(names[page]), &now);
    const int t = track[page];
    if (!st.soundValid[t]) st.bank.sound(st.bankAddress.pattern(),t,st.sound[t]);
    st.soundValid[t] = true;
    std::vector<uint16_t> px(w*h);
    Ui ui({px.data(),w,h});
    CHECK(ui.update(st,now));
    const auto before = px;
    st.sound[t][ui.model().params[0].index] = 248;
    CHECK(ui.update(st,now+.025));
    int changed = 0;
    for (int y = 69; y < 186; ++y)
      for (int x = 20; x < 272; ++x)
        if (px[y*w+x] != before[y*w+x]) ++changed;
    CHECK_MESSAGE(changed > 24, names[page]);
  }
}

TEST_CASE("ui: 2/3 downscale averages 1.5x frames and maps dirty rows") {
  std::vector<uint16_t> big(6 * 6, 0xFFFF), small(4 * 4, 0);
  const Framebuffer src{big.data(), 6, 6}, dst{small.data(), 4, 4};
  Dirty d = downscale2of3(src, dst, {0, 6});
  CHECK(d.y0 == 0);
  CHECK(d.y1 == 4);
  for (uint16_t p : small) CHECK(p == 0xFFFF);

  std::fill(big.begin(), big.end(), 0);
  big[0] = 0xF800;  // pure red top-left: 4/9 of output (0, 0), nothing elsewhere
  downscale2of3(src, dst, {0, 1});
  CHECK(small[0] == (14 << 11));
  CHECK(small[1] == 0);
  CHECK(small[4] == 0xFFFF);  // row 1 untouched: source row 0 only feeds output row 0

  CHECK(downscale2of3(src, dst, {4, 5}).y0 == 2);
  CHECK(downscale2of3(src, dst, {4, 5}).y1 == 4);
  CHECK(downscale2of3(src, dst, {0, 4}).y1 == 3);
  CHECK(downscale2of3(src, {small.data(), 3, 4}, {0, 6}).empty());
}

TEST_CASE("ui: 2/3 downscale matches an area-average reference, incremental or full") {
  constexpr int W = 12, H = 8, SW = 18, SH = 12;
  std::vector<uint16_t> big(SW * SH);
  for (int y = 0; y < SH; ++y)
    for (int x = 0; x < SW; ++x)  // asymmetric per channel, so a swapped weight or channel shows up
      big[y * SW + x] = static_cast<uint16_t>(((x * 7 + y * 3) % 32) << 11 | ((x * 5 + y * 11) % 64) << 5 | (x * 13 + y * 2) % 32);
  auto channel = [&](int x, int y, int shift, int mask) { return (big[y * SW + x] >> shift) & mask; };
  auto reference = [&](int X, int Y) {  // each output pixel averages the 1.5 x 1.5 source area it covers
    const int sx = X / 2 * 3 + (X & 1), sy = Y / 2 * 3 + (Y & 1);
    const int wx[2] = {X & 1 ? 1 : 2, X & 1 ? 2 : 1}, wy[2] = {Y & 1 ? 1 : 2, Y & 1 ? 2 : 1};
    int out = 0;
    for (const auto [shift, mask] : {std::pair{11, 31}, std::pair{5, 63}, std::pair{0, 31}}) {
      int sum = 4;
      for (int j = 0; j < 2; ++j)
        for (int i = 0; i < 2; ++i) sum += wy[j] * wx[i] * channel(sx + i, sy + j, shift, mask);
      out |= (sum / 9) << shift;
    }
    return static_cast<uint16_t>(out);
  };
  std::vector<uint16_t> full(W * H, 0), parts(W * H, 0);
  downscale2of3({big.data(), SW, SH}, {full.data(), W, H}, {0, SH});
  for (int y = 0; y < SH; y += 5) downscale2of3({big.data(), SW, SH}, {parts.data(), W, H}, {y, std::min(SH, y + 5)});
  for (int Y = 0; Y < H; ++Y)
    for (int X = 0; X < W; ++X) {
      CHECK(full[Y * W + X] == reference(X, Y));
      CHECK(parts[Y * W + X] == full[Y * W + X]);
    }
  // The last source row only reaches the last output row.
  std::fill(parts.begin(), parts.end(), 0);
  const Dirty d = downscale2of3({big.data(), SW, SH}, {parts.data(), W, H}, {SH - 1, SH});
  CHECK(d.y0 == H - 1);
  CHECK(d.y1 == H);
}

TEST_CASE("XIAO strips reproduce full RGB565 frames including transitions and unchanged bands") {
  std::vector<uint16_t> reference(480 * 255), assembled(reference.size()), strip(480 * 48);
  Ui full({reference.data(), 480, 255});
  Ui tiled({strip.data(), 480, 255}, 48, [](void* dst, int y, Framebuffer src) {
    std::copy_n(src.px, src.width * src.height, static_cast<uint16_t*>(dst) + y * src.width);
  }, assembled.data());
  opz_fixture::SampleWorld world;
  for (int i = 0; i < opz_fixture::scenarioCount(); ++i) {
    double now;
    const auto& state = world.build(i, &now);
    for (double t : {now, now + .04, now + .25, now + .25}) {
      INFO(opz_fixture::scenarioName(i));
      UiModel snapshot;
      buildModel(snapshot, state, t);
      CHECK(full.update(state, t) == tiled.updateModel(snapshot, t));
      CHECK(full.dirty().y0 == tiled.dirty().y0);
      CHECK(full.dirty().y1 == tiled.dirty().y1);
      CHECK(reference == assembled);
    }
  }
}

TEST_CASE("page: assumed SOUND until the OP-Z reports one") {
  opz::OpzState st;
  st.panel.track = 4;
  st.panel.pageKnown = false;
  ui::UiModel m;
  ui::buildModel(m, st, 0.0);
  CHECK(m.page == 0);
  st.panel.pageKnown = true;
  st.panel.page = 2;
  ui::buildModel(m, st, 0.0);
  CHECK(m.page == 2);
}
