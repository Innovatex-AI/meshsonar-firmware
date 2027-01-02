// LVGL 9.2 configuration for MeshSonar Firmware. Only values that differ from LVGL's defaults are set here.
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_DEPTH 16

// Memory: use the C library allocator (ESP32 heap; large blocks go to PSRAM)
#define LV_USE_STDLIB_MALLOC    LV_STDLIB_CUSTOM   // src/ui/lv_psram_alloc.c: LVGL heap lives in PSRAM
#define LV_USE_STDLIB_STRING    LV_STDLIB_CLIB
#define LV_USE_STDLIB_SPRINTF   LV_STDLIB_CLIB

#define LV_USE_OS   LV_OS_NONE
#define LV_DEF_REFR_PERIOD  16
#define LV_DPI_DEF 130

#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 0   // a null pointer restarts the radio by itself; the checks took program space
#define LV_USE_ASSERT_MALLOC 1
#define LV_ASSERT_HANDLER_INCLUDE <stdlib.h>
#define LV_ASSERT_HANDLER abort();   // restart with a core dump at once; LVGL's own handler hangs until the watchdog

// Built-in fonts: used as fallbacks for the Barlow fonts (symbols live in these)
#define LV_FONT_MONTSERRAT_12 0
#define LV_FONT_MONTSERRAT_14 0
#define LV_FONT_MONTSERRAT_16 0
#define LV_FONT_MONTSERRAT_22 0
#define LV_FONT_MONTSERRAT_28 0   /* every text uses our own fonts, src/fonts */
#define LV_FONT_CUSTOM_DECLARE LV_FONT_DECLARE(ms_font_11_l)
#define LV_FONT_DEFAULT &ms_font_11_l

#define LV_USE_SNAPSHOT 1

// Widgets not needed
#define LV_USE_CALENDAR 0
#define LV_USE_CHART 0
#define LV_USE_IMAGEBUTTON 0
#define LV_USE_LOTTIE 0
#define LV_USE_MENU 0
#define LV_USE_SPAN 0
#define LV_USE_SPINBOX 0
#define LV_USE_TABVIEW 0
#define LV_USE_TILEVIEW 0
#define LV_USE_WIN 0
#define LV_USE_TABLE 0
#define LV_USE_LED 0
#define LV_USE_SCALE 0
#define LV_USE_ROLLER 0
#define LV_USE_ARC 0
#define LV_USE_DROPDOWN 0
#define LV_USE_CHECKBOX 0
#define LV_USE_LIST 0
#define LV_USE_MSGBOX 0
#define LV_USE_SPINNER 0
#define LV_USE_GRID 0
#define LV_USE_LINE 0
#define LV_USE_ANIMIMG 0
#define LV_USE_KEYBOARD 1
#define LV_USE_TEXTAREA 1
#define LV_USE_QRCODE 1     // MeshSonar account page (lv_qrcode: Nayuki QR Code generator, MIT, bundled with LVGL)

// Drawing INTO these formats is not needed: the screen and its snapshots are RGB565, layers are ARGB8888. Pictures IN
// them still show (the QR code is a 1-bit picture).
#define LV_DRAW_SW_SUPPORT_RGB888 0
#define LV_DRAW_SW_SUPPORT_XRGB8888 0   // off with RGB888: its code calls the RGB888 functions
#define LV_DRAW_SW_SUPPORT_RGB565A8 0
#define LV_DRAW_SW_SUPPORT_L8 0
#define LV_DRAW_SW_SUPPORT_AL88 0
#define LV_DRAW_SW_SUPPORT_I1 0

#define LV_BUILD_EXAMPLES 0
#define LV_USE_DEMO_WIDGETS 0

/* characters the fonts do not have (emoji) are left out instead of drawn as boxes */
#define LV_USE_FONT_PLACEHOLDER 0

#endif
