// The last font behind every text: all emoji of Noto Emoji in one colour (src/fonts/ms_emoji_set.c, tools/gen_fonts.sh).
// What only changes the emoji before it (skin tone, "show as picture", the joiner in 👨‍👩‍👧, tags) takes no room, so 👍🏽 reads 👍.
#include <lvgl.h>

LV_FONT_DECLARE(ms_emoji_set);

static bool changes_only(uint32_t c) {
  return c == 0x200D || c == 0x20E3 || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0000 && c <= 0xE01EF) ||
         (c >= 0x200B && c <= 0x200F) || (c >= 0x2060 && c <= 0x2064);
}
static bool glyph(const lv_font_t* f, lv_font_glyph_dsc_t* d, uint32_t c, uint32_t next) {
  if (c == 0x2764) c = 0x2665;   // the red heart: Noto draws it hatched, too fine at this size; the filled one reads as a heart
  if (!changes_only(c)) {
    if (!lv_font_get_glyph_dsc_fmt_txt(f, d, c, next)) return false;
    if (c >= 0x1F1E6 && c <= 0x1F1FF) { d->ofs_x = 1; d->adv_w = d->box_w + 2; }   // a flag is two letters: close together, so it reads US
    return true;
  }
  d->adv_w = d->box_w = d->box_h = 0; d->ofs_x = d->ofs_y = 0; d->format = LV_FONT_GLYPH_FORMAT_NONE; d->is_placeholder = false; d->gid.index = 0;
  return true;
}
extern "C" { extern const lv_font_t ms_emoji; }
static lv_font_t make() { lv_font_t f = ms_emoji_set; f.get_glyph_dsc = glyph; return f; }
const lv_font_t ms_emoji = make();
