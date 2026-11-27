# Third-party notices

## Fonts and data (feat/device)
- Barlow, Barlow Semi Condensed (The Barlow Project Authors), SIL Open Font License 1.1, https://github.com/jpt/barlow . Licence
  text: `assets/fonts/Barlow-OFL.txt`. The Large text set `src/fonts/ms_font_11_l.c`, `ms_font_13_l.c`,
  `ms_font_15b_l.c` are bitmap conversions of Barlow SemiBold / Bold (same as the existing ms_font_* files).
- lv_font_conv 1.5.3 (LVGL), MIT, https://github.com/lvgl/lv_font_conv : build-time tool used to make the font files;
  not part of the firmware image.
- No new firmware libraries. Hardware facts (buzzer pin GPIO6, Sensor socket pins) come from Heltec's published
  schematic and wiki; no code was taken from other firmware.
