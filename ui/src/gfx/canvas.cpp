// SPDX-License-Identifier: MIT
// The 5x7 glyph art comes from Galax-z DotKit/DotFont.swift (MIT, (c) 2026 Luis Tosado); see font5x7.inc
// and docs/ui.md. Everything else here is original.
#include "gfx/canvas.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace ui {

namespace {
struct GlyphDef { char c; uint8_t rows[7]; };
const GlyphDef kGlyphs[] = {
#include "gfx/font5x7.inc"
};
constexpr int kGlyphCount = sizeof(kGlyphs) / sizeof(kGlyphs[0]);

struct GlyphLut {
  uint8_t index[128];
  GlyphLut() {
    memset(index, 0xFF, sizeof index);
    for (int i = 0; i < kGlyphCount; i++) index[(uint8_t)kGlyphs[i].c] = (uint8_t)i;
  }
};
const GlyphDef* glyphFor(char ch) {
  static const GlyphLut lut;  // thread-safe one-time init (several Ui instances may render concurrently)
  const uint8_t* lutIndex = lut.index;
  unsigned u = (unsigned char)ch;
  if (u >= 'a' && u <= 'z') u -= 32;
  if (u >= 128 || lutIndex[u] == 0xFF) u = '?';
  return lutIndex[u] == 0xFF ? nullptr : &kGlyphs[lutIndex[u]];
}
// Used columns [lo, hi]; digits are tabular (0..4).
void span(const GlyphDef& g, int& lo, int& hi) {
  if (g.c >= '0' && g.c <= '9') { lo = 0; hi = 4; return; }
  int m = 0;
  for (int r = 0; r < 7; r++) m |= g.rows[r];
  lo = 4; hi = 0;
  for (int c = 0; c < 5; c++) if (m & (0x10 >> c)) { if (c < lo) lo = c; hi = c; }
  if (m == 0) { lo = 0; hi = 1; }
}
int clamp255(int v) { return v < 0 ? 0 : (v > 255 ? 255 : v); }

#ifdef OPZ_SOFT_FLOAT_RENDERER
// The C6 has no floating-point unit. Use 1/64 px for the distance field.
// Bounds keep dot products and squared distances within signed 32 bits.
constexpr int unit = 64, half = unit / 2;
int fixed(float v) { return int(v * unit + (v < 0 ? -.5f : .5f)); }
bool inRange(float x, float y) {
  return x >= -32 && x <= 512 && y >= -32 && y <= 288;
}

int root(unsigned v) {
  if (!v) return 0;
  unsigned r = 1u << ((32 - __builtin_clz(v) + 1) / 2);
  for (;;) {
    const unsigned next = (r + v / r) / 2;
    if (next >= r) return int(r);
    r = next;
  }
}

#endif

// Keep the reference layout grid, but rasterize directly at panel density.
inline int pixel(int x) {
#ifdef OPZ_SOFT_FLOAT_RENDERER
  // Round half away from zero: (2x +- 1) / 3 at the C6's 2/3.
  return (2*kRenderNum*x + (x < 0 ? -kRenderDen : kRenderDen)) / (2*kRenderDen);
#else
  return x;
#endif
}

struct AtlasGlyph {
  uint16_t offset;
  int8_t x, y;
  uint8_t w, h, advance;
};
#include "gfx/inter_atlas.inc"
#include "gfx/track_icons.inc"

const AtlasGlyph& atlasGlyph(const AtlasGlyph* glyphs, char ch) {
  if (ch >= 'a' && ch <= 'z') ch -= 'a' - 'A';
  return glyphs[(ch >= ' ' && ch <= 'Z' ? ch : '?') - ' '];
}

int atlasScale(int value, int height, int cap) {
  return (value * height + (value < 0 ? -cap / 2 : cap / 2)) / cap;
}

int atlasWidth(const char* s, int height, int cap, const AtlasGlyph* glyphs) {
  int width = 0;
  if (s) for (; *s; ++s) width += atlasScale(atlasGlyph(glyphs, *s).advance, height, cap);
  return width;
}

bool heroReadout(const char* s, int height) {
  return s && height >= 49 && std::strspn(s,"0123456789-.") == std::strlen(s);
}

int coverageAt(const uint8_t* pixels, const AtlasGlyph& g, int x, int y) {
  const int index = y * g.w + x;
  const uint8_t packed = pixels[g.offset + index / 2];
  return (index & 1 ? packed & 15 : packed >> 4) * 17;
}

void drawAtlas(Canvas& canvas, int x, int y, const char* s, int height, int cap,
               const AtlasGlyph* glyphs, const uint8_t* pixels, Color ink, Align align) {
  if (!s || height <= 0) return;
  const Rect clip = canvas.clip();
  // Integer ratio on the panel: lay glyphs out in atlas texels and box-filter k x k texels per
  // pixel, so every glyph sits on the same pixel grid without per-glyph rounding drift.
  if (const int ph = pixel(height); ph > 0 && cap % ph == 0) {
    const int k = cap / ph;
    int pen = 0;
    for (const char* t = s; *t; ++t) pen += atlasGlyph(glyphs, *t).advance;
    int left0 = pixel(x);
    if (align == Align::Center) left0 -= pen / k / 2;
    else if (align == Align::Right) left0 -= pen / k;
    const int top0 = pixel(y);
    auto floorDiv = [k](int v) { return v >= 0 ? v / k : -((k - 1 - v) / k); };
    for (pen = 0; *s; ++s) {
      const AtlasGlyph& g = atlasGlyph(glyphs, *s);
      const int gx = pen + g.x, fx = floorDiv(gx), fy = floorDiv(g.y);
      const int ox = gx - fx * k, oy = g.y - fy * k;  // texel offset inside the first pixel
      const int left = left0 + fx, top = top0 + fy;
      const int w = (g.w + ox + k - 1) / k, h = (g.h + oy + k - 1) / k;
      pen += g.advance;
      if (left >= clip.x1()) break;
      for (int row = 0; row < h; ++row) {
        if (top + row < clip.y || top + row >= clip.y1()) continue;
        for (int col = 0; col < w; ++col) {
          if (left + col < clip.x || left + col >= clip.x1()) continue;
          int sum = 0;
          for (int dy = 0; dy < k; ++dy) {
            const int sy = row * k + dy - oy;
            if (sy < 0 || sy >= g.h) continue;
            for (int dx = 0; dx < k; ++dx) {
              const int sx = col * k + dx - ox;
              if (sx >= 0 && sx < g.w) sum += coverageAt(pixels, g, sx, sy);
            }
          }
          if (sum) canvas.blend(left + col, top + row, ink, sum / (k * k));
        }
      }
    }
    return;
  }
  const int width = atlasWidth(s, height, cap, glyphs);
  if (align == Align::Center) x -= width / 2;
  else if (align == Align::Right) x -= width;
  for (; *s && pixel(x) < clip.x1(); ++s) {
    const AtlasGlyph& g = atlasGlyph(glyphs, *s);
    const int left = pixel(x + atlasScale(g.x, height, cap));
    const int top = pixel(y + atlasScale(g.y, height, cap));
    const int w = pixel(atlasScale(g.w, height, cap));
    const int h = pixel(atlasScale(g.h, height, cap));
    x += atlasScale(g.advance, height, cap);
    if (w <= 0 || h <= 0 || left + w <= clip.x || left >= clip.x1()) continue;
#ifdef OPZ_SOFT_FLOAT_RENDERER
    auto& cache = canvas.glyphs;
    uint8_t* mask = nullptr;
    bool cached = false;
    if (w*h <= int(sizeof cache.masks)) {
      for (int i = 0; i < cache.count; ++i) {
        const auto& e = cache.entries[i];
        if (e.glyph == &g && e.w == w && e.h == h) {
          mask = cache.masks + e.offset;
          cached = true;
          break;
        }
      }
      if (!cached) {
        if (cache.count == 96 || cache.used + w*h > int(sizeof cache.masks))
          cache.count = cache.used = 0;
        mask = cache.masks + cache.used;
        cache.entries[cache.count++] = {&g,w,h,cache.used};
        cache.used += w*h;
      }
    }
#else
    constexpr uint8_t* mask = nullptr;
    constexpr bool cached = false;
#endif
    for (int row = 0; row < h; ++row) {
      // Populate the entire mask even when this particular draw is clipped.
      if (!mask && (top + row < clip.y || top + row >= clip.y1())) continue;
      if (cached) {
        for (int col = 0; col < w; ++col) {
          const int a = mask[row*w + col];
          if (a) canvas.blend(left + col, top + row, ink, a);
        }
        continue;
      }
      const int yy = (2 * row + 1) * g.h * 128 / h - 128;
      const int sy = yy < 0 ? 0 : yy;
      const int y0 = sy >> 8, y1 = y0 + 1 < g.h ? y0 + 1 : y0;
      const int ty = sy & 255;
      for (int col = 0; col < w; ++col) {
        if (!mask && (left + col < clip.x || left + col >= clip.x1())) continue;
        const int xx = (2 * col + 1) * g.w * 128 / w - 128;
        const int sx = xx < 0 ? 0 : xx;
        const int x0 = sx >> 8, x1 = x0 + 1 < g.w ? x0 + 1 : x0;
        const int tx = sx & 255;
        const int upper = coverageAt(pixels,g,x0,y0)*(256-tx) + coverageAt(pixels,g,x1,y0)*tx;
        const int lower = coverageAt(pixels,g,x0,y1)*(256-tx) + coverageAt(pixels,g,x1,y1)*tx;
        const int coverage = (upper*(256-ty) + lower*ty + 32768) >> 16;
        if (mask) mask[row*w + col] = coverage;
        if (coverage) canvas.blend(left + col, top + row, ink, coverage);
      }
    }
  }
}
}  // namespace

Canvas::Canvas(Framebuffer fb) : fb_(fb) { setRows(0, fb.height); }

void Canvas::setRows(int start, int end) {
  first_ = start;
  end_ = end;
  resetClip();
}

void Canvas::clipLayout(Rect r) {
  setClip({pixel(r.x), pixel(r.y), pixel(r.x1()) - pixel(r.x), pixel(r.y1()) - pixel(r.y)});
}

void Canvas::setClip(Rect r) {
  cx0_ = r.x < 0 ? 0 : r.x;
  cy0_ = r.y < first_ ? first_ : r.y;
  cx1_ = r.x + r.w > fb_.width ? fb_.width : r.x + r.w;
  cy1_ = r.y + r.h > end_ ? end_ : r.y + r.h;
  if (cx1_ < cx0_) cx1_ = cx0_;
  if (cy1_ < cy0_) cy1_ = cy0_;
}

void Canvas::clear(Color c) {
  if (!fb_.px) return;
  const size_t n = (size_t)fb_.width * (end_ - first_);
  for (size_t i = 0; i < n; i++) fb_.px[i] = c;
}

void Canvas::px(int x, int y, Color c) {
  x = pixel(x); y = pixel(y);
  if (x < cx0_ || x >= cx1_ || y < cy0_ || y >= cy1_ || !fb_.px) return;
  fb_.px[(y - first_) * fb_.width + x] = c;
}

Color Canvas::get(int x, int y) const {
  if (x < 0 || y < first_ || x >= fb_.width || y >= end_ || !fb_.px) return 0;
  return fb_.px[(y - first_) * fb_.width + x];
}

void Canvas::blend(int x, int y, Color c, int a) {
  if (x < cx0_ || x >= cx1_ || y < cy0_ || y >= cy1_ || !fb_.px || a <= 0) return;
  uint16_t& p = fb_.px[(y - first_) * fb_.width + x];
  p = a >= 255 ? c : mix(p, c, a + (a >> 7));
}

void Canvas::fillRect(int x, int y, int w, int h, Color c) {
  if (!fb_.px || w <= 0 || h <= 0) return;
  w = std::max(1, pixel(x+w) - pixel(x));
  h = std::max(1, pixel(y+h) - pixel(y));
  x = pixel(x); y = pixel(y);
  int x0 = x < cx0_ ? cx0_ : x, y0 = y < cy0_ ? cy0_ : y;
  int x1 = x + w > cx1_ ? cx1_ : x + w, y1 = y + h > cy1_ ? cy1_ : y + h;
  for (int yy = y0; yy < y1; yy++) {
    uint16_t* row = fb_.px + (yy - first_) * fb_.width;
    for (int xx = x0; xx < x1; xx++) row[xx] = c;
  }
}

void Canvas::frame(Rect r, Color c, int t) {
  fillRect(r.x, r.y, r.w, t, c);
  fillRect(r.x, r.y + r.h - t, r.w, t, c);
  fillRect(r.x, r.y + t, t, r.h - 2 * t, c);
  fillRect(r.x + r.w - t, r.y + t, t, r.h - 2 * t, c);
}

#ifdef OPZ_SOFT_FLOAT_RENDERER
// Walk the major axis. Only pixels within the stroke and its one-pixel
// coverage ramp need blending. Preserve fractional endpoints at joins.
void Canvas::strokeQ6(int x0, int y0, int x1, int y1, int diameter, Color ink) {
  const bool steep = std::abs(y1-y0) > std::abs(x1-x0);
  if (steep) { std::swap(x0,y0); std::swap(x1,y1); }
  if (x1 < x0) { std::swap(x0,x1); std::swap(y0,y1); }
  const int dx = x1-x0, dy = y1-y0;
  const int radius = half + diameter/2;
  const int slope = dx ? dy*16384/dx : 0;
  // Convert vertical offsets to perpendicular distances, once per segment.
  const int norm = 16384*16384 / root(16384*16384 + slope*slope);
  const int pad = (radius*3+1)/2;
  const int first = std::max(steep ? cy0_ : cx0_, (x0-radius)/unit);
  const int end = std::min(steep ? cy1_ : cx1_, (x1+radius)/unit+1);
  for (int x = first; x < end; ++x) {
    const int u = x*unit + half - x0;
    const int center = y0 + ((std::clamp(u,0,dx)*slope + 8192) >> 14);
    for (int y = (center-pad) >> 6; y <= (center+pad) >> 6; ++y) {
      const int v = y*unit + half - y0;
      const int along = u*dx + v*dy;
      int dist;
      if (along <= 0) dist = root(u*u + v*v);
      else if (along >= dx*dx + dy*dy) dist = root((u-dx)*(u-dx) + (v-dy)*(v-dy));
      else dist = (std::abs(v - ((u*slope + 8192) >> 14))*norm + 8192) >> 14;
      if (dist < radius) blend(steep ? y : x, steep ? x : y, ink, (radius-dist)*4);
    }
  }
}
#endif

void Canvas::line(float x0, float y0, float x1, float y1, float th, Color c) {
#ifdef OPZ_SOFT_FLOAT_RENDERER
  constexpr float scale = kRenderScale;
  x0 *= scale; y0 *= scale; x1 *= scale; y1 *= scale;
  if (inRange(x0,y0) && inRange(x1,y1) && th > 0 && th <= 8) {
    strokeQ6(fixed(x0), fixed(y0), fixed(x1), fixed(y1), fixed(th*scale), c);
    return;
  }
  th *= scale;
#endif
  const float hw = th * 0.5f;
  const float pad = hw + 1.0f;
  int bx0 = (int)floorf((x0 < x1 ? x0 : x1) - pad), bx1 = (int)ceilf((x0 > x1 ? x0 : x1) + pad);
  int by0 = (int)floorf((y0 < y1 ? y0 : y1) - pad), by1 = (int)ceilf((y0 > y1 ? y0 : y1) + pad);
  if (bx0 < cx0_) bx0 = cx0_;
  if (by0 < cy0_) by0 = cy0_;
  if (bx1 > cx1_) bx1 = cx1_;
  if (by1 > cy1_) by1 = cy1_;
  const float dx = x1 - x0, dy = y1 - y0, n = dx * dx + dy * dy;
  if (by0 >= by1 || bx0 >= bx1) return;
  // Bound diagonal strokes per scanline before the expensive distance test.
  // The axis-aligned square of radius pad encloses the circular end caps.
  const bool narrow = fabsf(dy) > 4 && fabsf(dx) > 4;
  const float slope = narrow ? dx / dy : 0;
  const float span = pad * (1 + fabsf(slope));
  for (int y = by0; y < by1; y++) {
    int left = bx0, right = bx1;
    if (narrow) {
      const float mid = x0 + (y + .5f - y0) * slope;
      if (mid - span > left) left = (int)floorf(mid - span);
      if (mid + span < right) right = (int)ceilf(mid + span);
    }
    for (int x = left; x < right; x++) {
      const float px_ = x + 0.5f - x0, py_ = y + 0.5f - y0;
      float t = n > 0 ? (px_ * dx + py_ * dy) / n : 0;
      t = t < 0 ? 0 : (t > 1 ? 1 : t);
      const float ex = px_ - dx * t, ey = py_ - dy * t;
      const float d = sqrtf(ex * ex + ey * ey);
      const int a = clamp255((int)((hw + 0.5f - d) * 255.0f));
      if (a) blend(x, y, c, a);
    }
  }
}

void Canvas::fillCircle(float cx, float cy, float r, Color c, int alpha) {
  radial(cx, cy, r, -1, c, alpha);
}

void Canvas::ring(float cx, float cy, float r, float th, Color c, int alpha) {
  radial(cx, cy, r + th * 0.5f, r - th * 0.5f, c, alpha);
}

void Canvas::arc(float cx, float cy, float r, float th, float a0, float a1, Color c) {
  radial(cx, cy, r + th * 0.5f, r - th * 0.5f, c, 255, a0, a1 - a0);
}

void Canvas::radial(float cx, float cy, float ro, float ri, Color c, int alpha, float start, float sweep) {
  constexpr float twoPi = 6.2831853f;
#ifdef OPZ_SOFT_FLOAT_RENDERER
  constexpr float scale = kRenderScale;
  cx *= scale; cy *= scale; ro *= scale; ri *= scale;
  if (sweep >= twoPi && fb_.width <= 480 && fb_.height <= 255 && inRange(cx,cy) &&
      ro >= 0 && ro <= 256 && ri >= -256 && ri <= ro) {
    const int x0 = fixed(cx), y0 = fixed(cy);
    const int outer = fixed(ro) + half, inner = fixed(ri) - half;
    const int min2 = inner > 0 ? inner*inner : 0;
    const int left = std::max(cx0_, (x0-outer)/unit), right = std::min(cx1_, (x0+outer)/unit+1);
    const int top = std::max(cy0_, (y0-outer)/unit), bottom = std::min(cy1_, (y0+outer)/unit+1);
    for (int y = top; y < bottom; ++y) {
      const int dy = y*unit + half - y0;
      for (int x = left; x < right; ++x) {
        const int dx = x*unit + half - x0;
        const int d2 = dx*dx + dy*dy;
        if (d2 < min2 || d2 >= outer*outer) continue;
        const int d = root(d2);
        const int coverage = clamp255(std::min(outer-d, d-inner)*4);
        blend(x, y, c, coverage*alpha/255);
      }
    }
    return;
  }
#endif
  const int x0 = (int)floorf(cx - ro - 1), x1 = (int)ceilf(cx + ro + 1);
  const int y0 = (int)floorf(cy - ro - 1), y1 = (int)ceilf(cy + ro + 1);
  for (int y = y0 < cy0_ ? cy0_ : y0; y < (y1 > cy1_ ? cy1_ : y1); y++)
    for (int x = x0 < cx0_ ? cx0_ : x0; x < (x1 > cx1_ ? cx1_ : x1); x++) {
      const float dx = x + 0.5f - cx, dy = y + 0.5f - cy, d = sqrtf(dx * dx + dy * dy);
      float cov = fminf(ro + 0.5f - d, d - ri + 0.5f);
      if (cov <= 0) continue;
      if (sweep < twoPi) {
        float ang = atan2f(dy, dx) - start;
        ang -= twoPi * floorf(ang / twoPi);
        // Soft end caps by arc distance to the nearer end.
        if (ang > sweep) cov = fminf(cov, 0.5f - fminf(ang - sweep, twoPi - ang) * d);
      }
      blend(x, y, c, clamp255((int)(cov * 255.0f)) * alpha / 255);
    }
}

void Canvas::fillRoundRect(Rect r, int rad, Color c) {
  if (rad * 2 > r.h) rad = r.h / 2;
  if (rad * 2 > r.w) rad = r.w / 2;
  if (rad <= 0) { fillRect(r, c); return; }
  fillRect(r.x + rad, r.y, r.w - 2 * rad, r.h, c);
  fillRect(r.x, r.y + rad, rad, r.h - 2 * rad, c);
  fillRect(r.x + r.w - rad, r.y + rad, rad, r.h - 2 * rad, c);
  const float f = (float)rad;
  fillCircle(r.x + f, r.y + f, f, c);
  fillCircle(r.x + r.w - f, r.y + f, f, c);
  fillCircle(r.x + f, r.y + r.h - f, f, c);
  fillCircle(r.x + r.w - f, r.y + r.h - f, f, c);
}

int Canvas::textWidth(const char* s, int scale) {
  if (scale > 1) return atlasWidth(s, textHeight(scale), kLabelCap, kLabelGlyphs);
  if (!s) return 0;
  int w = 0;
  for (; *s; s++) {
    if (*s == ' ') { w += 3 * scale; continue; }
    const GlyphDef* g = glyphFor(*s);
    if (!g) continue;
    int lo, hi;
    span(*g, lo, hi);
    w += (hi - lo + 2) * scale;
  }
  return w > 0 ? w - scale : 0;
}

int Canvas::fitChars(const char* s, int scale, int w) {
  int n = 0, acc = 0;
  if (!s || scale < 1) return 0;
  if (scale > 1) {
    for (; s[n]; ++n) {
      acc += atlasScale(atlasGlyph(kLabelGlyphs, s[n]).advance, textHeight(scale), kLabelCap);
      if (acc > w) break;
    }
    return n;
  }
  for (; s[n]; n++) {
    int cw;
    if (s[n] == ' ') cw = 3 * scale;
    else { const GlyphDef* g = glyphFor(s[n]); int lo = 0, hi = 4; if (g) span(*g, lo, hi); cw = (hi - lo + 2) * scale; }
    if (acc + cw - scale > w) break;
    acc += cw;
  }
  return n;
}

void Canvas::text(int x, int y, const char* s, int scale, Color c, Align a) {
  if (!s || scale < 1) return;
  if (scale > 1) {
    drawAtlas(*this, x, y, s, textHeight(scale), kLabelCap, kLabelGlyphs, kLabelPixels, c, a);
    return;
  }
  const int w = textWidth(s, scale);
  if (a == Align::Center) x -= w / 2;
  else if (a == Align::Right) x -= w;
  if (pixel(y) >= cy1_ || pixel(y + 7 * scale) <= cy0_ || pixel(x) >= cx1_ || pixel(x + w) <= cx0_) return;
  for (; *s; s++) {
    if (*s == ' ') { x += 3 * scale; continue; }
    const GlyphDef* g = glyphFor(*s);
    if (!g) continue;
    int lo, hi;
    span(*g, lo, hi);
    for (int r = 0; r < 7; r++)
      for (int col = lo; col <= hi; col++)
        if (g->rows[r] & (0x10 >> col)) fillRect(x + (col - lo) * scale, y + r * scale, scale, scale, c);
    x += (hi - lo + 2) * scale;
  }
}

void Canvas::display(int x, int y, const char* s, int height, Color c, Align a) {
  if (heroReadout(s,height)) drawAtlas(*this,x,y,s,height,kHeroCap,kHeroGlyphs,kHeroPixels,c,a);
  else drawAtlas(*this,x,y,s,height,kDisplayCap,kDisplayGlyphs,kDisplayPixels,c,a);
}

int Canvas::displayWidth(const char* s, int height) {
  return heroReadout(s,height) ? atlasWidth(s,height,kHeroCap,kHeroGlyphs)
                             : atlasWidth(s,height,kDisplayCap,kDisplayGlyphs);
}

// Icons reuse the glyph path: icon i is atlas character ' ' + i.
constexpr int kIconCount = sizeof kIconGlyphs / sizeof kIconGlyphs[0];

void Canvas::icon(int x, int y, int index, int height, Color c, Align a) {
  if (index < 0 || index >= kIconCount) return;
  const char s[2] = {static_cast<char>(' ' + index), 0};
  drawAtlas(*this,x,y,s,height,kIconCap,kIconGlyphs,kIconPixels,c,a);
}

int Canvas::iconWidth(int index, int height) {
  if (index < 0 || index >= kIconCount) return 0;
  const char s[2] = {static_cast<char>(' ' + index), 0};
  return atlasWidth(s,height,kIconCap,kIconGlyphs);
}

void Canvas::small(int x, int y, const char* s, int height, Color c, Align a) {
  drawAtlas(*this,x,y,s,height,kLabelCap,kLabelGlyphs,kLabelPixels,c,a);
}

int Canvas::smallWidth(const char* s, int height) { return atlasWidth(s,height,kLabelCap,kLabelGlyphs); }

}  // namespace ui
