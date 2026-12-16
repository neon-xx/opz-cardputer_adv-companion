// SPDX-License-Identifier: MIT
#include "screens/screens.h"

namespace ui {

const char* screenName(ScreenId s) {
  static const char* n[] = {"connection", "mixer", "project", "tempo", "tracks", "step", "effects", "master", "perform", "instrument"};
  return (unsigned)s < (unsigned)ScreenId::Count ? n[(int)s] : "?";
}

bool screenAnimates(ScreenId id, const UiModel& m) {
  using P = opz::ConnectionPhase;
  if (m.recording || m.keys.show) return true;
  switch (id) {
    case ScreenId::Connection:
      return m.phase != P::Disconnected && !(m.phase == P::Connected && m.live && !m.justConnected);
    case ScreenId::Mixer: return m.activity;
    case ScreenId::Instrument: case ScreenId::Effects: case ScreenId::Master: case ScreenId::Perform:
      return m.activity || m.touched >= 0 || (m.track == 10 && m.playing);
    default: return false;
  }
}

void drawScreen(ScreenId id, Scene& s) {
  switch (id) {
    case ScreenId::Connection: drawConnection(s); break;
    case ScreenId::Mixer: drawMixer(s); break;
    case ScreenId::Project: drawProject(s); break;
    case ScreenId::Tempo: drawTempo(s); break;
    case ScreenId::Tracks: drawTracks(s); break;
    case ScreenId::Step: drawStepDetail(s); break;
    default: drawInstrumentLike(s, id); break;
  }
  drawRecOverlay(s);
  drawKeysOverlay(s);
}

}  // namespace ui
