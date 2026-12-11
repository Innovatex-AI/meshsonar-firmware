// The Map look on the radio's screen map (Andy, Dec 11 2026: one look across meshsonar.com, the iOS and Android apps, CarPlay
// and the V4): the icon set (Beacon pins standing on their tip, Chart hexagons, Pulse discs), the icon size, and how names read
// (hash + name, pill / outline / caps, Plex Sans / Plex Mono / the standard font, white / grey / warm / status colour).
// Numbers and colours are the website's Map Definition (symbols.set.sets, labels.spec.look; the app's kFallbackMapLookJson),
// scaled for the 320 x 240 screen. Saved in NVS namespace "msmap" (keys below; never reuse or rename one).
#pragma once
#include <lvgl.h>
#include <stdint.h>

namespace MSMapLook {

enum Set : uint8_t { BEACON = 0, CHART = 1, PULSE = 2, SET_COUNT };
enum Show : uint8_t { SHOW_BOTH = 0, SHOW_NAME = 1, SHOW_HASH = 2, SHOW_COUNT };
enum Style : uint8_t { STYLE_PILL = 0, STYLE_OUTLINE = 1, STYLE_CAPS = 2, STYLE_COUNT };
enum Font : uint8_t { FONT_PLEX_SANS = 0, FONT_PLEX_MONO = 1, FONT_STANDARD = 2, FONT_COUNT };
enum Ink : uint8_t { INK_WHITE = 0, INK_GREY = 1, INK_WARM = 2, INK_STATUS = 3, INK_COUNT };
enum Size : uint8_t { SIZE_S = 0, SIZE_M = 1, SIZE_L = 2, SIZE_XL = 3, SIZE_COUNT };
enum Role : uint8_t { ROLE_REPEATER = 0, ROLE_ROOM, ROLE_OBSERVER, ROLE_COMPANION, ROLE_SENSOR, ROLE_UNKNOWN };
// the freshness ring: SOLID heard today, DASHED this week, NONE older (the symbol is faded)
enum Ring : uint8_t { RING_SOLID = 0, RING_DASHED = 1, RING_NONE = 2 };
// the Map Definition status tints (Colour nodes by Status)
enum Status : uint8_t { ST_PLAIN = 0, ST_ACTIVE, ST_DEGRADED, ST_SILENT };

struct Look { uint8_t set, icon, show, style, font, ink, name; };   // icon and name are Size values (name: S, M, L)

extern Look look;
void load();
void save();
void reset();
void pickSet(uint8_t s);   // also takes the name style and font that come with the set, as the site's Style tab does

const char* setName(uint8_t s);
const char* setHint(uint8_t s);
const char* showName(uint8_t s);
const char* styleName(uint8_t s);
const char* fontName(uint8_t s);
const char* inkName(uint8_t s);
const char* sizeName(uint8_t s);
bool parse(const char* args, char* err, int errn);   // "set=chart icon=l show=both style=pill font=plex-sans ink=white name=m"
void describe(char* out, int n);

// the symbol's scale on this screen at the person's icon size (the site's sprite points x this = pixels)
float scale();
// how far above its point the head of a symbol is (Beacon pins; 0 for the others and for dots), in pixels at [sc]
int headLift(uint8_t role, float sc);
int headRadius(uint8_t role, float sc);
// the theme-aware colour (Amber night turns every colour amber of the same brightness)
uint32_t rgb(uint32_t hex);
uint32_t statusRgb(uint8_t st);

// one symbol with its POINT at (x, y): a pin's tip, else the centre. [mine] adds a second ring (your own node).
void drawSymbol(lv_layer_t* layer, int x, int y, uint8_t role, uint8_t status, uint8_t ring, float sc, bool mine = false,
                lv_opa_t opa = LV_OPA_COVER);

// the label text for a node: the hash prefix (first key byte) and/or the name; CAPS for the Caps style
void labelText(const uint8_t* key, const char* name, char* hash_out, int hn, char* name_out, int nn);
// measures a label (w, h in pixels, padding included)
void labelSize(const char* hash, const char* name, int& w, int& h);
// draws a label with its top left at (x, y)
void drawLabel(lv_layer_t* layer, int x, int y, const char* hash, const char* name, uint8_t status);

}  // namespace MSMapLook
