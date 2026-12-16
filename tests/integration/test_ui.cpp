// SPDX-License-Identifier: MIT
// The UI layer on top of a live Companion <-> virtual OP-Z session.
#include "support.h"

using namespace opz::sim;

namespace {
void connect(opz_desktop::Session& session) {
  session.rig().link().linkUp(0);
  session.step(14);
  REQUIRE(session.state().phase == opz::ConnectionPhase::Connected);
}
size_t litPixels(const std::vector<uint16_t>& px) {
  size_t n = 0;
  for (uint16_t p : px) n += p != 0;
  return n;
}
}  // namespace

TEST_CASE("ui: renders the connection screen, then the instrument screen, into a 536x240 framebuffer") {
  opz_desktop::SessionConfig sc;
  opz_desktop::Session session(sc);
  session.rig().link().linkUp(0);
  session.step(1.0);
  CHECK(std::string(session.ui().screenName()) == "connection");
  CHECK(session.renders() >= 1);
  size_t connectionPixels = litPixels(session.pixels());
  CHECK(connectionPixels > 100);
  session.step(14);
  CHECK(std::string(session.ui().screenName()) == "instrument");
  CHECK(session.model().live);
  CHECK(session.model().page == 0);  // no $06 yet: SOUND assumed
  CHECK(litPixels(session.pixels()) > 100);
  // Ui::update contract: true when something visible changed, false when idle
  ui::Ui& u = session.ui();
  double now = session.now();
  bool first = u.update(session.state(), now + 10);
  (void)first;
  bool idle = u.update(session.state(), now + 20);
  CHECK_FALSE(idle);
  CHECK_FALSE(u.animating());
  session.dev().selectTrack(6);
  session.dev().setPage(0);
  session.step(session.now() + 0.3);
  uint32_t r = session.renders();
  session.dev().turnKnob(6, 0, 77);
  session.step(session.now() + 0.3);
  CHECK(session.renders() > r);
}

TEST_CASE("ui: routed screen follows the track type and the held keys") {
  opz_desktop::Session session{opz_desktop::SessionConfig()};
  connect(session);
  auto settle = [&](double s = 1.5) { session.step(session.now() + s); };
  auto& d = session.dev();
  settle(3);
  d.selectTrack((int)opz::TrackId::Fx1);
  settle();
  CHECK(std::string(session.ui().screenName()) == "effects");
  d.selectTrack((int)opz::TrackId::Master);
  settle();
  CHECK(std::string(session.ui().screenName()) == "master");
  d.selectTrack((int)opz::TrackId::Perform);
  settle();
  CHECK(std::string(session.ui().screenName()) == "perform");
  d.selectTrack((int)opz::TrackId::Lead);
  settle();
  CHECK(std::string(session.ui().screenName()) == "instrument");
  d.holdKey(PanelKey::Mixer, true);
  settle(0.3);
  CHECK(std::string(session.ui().screenName()) == "mixer");
  d.holdKey(PanelKey::Project, true);  // mixer wins over project
  settle(0.3);
  CHECK(std::string(session.ui().screenName()) == "mixer");
  d.holdKey(PanelKey::Mixer, false);
  settle(0.3);
  CHECK(std::string(session.ui().screenName()) == "project");
  d.holdKey(PanelKey::Project, false);
  d.holdKey(PanelKey::Tempo, true);
  settle(0.3);
  CHECK(std::string(session.ui().screenName()) == "tempo");
  d.holdKey(PanelKey::Tempo, false);
  d.holdKey(PanelKey::Screen, true);
  settle(0.3);
  CHECK(std::string(session.ui().screenName()) == "tracks");
  d.holdKey(PanelKey::Screen, false);
  settle(2);
  CHECK(std::string(session.ui().screenName()) == "instrument");  // lingers 0.6 s, then returns
  d.holdStep(3);
  settle(0.3);
  CHECK(std::string(session.ui().screenName()) == "instrument");  // a tap never opens Step
  settle(1.4);
  CHECK(std::string(session.ui().screenName()) == "step");
  CHECK(session.model().held.active);
  CHECK(session.model().held.step == 3);
  d.holdStep(-1);
  settle(2);
  CHECK(std::string(session.ui().screenName()) == "instrument");
}

TEST_CASE("ui: a dropped link leaves the instrument screens; reconnect brings them back") {
  opz_desktop::Session session{opz_desktop::SessionConfig()};
  connect(session);
  session.step(session.now() + 2);
  CHECK(std::string(session.ui().screenName()) == "instrument");
  session.rig().link().linkDown(session.now());
  session.step(session.now() + 1.5);
  CHECK(std::string(session.ui().screenName()) == "connection");
  CHECK_FALSE(session.model().live);
  session.rig().link().linkUp(session.now());
  session.step(session.now() + 25);
  CHECK(session.state().phase == opz::ConnectionPhase::Connected);
  CHECK(std::string(session.ui().screenName()) == "instrument");
  CHECK(session.model().live);
  CHECK(session.model().page == 0);  // no $06 yet: SOUND assumed
}

TEST_CASE("ui: model mirrors the replica (selection, page, parameters, mixer level, mutes, notes)") {
  opz_desktop::Session session{opz_desktop::SessionConfig()};
  connect(session);
  auto& d = session.dev();
  d.selectTrack(4);
  d.turnKnob(4, opz::kLevel, 99);  // page 4 LEVEL: what the mixer shows (and the screen follows to that page)
  d.setPage(0);
  d.turnKnob(4, 0, 222);
  d.mute(0, 2);
  session.step(session.now() + 2);
  const ui::UiModel& m = session.model();
  CHECK(m.track == 4);
  CHECK(m.page == 0);
  CHECK(m.tracks[4].soundKnown);
  CHECK(m.tracks[4].sound[0] == 222);
  CHECK(m.params[0].valid);
  CHECK(m.params[0].value == 222);
  CHECK(m.tracks[4].levelKnown);
  CHECK(m.tracks[4].level == 99);
  CHECK(m.tracks[0].muted);
  CHECK(m.tracks[0].steps[0].on());
  CHECK(m.tracks[7].steps[0].notes == 4);  // the chord
  CHECK(m.tempoKnown);
  CHECK(m.tempo == 124);
  d.sendNote(4, 40, 100, 1.0);
  session.step(session.now() + 0.4);
  CHECK(session.model().tracks[4].noteAge < 255);
  d.sendRaw({0xFA});
  session.step(session.now() + 0.1);
  CHECK(session.model().playing);
  d.sendRaw({0xFC});
  session.step(session.now() + 0.1);
  CHECK_FALSE(session.model().playing);
}

TEST_CASE("ui: other framebuffer sizes render without trouble") {
  for (auto wh : {std::pair<int, int>{368, 448}, {600, 450}, {160, 120}, {536, 240}}) {
    opz_desktop::SessionConfig sc;
    sc.width = wh.first;
    sc.height = wh.second;
    opz_desktop::Session session(sc);
    session.rig().link().linkUp(0);
    session.step(14);
    CHECK(session.state().phase == opz::ConnectionPhase::Connected);
    CHECK(session.renders() >= 2);
    CHECK(litPixels(session.pixels()) > 50);
    session.dev().holdKey(PanelKey::Mixer, true);
    session.dev().play();
    session.step(session.now() + 2);
    CHECK(std::string(session.ui().screenName()) == "mixer");
  }
}
