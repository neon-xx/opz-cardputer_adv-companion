// SPDX-License-Identifier: MIT
#include "ui/ui.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include "router/router.h"
#include "screens/screens.h"
#include "ui/model.h"

namespace ui {

namespace {
constexpr int kBand = 8;
constexpr int kMaxBands = 512;  // up to 4096 rows
[[maybe_unused]] uint32_t fnv(const uint16_t* p, size_t n) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < n; i++) { h ^= p[i] & 0xFF; h *= 16777619u; h ^= p[i] >> 8; h *= 16777619u; }
  return h;
}
}  // namespace

struct Ui::Impl {
  Framebuffer fb;
  Canvas canvas;
  int stripRows;
  StripSink sink = nullptr;
  void* context = nullptr;
  Layout layout;
  UiModel model;
  Router router;
  Diagnostics diag;
  uint32_t lastHash = 0;
  int lastFade = 256;
  ScreenId lastScreen = ScreenId::Count;
  bool needFirst = true;
  bool anim = false;
  Dirty dirty;
#ifdef OPZ_SOFT_FLOAT_RENDERER
  Dirty rects[48];
  int rectCount = 0;
  void addRun(int left, int top, int right, int bottom) {
    // Join vertically identical spans. Fall back to the bounding box if
    // unusually fragmented damage would require too many SPI transactions.
    if (rectCount < 0) return;
    for (int i = rectCount - 1; i >= 0; --i) {
      auto& d = rects[i];
      if (d.y1 == top && d.x0 == left && d.x1 == right) {
        d.y1 = bottom;
        return;
      }
    }
    if (rectCount == 48) rectCount = -1;
    else rects[rectCount++] = {top, bottom, left, right};
  }
#endif
  uint32_t bands[kMaxBands] = {};
  int bandCount = 0;
  explicit Impl(Framebuffer f) : fb(f), canvas(f), stripRows(f.height), layout(makeLayout(f.width, f.height)) {
#ifdef OPZ_SOFT_FLOAT_RENDERER
    // Lay out at panel size / render scale, then rasterize scaled. Only coordinates scale.
    layout = makeLayout(f.width * kRenderDen / kRenderNum, f.height * kRenderDen / kRenderNum);
#endif
    bandCount = (f.height + kBand - 1) / kBand;
    if (bandCount > kMaxBands) bandCount = kMaxBands;
  }
};

Ui::Ui(Framebuffer fb) : impl_(new Impl(fb)) {}
Ui::Ui(Framebuffer fb, int rows, StripSink sink, void* context) : Ui(fb) {
  assert(rows > 0 && rows % kBand == 0 && sink);
  impl_->stripRows = rows;
  impl_->sink = sink;
  impl_->context = context;
}
Ui::~Ui() { delete impl_; }

const UiModel& Ui::model() const { return impl_->model; }
const char* Ui::screenName() const { return ui::screenName(impl_->router.current()); }
Dirty Ui::dirty() const { return impl_->dirty; }
const Dirty* Ui::dirtyRects(int& count) const {
#ifdef OPZ_SOFT_FLOAT_RENDERER
  if (impl_->rectCount > 0) {
    count = impl_->rectCount;
    return impl_->rects;
  }
#endif
  count = impl_->dirty.empty() ? 0 : 1;
  return &impl_->dirty;
}
bool Ui::animating() const { return impl_->anim; }
void Ui::setDiagnostics(const Diagnostics& d) { impl_->diag = d; }

bool Ui::update(const opz::OpzState& s, double now) {
  buildModel(impl_->model, s, now);
  return updateModel(impl_->model, now);
}

bool Ui::updateModel(const UiModel& model, double now) {
  Impl& I = *impl_;
  I.dirty = Dirty();
#ifdef OPZ_SOFT_FLOAT_RENDERER
  I.rectCount = 0;
#endif
  if (!I.fb.px || I.fb.width < 16 || I.fb.height < 16) return false;
  if (&model != &I.model) std::memcpy(&I.model, &model, sizeof model);
  const ScreenId id = I.router.pick(I.model, now);
  const int fade = I.router.fade(now);
  const bool anim = screenAnimates(id, I.model) || I.router.busy(now);
  I.anim = anim;

  uint32_t h = hashModel(I.model);
  h = (h ^ (uint32_t)id) * 16777619u;
  if (I.diag.enabled) {
    h = (h ^ (uint32_t)(I.diag.frameMs * 10) ^ (uint32_t)(I.diag.fps * 10) << 8 ^ I.diag.blePackets) * 16777619u;
  }
  const bool changed = I.needFirst || h != I.lastHash || fade != I.lastFade || id != I.lastScreen;
  if (!changed && !anim) return false;
  I.lastHash = h;
  I.lastFade = fade;
  I.lastScreen = id;

  int y0 = -1, y1 = -1;
#ifdef OPZ_SOFT_FLOAT_RENDERER
  int x0 = I.fb.width, x1 = 0;
#endif
  for (int start = 0; start < I.fb.height; start += I.stripRows) {
    const int end = std::min(start + I.stripRows, I.fb.height);
    Canvas& c = I.canvas;
    c.setRows(start, end);
    c.clear(pal::kBlack);
    Scene sc{c, I.model, I.layout, now};
    drawScreen(id, sc);

    if (I.diag.enabled) {
      char b[64];
      snprintf(b, sizeof b, "%.0f FPS  %.1f MS  BLE %u", I.diag.fps, I.diag.frameMs, (unsigned)I.diag.blePackets);
      c.text(I.layout.w - 12, I.layout.h - 10, b, 1, pal::kDim2, Align::Right);
    }
    if (fade < 256) {
      const size_t n = (size_t)I.fb.width * (end - start);
      for (size_t i = 0; i < n; i++) I.fb.px[i] = dim(I.fb.px[i], fade);
    }

    // dirty rows: hash 8-row bands against the previous frame
#ifdef OPZ_SOFT_FLOAT_RENDERER
    // 20 x 22 tiles fit in the existing hash array, including the final two rows.
    constexpr int tile = 16;
    const int columns = (I.fb.width + tile - 1) / tile;
    assert(columns * I.bandCount <= kMaxBands);
    for (int y = start; y < end; y += kBand) {
      const int bottom = std::min(y + kBand, end);
      int left = -1, last = 0;
      for (int x = 0; x < I.fb.width; x += tile) {
        const int right = std::min(x + tile, I.fb.width);
        uint32_t hash = 2166136261u;
        for (int row = y; row < bottom; ++row) {
          const uint16_t* p = I.fb.px + (row - start) * I.fb.width + x;
          for (int i = 0; i < right - x; ++i) hash = (hash ^ p[i]) * 16777619u;
        }
        auto& old = I.bands[(y / kBand) * columns + x / tile];
        if (!I.needFirst && old == hash) continue;
        old = hash;
        // A short gap costs less to send than starting a new SPI window.
        if (left >= 0 && x - last > 2*tile) {
          I.addRun(left, y, last, bottom);
          left = -1;
        }
        if (left < 0) left = x;
        last = right;
        x0 = std::min(x0, x);
        x1 = std::max(x1, right);
        if (y0 < 0) y0 = y;
        y1 = bottom;
      }
      if (left >= 0) I.addRun(left, y, last, bottom);
    }
#else
    bool changedStrip = false;
    for (int b = start / kBand; b < I.bandCount && b * kBand < end; b++) {
      const int ya = b * kBand, yb = ya + kBand > I.fb.height ? I.fb.height : ya + kBand;
      const uint32_t bh = fnv(I.fb.px + (size_t)(ya - start) * I.fb.width, (size_t)(yb - ya) * I.fb.width);
      if (I.needFirst || bh != I.bands[b]) {
        changedStrip = true;
        I.bands[b] = bh;
        if (y0 < 0) y0 = ya;
        y1 = yb;
      }
    }
    if (changedStrip && I.sink) I.sink(I.context, start, {I.fb.px, I.fb.width, end - start});
#endif
  }
  I.needFirst = false;
  if (y0 >= 0) I.dirty = {y0, y1};
#ifdef OPZ_SOFT_FLOAT_RENDERER
  if (y0 >= 0) { I.dirty.x0 = x0; I.dirty.x1 = x1; }
#endif
  return !I.dirty.empty();
}

Dirty downscale2of3(const Framebuffer& src, const Framebuffer& dst, Dirty rows) {
  if (src.width * 2 != dst.width * 3 || src.height * 2 != dst.height * 3 || rows.empty()) return {};
  // Output pixel 2k covers input 3k fully and half of 3k+1; output 2k+1 the other half and 3k+2.
  // Per-axis weights (2, 1) or (1, 2), so the 2x2 tap weights sum to 9.
  Dirty out{std::max(0, rows.y0 * 2 / 3), std::min(dst.height, (rows.y1 * 2 + 2) / 3)};
  for (int y = out.y0; y < out.y1; ++y) {
    const int sy = y / 2 * 3 + (y & 1), wy0 = y & 1 ? 1 : 2;
    const uint16_t* r0 = src.px + (size_t)sy * src.width;
    const uint16_t* r1 = r0 + src.width;
    uint16_t* o = dst.px + (size_t)y * dst.width;
    for (int x = 0; x < dst.width; ++x) {
      const int sx = x / 2 * 3 + (x & 1), wx0 = x & 1 ? 1 : 2;
      const int w[4] = {wy0 * wx0, wy0 * (3 - wx0), (3 - wy0) * wx0, (3 - wy0) * (3 - wx0)};
      const uint16_t p[4] = {r0[sx], r0[sx + 1], r1[sx], r1[sx + 1]};
      if (p[0] == p[1] && p[0] == p[2] && p[0] == p[3]) {
        o[x] = p[0];
        continue;
      }
      int r = 4, g = 4, b = 4;  // rounding
      for (int i = 0; i < 4; ++i) {
        r += w[i] * (p[i] >> 11);
        g += w[i] * ((p[i] >> 5) & 0x3F);
        b += w[i] * (p[i] & 0x1F);
      }
      o[x] = static_cast<uint16_t>((r / 9) << 11 | (g / 9) << 5 | b / 9);
    }
  }
  return out;
}

}  // namespace ui
