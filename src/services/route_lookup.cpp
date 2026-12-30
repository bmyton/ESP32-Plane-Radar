#include "services/route_lookup.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <cctype>
#include <cmath>
#include <cstring>

#include "services/adsb_client.h"

namespace services::routes {
namespace {

constexpr char kApiBase[] = "https://vrs-standing-data.adsb.lol/routes/";
constexpr size_t kMaxStops = 6;
constexpr int kTimeoutMs = 5000;
constexpr size_t kCacheSize = 48;
/** Flight numbers get reused, and unknown ones may be added: ask again. */
constexpr unsigned long kRefreshMs = 60UL * 60UL * 1000UL;
constexpr unsigned long kErrorBackoffMs = 60UL * 1000UL;

struct Stop {
  char code[4];  // IATA
  float lat, lon;
};

struct Entry {
  char callsign[9];
  Stop stops[kMaxStops];  // in flying order
  uint8_t stop_count;     // 0 when unknown
  unsigned long looked_up_ms;
};

Entry s_cache[kCacheSize] = {};
size_t s_next_slot = 0;
unsigned long s_failed_ms = 0;
SemaphoreHandle_t s_mutex = nullptr;

/** Airline flights look like "ASA823"; private tail numbers don't. */
bool isAirlineCallsign(const char* c) {
  return isalpha(c[0]) && isalpha(c[1]) && isalpha(c[2]) && isdigit(c[3]);
}

Entry* find(const char* callsign) {
  for (Entry& e : s_cache) {
    if (strcmp(e.callsign, callsign) == 0) {
      return &e;
    }
  }
  return nullptr;
}

void store(const Entry& entry) {
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  Entry* slot = find(entry.callsign);
  if (slot == nullptr) {
    slot = &s_cache[s_next_slot];
    s_next_slot = (s_next_slot + 1) % kCacheSize;
  }
  *slot = entry;
  xSemaphoreGive(s_mutex);
}

/** False on a network or server error, so nothing is cached. */
bool fetch(const char* callsign, Entry* out) {
  WiFiClientSecure client;
  client.setInsecure();
  HTTPClient http;
  http.useHTTP10(true);  // no chunked body to unpick
  http.setConnectTimeout(kTimeoutMs);
  http.setTimeout(kTimeoutMs);
  // Files are grouped by the airline prefix: routes/AS/ASA823.json
  const String url = String(kApiBase) + String(callsign).substring(0, 2) + "/" +
                     callsign + ".json";
  if (!http.begin(client, url)) {
    return false;
  }
  const int code = http.GET();
  if (code == HTTP_CODE_NOT_FOUND) {
    http.end();
    return true;  // unknown callsign: cache the empty route
  }
  if (code != HTTP_CODE_OK) {
    Serial.printf("route: %s HTTP %d\n", callsign, code);
    http.end();
    return false;
  }

  JsonDocument filter;
  JsonObject f = filter["_airports"].add<JsonObject>();
  f["iata"] = true;
  f["lat"] = true;
  f["lon"] = true;
  JsonDocument doc;
  const DeserializationError err = deserializeJson(
      doc, http.getStream(), DeserializationOption::Filter(filter));
  http.end();
  if (err) {
    return false;
  }

  for (JsonObject airport : doc["_airports"].as<JsonArray>()) {
    const char* code = airport["iata"] | "";
    if (out->stop_count >= kMaxStops || strlen(code) != 3) {
      break;
    }
    Stop& stop = out->stops[out->stop_count++];
    memcpy(stop.code, code, 4);
    stop.lat = airport["lat"] | 0.0f;
    stop.lon = airport["lon"] | 0.0f;
  }
  return true;
}

/** Great-circle distance in km. */
float distanceKm(float lat1, float lon1, float lat2, float lon2) {
  constexpr float kRad = 0.01745329252f;
  const float a = sinf((lat2 - lat1) * kRad / 2.0f);
  const float b = sinf((lon2 - lon1) * kRad / 2.0f);
  const float h = a * a + cosf(lat1 * kRad) * cosf(lat2 * kRad) * b * b;
  return 2.0f * 6371.0f * asinf(sqrtf(h));
}

/** Rough compass bearing, good enough to tell one direction from its reverse. */
float bearingDeg(float lat1, float lon1, float lat2, float lon2) {
  const float east =
      remainderf(lon2 - lon1, 360.0f) * cosf(lat1 * 0.01745329252f);
  return atan2f(east, lat2 - lat1) / 0.01745329252f;
}

}  // namespace

void init() {
  if (s_mutex == nullptr) {
    s_mutex = xSemaphoreCreateMutex();
  }
}

void lookupNearest(double lat, double lon, size_t max_lookups) {
  if (s_failed_ms != 0 && millis() - s_failed_ms < kErrorBackoffMs) {
    return;
  }
  static adsb::Aircraft planes[adsb::kMaxAircraft];
  const size_t n = adsb::snapshotAircraft(planes, adsb::kMaxAircraft, nullptr);

  for (size_t done = 0; done < max_lookups; ++done) {
    const adsb::Aircraft* best = nullptr;
    float best_km = 0.0f;
    for (size_t i = 0; i < n; ++i) {
      if (!isAirlineCallsign(planes[i].callsign)) {
        continue;
      }
      const Entry* e = find(planes[i].callsign);  // only this task writes
      if (e != nullptr && millis() - e->looked_up_ms < kRefreshMs) {
        continue;
      }
      const float km = distanceKm(lat, lon, planes[i].lat, planes[i].lon);
      if (best == nullptr || km < best_km) {
        best = &planes[i];
        best_km = km;
      }
    }
    if (best == nullptr) {
      return;
    }

    Entry entry = {};
    strncpy(entry.callsign, best->callsign, sizeof(entry.callsign) - 1);
    if (!fetch(entry.callsign, &entry)) {
      s_failed_ms = millis();
      return;
    }
    s_failed_ms = 0;
    entry.looked_up_ms = millis();
    store(entry);
    Serial.printf("route: %s", entry.callsign);
    for (size_t i = 0; i < entry.stop_count; ++i) {
      Serial.printf("%c%s", i == 0 ? ' ' : '>', entry.stops[i].code);
    }
    Serial.printf("%s (free heap %u)\n", entry.stop_count ? "" : " unknown",
                  ESP.getFreeHeap());
  }
}

bool routeFor(const char* callsign, float lat, float lon, float track_deg,
              char* out, size_t out_len) {
  if (s_mutex == nullptr || callsign[0] == '\0') {
    return false;
  }
  xSemaphoreTake(s_mutex, portMAX_DELAY);
  const Entry* e = find(callsign);
  bool ok = false;
  float best_turn = 0.0f;
  for (size_t i = 0; e != nullptr && i + 1 < e->stop_count; ++i) {
    const Stop& from = e->stops[i];
    const Stop& to = e->stops[i + 1];
    // Going via the plane shouldn't be much longer than the leg itself.
    const float direct = distanceKm(from.lat, from.lon, to.lat, to.lon);
    const float via = distanceKm(from.lat, from.lon, lat, lon) +
                      distanceKm(lat, lon, to.lat, to.lon);
    if (via > direct * 1.1f + 100.0f) {
      continue;
    }
    // Out-and-back legs both fit: take the one the plane is heading along.
    const float turn =
        fabsf(remainderf(bearingDeg(lat, lon, to.lat, to.lon) - track_deg,
                         360.0f));
    if (!ok || turn < best_turn) {
      ok = true;
      best_turn = turn;
      snprintf(out, out_len, "%s>%s", from.code, to.code);
    }
  }
  xSemaphoreGive(s_mutex);
  return ok;
}

}  // namespace services::routes
