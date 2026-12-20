#pragma once

#include <stdint.h>
#include <stddef.h>

/** Convert 8-bit RGB to byte-swapped big-endian RGB565 expected by CO5300 QSPI. */
static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  uint16_t c = ((uint16_t)(r & 0xF8) << 8) |
               ((uint16_t)(g & 0xFC) << 3) |
               ((uint16_t)(b >> 3));
  return __builtin_bswap16(c);
}

/** Alpha-blend foreground big-endian RGB565 over background big-endian RGB565 (alpha 0..255). */
static inline uint16_t blend565(uint16_t bg_be, uint16_t fg_be, uint8_t alpha) {
  if (alpha == 0) return bg_be;
  if (alpha == 255) return fg_be;
  uint16_t bg = __builtin_bswap16(bg_be);
  uint16_t fg = __builtin_bswap16(fg_be);
  uint16_t inv = 255 - alpha;

  uint8_t br = (bg >> 11) & 0x1F, bg_c = (bg >> 5) & 0x3F, bb = bg & 0x1F;
  uint8_t fr = (fg >> 11) & 0x1F, fg_c = (fg >> 5) & 0x3F, fb = fg & 0x1F;

  uint16_t r = (uint16_t)((fr * alpha + br * inv + 127) / 255);
  uint16_t g = (uint16_t)((fg_c * alpha + bg_c * inv + 127) / 255);
  uint16_t b = (uint16_t)((fb * alpha + bb * inv + 127) / 255);

  return __builtin_bswap16((r << 11) | (g << 5) | b);
}

class GfxCanvas {
public:
  GfxCanvas(uint16_t *buf, int16_t w, int16_t h);

  void setBuffer(uint16_t *buf) { _buf = buf; }
  void setWindow(uint16_t *buf, int16_t wx, int16_t wy, int16_t ww, int16_t wh, bool precleared_zero = false);
  uint16_t *buffer() const { return _buf; }
  int16_t width() const { return _w; }
  int16_t height() const { return _h; }

  void clear(uint16_t color);
  void setPixel(int16_t x, int16_t y, uint16_t color);
  void fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color);
  void fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color);
  void drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color);
  void fillCircle(int16_t cx, int16_t cy, int16_t r, uint16_t color);
  void drawCircle(int16_t cx, int16_t cy, int16_t r, uint16_t color);
  void drawRing(int16_t cx, int16_t cy, int16_t r_outer, int16_t r_inner, uint16_t color);
  void fillTriangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2, uint16_t color);

  /** Draw circular arc from start_deg to end_deg (0 deg = top 12 o'clock, clockwise). */
  void drawArc(int16_t cx, int16_t cy, int16_t r_outer, int16_t r_inner,
               float start_deg, float end_deg, uint16_t color);

  /** Draw rounded-cap line segment with given pixel thickness. */
  void drawThickLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t thickness, uint16_t color);

  int16_t measureTextWidth(const char *str, uint8_t scale) const;
  void drawCodepoint(int16_t x, int16_t y, uint16_t cp, uint16_t color, uint8_t scale);
  void drawText(int16_t x, int16_t y, const char *str, uint16_t color, uint8_t scale);
  void drawTextCentered(int16_t cx, int16_t y, const char *str, uint16_t color, uint8_t scale);
  void drawTextClipped(int16_t x, int16_t y, int16_t clip_x0, int16_t clip_x1,
                       const char *str, uint16_t color, uint8_t scale);
  void drawTextWrapped(int16_t x, int16_t y, int16_t max_w, uint8_t max_lines,
                       const char *str, uint16_t color, uint8_t scale);

  /** Draw large crisp 7-segment MM:SS digits centered at (cx, cy). */
  void drawBigTime(int16_t cx, int16_t cy, uint8_t mm, uint8_t ss, uint16_t color, bool show_colon);

  /** Draw 2-digit 7-segment number centered at (cx, cy) with custom geometry. */
  void drawBigNumber2(int16_t cx, int16_t cy, uint8_t val, int16_t dw, int16_t dh, int16_t dt, int16_t gap, uint16_t color);

  /** Draw rounded battery icon with proportional fill bar and charging/USB styling. */
  void drawBatteryIcon(int16_t x, int16_t y, int16_t w, int16_t h,
                       uint8_t pct, bool charging, bool usb_only);

  /** Crisp vector icons sized for 466x466 round AMOLED UI. */
  void drawWeatherIcon(int16_t cx, int16_t cy, uint8_t icon_code, int16_t size);
  void drawBellIcon(int16_t cx, int16_t cy, uint16_t color);
  void drawSpeakerIcon(int16_t cx, int16_t cy, uint8_t level, uint16_t color);
  void drawMoonIcon(int16_t cx, int16_t cy, uint16_t color, uint16_t bg_color);
  void drawBluetoothIcon(int16_t cx, int16_t cy, uint16_t color);
  void drawPhoneIcon(int16_t cx, int16_t cy, uint16_t color, bool ringing);
  void drawNoteIcon(int16_t cx, int16_t cy, uint16_t color);

private:
  uint16_t *_buf;
  int16_t _w;
  int16_t _h;
  int16_t _win_x = 0;
  int16_t _win_y = 0;
  int16_t _win_w = 0;
  int16_t _win_h = 0;
  bool _precleared_zero = false;

  void drawHLine(int16_t x, int16_t y, int16_t w, uint16_t color);
  void drawBigDigit(int16_t x, int16_t y, int16_t w, int16_t h, int16_t t, uint8_t digit, uint16_t color);
};
