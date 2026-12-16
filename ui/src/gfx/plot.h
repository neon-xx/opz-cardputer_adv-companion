// SPDX-License-Identifier: MIT
#pragma once
#include <cmath>
#include <initializer_list>
#include "gfx/canvas.h"

namespace ui {

struct Point {
  float x, y;
};

constexpr float kTau = 6.28318530718f;

#ifdef OPZ_SOFT_FLOAT_RENDERER
// One turn is 65536. Interpolate a quarter-wave table at 1/256 of a step.
inline int sineQ14(unsigned angle) {
  static constexpr uint16_t quarter[] = {
    0, 402, 804, 1205, 1606, 2006, 2404, 2801, 3196, 3590,
    3981, 4370, 4756, 5139, 5520, 5897, 6270, 6639, 7005, 7366,
    7723, 8076, 8423, 8765, 9102, 9434, 9760, 10080, 10394, 10702,
    11003, 11297, 11585, 11866, 12140, 12406, 12665, 12916, 13160, 13395,
    13623, 13842, 14053, 14256, 14449, 14635, 14811, 14978, 15137, 15286,
    15426, 15557, 15679, 15791, 15893, 15986, 16069, 16143, 16207, 16261,
    16305, 16340, 16364, 16379, 16384,
  };
  unsigned t = angle & 16383;
  if (angle & 16384) t = 16384-t;
  const int i = t >> 8, f = t & 255;
  const int v = i == 64 ? quarter[64] : (quarter[i]*(256-f) + quarter[i+1]*f + 128) >> 8;
  return angle & 32768 ? -v : v;
}
#endif

// Small normalized drawing surface. Illustrations use the same geometry at any aspect ratio.
struct Plot {
  Canvas& c;
  Rect r;

  Point pixel(Point p) const { return {r.x + p.x * r.w, r.y + p.y * r.h}; }

  void line(Point a, Point b, Color color, float weight = 1.0f) const {
    a = pixel(a);
    b = pixel(b);
    c.line(a.x, a.y, b.x, b.y, weight, color);
  }

  void stroke(std::initializer_list<Point> points, Color color, float weight = 1.0f) const {
    for (auto v = points.begin(); v + 1 < points.end(); ++v) line(*v, *(v + 1), color, weight);
  }

  void node(Point p, Color color, float radius = 3.2f, bool hollow = false) const {
    p = pixel(p);
    if (hollow) c.ring(p.x, p.y, radius, 1.25f, color);
    else c.fillCircle(p.x, p.y, radius, color);
  }

  void cross(Point p, Color color, float radius = 2.5f) const {
    p = pixel(p);
    c.line(p.x - radius, p.y, p.x + radius, p.y, 1, color);
    c.line(p.x, p.y - radius, p.x, p.y + radius, 1, color);
  }

  static Point bezier(Point a, Point b, Point d, Point e, float t) {
    const float p = 1 - t;
    const float w0 = p * p * p, w1 = 3 * p * p * t, w2 = 3 * p * t * t, w3 = t * t * t;
    return {a.x*w0 + b.x*w1 + d.x*w2 + e.x*w3, a.y*w0 + b.y*w1 + d.y*w2 + e.y*w3};
  }

  void curve(Point a, Point b, Point d, Point e, Color color, float weight = 1.65f) const {
    Point previous = a;
    for (int i = 1; i <= 20; ++i) {
      const Point next = bezier(a, b, d, e, i / 20.0f);
      line(previous, next, color, weight);
      previous = next;
    }
  }

  void ellipse(Point p, float rx, float ry, Color color, float weight = 1.1f) const {
#ifdef OPZ_SOFT_FLOAT_RENDERER
    const Point center = pixel(p);
    constexpr float scale = 64.0f * kRenderNum / kRenderDen;
    const int cx = int(center.x*scale + .5f), cy = int(center.y*scale + .5f);
    const int w = int(rx*r.w*scale + .5f), h = int(ry*r.h*scale + .5f);
    const int pen = int(weight*scale + .5f);
    int x = cx + w, y = cy;
    for (int i = 1; i <= 32; ++i) {
      const int nextX = cx + ((w*sineQ14(i*2048 + 16384) + 8192) >> 14);
      const int nextY = cy + ((h*sineQ14(i*2048) + 8192) >> 14);
      c.strokeQ6(x, y, nextX, nextY, pen, color);
      x = nextX; y = nextY;
    }
#else
    Point previous{p.x + rx, p.y};
    for (int i = 1; i <= 32; ++i) {
      const float angle = i * (kTau / 32);
      const Point next{p.x + rx * cosf(angle), p.y + ry * sinf(angle)};
      line(previous, next, color, weight);
      previous = next;
    }
#endif
  }
};

}  // namespace ui
