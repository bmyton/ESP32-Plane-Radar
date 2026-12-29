#include "ui/water_overlay.h"

#include <cmath>
#include <cstring>

#include "config.h"
#include "data/water.h"
#include "services/radar_location.h"
#include "ui/radar_range.h"
#include "ui/radar_theme.h"

namespace ui::water {
namespace {

constexpr int kSize = radar::kSize;
constexpr int kRowBytes = kSize / 8;

// 1 bit per pixel, rebuilt only when the location or range changes.
uint8_t s_mask[kSize][kRowBytes];
double s_lat = 1000.0;
double s_lon = 1000.0;
float s_outer_km = -1.0f;

bool isWater(int x, int y) { return s_mask[y][x >> 3] & (1 << (x & 7)); }

/** Mark where an edge crosses each pixel row; fillRows() turns marks into spans. */
void markEdge(float x0, float y0, float x1, float y1) {
  if (y0 == y1) {
    return;
  }
  if (y0 > y1) {
    const float tx = x0, ty = y0;
    x0 = x1;
    y0 = y1;
    x1 = tx;
    y1 = ty;
  }
  // Rows whose centre (y + 0.5) falls in [y0, y1).
  int first = static_cast<int>(ceilf(y0 - 0.5f));
  int last = static_cast<int>(ceilf(y1 - 0.5f)) - 1;
  if (first < 0) first = 0;
  if (last > kSize - 1) last = kSize - 1;
  const float slope = (x1 - x0) / (y1 - y0);
  for (int y = first; y <= last; ++y) {
    const float x = x0 + slope * (static_cast<float>(y) + 0.5f - y0);
    int col = static_cast<int>(ceilf(x - 0.5f));
    if (col >= kSize) continue;
    if (col < 0) col = 0;
    s_mask[y][col >> 3] ^= (1 << (col & 7));
  }
}

/** Even-odd fill: a pixel is water if an odd number of edges lie to its left. */
void fillRows() {
  for (int y = 0; y < kSize; ++y) {
    bool inside = false;
    for (int x = 0; x < kSize; ++x) {
      if (isWater(x, y)) inside = !inside;
      const uint8_t bit = 1 << (x & 7);
      if (inside) {
        s_mask[y][x >> 3] |= bit;
      } else {
        s_mask[y][x >> 3] &= ~bit;
      }
    }
  }
}

void rebuildMask() {
  memset(s_mask, 0, sizeof(s_mask));

  constexpr float kKmPerDeg = 111.0f;
  const float px_per_km =
      static_cast<float>(radar::kGridOuterRadius) / s_outer_km;
  const float px_per_lat = kKmPerDeg * px_per_km;
  const float px_per_lon =
      px_per_lat * cosf(static_cast<float>(s_lat) * 3.14159265f / 180.0f);
  const int32_t lat_e5 = static_cast<int32_t>(lround(s_lat * 1e5));
  const int32_t lon_e5 = static_cast<int32_t>(lround(s_lon * 1e5));

  const data::water::Point* ring = data::water::kPoints;
  for (size_t r = 0; r < data::water::kRingCount; ++r) {
    const size_t n = data::water::kRingSizes[r];
    float prev_x = 0.0f;
    float prev_y = 0.0f;
    for (size_t i = 0; i <= n; ++i) {
      const data::water::Point& p = ring[i % n];
      const float x = radar::kCenterX +
                      static_cast<float>(p.lon_e5 - lon_e5) * 1e-5f * px_per_lon;
      const float y = radar::kCenterY -
                      static_cast<float>(p.lat_e5 - lat_e5) * 1e-5f * px_per_lat;
      if (i > 0) markEdge(prev_x, prev_y, x, y);
      prev_x = x;
      prev_y = y;
    }
    ring += n;
  }
  fillRows();
}

bool isShore(int x, int y) {
  return (x > 0 && !isWater(x - 1, y)) || (x < kSize - 1 && !isWater(x + 1, y)) ||
         (y > 0 && !isWater(x, y - 1)) || (y < kSize - 1 && !isWater(x, y + 1));
}

/** The BGR panel shows red and blue swapped, so swap them here. */
uint16_t panelColor(lgfx::LGFXBase& gfx, uint8_t r, uint8_t g, uint8_t b) {
  return config::kDisplayRgbOrder ? gfx.color565(b, g, r)
                                  : gfx.color565(r, g, b);
}

}  // namespace

void drawWater(lgfx::LGFXBase& gfx) {
  const double lat = services::location::lat();
  const double lon = services::location::lon();
  const float outer_km = radar::rangeCurrent().outer_km;
  if (lat != s_lat || lon != s_lon || outer_km != s_outer_km) {
    s_lat = lat;
    s_lon = lon;
    s_outer_km = outer_km;
    rebuildMask();
  }

  const uint16_t fill = panelColor(gfx, 0, 0, 80);
  const uint16_t shore = panelColor(gfx, 0, 109, 170);
  for (int y = 0; y < kSize; ++y) {
    int x = 0;
    while (x < kSize) {
      if (!isWater(x, y)) {
        ++x;
        continue;
      }
      const bool edge = isShore(x, y);
      int end = x + 1;
      while (end < kSize && isWater(end, y) && isShore(end, y) == edge) ++end;
      gfx.drawFastHLine(x, y, end - x, edge ? shore : fill);
      x = end;
    }
  }
}

}  // namespace ui::water
