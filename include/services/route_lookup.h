#pragma once

#include <cstddef>

/**
 * Origin/destination by callsign, cached in RAM. ADS-B doesn't carry routes.
 * Data: Virtual Radar Server standing data, served by adsb.lol. Idea follows
 * github.com/GrimmNorth/plane-radar.
 */
namespace services::routes {

/** Create the internal lock. Call once at boot. */
void init();

/**
 * Look up at most `max_lookups` airline callsigns that aren't cached, nearest
 * to (lat, lon) first. Blocks on the network: call from the fetch task.
 */
void lookupNearest(double lat, double lon, size_t max_lookups);

/**
 * Copy the cached route (e.g. "LAX>SEA") into `out`. A multi-stop flight gives
 * the leg the plane is on. False if unknown, or if a plane at (lat, lon) is too
 * far off every leg for it to be today's flight.
 */
bool routeFor(const char* callsign, float lat, float lon, float track_deg,
              char* out, size_t out_len);

}  // namespace services::routes
