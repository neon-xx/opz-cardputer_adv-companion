// SPDX-License-Identifier: MIT
// Screens read only UiModel. Each draws a whole frame into the canvas (background already black).
#pragma once
#include "gfx/canvas.h"
#include "theme/theme.h"
#include "ui/model.h"

namespace ui {

enum class ScreenId : uint8_t { Connection, Mixer, Project, Tempo, Tracks, Step, Effects, Master, Perform, Instrument, Count };
const char* screenName(ScreenId s);

struct Scene {
  Canvas& c;
  const UiModel& m;
  const Layout& L;
  double now;
};

void drawScreen(ScreenId id, Scene& s);
void drawKeysOverlay(Scene& s);

// Does this screen need frames even when the model is unchanged?
bool screenAnimates(ScreenId id, const UiModel& m);

void drawConnection(Scene& s);
void drawInstrumentLike(Scene& s, ScreenId id);  // Instrument / Effects / Master / Perform
void drawTracks(Scene& s);
void drawMixer(Scene& s);
void drawProject(Scene& s);
void drawTempo(Scene& s);
void drawStepDetail(Scene& s);

// widgets.cpp
// Top bar geometry is given in C6 panel pixels; panelPx() lands exactly on them through the 3:2 grid.
constexpr int panelPx(int p) { return 3 * p / 2; }
// Top bar titles use the label face at its baked 14 px cap, so the panel draws them 1:1.
constexpr int kHeaderText = panelPx(14);
// Returns the first free x after the title or track icon, in panel pixels.
int drawHeader(Scene& s, const char* title = nullptr);
void drawRecOverlay(Scene& s);
void drawStepStrip(Scene& s, Rect r, int track);
void drawRuler(Canvas& c, int left, int right, int y, int value, Color color, bool centered = false);
void drawParam(Canvas& c, const Layout& l, Rect r, const ParamView& p, Color color, bool touched);
void drawPageIndicator(Canvas& c, int x, int page, const char* name, bool tape);
void drawGraphic(Scene& s, Rect g, int track);
const char* noteName(int note, char* buf);

}  // namespace ui
