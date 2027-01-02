// Radio presets by country: MeshCore's own list (api.meshcore.nz/api/v1/config, suggested_radio_settings, read 2027-01-01), with the
// names it uses. USA and Canada first, then its order. Left out: the two it calls deprecated, and the 433 MHz ones (other hardware).
// path = bytes per repeater in a path that the list asks for; 0 = it names none (MeshCore's default is 1).
// zone = place in TZ_NAMES (MSUISettings.cpp); -1 = the country has several or none of ours fits.
#pragma once
#include <stdint.h>
#include <math.h>

namespace MSPresets {
struct Preset { const char* name; float freq, bw; uint8_t sf, cr, path; int8_t zone; };
static const Preset LIST[] = {
  { "USA",                       910.525f,  62.5f,  7, 5, 0, -1 },
  { "USA - Southern California", 927.875f,  62.5f,  7, 5, 3,  4 },
  { "Canada",                    910.525f,  62.5f,  7, 5, 3, -1 },
  { "Australia",                 915.800f, 250.0f, 10, 5, 2, 22 },
  { "Australia (Narrow)",        916.575f,  62.5f,  7, 7, 2, 22 },
  { "Australia (Mid)",           915.075f, 125.0f,  9, 5, 2, 22 },
  { "Australia: SA, WA",         923.125f,  62.5f,  8, 8, 2, 20 },
  { "Australia: QLD",            923.125f,  62.5f,  8, 5, 2, 21 },
  { "Brazil",                    923.125f,  62.5f,  8, 8, 0, 17 },
  { "Costa Rica",                910.525f, 125.0f, 11, 5, 0, 10 },
  { "EU/UK (Narrow)",            869.618f,  62.5f,  8, 8, 0, 15 },
  { "Czech Republic (Narrow)",   869.432f,  62.5f,  7, 5, 2, 15 },
  { "Hungary",                   869.618f,  62.5f,  7, 5, 2, 15 },
  { "Netherlands",               869.618f,  62.5f,  7, 5, 0, 15 },
  { "Netherlands (Limburg)",     869.618f,  62.5f,  8, 8, 2, 15 },
  { "New Zealand (Narrow)",      917.375f,  62.5f,  7, 5, 2, 23 },
  { "New Zealand (Gisborne)",    917.375f, 250.0f, 11, 5, 1, 23 },
  { "Portugal 868",              869.618f,  62.5f,  7, 6, 2, 14 },
  { "Slovakia",                  869.618f,  62.5f,  7, 5, 2, 15 },
  { "Switzerland",               869.618f,  62.5f,  8, 8, 0, 15 },
  { "Thailand",                  921.000f,  62.5f,  7, 5, 0, 18 },
  { "Vietnam (Narrow)",          920.250f,  62.5f,  8, 5, 0, 18 },
};
static const int N = sizeof(LIST) / sizeof(LIST[0]);
static const int HOME_N = 3;   // USA and Canada
inline bool same(const Preset& p, float freq, float bw, int sf, int cr) { return fabsf(p.freq - freq) < 0.0011f && fabsf(p.bw - bw) < 0.051f && p.sf == sf && p.cr == cr; }
// the preset a radio is on; path (1-3 bytes) picks between two with the same radio settings. -1 = none
inline int find(float freq, float bw, int sf, int cr, int path = 0) {
  int first = -1;
  for (int i = 0; i < N; i++) if (same(LIST[i], freq, bw, sf, cr)) { if (first < 0) first = i; if (path && (LIST[i].path ? LIST[i].path : 1) == path) return i; }
  return first;
}
}
