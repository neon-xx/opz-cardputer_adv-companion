// SPDX-License-Identifier: MIT
// Original schematic illustrations. Control values and note events drive the geometry.
#include <algorithm>
#include <cmath>
#include "gfx/plot.h"
#include "screens/screens.h"

namespace ui {
namespace {

struct Graphic {
  Plot p;
  const TrackView& track;
  Color accent;
  float hit, age;
  bool known;
  float value(opz::SoundParam id) const { return known ? track.sound[id] / 255.0f : .5f; }
  Color color(Color c) const { return known ? c : dim(c, 80); }
};

void grid(const Plot& p, int columns = 8, int rows = 4) {
  for (int i = 0; i <= columns; ++i) {
    const float x = .06f + .88f * i / columns;
    p.line({x, .10f}, {x, .90f}, pal::kHair);
  }
  for (int i = 0; i <= rows; ++i) {
    const float y = .10f + .80f * i / rows;
    p.line({.06f, y}, {.94f, y}, pal::kHair);
  }
}

void kick(const Graphic& g) {
  const Plot& p = g.p;
  const Point center{.49f, .52f};
  const float spread = .91f + .10f * g.hit;
  const float shift = .03f * (g.value(opz::kP1) - .5f);
  p.line({.06f, .83f}, {.94f, .83f}, pal::kHair);
  p.line({.49f, .10f}, {.49f, .88f}, pal::kHair);
  const Color colors[] = {pal::kOrange, pal::kRec, pal::kViolet, pal::kBlue, pal::kDim1};
  for (int i = 0; i < 5; ++i)
    p.ellipse({center.x + i * .013f, center.y - i * .017f}, (.070f + i*.073f) * spread,
              (.058f + i*.057f) * spread, g.color(colors[i]), i ? 1.15f : 2);
  const float beat = .13f + .15f * g.hit;
  p.stroke({{.06f,.72f},{.21f,.72f},{.25f,.68f},{.30f,.75f},{.33f,.72f - beat},{.39f,.74f},
            {.41f,.59f - beat*.4f},{.44f,.67f},{center.x,center.y}}, g.accent, 1.8f);
  for (const Point pt : {Point{.80f, .24f + shift}, Point{.77f, .69f - shift}}) {
    p.line(center, pt, pal::kDim1);
    p.node(pt, g.color(pal::kBlue), 3.2f, true);
  }
  p.node(center, g.accent, 2.8f);
  p.cross({center.x, .83f}, pal::kDim3, 3.2f);
}

void snare(const Graphic& g) {
  grid(g.p);
  const Point center{.49f,.50f};
  constexpr Color rays[] = {pal::kOrange, pal::kBlue, pal::kViolet, pal::kWhite};
  for (int i = 0; i < 17; ++i) {
    const float t = kTau * i / 17 + .35f * g.value(opz::kP2);
    const float r = .46f + (i*13 % 19) * .022f + .08f*g.hit;
    const Point start{center.x + .052f*cosf(t), center.y + .087f*sinf(t)};
    const Point end{center.x + .38f*r*cosf(t), center.y + .40f*r*sinf(t)};
    const Color c = g.color(rays[i%4]);
    g.p.line(start, end, c, i%3 ? 1.1f : 1.55f);
    if (i%2 == 0) g.p.node(end, c, 2.2f);
  }
  g.p.ellipse(center,.052f,.087f,g.accent,1.35f);
  g.p.node(center,g.accent,2.4f);
}

void percussion(const Graphic& g) {
  grid(g.p);
  Rng rng(341 + (g.known ? g.track.sound[opz::kP1] / 8 : 0));
  const Color colors[] = {pal::kWarn, pal::kGreen, pal::kBlue, pal::kViolet};
  Point last{};
  for (int i = 0; i < 6; ++i) {
    const Point impact{.14f + i*.147f, .25f + .48f * rng.unit() - .04f * g.hit};
    if (i) g.p.line(last, impact, pal::kDim1);
    g.p.line(impact, {impact.x, .90f}, pal::kHair);
    const Color color = g.color(colors[i%4]);
    g.p.node(impact, color, g.p.r.h * (.052f + .012f*i + .014f*g.hit), true);
    g.p.node(impact, color, 2.3f);
    last = impact;
  }
}

void sample(const Graphic& g) {
  grid(g.p);
  const bool reverse = g.known && g.track.sound[opz::kP2] >= 128;
  const float scan = reverse ? 1 - g.age : g.age;
  const float pitch = 5.0f + 12.0f * g.value(opz::kP1);
  for (int i = 0; i < 42; ++i) {
    const float u = static_cast<float>(i) / 41;
    const float x = .07f + .86f*u;
    const float grain = fabsf(sinf(u*pitch)) * .61f + fabsf(sinf(u*25.4f)) * .29f;
    const float h = .07f + .28f * grain * (1.0f - .42f*u);
    const Color c = (i >= 16 && i <= 28) ? pal::kOrange : pal::kBlue;
    g.p.line({x,.5f-h},{x,.5f+h},g.color(c),1.25f);
  }
  for (const float x : {.39f,.66f}) {
    g.p.line({x,.11f},{x,.89f},g.color(pal::kDim3));
    g.p.node({x,.12f},g.color(x < .50f ? pal::kGreen : pal::kOrange),3);
  }
  if (g.age < 1.0f) {
    const float x = .07f + scan*.86f;
    g.p.line({x,.12f},{x,.89f},g.color(pal::kInk),1.5f);
  }
}

void synth(const Graphic& g, bool bass) {
  const Plot& p = g.p;
  const int bands = 8, samples = 56;
  for (int i = 0; i <= 7; ++i) {
    const float x = .04f + i*.107f;
    p.line({x,.89f},{x+.15f,.14f},pal::kHair);
  }
  for (int i = 0; i <= 4; ++i)
    p.line({.04f+i*.0375f,.89f-i*.1875f},{.79f+i*.0375f,.89f-i*.1875f},pal::kHair);
  const float frequency = (bass ? .95f : 1.7f) + .80f*g.value(opz::kP1);
  const float shape = g.value(opz::kP2);
  const float cutoff = g.value(opz::kFilter);
  const float strength = .22f + .045f*g.hit;
  Point marker{};
  for (int z = bands-1; z >= 0; --z) {
    const float depth = static_cast<float>(z)/(bands-1);
    const Color colors[] = {pal::kGreen, pal::kGreen, pal::kBlue, pal::kBlue,
                            pal::kViolet, pal::kDim1, pal::kViolet, pal::kDim1};
    const Color color = g.color(z == 0 && bass ? pal::kBlue : colors[z]);
#ifdef OPZ_SOFT_FLOAT_RENDERER
    // Same 8 x 56 segments and harmonics. Convert to Q14 once per band
    // so the C6 needs no software floating point in the sample loop.
    const int cycles = int(frequency*65536 + .5f), offset = int(depth*1.24f*65536/kTau + .5f);
    const int third = int(.18f*shape*16384 + .5f), fifth = int(.08f*cutoff*16384 + .5f);
    const int gain = int(strength*(1 - depth*.49f)*16384 + .5f);
    const int left = int((.059f + .15f*depth)*16384 + .5f);
    const int base = int((.78f - .50f*depth)*16384 + .5f);
    int priorX = 0, priorY = 0;
    for (int i = 0; i <= samples; ++i) {
      const int phase = cycles*i/samples + offset;
      const int wave = (12124*sineQ14(phase) + third*sineQ14(3*phase) + fifth*sineQ14(5*phase)) >> 14;
      const int taper = 10977 + ((5407*sineQ14(32768*i/samples)) >> 14);
      const int u = left + 12124*i/samples;
      const int v = base + ((((wave*gain) >> 14)*taper) >> 14);
      // Normalized Q14 to panel Q6, including the layout scale (384 at the C6's 2/3).
      constexpr int toQ6 = 256*kRenderDen/kRenderNum;
      const int x = (p.r.x*16384 + u*p.r.w + toQ6/2)/toQ6;
      const int y = (p.r.y*16384 + v*p.r.h + toQ6/2)/toQ6;
      if (i) p.c.strokeQ6(priorX, priorY, x, y, z ? 48 : 83, color);
      if (z == 0 && i == 38) marker = {u/16384.0f, v/16384.0f};
      priorX = x; priorY = y;
    }
#else
    Point prior{};
    for (int i = 0; i <= samples; ++i) {
      const float u = i / static_cast<float>(samples);
      const float phase = kTau * frequency * u + depth * 1.24f;
      const float harmonic = .18f * shape * sinf(3*phase) + .08f * cutoff * sinf(5*phase);
      const float wave = (.74f*sinf(phase) + harmonic) * strength * (1 - depth*.49f);
      const float taper = .67f + .33f*sinf(u * kTau/2);
      const Point next{.059f + .74f*u + .15f*depth, .78f - .50f*depth + wave*taper};
      if (i) p.line(prior, next, color, z ? 1.12f : 1.95f);
      if (z == 0 && i == 38) marker = next;
      prior = next;
    }
#endif
  }
  const Color markerColor = g.color(bass ? pal::kBlue : pal::kGreen);
  p.line(marker,{marker.x,.94f},dim(markerColor,130));
  p.node(marker,markerColor,5,true);
  p.node(marker,markerColor,2.1f);
  p.cross({marker.x,.94f},markerColor);
}

// No programmed steps (the usual case: the arp plays held keys). Draw a schematic run from the ARP page:
// speed sets the note count, range the octave levels, pattern the direction. The bucket mapping is ours,
// not a decoded OP-Z table.
void arpSchematic(const Graphic& g) {
  const int count = 4 + static_cast<int>(g.value(opz::kLfoDepth) * 12.0f + .5f);
  const int levels = 1 + std::min(3, static_cast<int>(g.value(opz::kLfoShape) * 4.0f));
  // Same six bands as the PATTERN label: manual, up, down, up/down, down/up, random.
  const int pattern = std::min(5, static_cast<int>(g.value(opz::kLfoSpeed) * 6.0f));
  const int span = levels * 3;  // three chord tones per octave
  const int active = g.age < 1.5f ? g.track.noteValue % count : -1;
  Point last{};
  for (int i = 0; i < count; ++i) {
    int k = i % span;
    const int c = i % (2 * span - 2 > 0 ? 2 * span - 2 : 1), bounce = c < span ? c : 2 * span - 2 - c;
    if (pattern == 2) k = span - 1 - k;
    else if (pattern == 3) k = bounce;
    else if (pattern == 4) k = span - 1 - bounce;
    else if (pattern == 5) k = (i * 7 + 3) % span;  // fixed scramble: drawn, not played
    const float rel = span > 1 ? static_cast<float>(k) / (span - 1) : .5f;
    const Point pt{.08f + .84f * i / std::max(1, count - 1), .81f - .64f * rel};
    if (i) g.p.line(last, pt, g.color(g.accent), 1.5f);
    g.p.line(pt, {pt.x, .90f}, pal::kHair);
    const bool on = i == active;
    g.p.node(pt, on ? pal::kGreen : g.color(pal::kInk), on ? 4.4f : 2.6f, !on);
    last = pt;
  }
  for (int o = 1; o < levels; ++o) {  // octave guides
    const float y = .81f - .64f * (3.0f * o - .5f) / std::max(1, span - 1);
    g.p.line({.06f, y}, {.94f, y}, pal::kDim1);
  }
}

void arp(const Graphic& g, bool bankKnown) {
  grid(g.p);
  Point last{};
  bool first = true;
  bool programmed = false;
  for (int i = 0; bankKnown && i < g.track.stepCount; ++i) programmed |= g.track.steps[i].on();
  if (!programmed) { arpSchematic(g); return; }
  int lo = 127, hi = 0;
  for (int i = 0; i < g.track.stepCount; ++i) {
    const auto& step = g.track.steps[i];
    if (!step.on()) continue;
    lo = std::min<int>(lo,step.low);
    hi = std::max<int>(hi,step.low);
  }
  const int range = std::max(12,hi-lo);
  for (int i = 0; i < g.track.stepCount; ++i) {
    const auto& step = g.track.steps[i];
    if (!step.on()) continue;
    const float relative = .5f + (step.low - .5f*(lo+hi))/range;
    const Point pt{.08f + .84f*i/15, .81f - .64f*relative};
    const bool active = g.age < 1.5f && step.low == g.track.noteValue;
    if (!first) g.p.line(last, pt, g.accent, 1.7f);
    g.p.line(pt,{pt.x,.90f},pal::kDim1);
    g.p.node(pt,active ? pal::kGreen : pal::kInk,active ? 4.4f : 3.2f,!active);
    first = false;
    last = pt;
  }
}

void chord(const Graphic& g) {
  grid(g.p);
  const int voices = std::min<int>(4, g.track.heldNotes);
  constexpr Color colors[] = {pal::kBlue, pal::kViolet, pal::kGreen, pal::kWhite};
  for (int i = 0; i < 4; ++i) {
    const float x = .09f + .14f*i, y = .79f - .16f*i;
    const float width = .20f + (voices > i ? .12f*g.hit : .05f);
    const Color c = g.color(voices > i || i < 3 ? colors[i] : pal::kDim1);
    g.p.stroke({{x,y},{x+width,y},{x+width+.13f,y-.14f},{.84f,y-.14f}},c,1.65f);
    g.p.node({.84f,y-.14f},c,3.3f,voices <= i);
  }
}

void fx(const Graphic& g, bool second) {
  const Plot& p = g.p;
  p.line({.06f,.80f},{.94f,.80f},pal::kDim1);
  if (!second) {
    const float spacing = .13f + .039f*g.value(opz::kP1);
    const float height = .37f + .38f*g.value(opz::kP2);
    for (int i = 0; i < 5; ++i) {
      const float x = .08f + spacing*i, h = height*(1 - .16f*i);
      const Color colors[] = {pal::kGreen,pal::kBlue,pal::kViolet,pal::kDim1,pal::kDim1};
      p.curve({x,.80f},{x+spacing*.27f,.80f-h},{x+spacing*.62f,.80f-h},{x+spacing*.9f,.80f},
              g.color(colors[i]),i ? 1.25f : 1.85f);
    }
    p.node({.08f,.80f},g.accent,2.8f);
  } else {
    const float y = .49f + .23f*g.value(opz::kP1), width = .14f + .19f*g.value(opz::kP2);
    p.stroke({{.06f,y},{.36f,y}},g.color(pal::kInk),1.4f);
    p.curve({.36f,y},{.36f+width,y},{.44f,.20f},{.70f,.20f},g.color(pal::kBlue),1.8f);
    p.curve({.36f,y},{.36f+width,y},{.44f,.82f},{.70f,.82f},g.color(pal::kViolet),1.8f);
    p.stroke({{.70f,.20f},{.92f,.20f}},g.color(pal::kBlue),1.8f);
    p.stroke({{.70f,.82f},{.92f,.82f}},g.color(pal::kViolet),1.8f);
    p.node({.36f,y},g.accent,3.2f);
    p.node({.92f,.20f},g.color(pal::kBlue),3.2f,true);
    p.node({.92f,.82f},g.color(pal::kViolet),3.2f,true);
  }
}

void tape(const Graphic& g, double now, bool playing) {
  const auto& p = g.p;
  const float ratio = std::min<float>(p.r.w * .15f, p.r.h * .31f);
  p.line({.08f,.78f},{.92f,.78f},pal::kDim1);
  for (int i = 0; i < 2; ++i) {
    const Point hub{.28f + .44f*i,.48f};
    const Point px = p.pixel(hub);
    const float radius = ratio * (i ? 1.0f : .81f);
    const Color tint = g.color(i ? pal::kWarn : pal::kBlue);
    p.c.ring(px.x,px.y,radius,1.4f,tint);
    p.c.ring(px.x,px.y,radius*.79f,1,pal::kDim1);
    p.c.ring(px.x,px.y,radius*.41f,1.1f,tint);
    p.c.ring(px.x,px.y,radius*.16f,1.2f,pal::kInk);
    const float rotation = playing ? static_cast<float>(fmod(now * (1.3f + 1.8f*g.value(opz::kP1)), kTau)) : 0;
    for (int j = 0; j < 3; ++j) {
      const float t = rotation + j*kTau/3;
      p.c.line(px.x + cosf(t)*radius*.44f,px.y + sinf(t)*radius*.44f,
               px.x + cosf(t)*radius*.69f,px.y + sinf(t)*radius*.69f,1.2f,tint);
    }
  }
  p.node({.50f,.78f},g.color(pal::kOrange),3.1f);
}

void master(const Graphic& g) {
  const auto& p = g.p;
  grid(p);
  const float cutoff = .22f + .57f*g.value(opz::kFilter);
  const float resonance = .05f + .26f*g.value(opz::kResonance);
  const Point peak{cutoff,.48f-resonance};
  const float fall = .18f + .09f*g.value(opz::kP2);
  p.curve({.07f,.71f},{peak.x*.67f,.71f},{peak.x*.73f,peak.y},peak,g.color(pal::kBlue),2.0f);
  p.curve(peak,{peak.x+.07f,peak.y},{peak.x+.04f,.59f},{std::min(.89f,peak.x+fall),.66f},g.color(pal::kBlue),2.0f);
  p.curve({std::min(.89f,peak.x+fall),.66f},{.91f,.66f},{.90f,.83f},{.94f,.86f},g.color(pal::kBlue),2.0f);
  p.line(peak,{cutoff,.90f},pal::kDim1);
  p.node(peak,g.color(pal::kGreen),4.3f,true);
}

void perform(const Graphic& g) {
  const int note = g.age < 99 ? g.track.noteValue : -1;
  for (int y = 0; y < 2; ++y) {
    for (int x = 0; x < 12; ++x) {
      const Point p{.06f + .08f*x,.32f + .36f*y};
      const bool hot = note >= 0 && x == note % 12 && y == ((note/12)&1);
      const Color c = hot ? pal::kViolet : x % 4 == 0 ? pal::kBlue : pal::kDim1;
      const float r = .029f;
      g.p.stroke({{p.x-r,p.y},{p.x-r*.55f,p.y-.074f},{p.x+r*.55f,p.y-.074f},
                  {p.x+r,p.y},{p.x+r*.55f,p.y+.074f},{p.x-r*.55f,p.y+.074f},{p.x-r,p.y}},c,hot ? 1.9f : 1.15f);
      g.p.node(p,c,hot ? 3.3f : 1.7f);
    }
  }
}

void module(const Graphic& g) {
  grid(g.p);
  constexpr opz::SoundParam params[] = {opz::kP1,opz::kP2,opz::kFilter,opz::kResonance};
  for (int i = 0; i < 4; ++i) {
    const float y = .18f + .21f*i, x = .14f + .75f*g.value(params[i]);
    const Color c = g.color(pal::kEnc[i]);
    g.p.line({.07f,y},{x,y},c,1.6f);
    g.p.node({x,y},c,4,true);
  }
}

void lights(const Graphic& g) {
  grid(g.p,12,4);
  for (int y = 0; y < 4; ++y) {
    for (int x = 0; x < 12; ++x) {
      const bool bright = (x*3 + y) % 7 < 3;
      const Color c = bright ? g.color(pal::kEnc[y]) : pal::kDim1;
      g.p.node({.096f + x*.0735f,.20f + y*.20f},c,bright ? 3.3f : 1.5f,!bright);
    }
  }
}

void motion(const Graphic& g) {
  const Plot& p = g.p;
  grid(p);
  const Color c = g.color(pal::kBlue);
  const float shift = .12f*(g.value(opz::kP1)-.5f);
  const Point a{.22f,.33f}, b{.48f+shift,.10f}, d{.80f,.32f}, e{.54f+shift,.55f};
  const Point f{a.x,a.y+.31f}, h{b.x,b.y+.31f}, j{d.x,d.y+.31f}, k{e.x,e.y+.31f};
  p.stroke({a,b,d,e,a,f,h,j,k,f},c,1.45f);
  p.line(e,k,c,1.45f);
  p.line(d,j,c,1.45f);
  p.line(b,h,c,1.45f);
  p.node(h,g.color(pal::kGreen),3.5f);
  p.node(e,g.color(pal::kInk),2.9f,true);
}

}  // namespace

void drawGraphic(Scene& s, Rect r, int track) {
  if (track < 0 || static_cast<unsigned>(track) >= opz::kTracks || r.w < 26 || r.h < 25) return;
  const Rect previous = s.c.clip();
  s.c.clipLayout(r);
  const TrackView& tv = s.m.tracks[track];
  const float age = tv.noteAge == 255 ? 99.0f : tv.noteAge / 20.0f;
  const float hit = age < 1.5f ? expf(-age * 3.2f) : 0.0f;
  const Color accent = tv.soundKnown ? trackColor(track) : dim(trackColor(track), 80);
  const Graphic g{{s.c, r.inset(3)},tv,accent,hit,age,tv.soundKnown};
  switch (track) {
    case 0: kick(g); break;
    case 1: snare(g); break;
    case 2: percussion(g); break;
    case 3: sample(g); break;
    case 4: case 5: synth(g,track == 4); break;
    case 6: arp(g,s.m.hasPattern); break;
    case 7: chord(g); break;
    case 8: case 9: fx(g,track == 9); break;
    case 10: tape(g,s.now,s.m.playing); break;
    case 11: master(g); break;
    case 12: perform(g); break;
    case 13: module(g); break;
    case 14: lights(g); break;
    case 15: motion(g); break;
  }
  s.c.setClip(previous);
}

}  // namespace ui
