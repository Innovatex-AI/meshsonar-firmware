// MeshSonar region and live network figures for the Home page, read over Wi-Fi from MeshSonar's public read API
// (meshcore-insights, /v1): GET https://meshsonar.com/v1/regions picks the region (the smallest region box holding the
// radio's position, else the region whose code is the uplink's IATA code), then GET /v1/summary?region=<slug>&window=24h
// gives the figures. HTTPS through esp_http_client with the ESP-IDF certificate bundle. Fetched in a short-lived task
// every 15 minutes while Wi-Fi is up; the last values are kept in NVS ("msnet") and shown with their age when offline.
#pragma once
#include <Arduino.h>
#include "MSNodeFacts.h"

namespace MSNetStats {
  struct Data {
    uint32_t version;            // layout version of the saved copy
    char slug[24], code[8], name[48];
    float bbox[4];               // west, south, east, north of the region
    uint32_t fetched_at;         // RTC (UTC) of the last good summary, 0 = never
    int32_t repeaters24h, companions24h, rooms24h, repeaters_total;
    int32_t observers_online, packets24h, packets_hour, messages24h;
  };

  void loop();                                  // main loop: schedules fetches, stores results
  void setPosition(bool valid, double lat, double lon);
  void refreshIfOlder(uint32_t sec);           // fetch soon if the last good values are older than sec (Home)
  void refreshNow();                            // fetch on the next loop (Wi-Fi permitting)
  void forgetRegion();                          // pick the region again on the next fetch
  // The one MeshSonar region of the radio (Home figures, map overlays, repeater names). Empty = automatic (position,
  // else the uplink's IATA code). Saved in NVS; the map's overlay region (MSMapNet) follows the region picked here.
  void setManualRegion(const char* slug);
  const char* manualRegion();
  void setPositionGps(bool gps);                // the next setPosition() is a live GPS fix (a region set by hand gives way to it)
  const Data& data();                           // last good values (fetched_at == 0: none yet)
  const char* stateText();                      // "Updated", "Waiting for Wi-Fi", "Can't reach MeshSonar"...
  bool busy();

  // What MeshSonar knows about one repeater or room (MSNodeFacts.h): plain facts, no verdict. Asked when its
  // contact page opens (Wi-Fi permitting), kept for that one node only.
  struct NodeFacts {
    uint8_t pub[32];
    uint8_t state;            // 0 none, 1 waiting for Wi-Fi, 2 loading, 3 done, 4 not on MeshSonar, 5 failed
    MSNodeFacts::Facts f;
    uint32_t at;              // RTC (UTC) of the answer
    uint32_t seq;             // bumps on every change (the contact page redraws)
  };
  void requestNodeFacts(const uint8_t* pub32);  // ask now (again if older than 2 minutes)
  const NodeFacts& nodeFacts();
#ifdef MS_TDECK_UI
  // Who has this exact name? (a channel message carries no key) GET /v1/nodes?region=..&role=companion&q=<name>&limit=10
  struct NameHit { uint8_t key[32]; char name[32]; uint32_t last; int32_t lat, lon; };
  enum FindState : uint8_t { FIND_NONE, FIND_BUSY, FIND_DONE, FIND_FAILED, FIND_NO_WIFI };
  void findName(const char* name);              // the newest question replaces the one before
  void findStop();
  FindState findState();
  int findHits(const NameHit** out);
#endif

#ifdef MS_TDECK_UI
  // the region's traffic for the Analyze page: GET /v1/insights/overview?region=&window= (1h, 24h, 7d), asked when it is shown
  struct Overview {
    uint8_t state;            // 0 none, 1 asked (loading or waiting for Wi-Fi), 3 done, 5 failed
    uint32_t at;              // RTC (UTC) of the answer
    int32_t packets, nodes; float snr, rssi;
    int nper; uint32_t per[30];     // packets per hour (per day for 7d), oldest first
    uint32_t hops[9];         // 0..7, 8 or more
    int ntype; struct { char name[14]; uint32_t n; } type[8];
  };
  void requestOverview(int win);              // 0 hour, 1 day, 2 week; again only when older than 5 minutes
  const Overview* overview(int win);          // nullptr = no memory
#endif
}
