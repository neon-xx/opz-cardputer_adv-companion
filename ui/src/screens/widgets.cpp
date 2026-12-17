// SPDX-License-Identifier: MIT
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "screens/screens.h"

namespace ui {

const char* noteName(int note, char* buf) {  // buf: at least 16 bytes
  static const char* nm[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
  if (note < 0) note = 0;
  if (note > 127) note = 127;
  snprintf(buf, 16, "%s%d", nm[note % 12], note / 12 - 1);
  return buf;
}

int drawHeader(Scene& s, const char* title) {
  Canvas& c = s.c;
  const UiModel& m = s.m;
  const int left = 2 * s.L.m / 3;
  if (!title && m.track >= 0) {
    // Icon only, at exactly half its 32 px atlas, centred on the 24 px bar.
    c.icon(panelPx(left), panelPx(4), m.track, panelPx(16), trackColor(m.track));
    return left + (Canvas::iconWidth(m.track, 32) + 1) / 2;
  }
  if (!title) title = "OP-Z";
  c.small(panelPx(left), panelPx(5), title, kHeaderText, pal::kInk);
  return left + Canvas::smallWidth(title, 14);
}

void drawRecOverlay(Scene& s) {
  if (!s.m.recording) return;
  const bool on = ((int)(s.now * 2.0)) % 2 == 0;
  const float cx = s.L.w - s.L.m - 9.0f, cy = 18.0f;
  s.c.ring(cx, cy, 5.0f, 1.45f, pal::kRec);
  if (on) s.c.fillCircle(cx, cy, 3.0f, pal::kRec);
}

// Keyboard piano toast: a bar across the bottom while octave, velocity or the note track just changed.
void drawKeysOverlay(Scene& s) {
  const KeysView& k = s.m.keys;
  if (!k.show) return;
  Canvas& c = s.c;
  const int lab = s.L.lab, th = Canvas::textHeight(lab);
  const int h = th + 16, y = s.L.h - h;
  c.fillRect(0, y - 2, s.L.w, h + 2, pal::kBlack);
  c.hline(0, y - 2, s.L.w, pal::kDim1);
  if (k.usb >= 0) {
    static const char* const kUsb[] = {"HOST FAILED", "READY", "CONNECTED", "OFF (KEY HELD)"};
    c.text(s.L.m, y + 8, "USB MIDI", lab, pal::kInk);
    c.text(s.L.w - s.L.m, y + 8, kUsb[k.usb & 3], lab, k.usb == 2 ? pal::kGreen : k.usb == 1 ? pal::kInk : pal::kWarn,
           Align::Right);
    return;
  }
  if (k.monitor) {
    char left[24], right[24];
    snprintf(left, sizeof left, "MIDI IN CC %u", static_cast<unsigned>(k.monitorCc));
    if (k.monitorOut < 0) snprintf(right, sizeof right, "%u DROPPED", static_cast<unsigned>(k.monitorIn));
    else snprintf(right, sizeof right, "%u TO CH%u: %d", static_cast<unsigned>(k.monitorIn),
                  static_cast<unsigned>(k.monitorChannel) + 1, k.monitorOut);
    c.text(s.L.m, y + 8, left, lab, pal::kInk);
    c.text(s.L.w - s.L.m, y + 8, right, lab, k.monitorOut < 0 ? pal::kWarn : pal::kGreen, Align::Right);
    return;
  }
  if (k.routeToast) {
    c.text(s.L.m, y + 8, "MIDI IN TRACK", lab, pal::kInk);
    c.text(s.L.w - s.L.m, y + 8, k.routeCardputer ? "CARDPUTER" : "OP-Z ACTIVE", lab,
           k.routeCardputer ? pal::kGreen : pal::kWarn, Align::Right);
    return;
  }
  if (k.convertToast) {
    c.text(s.L.m, y + 8, "MIDI IN CC 32-49", lab, pal::kInk);
    c.text(s.L.w - s.L.m, y + 8, k.convert ? "OFFSET TO 2S COMP" : "STRAIGHT THRU", lab,
           k.convert ? pal::kGreen : pal::kWarn, Align::Right);
    return;
  }
  char left[24];
  snprintf(left, sizeof left, "OCT %d  VEL %u", k.octave, static_cast<unsigned>(k.velocity));
  c.text(s.L.m, y + 8, left, lab, pal::kInk);
  c.text(s.L.w - s.L.m, y + 8, trackLabel(k.track), lab, pal::kGreen, Align::Right);
}

// Sequencer strip after the app: numbered cells in groups of four, one dot per step, then the track
// length (step count x step length = sum, in sixteenths) when there is room.
void drawStepStrip(Scene& s, Rect r, int track) {
  if (!kStepStrip || r.h <= 0) return;
  Canvas& c = s.c;
  const TrackView& tv = s.m.tracks[track];
  const int th = Canvas::textHeight(s.L.lab);
  const int rowH = th + 18;
  const int rows = r.w >= 16 * 28 ? 1 : 2, count = 16 / rows;
  const float cell = static_cast<float>(r.w) / count;
  c.hline(r.x, r.y, r.w, pal::kHair);
  for (int i = 0; i < 16; ++i) {
    const int row = i / count, column = i % count;
    const int x0 = r.x + static_cast<int>(column * cell), x1 = r.x + static_cast<int>((column + 1) * cell);
    const int y0 = r.y + row * rowH, cx = (x0 + x1) / 2, cy = y0 + th + 10;
    if (column) c.vline(x0, y0 + (row ? 0 : 1), rowH - (row ? 0 : 1), i % 4 == 0 ? pal::kDim1 : pal::kHair);
    const bool present = s.m.hasPattern && i < tv.stepCount;
    const bool play = present && s.m.playing && tv.playStep == i;
    const StepView& sv = tv.steps[i];
    const bool active = present && sv.on();
    char n[4];
    snprintf(n, sizeof n, "%d", i + 1);
    c.text(cx, y0 + 4, n, s.L.lab, play ? pal::kInk : present ? pal::kDim2 : pal::kHair, Align::Center);
    if (active) c.fillCircle(cx, cy, 3.4f, dim(trackColor(track), 128 + std::min<int>(sv.velocity, 127)));
    else if (present) c.fillCircle(cx, cy, 2.2f, pal::kDim1);
    else c.ring(cx, cy, 1.6f, 1.0f, pal::kHair);
    if (present && sv.lock) c.fillRect(cx - 2, cy + 6, 5, 2, pal::kViolet);
    if (present && sv.component) c.fillRect(cx + 5, cy - 5, 3, 3, pal::kWarn);
    const Rect box{x0 + 1, y0 + 1, x1 - x0 - 1, rowH - 1};
    if (play) c.frame(box, pal::kYellow, 2);
    else if (s.m.held.active && s.m.held.step == i && s.m.track == track) c.frame(box, pal::kWarn);
  }
  const int y = r.y + rows * rowH + 6, sh = 10;  // length line in a smaller face
  c.hline(r.x, y - 6, r.w, pal::kHair);
  if (y + sh > r.y1()) return;
  char b[8];
  auto field = [&](int x, const char* label, int value, Color ink) {
    if (s.m.hasPattern) snprintf(b, sizeof b, "%d", value);
    else snprintf(b, sizeof b, "--");
    c.small(x, y, label, sh, pal::kDim3);
    c.small(x + Canvas::smallWidth(label, sh) + 7, y, b, sh, s.m.hasPattern ? ink : pal::kDim2);
  };
  const int length = tv.stepLength == 0 || tv.stepLength == 10 ? 1 : tv.stepLength == 9 ? 16 : tv.stepLength;
  const bool wide = r.w >= 360;
  field(r.x, wide ? "STEP COUNT" : "COUNT", tv.stepCount, pal::kInk);
  field(r.x + r.w * 2 / 5, wide ? "STEP LENGTH" : "LENGTH", length, pal::kInk);
  snprintf(b, sizeof b, "%d", tv.stepCount * length);
  c.small(r.x1(), y, s.m.hasPattern ? b : "--", sh, s.m.hasPattern ? pal::kOk : pal::kDim2, Align::Right);
  c.small(r.x1() - Canvas::smallWidth(s.m.hasPattern ? b : "--", sh) - 7, y, "SUM", sh, pal::kDim3, Align::Right);
}

void drawRuler(Canvas& c, int left, int right, int y, int value, Color color, bool centered) {
  if (right <= left) return;
  const int mid = centered ? 128 : 0;
  // Plain progress bar: a dim track, filled from 0 (or from the centre when bipolar) to the value.
  const int w = right - left + 1;
  c.fillRect(left, y - 1, w, 2, pal::kHair);
  if (centered) c.vline(left + w / 2, y - 3, 4, pal::kDim1);
  if (value < 0) return;
  const int a = left + w * std::min(value, mid) / 255, b = left + w * std::max(value, mid) / 255;
  c.fillRect(a, y - 1, std::max(2, b - a), 2, color);
}

void drawParam(Canvas& c, const Layout& l, Rect r, const ParamView& p, Color color, bool touched) {
  char value[12];
  if (!p.valid) snprintf(value, sizeof value, "--");
  else if (p.text) snprintf(value, sizeof value, "%s", p.text);
  else snprintf(value, sizeof value, "%02u", static_cast<unsigned>(p.value));
  const int th = Canvas::textHeight(l.lab);
  int height = std::min(28, r.h - 8);
  const auto fits = [&](int h) { return Canvas::displayWidth(value, h) + Canvas::textWidth(p.name, l.lab) + 8 < r.w; };
  while (r.h < 60 && height > 14 && !fits(height)) --height;
  // one row: name left, value right, bar under both; a long name with a long value stacks instead
  if (r.h < 60 && (fits(height) || r.h - th - 13 < 14)) {
    // Narrow panels: shorten the name rather than letting it run into the value.
    char name[16];
    snprintf(name, sizeof name, "%s", p.name);
    for (size_t n = strlen(name); n > 3 && !fits(height); ) {
      name[--n] = 0;
      if (Canvas::displayWidth(value, height) + Canvas::textWidth(name, l.lab) + 8 < r.w) break;
    }
    c.display(r.x1(), r.y, value, height, p.valid ? color : pal::kDim2, Align::Right);
    c.text(r.x, r.y + height - th, name, l.lab, touched ? pal::kInk : pal::kDim3);
    drawRuler(c, r.x, r.x1() - 1, r.y1() - 1, p.valid ? p.value : -1, color, p.bipolar);
    if (touched) c.fillRect(r.x - 6, r.y + height - th, 2, th, color);
    return;
  }
  c.text(r.x, r.y, p.name, l.lab, touched ? pal::kInk : pal::kDim3);
  height = std::min(32, r.h - th - 13);
  while (height > 14 && Canvas::displayWidth(value, height) >= r.w - 1) --height;
  c.display(r.x, r.y + Canvas::textHeight(l.lab) + 3, value, height, p.valid ? color : pal::kDim2);
  drawRuler(c, r.x + 1, r.x1() - 3, r.y1() - 4, p.valid ? p.value : -1, color, p.bipolar);
  if (touched) c.fillRect(r.x - 6, r.y, 2, Canvas::textHeight(l.lab), color);
}

// Page accent follows the OP-Z page LED: SOUND white, ENVELOPE green, LFO purple, SEND yellow, ARP blue (guide 4.3).
static Color pageColor(const char* name) {
  if (!strcmp(name, "SOUND")) return pal::kWhite;
  if (!strcmp(name, "ENVELOPE")) return pal::kGreen;
  if (!strcmp(name, "LFO")) return pal::kViolet;
  if (!strcmp(name, "SEND")) return pal::kYellow;
  if (!strcmp(name, "ARP")) return pal::kBlue;
  return pal::kDim3;
}

// Vertical page marks left of the name: 3 px wide, 3 px apart, as tall as the 14 px caps (panel pixels).
void drawPageIndicator(Canvas& c, int x, int page, const char* name, bool tape) {
  const Color color = pageColor(name);
  const int n = tape ? 2 : 4;
  for (int i = 0; i < n; ++i) {
    const int x0 = panelPx(x + 6 * i);
    c.fillRect(x0, panelPx(5), panelPx(x + 6 * i + 3) - x0, panelPx(19) - panelPx(5), i == page ? color : pal::kDim1);
  }
  c.small(panelPx(x + 6 * n + 3), panelPx(5), name, kHeaderText, color);
}

}  // namespace ui
