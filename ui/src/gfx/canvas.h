// SPDX-License-Identifier: MIT
// 2D drawing over a caller-owned RGB565 framebuffer: clip rectangle, rectangles, lines, anti-aliased
// discs / rings / arcs and bitmap text. Every call is safe for out-of-bounds arguments.
#pragma once
#include "gfx/color.h"
#include "ui/ui.h"

#ifdef OPZ_SOFT_FLOAT_RENDERER
// Native-density renderer: screens lay out at panel size / scale, then rasterize scaled.
// 2/3 for the XIAO C6 (320x170 shows the 480x255 layout); the Cardputer uses 1/2 (240x135 shows 480x270),
// the same layout as the XIAO at 75% size.
#ifndef OPZ_RENDER_SCALE_NUM
#define OPZ_RENDER_SCALE_NUM 2
#endif
#ifndef OPZ_RENDER_SCALE_DEN
#define OPZ_RENDER_SCALE_DEN 3
#endif
constexpr int kRenderNum = OPZ_RENDER_SCALE_NUM, kRenderDen = OPZ_RENDER_SCALE_DEN;
constexpr float kRenderScale = float(kRenderNum) / kRenderDen;
#endif

namespace ui {

struct Rect {
  int x = 0, y = 0, w = 0, h = 0;
  int x1() const { return x + w; }
  int y1() const { return y + h; }
  int cx() const { return x + w / 2; }
  int cy() const { return y + h / 2; }
  Rect inset(int d) const { return {x + d, y + d, w - 2 * d, h - 2 * d}; }
};

enum class Align : uint8_t { Left, Center, Right };

class Canvas {
 public:
  explicit Canvas(Framebuffer fb);

  int width() const { return fb_.width; }
  int height() const { return fb_.height; }
  Rect bounds() const { return {0, 0, fb_.width, fb_.height}; }

  // The clip rectangle is intersected with the framebuffer.
  void setRows(int start, int end);
  void setClip(Rect r);
  void clipLayout(Rect r);  // convert logical layout coordinates to physical pixels
  void resetClip() { setClip(bounds()); }
  Rect clip() const { return {cx0_, cy0_, cx1_ - cx0_, cy1_ - cy0_}; }

  void clear(Color c);
  void px(int x, int y, Color c);
  // Blend `c` over the pixel with coverage a (0..255).
  void blend(int x, int y, Color c, int a);
  Color get(int x, int y) const;

  void fillRect(int x, int y, int w, int h, Color c);
  void fillRect(Rect r, Color c) { fillRect(r.x, r.y, r.w, r.h, c); }
  void frame(Rect r, Color c, int t = 1);  // outline, t px thick, inside r
  void hline(int x, int y, int w, Color c) { fillRect(x, y, w, 1, c); }
  void vline(int x, int y, int h, Color c) { fillRect(x, y, 1, h, c); }
  // Anti-aliased segment with round caps, thickness in px.
  void line(float x0, float y0, float x1, float y1, float thickness, Color c);
#ifdef OPZ_SOFT_FLOAT_RENDERER
  // Reuse scaled glyph coverage across text, icon and readout draws.
  struct GlyphCache {
    struct Entry { const void* glyph; int w, h, offset; };
    Entry entries[96];
    uint8_t masks[16384];
    int count = 0, used = 0;
  } glyphs;
  // Panel coordinates and pen diameter in 1/64 px.
  void strokeQ6(int x0, int y0, int x1, int y1, int diameter, Color ink);
#endif
  void fillCircle(float cx, float cy, float r, Color c, int alpha = 255);
  void ring(float cx, float cy, float r, float thickness, Color c, int alpha = 255);
  // Arc of a ring; angles in radians, 0 = 3 o'clock, clockwise on screen, a0 < a1.
  void arc(float cx, float cy, float r, float thickness, float a0, float a1, Color c);
  void fillRoundRect(Rect r, int radius, Color c);

  // Uppercase labels. The 1x diagnostics use the original 5x7 bitmap.
  void text(int x, int y, const char* s, int scale, Color c, Align a = Align::Left);
  // Light-weight face for readouts. Height is cap height in pixels.
  void display(int x, int y, const char* s, int height, Color c, Align a = Align::Left);
  static int displayWidth(const char* s, int height);
  // OP-Z app icon, `height` px for a letter-height icon; y is its top.
  // 0-15: track icons. kStepIcon + 0-13: step components in OP-Z manual order.
  static constexpr int kStepIcon = 16;
  void icon(int x, int y, int index, int height, Color c, Align a = Align::Left);
  static int iconWidth(int index, int height);
  // Label face at an arbitrary cap height in px (smaller than the standard label scale).
  void small(int x, int y, const char* s, int height, Color c, Align a = Align::Left);
  static int smallWidth(const char* s, int height);
  // Fixed digit cell: use for numbers that must not jitter.
  static int textWidth(const char* s, int scale);
  static int textHeight(int scale) { return 7 * scale; }
  // Longest prefix of s that fits in w (px); returns its length.
  static int fitChars(const char* s, int scale, int w);

 private:
  void radial(float cx, float cy, float outer, float inner, Color c, int alpha, float start = 0, float sweep = 6.2831853f);
  Framebuffer fb_;
  int first_ = 0, end_ = 0;
  int cx0_ = 0, cy0_ = 0, cx1_ = 0, cy1_ = 0;
};

// Deterministic xorshift32 (no wall clock, no rand()).
struct Rng {
  uint32_t s;
  explicit Rng(uint32_t seed) : s(seed ? seed : 0x9E3779B9u) {}
  uint32_t next() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return s; }
  float unit() { return (next() >> 8) * (1.0f / 16777216.0f); }
};

}  // namespace ui
