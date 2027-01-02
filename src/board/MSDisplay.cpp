#include "MSDisplay.h"
#include <Arduino.h>
#include <helpers/RefCountedDigitalPin.h>

#define LGFX_USE_V1
#include <LovyanGFX.hpp>

// MeshCore's DisplayDriver colour slots (only used by the boot splash)
ColorVal UIColor::window_bkg    = 0x08A4;   // #0A1620
ColorVal UIColor::title_bkg     = 0x10F2;
ColorVal UIColor::title_txt     = 0xEF9E;
ColorVal UIColor::primary_txt   = 0xEF9E;   // #E8F1F4
ColorVal UIColor::secondary_txt = 0x9DB8;   // #9FB6C2
ColorVal UIColor::warning_txt   = 0xFDA8;   // #FFB547
ColorVal UIColor::popup_bkg     = 0x10F2;
ColorVal UIColor::popup_txt     = 0xEF9E;
ColorVal UIColor::corp_blue     = 0x3F19;   // #3EE0CF

#ifndef PIN_TFT_MISO
  #define PIN_TFT_MISO -1   // V4 kit: write-only bus. Kit V2 (V4-R8): MISO 45, shared with the microSD card
#endif
#if defined(MS_HAS_SD) || defined(MS_ONE_SPI_BUS)
  #define MS_TFT_BUS_SHARED true
#else
  #define MS_TFT_BUS_SHARED false
#endif

// ST7789 240x320 on SPI2 (FSPI). The LoRa radio is on SPI3: MeshCore's targets make it with a default SPIClass, which
// is HSPI = SPI3 on the ESP32-S3. The display was on SPI3_HOST too, which works on the V4 kit (the display has no MISO)
// but on the Kit V2 its MISO (GPIO45, shared with the microSD) took the bus's one MISO input, so every read from the
// SX1262 returned FF and the radio heard nothing (Greg's V4-R8, 2026-11-28).
// MS_ONE_SPI_BUS (T-Deck, ThinkNode M9): screen, card and radio are on the same wires, so all three use SPI2 through
// Arduino's global SPI. LovyanGFX starts exactly that object for SPI2 and takes its lock around every transfer
// (platforms/esp32/common.cpp, "SPI.begin"), so no transfer can run into another. No DMA: it would hold the bus.
#ifdef MS_LIGHT_AW9364
// Screen light through an AW9364: 16 steps, set by counting pulses. After power-on or 3 ms low the first rising edge
// gives full light, and each further pulse goes one step down (16 down to 1, then 16 again).
struct MSLightSteps : public lgfx::ILight {
  uint8_t at = 0;   // 0 = off, 1..16
  bool init(uint8_t b) override { pinMode(PIN_TFT_LEDA_CTL, OUTPUT); digitalWrite(PIN_TFT_LEDA_CTL, LOW); delay(3); at = 0; setBrightness(b); return true; }
  void setBrightness(uint8_t b) override {
    uint8_t want = b ? 1 + (b * 15 + 127) / 255 : 0;
    if (want == at) return;
    if (!want) { digitalWrite(PIN_TFT_LEDA_CTL, LOW); delay(3); at = 0; return; }
    if (!at) { digitalWrite(PIN_TFT_LEDA_CTL, HIGH); delayMicroseconds(30); at = 16; }
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    for (int n = (at + 16 - want) % 16; n > 0; n--) {   // a pulse stretched by an interrupt would switch the light off
      portENTER_CRITICAL(&mux);
      digitalWrite(PIN_TFT_LEDA_CTL, LOW); delayMicroseconds(2); digitalWrite(PIN_TFT_LEDA_CTL, HIGH);
      portEXIT_CRITICAL(&mux);
      delayMicroseconds(2);
    }
    at = want;
  }
};
#endif
#ifdef MS_BOARD_TDECK
struct MSPanelST7789 : public lgfx::Panel_ST7789 {   // this panel needs gamma curve 1 (Meshtastic's device-ui found it)
  const uint8_t* getInitCommands(uint8_t n) const override {
    static const uint8_t gamma[] = { 0x26, 1, 0x01, 0xFF, 0xFF };
    return n == 1 ? gamma : Panel_ST7789::getInitCommands(n);
  }
};
#else
typedef lgfx::Panel_ST7789 MSPanelST7789;
#endif
struct MSPanel : public lgfx::LGFX_Device {
  MSPanelST7789 panel;
  lgfx::Bus_SPI bus;
#ifdef MS_LIGHT_AW9364
  MSLightSteps light;
#else
  lgfx::Light_PWM light;
#endif

  MSPanel() {
    {
      auto cfg = bus.config();
      cfg.spi_host = SPI2_HOST;
      cfg.spi_mode = 0;
      cfg.freq_write = 40000000;
      cfg.freq_read = 16000000;
      cfg.pin_sclk = PIN_TFT_SCL;
      cfg.pin_mosi = PIN_TFT_SDA;
      cfg.pin_miso = PIN_TFT_MISO;
      cfg.pin_dc = PIN_TFT_DC;
#ifdef MS_ONE_SPI_BUS
      cfg.use_lock = true;
      cfg.dma_channel = 0;
#else
      cfg.dma_channel = SPI_DMA_CH_AUTO;
#endif
      bus.config(cfg);
      panel.setBus(&bus);
    }
    {
      auto cfg = panel.config();
      cfg.pin_cs = PIN_TFT_CS;
      cfg.pin_rst = PIN_TFT_RST;
      cfg.pin_busy = -1;
      cfg.panel_width = 240;
      cfg.panel_height = 320;
      cfg.offset_x = 0;
      cfg.offset_y = 0;
      cfg.offset_rotation = 0;
      cfg.readable = false;
      cfg.invert = true;
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = MS_TFT_BUS_SHARED;
      panel.config(cfg);
    }
#ifndef MS_LIGHT_AW9364
    {
      auto cfg = light.config();
      cfg.pin_bl = PIN_TFT_LEDA_CTL;
#ifdef MS_TFT_LIGHT_INVERT
      cfg.invert = true;    // ThinkNode M9: LOW is on
#else
      cfg.invert = false;
#endif
      cfg.freq = 44100;   // as Meshtastic's LGFX_HELTEC_V4_TFT
      cfg.pwm_channel = 7;
      light.config(cfg);
      panel.setLight(&light);
    }
#else
    panel.setLight(&light);
#endif
    setPanel(&panel);
  }
};

#ifndef MS_DISPLAY_ROTATION
  #define MS_DISPLAY_ROTATION 3   // same landscape orientation as MeshCore's stock V4 TFT build
#endif

MSDisplay::MSDisplay(RefCountedDigitalPin* peripher_power)
  : DisplayDriver(W, H), _panel(nullptr), _isOn(false), _cx(0), _cy(0), _size(2), _color(0xFFFF), _brightness(180) {
  (void)peripher_power;   // the V4 TFT is powered from the always-on rail; the backlight pin switches it
}

bool MSDisplay::begin() {
  if (_panel == nullptr) {
    _panel = new MSPanel();
    _panel->init();
    _panel->setRotation(MS_DISPLAY_ROTATION);
    _panel->setColorDepth(16);
  }
  _panel->setBrightness(_brightness);
  _isOn = true;
  return true;
}

void MSDisplay::reinit() {
  if (_panel == nullptr) { begin(); return; }
  _panel->init();   // pulses the panel reset line (GPIO 21 on Kit V2, shared with the touch controller)
  _panel->setRotation(MS_DISPLAY_ROTATION);
  _panel->setColorDepth(16);
  if (_isOn) _panel->setBrightness(_brightness); else { _panel->setBrightness(0); _panel->sleep(); }
}

#ifdef MS_TOUCH_SHARES_LCD_RESET
void MSDisplay::turnOnFresh() {
  if (_panel == nullptr) { begin(); return; }
  _isOn = false;
  reinit();
  _panel->wakeup();
  _panel->fillScreen(0);
  _panel->setBrightness(_brightness);
  _isOn = true;
}
#endif

void MSDisplay::turnOn() {
  if (_panel == nullptr) { begin(); return; }
  _panel->wakeup();
  _panel->setBrightness(_brightness);
  _isOn = true;
}

void MSDisplay::turnOff() {
  if (_panel == nullptr) return;
  _panel->setBrightness(0);
  _panel->sleep();
  _isOn = false;
}

void MSDisplay::setBrightness(uint8_t level) {
  _brightness = level;
  if (_panel && _isOn) _panel->setBrightness(level);
}

void MSDisplay::clear() { if (_panel) _panel->fillScreen(UIColor::window_bkg); }
void MSDisplay::startFrame(ColorVal bkg) { if (_panel) { _panel->startWrite(); _panel->fillScreen(bkg); } }
void MSDisplay::setTextSize(int sz) { _size = sz < 1 ? 1 : sz; if (_panel) _panel->setTextSize(_size); }
void MSDisplay::setColor(ColorVal c) { _color = c; if (_panel) _panel->setTextColor(c); }
void MSDisplay::setCursor(int x, int y) { _cx = x; _cy = y; if (_panel) _panel->setCursor(x, y); }
#ifdef MS_TDECK_UI
// MeshCore's start screen says "Loading..." and nothing else. Ours: the name, the version, and a line under it.
static void start_screen(MSPanel* p) {
  auto mid = [&](const char* t, int y, int size, uint16_t col) { p->setTextSize(size); p->setTextColor(col); p->setCursor((320 - p->textWidth(t)) / 2, y); p->print(t); };
  p->fillScreen(p->color565(0x0A, 0x0D, 0x12));
  const uint16_t orange = p->color565(0xFF, 0x7A, 0x00), text = p->color565(0xE3, 0xE8, 0xEE), muted = p->color565(0x8B, 0x95, 0xA3);
  for (int r = 12; r <= 36; r += 12) p->drawArc(160, 96, r, r - 3, 205, 335, orange);   // waves over a mast
  p->fillCircle(160, 96, 4, text); p->fillRect(159, 96, 3, 22, text);
  mid("MeshSonar", 134, 3, text);
  mid("Starting, " MS_FW_VERSION, 172, 1, muted);
}
void MSDisplay::print(const char* str) { if (!_panel) return; if (!strcmp(str, "Loading...")) start_screen(_panel); else _panel->print(str); }
#else
void MSDisplay::print(const char* str) { if (_panel) _panel->print(str); }
#endif
void MSDisplay::fillRect(int x, int y, int w, int h) { if (_panel) _panel->fillRect(x, y, w, h, _color); }
void MSDisplay::drawRect(int x, int y, int w, int h) { if (_panel) _panel->drawRect(x, y, w, h, _color); }

void MSDisplay::drawXbm(int x, int y, const uint8_t* bits, int w, int h) {
  if (_panel) _panel->drawXBitmap(x, y, bits, w, h, _color);
}

uint16_t MSDisplay::getTextWidth(const char* str) {
  return _panel ? _panel->textWidth(str) : 0;
}

void MSDisplay::endFrame() { if (_panel) _panel->endWrite(); }

void MSDisplay::pushPixels(int x, int y, int w, int h, const uint16_t* px) {
  if (!_panel) return;
  _panel->startWrite();
  _panel->setAddrWindow(x, y, w, h);
  _panel->writePixels(px, w * h, true);   // LVGL RGB565 is little-endian; the panel wants big-endian
  _panel->endWrite();
}

#ifdef MS_BOARD_TDECK
void MSDisplay::invertColors(bool on) { if (_panel) _panel->invertDisplay(on); }
#endif

void MSDisplay::waitIdle() { if (_panel) _panel->waitDMA(); }
