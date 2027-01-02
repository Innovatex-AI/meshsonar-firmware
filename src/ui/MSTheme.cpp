// Colour themes (Settings > Theme): Dark (default), Amber night, High contrast. The palettes live in MSThemePal.h (pure
// data, unit-tested for contrast); this file holds the current colours every screen reads (C_BG, C_TEXT ...), loads and
// saves the choice (NVS "msui"/"theme") and rebuilds the UI when it changes (the same path as the text size).
#include "MSUIPriv.h"
#include "MSKit.h"
#include "MSThemePal.h"
#include <Preferences.h>

namespace MSUI {

// Dark values until theme_load() runs (static data, so they are valid before any constructor)
uint32_t C_BG = 0x070C11, C_SURF = 0x131C26, C_SURF_HI = 0x1C2834, C_SURF_HST = 0x263443;
uint32_t C_OUTLINE_V = 0x314254, C_TEXT = 0xF0F4F7, C_MUTED = 0x9AA8B5;
uint32_t C_ACCENT = 0xFF7A00, C_ON_ACCENT = 0x1A0B00, C_ACCENT_CT = 0x4A2400, C_ON_ACCENT_CT = 0xFFD0A8;
uint32_t C_DANGER = 0xFF5D5D, C_BEACON = 0xFFB547;
uint32_t C_HEARD = 0x3FB950;
uint32_t C_GOOD = 0x5BD67A, C_DIM = 0x5E7584;
uint32_t C_M_CHAT = 0x4DA3FF, C_M_ROOM = 0x8EC5FF, C_M_SENSOR = 0x8BE07A, C_M_ACK = 0x7BE07A, C_M_CHAN = 0x6EC1FF;
uint32_t C_CHART_BAR = 0x3A4A5C;
int BORDER_W = 1;
uint8_t theme_id = MSTheme::DARK;

const char* theme_name(int t) { return MSTheme::name(t); }

void theme_apply(int t) {
  if (t < 0 || t >= MSTheme::COUNT) t = MSTheme::DARK;
  const MSTheme::Pal& p = MSTheme::PALS[t];
  theme_id = (uint8_t)t;
  C_BG = p.bg; C_SURF = p.surf; C_SURF_HI = p.surf_hi; C_SURF_HST = p.surf_hst;
  C_OUTLINE_V = p.outline; C_TEXT = p.text; C_MUTED = p.muted;
  C_ACCENT = p.accent; C_ON_ACCENT = p.on_accent; C_ACCENT_CT = p.accent_ct; C_ON_ACCENT_CT = p.on_accent_ct;
  C_DANGER = p.danger; C_BEACON = p.beacon; C_HEARD = p.heard; C_GOOD = p.good; C_DIM = p.dim;
  C_M_CHAT = p.chat; C_M_ROOM = p.room; C_M_SENSOR = p.sensor; C_M_ACK = p.ack; C_M_CHAN = p.chan;
  C_CHART_BAR = p.chart_bar;
  BORDER_W = p.border;
#ifdef MS_TDECK_UI
  look_colors();
#endif
}

void theme_load() {
#ifdef MS_TDECK_UI
  look_load();
#endif
  Preferences p;
  uint8_t t = MSTheme::DARK;
  if (p.begin("msui", true)) { if (p.isKey("theme")) t = p.getUChar("theme", MSTheme::DARK); p.end(); }
  theme_apply(t < MSTheme::COUNT ? t : MSTheme::DARK);
}

void theme_set(int t) {
  if (t < 0 || t >= MSTheme::COUNT) return;
  theme_apply(t);
  Preferences p;
  if (p.begin("msui", false)) { p.putUChar("theme", (uint8_t)t); p.end(); }
  request_rebuild();
}

// the map palette, recoloured once per theme / pack palette
const uint16_t* theme_map_pal(const uint16_t* pal16) {
  #ifdef MS_TDECK_UI
  if (!pal16 || (theme_id != MSTheme::AMBER && theme_id != MSTheme::RED)) return pal16;
#else
  if (!pal16 || theme_id != MSTheme::AMBER) return pal16;
#endif
  static uint16_t out[16], src[16]; static int made_for = -1;
  if (made_for != theme_id || memcmp(src, pal16, sizeof(src)) != 0) {
    memcpy(src, pal16, sizeof(src));
    for (int i = 0; i < 16; i++) out[i] = MSTheme::map565(theme_id, pal16[i]);
    made_for = theme_id;
  }
  return out;
}

uint16_t theme_map_bg565() {
  uint32_t c = MSTheme::map_bg(theme_id);
  return (uint16_t)((((c >> 16) & 0xFF) >> 3) << 11 | (((c >> 8) & 0xFF) >> 2) << 5 | ((c & 0xFF) >> 3));
}

}  // namespace MSUI
