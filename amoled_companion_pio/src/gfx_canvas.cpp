#include "gfx_canvas.h"

#include <string.h>
#include <math.h>

// Compact 5x7 digit glyphs ('0'..'9')
static const uint8_t FONT5X7_DIGITS[10][5] = {
  {0x3E,0x51,0x49,0x45,0x3E}, // '0'
  {0x00,0x42,0x7F,0x40,0x00}, // '1'
  {0x42,0x61,0x51,0x49,0x46}, // '2'
  {0x21,0x41,0x45,0x4B,0x31}, // '3'
  {0x18,0x14,0x12,0x7F,0x10}, // '4'
  {0x27,0x45,0x45,0x45,0x39}, // '5'
  {0x3C,0x4A,0x49,0x49,0x30}, // '6'
  {0x01,0x71,0x09,0x05,0x03}, // '7'
  {0x36,0x49,0x49,0x49,0x36}, // '8'
  {0x06,0x49,0x49,0x29,0x1E}, // '9'
};

static const uint8_t *lookupSymbolGlyph(uint16_t cp) {
  static const uint8_t G_SPACE[5] = {0x00,0x00,0x00,0x00,0x00};
  static const uint8_t G_EXCL[5]  = {0x00,0x00,0x5F,0x00,0x00};
  static const uint8_t G_QUOT[5]  = {0x00,0x07,0x00,0x07,0x00};
  static const uint8_t G_PCT[5]   = {0x23,0x13,0x08,0x64,0x62};
  static const uint8_t G_APOS[5]  = {0x00,0x05,0x03,0x00,0x00};
  static const uint8_t G_LPAR[5]  = {0x00,0x1C,0x22,0x41,0x00};
  static const uint8_t G_RPAR[5]  = {0x00,0x41,0x22,0x1C,0x00};
  static const uint8_t G_PLUS[5]  = {0x08,0x08,0x3E,0x08,0x08};
  static const uint8_t G_COMMA[5] = {0x00,0x50,0x30,0x00,0x00};
  static const uint8_t G_MINUS[5] = {0x08,0x08,0x08,0x08,0x08};
  static const uint8_t G_DOT[5]   = {0x00,0x60,0x60,0x00,0x00};
  static const uint8_t G_SLASH[5] = {0x20,0x10,0x08,0x04,0x02};
  static const uint8_t G_COLON[5] = {0x00,0x36,0x36,0x00,0x00};
  static const uint8_t G_LT[5]    = {0x08,0x14,0x22,0x41,0x00};
  static const uint8_t G_EQ[5]    = {0x14,0x14,0x14,0x14,0x14};
  static const uint8_t G_GT[5]    = {0x00,0x41,0x22,0x14,0x08};
  static const uint8_t G_QMARK[5] = {0x02,0x01,0x51,0x09,0x06};
  static const uint8_t G_AT[5]    = {0x32,0x49,0x79,0x41,0x3E};
  static const uint8_t G_UNDER[5] = {0x40,0x40,0x40,0x40,0x40};
  static const uint8_t G_PIPE[5]  = {0x00,0x00,0x7F,0x00,0x00};
  static const uint8_t G_DEG[5]   = {0x06,0x09,0x09,0x06,0x00};
  switch (cp) {
    case ' ':  return G_SPACE;
    case '!':  return G_EXCL;
    case '"':  return G_QUOT;
    case '%':  return G_PCT;
    case '\'': return G_APOS;
    case '(':  return G_LPAR;
    case ')':  return G_RPAR;
    case '+':  return G_PLUS;
    case ',':  return G_COMMA;
    case '-':  return G_MINUS;
    case '.':  return G_DOT;
    case '/':  return G_SLASH;
    case ':':  return G_COLON;
    case '<':  return G_LT;
    case '=':  return G_EQ;
    case '>':  return G_GT;
    case '@':  return G_AT;
    case '_':    return G_UNDER;
    case '|':    return G_PIPE;
    case 0x00B0: return G_DEG;
    default:     return G_QMARK;
  }
}

// Compact 5x7 uppercase Latin bitmap font ('A'..'Z') for app names and mixed notifications
static const uint8_t FONT5X7_LATIN[26][5] = {
  {0x7E,0x11,0x11,0x11,0x7E}, // A
  {0x7F,0x49,0x49,0x49,0x36}, // B
  {0x3E,0x41,0x41,0x41,0x22}, // C
  {0x7F,0x41,0x41,0x22,0x1C}, // D
  {0x7F,0x49,0x49,0x49,0x41}, // E
  {0x7F,0x09,0x09,0x09,0x01}, // F
  {0x3E,0x41,0x49,0x49,0x7A}, // G
  {0x7F,0x08,0x08,0x08,0x7F}, // H
  {0x00,0x41,0x7F,0x41,0x00}, // I
  {0x20,0x40,0x41,0x3F,0x01}, // J
  {0x7F,0x08,0x14,0x22,0x41}, // K
  {0x7F,0x40,0x40,0x40,0x40}, // L
  {0x7F,0x02,0x0C,0x02,0x7F}, // M
  {0x7F,0x04,0x08,0x10,0x7F}, // N
  {0x3E,0x41,0x41,0x41,0x3E}, // O
  {0x7F,0x09,0x09,0x09,0x06}, // P
  {0x3E,0x41,0x51,0x21,0x5E}, // Q
  {0x7F,0x09,0x19,0x29,0x46}, // R
  {0x46,0x49,0x49,0x49,0x31}, // S
  {0x01,0x01,0x7F,0x01,0x01}, // T
  {0x3F,0x40,0x40,0x40,0x3F}, // U
  {0x1F,0x20,0x40,0x20,0x1F}, // V
  {0x3F,0x40,0x38,0x40,0x3F}, // W
  {0x63,0x14,0x08,0x14,0x63}, // X
  {0x07,0x08,0x70,0x08,0x07}, // Y
  {0x61,0x51,0x49,0x45,0x43}, // Z
};

// 5x7 uppercase Cyrillic bitmap font (А..Я = U+0410..U+042F, plus Ё = U+0401 at index 32)
static const uint8_t FONT5X7_CYR[33][5] = {
  {0x7E,0x11,0x11,0x11,0x7E}, // А
  {0x7F,0x49,0x49,0x49,0x31}, // Б
  {0x7F,0x49,0x49,0x49,0x36}, // В
  {0x7F,0x01,0x01,0x01,0x01}, // Г
  {0x60,0x3F,0x21,0x3F,0x60}, // Д
  {0x7F,0x49,0x49,0x49,0x41}, // Е
  {0x63,0x14,0x7F,0x14,0x63}, // Ж
  {0x22,0x41,0x49,0x49,0x36}, // З
  {0x7F,0x10,0x08,0x04,0x7F}, // И
  {0x7C,0x21,0x12,0x09,0x7C}, // Й
  {0x7F,0x08,0x14,0x22,0x41}, // К
  {0x40,0x3F,0x01,0x01,0x7F}, // Л
  {0x7F,0x02,0x0C,0x02,0x7F}, // М
  {0x7F,0x08,0x08,0x08,0x7F}, // Н
  {0x3E,0x41,0x41,0x41,0x3E}, // О
  {0x7F,0x01,0x01,0x01,0x7F}, // П
  {0x7F,0x09,0x09,0x09,0x06}, // Р
  {0x3E,0x41,0x41,0x41,0x22}, // С
  {0x01,0x01,0x7F,0x01,0x01}, // Т
  {0x47,0x48,0x48,0x28,0x1F}, // У
  {0x1C,0x22,0x7F,0x22,0x1C}, // Ф
  {0x63,0x14,0x08,0x14,0x63}, // Х
  {0x3F,0x20,0x20,0x3F,0x60}, // Ц
  {0x07,0x08,0x08,0x08,0x7F}, // Ч
  {0x7F,0x40,0x7F,0x40,0x7F}, // Ш
  {0x3F,0x20,0x3F,0x20,0x7F}, // Щ
  {0x01,0x7F,0x48,0x48,0x30}, // Ъ
  {0x7F,0x48,0x30,0x00,0x7F}, // Ы
  {0x7F,0x48,0x48,0x48,0x30}, // Ь
  {0x22,0x41,0x49,0x49,0x3E}, // Э
  {0x7F,0x08,0x3E,0x41,0x3E}, // Ю
  {0x46,0x29,0x19,0x09,0x7F}, // Я
  {0x7C,0x55,0x54,0x55,0x44}, // Ё
};

static uint16_t decodeUtf8(const char *&p) {
  uint8_t b0 = (uint8_t)(*p++);
  if (b0 < 0x80) {
    return b0;
  }
  if ((b0 & 0xE0) == 0xC0 && (*p & 0xC0) == 0x80) {
    uint8_t b1 = (uint8_t)(*p++);
    return ((uint16_t)(b0 & 0x1F) << 6) | (b1 & 0x3F);
  }
  if ((b0 & 0xF0) == 0xE0 && (*p & 0xC0) == 0x80) {
    p++;
    if ((*p & 0xC0) == 0x80) p++;
    return '?';
  }
  if ((b0 & 0xF8) == 0xF0) {
    for (int i = 0; i < 3 && (*p & 0xC0) == 0x80; ++i) p++;
    return '*';
  }
  return '?';
}

GfxCanvas::GfxCanvas(uint16_t *buf, int16_t w, int16_t h)
  : _buf(buf), _w(w), _h(h) {}

void GfxCanvas::clear(uint16_t color) {
  if (!_buf) return;
  size_t total = (size_t)_w * _h;
  if (color == 0) {
    memset(_buf, 0, total * sizeof(uint16_t));
    return;
  }
  uint32_t pair = ((uint32_t)color << 16) | color;
  uint32_t *p32 = (uint32_t *)_buf;
  size_t pairs = total >> 1;
  for (size_t i = 0; i < pairs; ++i) {
    p32[i] = pair;
  }
  if (total & 1) {
    _buf[total - 1] = color;
  }
}

void GfxCanvas::setPixel(int16_t x, int16_t y, uint16_t color) {
  if (x < 0 || x >= _w || y < 0 || y >= _h) return;
  _buf[y * _w + x] = color;
}

void GfxCanvas::drawHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (y < 0 || y >= _h || w <= 0) return;
  int16_t x0 = x < 0 ? 0 : x;
  int16_t x1 = (x + w > _w) ? _w : (x + w);
  if (x0 >= x1) return;
  uint16_t *row = _buf + y * _w;
  int16_t i = x0;
  if ((i & 1) && i < x1) {
    row[i++] = color;
  }
  uint32_t pair = ((uint32_t)color << 16) | color;
  uint32_t *p32 = (uint32_t *)(row + i);
  int16_t pairs = (x1 - i) >> 1;
  for (int16_t p = 0; p < pairs; ++p) {
    p32[p] = pair;
  }
  i += pairs << 1;
  if (i < x1) {
    row[i] = color;
  }
}

void GfxCanvas::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
  if (w <= 0 || h <= 0) return;
  int16_t y0 = y < 0 ? 0 : y;
  int16_t y1 = (y + h > _h) ? _h : (y + h);
  for (int16_t row = y0; row < y1; ++row) {
    drawHLine(x, row, w, color);
  }
}

void GfxCanvas::fillCircle(int16_t cx, int16_t cy, int16_t r, uint16_t color) {
  if (r < 0) return;
  if (r == 0) {
    setPixel(cx, cy, color);
    return;
  }
  int32_t r2 = (int32_t)r * r;
  for (int16_t dy = -r; dy <= r; ++dy) {
    int16_t py = cy + dy;
    if (py < 0 || py >= _h) continue;
    int32_t dx = (int32_t)sqrtf((float)(r2 - (int32_t)dy * dy));
    drawHLine(cx - dx, py, 2 * dx + 1, color);
  }
}

void GfxCanvas::drawCircle(int16_t cx, int16_t cy, int16_t r, uint16_t color) {
  if (r < 0) return;
  int16_t f = 1 - r;
  int16_t ddF_x = 1;
  int16_t ddF_y = -2 * r;
  int16_t x = 0;
  int16_t y = r;
  setPixel(cx, cy + r, color);
  setPixel(cx, cy - r, color);
  setPixel(cx + r, cy, color);
  setPixel(cx - r, cy, color);
  while (x < y) {
    if (f >= 0) {
      y--;
      ddF_y += 2;
      f += ddF_y;
    }
    x++;
    ddF_x += 2;
    f += ddF_x;
    setPixel(cx + x, cy + y, color);
    setPixel(cx - x, cy + y, color);
    setPixel(cx + x, cy - y, color);
    setPixel(cx - x, cy - y, color);
    setPixel(cx + y, cy + x, color);
    setPixel(cx - y, cy + x, color);
    setPixel(cx + y, cy - x, color);
    setPixel(cx - y, cy - x, color);
  }
}

void GfxCanvas::fillRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) {
  if (w <= 0 || h <= 0) return;
  if (r <= 0) {
    fillRect(x, y, w, h, color);
    return;
  }
  int16_t max_r = (w < h ? w : h) / 2;
  if (r > max_r) r = max_r;

  fillRect(x + r, y, w - 2 * r, h, color);
  fillRect(x, y + r, r, h - 2 * r, color);
  fillRect(x + w - r, y + r, r, h - 2 * r, color);

  int32_t r2 = (int32_t)r * r;
  for (int16_t dy = 0; dy <= r; ++dy) {
    int16_t dx = (int16_t)sqrtf((float)(r2 - (int32_t)dy * dy));
    drawHLine(x + r - dx, y + r - dy, dx, color);
    drawHLine(x + w - r, y + r - dy, dx, color);
    drawHLine(x + r - dx, y + h - 1 - r + dy, dx, color);
    drawHLine(x + w - r, y + h - 1 - r + dy, dx, color);
  }
}

void GfxCanvas::drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) {
  if (w <= 0 || h <= 0) return;
  int16_t max_r = (w < h ? w : h) / 2;
  if (r > max_r) r = max_r;
  drawHLine(x + r, y, w - 2 * r, color);
  drawHLine(x + r, y + h - 1, w - 2 * r, color);
  for (int16_t py = y + r; py < y + h - r; ++py) {
    setPixel(x, py, color);
    setPixel(x + w - 1, py, color);
  }
  int16_t f = 1 - r, ddF_x = 1, ddF_y = -2 * r, cx = 0, cy = r;
  while (cx <= cy) {
    setPixel(x + r - cx, y + r - cy, color);
    setPixel(x + r - cy, y + r - cx, color);
    setPixel(x + w - 1 - r + cx, y + r - cy, color);
    setPixel(x + w - 1 - r + cy, y + r - cx, color);
    setPixel(x + r - cx, y + h - 1 - r + cy, color);
    setPixel(x + r - cy, y + h - 1 - r + cx, color);
    setPixel(x + w - 1 - r + cx, y + h - 1 - r + cy, color);
    setPixel(x + w - 1 - r + cy, y + h - 1 - r + cx, color);
    if (f >= 0) {
      cy--;
      ddF_y += 2;
      f += ddF_y;
    }
    cx++;
    ddF_x += 2;
    f += ddF_x;
  }
}

void GfxCanvas::drawRing(int16_t cx, int16_t cy, int16_t r_outer, int16_t r_inner, uint16_t color) {
  if (r_outer <= 0 || r_outer <= r_inner) return;
  int32_t r_out2 = (int32_t)r_outer * r_outer;
  int32_t r_in2 = (r_inner > 0) ? (int32_t)r_inner * r_inner : 0;

  for (int16_t dy = -r_outer; dy <= r_outer; ++dy) {
    int16_t py = cy + dy;
    if (py < 0 || py >= _h) continue;
    int32_t dy2 = (int32_t)dy * dy;
    int16_t dx_out = (int16_t)sqrtf((float)(r_out2 - dy2));
    if (dy2 >= r_in2) {
      drawHLine(cx - dx_out, py, 2 * dx_out + 1, color);
    } else {
      int16_t dx_in = (int16_t)sqrtf((float)(r_in2 - dy2));
      int16_t span = dx_out - dx_in + 1;
      if (span > 0) {
        drawHLine(cx - dx_out, py, span, color);
        drawHLine(cx + dx_in, py, span, color);
      }
    }
  }
}

void GfxCanvas::drawArc(int16_t cx, int16_t cy, int16_t r_outer, int16_t r_inner,
                        float start_deg, float end_deg, uint16_t color) {
  if (end_deg <= start_deg || r_outer <= r_inner) return;
  if ((end_deg - start_deg) >= 359.9f) {
    drawRing(cx, cy, r_outer, r_inner, color);
    return;
  }

  float r_mid = (float)(r_outer + r_inner) * 0.5f;
  int16_t cap_r = (r_outer - r_inner) / 2;
  if (cap_r < 1) cap_r = 1;
  float step_deg = (float)cap_r * 0.25f;
  if (step_deg < 0.8f) step_deg = 0.8f;

  constexpr float DEG_TO_RAD_F = 0.0174532925f;
  for (float deg = start_deg; deg <= end_deg; deg += step_deg) {
    float rad = deg * DEG_TO_RAD_F;
    int16_t px = cx + (int16_t)roundf(sinf(rad) * r_mid);
    int16_t py = cy - (int16_t)roundf(cosf(rad) * r_mid);
    fillCircle(px, py, cap_r, color);
  }
  float end_rad = end_deg * DEG_TO_RAD_F;
  fillCircle(cx + (int16_t)roundf(sinf(end_rad) * r_mid),
             cy - (int16_t)roundf(cosf(end_rad) * r_mid),
             cap_r, color);
}

void GfxCanvas::drawThickLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t thickness, uint16_t color) {
  if (thickness <= 1) {
    int16_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int16_t dy = (y1 >= y0) ? -(y1 - y0) : -(y0 - y1);
    int16_t sx = (x0 < x1) ? 1 : -1;
    int16_t sy = (y0 < y1) ? 1 : -1;
    int16_t err = dx + dy;
    while (true) {
      setPixel(x0, y0, color);
      if (x0 == x1 && y0 == y1) break;
      int16_t e2 = 2 * err;
      if (e2 >= dy) { err += dy; x0 += sx; }
      if (e2 <= dx) { err += dx; y0 += sy; }
    }
    return;
  }
  int16_t dx = x1 - x0;
  int16_t dy = y1 - y0;
  int16_t adx = (dx >= 0) ? dx : -dx;
  int16_t ady = (dy >= 0) ? dy : -dy;
  int16_t steps = (adx >= ady) ? adx : ady;
  int16_t r = thickness / 2;
  if (r < 1) r = 1;
  if (steps == 0) {
    fillCircle(x0, y0, r, color);
    return;
  }
  for (int16_t i = 0; i <= steps; ++i) {
    int16_t px = (int16_t)(x0 + ((int32_t)dx * i) / steps);
    int16_t py = (int16_t)(y0 + ((int32_t)dy * i) / steps);
    fillCircle(px, py, r, color);
  }
}

static const uint8_t *lookupGlyphBitmap(uint16_t cp) {
  if (cp >= 0x0410 && cp <= 0x042F) return FONT5X7_CYR[cp - 0x0410];
  if (cp >= 0x0430 && cp <= 0x044F) return FONT5X7_CYR[cp - 0x0430];
  if (cp == 0x0401 || cp == 0x0451) return FONT5X7_CYR[32];
  if (cp >= '0' && cp <= '9') return FONT5X7_DIGITS[cp - '0'];
  if (cp >= 'A' && cp <= 'Z') return FONT5X7_LATIN[cp - 'A'];
  if (cp >= 'a' && cp <= 'z') return FONT5X7_LATIN[cp - 'a'];
  return lookupSymbolGlyph(cp);
}

static void swapI16(int16_t &a, int16_t &b) {
  int16_t t = a;
  a = b;
  b = t;
}

void GfxCanvas::fillTriangle(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t x2, int16_t y2, uint16_t color) {
  if (y0 > y1) { swapI16(y0, y1); swapI16(x0, x1); }
  if (y1 > y2) { swapI16(y1, y2); swapI16(x1, x2); }
  if (y0 > y1) { swapI16(y0, y1); swapI16(x0, x1); }
  if (y0 == y2) return;

  int32_t total_h = y2 - y0;
  for (int16_t y = y0; y <= y2; ++y) {
    bool second_half = (y > y1) || (y1 == y0);
    int32_t seg_h = second_half ? (y2 - y1) : (y1 - y0);
    if (seg_h == 0) continue;
    int32_t xa = x0 + ((int32_t)(x2 - x0) * (y - y0)) / total_h;
    int32_t xb = second_half
               ? (x1 + ((int32_t)(x2 - x1) * (y - y1)) / seg_h)
               : (x0 + ((int32_t)(x1 - x0) * (y - y0)) / seg_h);
    if (xa > xb) {
      int32_t t = xa; xa = xb; xb = t;
    }
    drawHLine((int16_t)xa, y, (int16_t)(xb - xa + 1), color);
  }
}

void GfxCanvas::drawCodepoint(int16_t x, int16_t y, uint16_t cp, uint16_t color, uint8_t scale) {
  const uint8_t *glyph = lookupGlyphBitmap(cp);
  for (int col = 0; col < 5; ++col) {
    uint8_t bits = glyph[col];
    for (int row = 0; row < 7; ++row) {
      if (bits & (1 << row)) {
        if (scale == 1) {
          setPixel(x + col, y + row, color);
        } else {
          fillRect(x + col * scale, y + row * scale, scale, scale, color);
        }
      }
    }
  }
}

int16_t GfxCanvas::measureTextWidth(const char *str, uint8_t scale) const {
  if (!str || !*str || scale == 0) return 0;
  int len = 0;
  const char *p = str;
  while (*p) {
    decodeUtf8(p);
    len++;
  }
  if (len == 0) return 0;
  return (int16_t)((len * 6 - 1) * scale);
}

void GfxCanvas::drawText(int16_t x, int16_t y, const char *str, uint16_t color, uint8_t scale) {
  if (!str) return;
  int16_t step = 6 * scale;
  while (*str) {
    uint16_t cp = decodeUtf8(str);
    drawCodepoint(x, y, cp, color, scale);
    x += step;
  }
}

void GfxCanvas::drawTextCentered(int16_t cx, int16_t y, const char *str, uint16_t color, uint8_t scale) {
  int16_t text_w = measureTextWidth(str, scale);
  if (text_w <= 0) return;
  drawText(cx - text_w / 2, y, str, color, scale);
}

void GfxCanvas::drawTextClipped(int16_t x, int16_t y, int16_t clip_x0, int16_t clip_x1,
                                const char *str, uint16_t color, uint8_t scale) {
  if (!str || clip_x1 <= clip_x0 || scale == 0) return;
  int16_t step = 6 * scale;
  int16_t glyph_w = 5 * scale;
  while (*str) {
    uint16_t cp = decodeUtf8(str);
    if (x + glyph_w > clip_x0 && x < clip_x1) {
      const uint8_t *glyph = lookupGlyphBitmap(cp);
      for (int col = 0; col < 5; ++col) {
        int16_t px0 = x + col * scale;
        int16_t px1 = px0 + scale;
        if (px1 <= clip_x0 || px0 >= clip_x1) continue;
        if (px0 < clip_x0) px0 = clip_x0;
        if (px1 > clip_x1) px1 = clip_x1;
        int16_t pw = px1 - px0;
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; ++row) {
          if (bits & (1 << row)) {
            if (pw == 1 && scale == 1) {
              setPixel(px0, y + row, color);
            } else {
              fillRect(px0, y + row * scale, pw, scale, color);
            }
          }
        }
      }
    }
    x += step;
    if (x >= clip_x1) break;
  }
}

void GfxCanvas::drawTextWrapped(int16_t x, int16_t y, int16_t max_w, uint8_t max_lines,
                                const char *str, uint16_t color, uint8_t scale) {
  if (!str || !*str || max_lines == 0 || scale == 0) return;
  int16_t char_w = 6 * scale;
  int16_t line_h = 9 * scale;
  int max_chars = (max_w + scale) / char_w;
  if (max_chars < 4) max_chars = 4;
  if (max_chars > 64) max_chars = 64;

  uint16_t line_cp[64];
  const char *p = str;

  for (uint8_t line = 0; line < max_lines && *p; ++line) {
    while (*p == ' ') p++;
    if (!*p) break;

    int len = 0;
    int last_space = -1;
    const char *after_space = nullptr;
    bool hit_eol = false;

    while (*p && len < max_chars) {
      uint16_t cp = decodeUtf8(p);
      if (cp == '\n') {
        hit_eol = true;
        break;
      }
      if (cp == '\r') continue;
      if (cp == ' ') {
        last_space = len;
        after_space = p;
      }
      line_cp[len++] = cp;
    }

    int draw_len = len;
    if (!hit_eol && *p && len == max_chars && last_space > 0) {
      draw_len = last_space;
      p = after_space;
    }

    bool truncated = (line + 1 == max_lines && *p != '\0');
    if (truncated && draw_len >= 3) {
      int dots_start = draw_len - 3;
      line_cp[dots_start] = '.';
      line_cp[dots_start + 1] = '.';
      line_cp[dots_start + 2] = '.';
    }

    for (int i = 0; i < draw_len; ++i) {
      drawCodepoint(x + i * char_w, y, line_cp[i], color, scale);
    }
    y += line_h;
  }
}

void GfxCanvas::drawBigDigit(int16_t x, int16_t y, int16_t w, int16_t h, int16_t t, uint8_t digit, uint16_t color) {
  // Segments: a(top), b(tr), c(br), d(bot), e(bl), f(tl), g(mid)
  static const uint8_t SEG_LUT[10] = {
    0x3F, // 0
    0x06, // 1
    0x5B, // 2
    0x4F, // 3
    0x66, // 4
    0x6D, // 5
    0x7D, // 6
    0x07, // 7
    0x7F, // 8
    0x6F  // 9
  };
  uint8_t mask = (digit < 10) ? SEG_LUT[digit] : 0;
  int16_t half_h = h / 2;
  int16_t r = t / 2;
  if (mask & 0x01) fillRoundRect(x + t, y, w - 2 * t, t, r, color);                 // a
  if (mask & 0x02) fillRoundRect(x + w - t, y + t, t, half_h - t - r, r, color);    // b
  if (mask & 0x04) fillRoundRect(x + w - t, y + half_h + r, t, half_h - t - r, r, color); // c
  if (mask & 0x08) fillRoundRect(x + t, y + h - t, w - 2 * t, t, r, color);         // d
  if (mask & 0x10) fillRoundRect(x, y + half_h + r, t, half_h - t - r, r, color);    // e
  if (mask & 0x20) fillRoundRect(x, y + t, t, half_h - t - r, r, color);             // f
  if (mask & 0x40) fillRoundRect(x + t, y + half_h - r, w - 2 * t, t, r, color);    // g
}

void GfxCanvas::drawBigTime(int16_t cx, int16_t cy, uint8_t mm, uint8_t ss, uint16_t color, bool show_colon) {
  const int16_t dw = 48;
  const int16_t dh = 92;
  const int16_t dt = 10;
  const int16_t gap = 10;
  const int16_t colon_w = 18;
  const int16_t total_w = 4 * dw + 2 * gap + colon_w + 16;

  int16_t x0 = cx - total_w / 2;
  int16_t y0 = cy - dh / 2;

  drawBigDigit(x0, y0, dw, dh, dt, (mm / 10) % 10, color);
  drawBigDigit(x0 + dw + gap, y0, dw, dh, dt, mm % 10, color);

  int16_t colon_cx = x0 + 2 * dw + gap + 8 + colon_w / 2;
  if (show_colon) {
    fillCircle(colon_cx, cy - 18, 6, color);
    fillCircle(colon_cx, cy + 18, 6, color);
  }

  int16_t x_sec = colon_cx + colon_w / 2 + 8;
  drawBigDigit(x_sec, y0, dw, dh, dt, (ss / 10) % 10, color);
  drawBigDigit(x_sec + dw + gap, y0, dw, dh, dt, ss % 10, color);
}

void GfxCanvas::drawBigNumber2(int16_t cx, int16_t cy, uint8_t val, int16_t dw, int16_t dh,
                               int16_t dt, int16_t gap, uint16_t color) {
  int16_t total_w = 2 * dw + gap;
  int16_t x0 = cx - total_w / 2;
  int16_t y0 = cy - dh / 2;
  drawBigDigit(x0, y0, dw, dh, dt, (val / 10) % 10, color);
  drawBigDigit(x0 + dw + gap, y0, dw, dh, dt, val % 10, color);
}

void GfxCanvas::drawBatteryIcon(int16_t x, int16_t y, int16_t w, int16_t h,
                                uint8_t pct, bool charging, bool usb_only) {
  if (w < 14 || h < 8) return;
  int16_t nub_w = (w >= 36) ? 4 : 3;
  int16_t body_w = w - nub_w;
  int16_t nub_h = h / 2;
  if (nub_h < 4) nub_h = 4;

  uint16_t outline = usb_only ? rgb565(0, 215, 255) : rgb565(185, 200, 220);
  uint16_t fill_col = usb_only ? rgb565(0, 215, 255)
                    : charging ? rgb565(75, 245, 135)
                    : (pct >= 50) ? rgb565(75, 245, 135)
                    : (pct >= 20) ? rgb565(255, 185, 40)
                                  : rgb565(255, 70, 90);

  drawRoundRect(x, y, body_w, h, 4, outline);
  if (h >= 16) {
    drawRoundRect(x + 1, y + 1, body_w - 2, h - 2, 3, outline);
  }
  fillRect(x + body_w, y + (h - nub_h) / 2, nub_w, nub_h, outline);

  int16_t pad = (h >= 18) ? 4 : 3;
  int16_t inner_w = body_w - 2 * pad;
  int16_t inner_h = h - 2 * pad;
  if (inner_w > 0 && inner_h > 0 && !usb_only) {
    if (pct > 100) pct = 100;
    int16_t bar_w = (int16_t)((int32_t)inner_w * pct / 100);
    if (pct > 0 && bar_w < 2) bar_w = 2;
    if (bar_w > 0) {
      fillRoundRect(x + pad, y + pad, bar_w, inner_h, 2, fill_col);
    }
  }

  if (charging && h >= 16) {
    int16_t cx = x + body_w / 2;
    int16_t cy = y + h / 2;
    uint16_t bolt = rgb565(255, 255, 255);
    fillRect(cx - 4, cy - 1, 9, 3, bolt);
    fillRect(cx - 1, cy - 4, 3, 9, bolt);
  }
}

void GfxCanvas::drawWeatherIcon(int16_t cx, int16_t cy, uint8_t icon_code, int16_t size) {
  int16_t s = (size < 14) ? 14 : size;
  uint16_t sun_col = rgb565(255, 205, 55);
  uint16_t cloud_col = rgb565(198, 214, 232);
  uint16_t cloud_dark = rgb565(132, 152, 178);
  uint16_t rain_col = rgb565(80, 185, 255);
  uint16_t snow_col = rgb565(225, 240, 255);

  if (icon_code == 0) {
    int16_t sr = (int16_t)(s * 30 / 100);
    if (sr < 4) sr = 4;
    fillCircle(cx, cy, sr, sun_col);
    int16_t r0 = sr + 3;
    int16_t r1 = sr + (s >= 22 ? 6 : 4);
    for (int i = 0; i < 8; ++i) {
      float a = (float)i * 0.78539816f;
      int16_t x0 = cx + (int16_t)roundf(cosf(a) * r0);
      int16_t y0 = cy + (int16_t)roundf(sinf(a) * r0);
      int16_t x1 = cx + (int16_t)roundf(cosf(a) * r1);
      int16_t y1 = cy + (int16_t)roundf(sinf(a) * r1);
      drawThickLine(x0, y0, x1, y1, 2, sun_col);
    }
    return;
  }

  int16_t cl_y = (icon_code == 2 || icon_code == 3 || icon_code == 5) ? (cy - 2) : (cy + 2);
  if (icon_code == 1) {
    fillCircle(cx - s / 4, cy - s / 4, s / 4, sun_col);
  }
  uint16_t cc = (icon_code == 3 || icon_code == 5) ? cloud_dark : cloud_col;
  int16_t br = s / 4;
  if (br < 4) br = 4;
  fillCircle(cx - br, cl_y + 2, br - 1, cc);
  fillCircle(cx, cl_y - 2, br + 1, cc);
  fillCircle(cx + br, cl_y + 2, br - 1, cc);
  fillRoundRect(cx - br - (br - 1), cl_y, (br + (br - 1)) * 2, br + 1, br / 2, cc);

  if (icon_code == 3 || icon_code == 5) {
    int16_t dy = cl_y + br + 3;
    drawThickLine(cx - 6, dy, cx - 8, dy + 4, 2, rain_col);
    drawThickLine(cx, dy + 1, cx - 2, dy + 5, 2, rain_col);
    drawThickLine(cx + 6, dy, cx + 4, dy + 4, 2, rain_col);
    if (icon_code == 5) {
      fillTriangle(cx + 1, cl_y + 2, cx - 3, cl_y + 9, cx + 2, cl_y + 9, sun_col);
      fillTriangle(cx - 1, cl_y + 8, cx + 4, cl_y + 8, cx - 2, cl_y + 15, sun_col);
    }
  } else if (icon_code == 2) {
    int16_t dy = cl_y + br + 4;
    fillCircle(cx - 6, dy, 2, snow_col);
    fillCircle(cx, dy + 2, 2, snow_col);
    fillCircle(cx + 6, dy, 2, snow_col);
  }
}

void GfxCanvas::drawBellIcon(int16_t cx, int16_t cy, uint16_t color) {
  fillCircle(cx, cy - 11, 2, color);
  fillCircle(cx, cy - 3, 7, color);
  fillRect(cx - 7, cy - 3, 15, 8, color);
  fillRoundRect(cx - 10, cy + 4, 21, 4, 2, color);
  fillCircle(cx, cy + 10, 3, color);
}

void GfxCanvas::drawSpeakerIcon(int16_t cx, int16_t cy, uint8_t level, uint16_t color) {
  fillRoundRect(cx - 11, cy - 4, 6, 9, 1, color);
  fillTriangle(cx - 7, cy - 4, cx - 7, cy + 4, cx, cy - 10, color);
  fillTriangle(cx - 7, cy + 4, cx, cy - 10, cx, cy + 10, color);
  if (level == 0) {
    uint16_t xcol = rgb565(255, 95, 110);
    drawThickLine(cx + 4, cy - 5, cx + 11, cy + 5, 2, xcol);
    drawThickLine(cx + 11, cy - 5, cx + 4, cy + 5, 2, xcol);
  } else {
    if (level >= 1) drawArc(cx + 1, cy, 7, 5, 48.0f, 132.0f, color);
    if (level >= 2) drawArc(cx + 1, cy, 11, 9, 44.0f, 136.0f, color);
    if (level >= 3) drawArc(cx + 1, cy, 15, 13, 40.0f, 140.0f, color);
  }
}

void GfxCanvas::drawMoonIcon(int16_t cx, int16_t cy, uint16_t color, uint16_t bg_color) {
  fillCircle(cx, cy, 11, color);
  fillCircle(cx + 5, cy - 4, 9, bg_color);
}

void GfxCanvas::drawBluetoothIcon(int16_t cx, int16_t cy, uint16_t color) {
  drawThickLine(cx, cy - 11, cx, cy + 11, 2, color);
  drawThickLine(cx, cy - 11, cx + 6, cy - 5, 2, color);
  drawThickLine(cx + 6, cy - 5, cx - 6, cy + 5, 2, color);
  drawThickLine(cx, cy + 11, cx + 6, cy + 5, 2, color);
  drawThickLine(cx + 6, cy + 5, cx - 6, cy - 5, 2, color);
}

void GfxCanvas::drawPhoneIcon(int16_t cx, int16_t cy, uint16_t color, bool ringing) {
  drawRoundRect(cx - 7, cy - 12, 15, 24, 3, color);
  drawRoundRect(cx - 6, cy - 11, 13, 22, 2, color);
  fillRect(cx - 3, cy - 9, 7, 2, color);
  fillCircle(cx, cy + 8, 2, color);
  if (ringing) {
    drawArc(cx, cy, 14, 12, 55.0f, 125.0f, color);
    drawArc(cx, cy, 14, 12, 235.0f, 305.0f, color);
  }
}

void GfxCanvas::drawNoteIcon(int16_t cx, int16_t cy, uint16_t color) {
  fillCircle(cx - 6, cy + 6, 4, color);
  fillCircle(cx + 6, cy + 4, 4, color);
  fillRect(cx - 3, cy - 9, 3, 15, color);
  fillRect(cx + 9, cy - 11, 3, 15, color);
  drawThickLine(cx - 2, cy - 9, cx + 10, cy - 11, 3, color);
}
