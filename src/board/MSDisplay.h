// MeshSonar display driver for the Heltec V4 Expansion Kit TFT (ST7789, 240x320 panel, used landscape 320x240).
// This header is force-included into every C++ file (see platformio.ini) so MeshCore's variant code can
// declare `DISPLAY_CLASS display(NULL);` with our class. It must stay light and C-safe.
#pragma once
#ifdef __cplusplus

#include <helpers/ui/DisplayDriver.h>

class RefCountedDigitalPin;
struct MSPanel;   // LovyanGFX device, defined in MSDisplay.cpp

class MSDisplay : public DisplayDriver {
  MSPanel* _panel;
  bool _isOn;
  int _cx, _cy, _size;
  uint16_t _color;
  uint8_t _brightness;
public:
  static const int W = 320;
  static const int H = 240;

  explicit MSDisplay(RefCountedDigitalPin* peripher_power = nullptr);

  // DisplayDriver (used by MeshCore's main.cpp for the "Loading..." splash)
  bool begin();
  bool isOn() override { return _isOn; }
  void turnOn() override;
  void turnOff() override;
  void clear() override;
  void startFrame(ColorVal bkg = UIColor::window_bkg) override;
  void setTextSize(int sz) override;
  void setColor(ColorVal c) override;
  void setCursor(int x, int y) override;
  void print(const char* str) override;
  void fillRect(int x, int y, int w, int h) override;
  void drawRect(int x, int y, int w, int h) override;
  void drawXbm(int x, int y, const uint8_t* bits, int w, int h) override;
  uint16_t getTextWidth(const char* str) override;
  void endFrame() override;

  // MeshSonar UI
  void pushPixels(int x, int y, int w, int h, const uint16_t* px);   // RGB565, LVGL byte order
  void setBrightness(uint8_t level);  // 0..255
  uint8_t getBrightness() const { return _brightness; }
#ifdef MS_BOARD_TDECK
  void invertColors(bool on);         // some T-Deck screens show a negative; it can't be detected, so it is a setting
#endif
  void waitIdle();
#ifdef MS_TOUCH_SHARES_LCD_RESET
  void turnOnFresh();                 // on again with a reset of the panel, which on Kit V2 is the touch controller's reset too
#endif
  void reinit();                      // reset and re-initialise the panel (Kit V2: also resets the touch controller)                    // finish any display transfer (the microSD card shares the bus on Kit V2)
};

#endif
