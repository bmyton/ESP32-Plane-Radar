#pragma once

#include <cstddef>
#include <cstdint>

/** Water polygons for the map background (data: src/data/water_data.cpp). */
namespace data::water {

/** Degrees * 1e5 (about 1 m). */
struct Point {
  int32_t lat_e5;
  int32_t lon_e5;
};

/** Ring vertices back to back; islands are rings inside a water ring. */
extern const Point kPoints[];
extern const uint16_t kRingSizes[];
extern const size_t kRingCount;

}  // namespace data::water
