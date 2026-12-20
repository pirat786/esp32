#include "gfx_canvas.h"
#include "ui_font.h"

#include <string.h>
#include <math.h>

static const AaFont &selectAaFont(uint8_t scale) {
  if (scale <= 1) return FONT_S;
  if (scale == 2) return FONT_M;
  return FONT_L;
}

static const AaGlyph *findAaGlyph(const AaFont &f, uint16_t cp) {
  // Binary search sorted codepoints table
  int lo = 0;
  int hi = (int)f.count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    uint16_t v = f.codepoints[mid];
    if (v == cp) return &f.glyphs[mid];
    if (v < cp) lo = mid + 1;
    else hi = mid - 1;
  }
  // Fallback to '?' (index 31 if ASCII starts at 0x20, or binary search)
  lo = 0;
  hi = (int)f.count - 1;
  while (lo <= hi) {
    int mid = (lo + hi) >> 1;
    uint16_t v = f.codepoints[mid];
    if (v == '?') return &f.glyphs[mid];
    if (v < '?') lo = mid + 1;
    else hi = mid - 1;
  }
  return &f.glyphs[0];
}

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

static inline int32_t isqrt32(int32_t n) {
  if (n <= 0) return 0;
  uint32_t x = (uint32_t)n;
  uint32_t res = 0;
  uint32_t bit = 1UL << 30;
  while (bit > x) bit >>= 2;
  while (bit != 0) {
    if (x >= res + bit) {
      x -= res + bit;
      res = (res >> 1) + bit;
    } else {
      res >>= 1;
    }
    bit >>= 2;
  }
  return (int32_t)res;
}

GfxCanvas::GfxCanvas(uint16_t *buf, int16_t w, int16_t h)
  : _buf(buf), _w(w), _h(h), _win_x(0), _win_y(0), _win_w(w), _win_h(h), _precleared_zero(false) {}

void GfxCanvas::setWindow(uint16_t *buf, int16_t wx, int16_t wy, int16_t ww, int16_t wh, bool precleared_zero) {
  _buf = buf;
  _win_x = wx;
  _win_y = wy;
  _win_w = ww;
  _win_h = wh;
  _precleared_zero = precleared_zero;
}

void GfxCanvas::clear(uint16_t color) {
  if (!_buf || _win_w <= 0 || _win_h <= 0) return;
  if (color == 0 && _precleared_zero) {
    _precleared_zero = false;
    return;
  }
  _precleared_zero = false;
  size_t total = (size_t)_win_w * (size_t)_win_h;
  if (color == 0) {
    memset(_buf, 0, total * sizeof(uint16_t));
    return;
  }
  uint32_t pair = ((uint32_t)color << 16) | color;
  size_t i = 0;
  if ((((uintptr_t)_buf & 2u) != 0) && total > 0) {
    _buf[i++] = color;
  }
  uint32_t *p32 = (uint32_t *)(_buf + i);
  size_t pairs = (total - i) >> 1;
  for (size_t p = 0; p < pairs; ++p) {
    p32[p] = pair;
  }
  i += pairs << 1;
  if (i < total) {
    _buf[i] = color;
  }
}

void GfxCanvas::setPixel(int16_t x, int16_t y, uint16_t color) {
  if (!_buf) return;
  int16_t lx = x - _win_x;
  int16_t ly = y - _win_y;
  if (lx < 0 || lx >= _win_w || ly < 0 || ly >= _win_h) return;
  _buf[(size_t)ly * (size_t)_win_w + (size_t)lx] = color;
}

void GfxCanvas::drawHLine(int16_t x, int16_t y, int16_t w, uint16_t color) {
  if (!_buf || w <= 0) return;
  int16_t ly = y - _win_y;
  if (ly < 0 || ly >= _win_h) return;
  int16_t lx0 = x - _win_x;
  int16_t lx1 = lx0 + w;
  if (lx0 < 0) lx0 = 0;
  if (lx1 > _win_w) lx1 = _win_w;
  if (lx0 >= lx1) return;
  uint16_t *row = _buf + (size_t)ly * (size_t)_win_w;
  int16_t i = lx0;
  if ((((uintptr_t)(row + i) & 2u) != 0) && i < lx1) {
    row[i++] = color;
  }
  uint32_t pair = ((uint32_t)color << 16) | color;
  uint32_t *p32 = (uint32_t *)(row + i);
  int16_t pairs = (lx1 - i) >> 1;
  for (int16_t p = 0; p < pairs; ++p) {
    p32[p] = pair;
  }
  i += pairs << 1;
  if (i < lx1) {
    row[i] = color;
  }
}

void GfxCanvas::fillRect(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color) {
  if (w <= 0 || h <= 0) return;
  int16_t win_y1 = _win_y + _win_h;
  if (y + h <= _win_y || y >= win_y1) return;
  int16_t y0 = (y < _win_y) ? _win_y : y;
  int16_t y1 = (y + h > win_y1) ? win_y1 : (y + h);
  for (int16_t row = y0; row < y1; ++row) {
    drawHLine(x, row, w, color);
  }
}

void GfxCanvas::fillCircle(int16_t cx, int16_t cy, int16_t r, uint16_t color) {
  if (r < 0) return;
  if (cy + r < _win_y || cy - r >= _win_y + _win_h) return;
  if (r == 0) {
    setPixel(cx, cy, color);
    return;
  }
  // Integer midpoint circle algorithm: zero FPU sqrtf, each row drawn once
  int16_t x = r;
  int16_t y = 0;
  int16_t err = 1 - x;
  drawHLine(cx - x, cy, 2 * x + 1, color);
  while (x > y) {
    y++;
    if (err < 0) {
      err += 2 * y + 1;
    } else {
      drawHLine(cx - y + 1, cy + x, 2 * (y - 1) + 1, color);
      drawHLine(cx - y + 1, cy - x, 2 * (y - 1) + 1, color);
      x--;
      err += 2 * (y - x) + 1;
    }
    if (x >= y) {
      drawHLine(cx - x, cy + y, 2 * x + 1, color);
      drawHLine(cx - x, cy - y, 2 * x + 1, color);
    }
  }
}

void GfxCanvas::drawCircle(int16_t cx, int16_t cy, int16_t r, uint16_t color) {
  if (r < 0) return;
  if (cy + r < _win_y || cy - r >= _win_y + _win_h) return;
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
  if (y + h <= _win_y || y >= _win_y + _win_h) return;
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
    int16_t dx = (int16_t)isqrt32(r2 - (int32_t)dy * dy);
    drawHLine(x + r - dx, y + r - dy, dx, color);
    drawHLine(x + w - r, y + r - dy, dx, color);
    drawHLine(x + r - dx, y + h - 1 - r + dy, dx, color);
    drawHLine(x + w - r, y + h - 1 - r + dy, dx, color);
  }
}

void GfxCanvas::drawRoundRect(int16_t x, int16_t y, int16_t w, int16_t h, int16_t r, uint16_t color) {
  if (w <= 0 || h <= 0) return;
  if (y + h <= _win_y || y >= _win_y + _win_h) return;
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
  int16_t win_y1 = _win_y + _win_h;
  int16_t dy0 = _win_y - cy;
  int16_t dy1 = win_y1 - 1 - cy;
  if (dy0 < -r_outer) dy0 = -r_outer;
  if (dy1 > r_outer) dy1 = r_outer;
  if (dy0 > dy1) return;
  int32_t r_out2 = (int32_t)r_outer * r_outer;
  int32_t r_in2 = (r_inner > 0) ? (int32_t)r_inner * r_inner : 0;

  for (int16_t dy = dy0; dy <= dy1; ++dy) {
    int16_t py = cy + dy;
    int32_t dy2 = (int32_t)dy * dy;
    int16_t dx_out = (int16_t)isqrt32(r_out2 - dy2);
    if (dy2 >= r_in2) {
      drawHLine(cx - dx_out, py, 2 * dx_out + 1, color);
    } else {
      int16_t dx_in = (int16_t)isqrt32(r_in2 - dy2);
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
  if (!_buf || end_deg <= start_deg || r_outer <= r_inner) return;
  int16_t win_y1 = _win_y + _win_h;
  if (cy + r_outer < _win_y || cy - r_outer >= win_y1) return;
  float sweep = end_deg - start_deg;
  if (sweep >= 359.9f) {
    drawRing(cx, cy, r_outer, r_inner, color);
    return;
  }

  constexpr float DEG_TO_RAD_F = 0.0174532925f;
  float s_rad = start_deg * DEG_TO_RAD_F;
  float e_rad = end_deg * DEG_TO_RAD_F;
  int32_t sx = (int32_t)lroundf(sinf(s_rad) * 1024.0f);
  int32_t sy = (int32_t)lroundf(-cosf(s_rad) * 1024.0f);
  int32_t ex = (int32_t)lroundf(sinf(e_rad) * 1024.0f);
  int32_t ey = (int32_t)lroundf(-cosf(e_rad) * 1024.0f);
  bool wide = (sweep > 180.0f);

  int32_t r_out2 = (int32_t)r_outer * r_outer;
  int32_t r_in2 = (r_inner > 0) ? (int32_t)r_inner * r_inner : 0;
  int16_t min_dx = (int16_t)(_win_x - cx);
  int16_t max_dx = (int16_t)(_win_x + _win_w - 1 - cx);
  int16_t base_x = (int16_t)(cx - _win_x);
  int16_t dy0 = _win_y - cy;
  int16_t dy1 = win_y1 - 1 - cy;
  if (dy0 < -r_outer) dy0 = -r_outer;
  if (dy1 > r_outer) dy1 = r_outer;

  for (int16_t dy = dy0; dy <= dy1; ++dy) {
    int16_t py = cy + dy;
    int32_t dy2 = (int32_t)dy * dy;
    int16_t dx_out = (int16_t)isqrt32(r_out2 - dy2);
    uint16_t *row_base = _buf + (size_t)(py - _win_y) * (size_t)_win_w;

    int16_t spans[2][2];
    int n_spans = 0;
    if (dy2 >= r_in2) {
      spans[0][0] = -dx_out;
      spans[0][1] = dx_out;
      n_spans = 1;
    } else {
      int16_t dx_in = (int16_t)isqrt32(r_in2 - dy2);
      spans[0][0] = -dx_out;
      spans[0][1] = -dx_in;
      spans[1][0] = dx_in;
      spans[1][1] = dx_out;
      n_spans = 2;
    }

    int32_t base_cs = sx * dy;
    int32_t base_ce = ex * dy;
    for (int s = 0; s < n_spans; ++s) {
      int16_t xL = spans[s][0];
      int16_t xR = spans[s][1];
      if (xL < min_dx) xL = min_dx;
      if (xR > max_dx) xR = max_dx;
      if (xL > xR) continue;
      int32_t cs = base_cs - sy * xL;
      int32_t ce = base_ce - ey * xL;
      if (wide) {
        for (int16_t dx = xL; dx <= xR; ++dx) {
          if (cs >= 0 || ce <= 0) row_base[base_x + dx] = color;
          cs -= sy;
          ce -= ey;
        }
      } else {
        for (int16_t dx = xL; dx <= xR; ++dx) {
          if (cs >= 0 && ce <= 0) row_base[base_x + dx] = color;
          cs -= sy;
          ce -= ey;
        }
      }
    }
  }

  float r_mid = (float)(r_outer + r_inner) * 0.5f;
  int16_t cap_r = (r_outer - r_inner) / 2;
  if (cap_r >= 1) {
    fillCircle(cx + (int16_t)lroundf(sinf(s_rad) * r_mid),
               cy - (int16_t)lroundf(cosf(s_rad) * r_mid),
               cap_r, color);
    fillCircle(cx + (int16_t)lroundf(sinf(e_rad) * r_mid),
               cy - (int16_t)lroundf(cosf(e_rad) * r_mid),
               cap_r, color);
  }
}

void GfxCanvas::drawThickLine(int16_t x0, int16_t y0, int16_t x1, int16_t y1, int16_t thickness, uint16_t color) {
  int16_t r_cull = (thickness <= 1) ? 0 : ((thickness / 2) < 1 ? 1 : (thickness / 2));
  int16_t min_y = (y0 < y1) ? y0 : y1;
  int16_t max_y = (y0 > y1) ? y0 : y1;
  if (max_y + r_cull < _win_y || min_y - r_cull >= _win_y + _win_h) return;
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
  int16_t step = (r >= 4) ? (r / 2) : 1;
  for (int16_t i = 0; i < steps; i += step) {
    int16_t px = (int16_t)(x0 + ((int32_t)dx * i) / steps);
    int16_t py = (int16_t)(y0 + ((int32_t)dy * i) / steps);
    fillCircle(px, py, r, color);
  }
  fillCircle(x1, y1, r, color);
}

static void drawAaGlyphClipped(uint16_t *buf, int16_t win_x, int16_t win_y, int16_t win_w, int16_t win_h,
                               int16_t x, int16_t y, const AaFont &f, const AaGlyph &g,
                               int16_t clip_x0, int16_t clip_x1, uint16_t color) {
  if (!buf || g.w == 0 || g.h == 0) return;
  int16_t gx0 = x + g.x_off;
  int16_t gy0 = y + g.y_off;
  int16_t gx1 = gx0 + g.w;
  int16_t gy1 = gy0 + g.h;
  if (clip_x0 < win_x) clip_x0 = win_x;
  int16_t win_x1 = win_x + win_w;
  if (clip_x1 > win_x1) clip_x1 = win_x1;
  int16_t dx0 = (gx0 > clip_x0) ? gx0 : clip_x0;
  int16_t dx1 = (gx1 < clip_x1) ? gx1 : clip_x1;
  int16_t dy0 = (gy0 > win_y) ? gy0 : win_y;
  int16_t win_y1 = win_y + win_h;
  int16_t dy1 = (gy1 < win_y1) ? gy1 : win_y1;
  if (dx0 >= dx1 || dy0 >= dy1) return;

  uint16_t fg = __builtin_bswap16(color);
  uint16_t fr = (fg >> 11) & 0x1F;
  uint16_t fg_c = (fg >> 5) & 0x3F;
  uint16_t fb = fg & 0x1F;

  uint32_t row_bytes = ((uint32_t)g.w + 1u) >> 1;
  const uint8_t *base = f.alpha4 + g.offset;
  int16_t sx0 = dx0 - gx0;
  int16_t sx1 = dx1 - gx0;
  int16_t x_off = gx0 - win_x;

  for (int16_t py = dy0; py < dy1; ++py) {
    const uint8_t *srow = base + (uint32_t)(py - gy0) * row_bytes;
    uint16_t *drow_base = buf + (size_t)(py - win_y) * (size_t)win_w;
    for (int16_t sx = sx0; sx < sx1; ++sx) {
      uint8_t byte = srow[sx >> 1];
      uint8_t a = (sx & 1) ? (byte & 0x0F) : (byte >> 4);
      if (a == 0) continue;
      int16_t dx = x_off + sx;
      if (a == 15) {
        drow_base[dx] = color;
      } else {
        uint16_t bg = __builtin_bswap16(drow_base[dx]);
        uint16_t a16 = (uint16_t)(a + (a >> 3)); // 1..15 -> 1..16
        uint16_t inv16 = (uint16_t)(16u - a16);
        uint16_t br = (bg >> 11) & 0x1F;
        uint16_t bg_c = (bg >> 5) & 0x3F;
        uint16_t bb = bg & 0x1F;
        uint16_t r = (uint16_t)((fr * a16 + br * inv16 + 8u) >> 4);
        uint16_t gc = (uint16_t)((fg_c * a16 + bg_c * inv16 + 8u) >> 4);
        uint16_t b = (uint16_t)((fb * a16 + bb * inv16 + 8u) >> 4);
        drow_base[dx] = __builtin_bswap16((uint16_t)((r << 11) | (gc << 5) | b));
      }
    }
  }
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
  int16_t win_y1 = _win_y + _win_h - 1;
  int16_t ys = (y0 > _win_y) ? y0 : _win_y;
  int16_t ye = (y2 < win_y1) ? y2 : win_y1;
  for (int16_t y = ys; y <= ye; ++y) {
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
  const AaFont &f = selectAaFont(scale);
  if (y + (int16_t)f.line_h + 4 <= _win_y || y - 4 >= _win_y + _win_h) return;
  const AaGlyph *g = findAaGlyph(f, cp);
  drawAaGlyphClipped(_buf, _win_x, _win_y, _win_w, _win_h, x, y, f, *g, _win_x, _win_x + _win_w, color);
}

int16_t GfxCanvas::measureTextWidth(const char *str, uint8_t scale) const {
  if (!str || !*str || scale == 0) return 0;
  const AaFont &f = selectAaFont(scale);
  int32_t w = 0;
  const char *p = str;
  while (*p) {
    uint16_t cp = decodeUtf8(p);
    w += findAaGlyph(f, cp)->adv;
  }
  return (int16_t)w;
}

void GfxCanvas::drawText(int16_t x, int16_t y, const char *str, uint16_t color, uint8_t scale) {
  if (!str || !_buf || scale == 0) return;
  const AaFont &f = selectAaFont(scale);
  if (y + (int16_t)f.line_h + 4 <= _win_y || y - 4 >= _win_y + _win_h) return;
  while (*str) {
    uint16_t cp = decodeUtf8(str);
    const AaGlyph *g = findAaGlyph(f, cp);
    drawAaGlyphClipped(_buf, _win_x, _win_y, _win_w, _win_h, x, y, f, *g, _win_x, _win_x + _win_w, color);
    x += g->adv;
  }
}

void GfxCanvas::drawTextCentered(int16_t cx, int16_t y, const char *str, uint16_t color, uint8_t scale) {
  if (!str || !*str || !_buf || scale == 0) return;
  const AaFont &f = selectAaFont(scale);
  if (y + (int16_t)f.line_h + 4 <= _win_y || y - 4 >= _win_y + _win_h) return;
  int16_t text_w = measureTextWidth(str, scale);
  if (text_w <= 0) return;
  drawText(cx - text_w / 2, y, str, color, scale);
}

void GfxCanvas::drawTextClipped(int16_t x, int16_t y, int16_t clip_x0, int16_t clip_x1,
                                const char *str, uint16_t color, uint8_t scale) {
  if (!str || !_buf || clip_x1 <= clip_x0 || scale == 0) return;
  const AaFont &f = selectAaFont(scale);
  if (y + (int16_t)f.line_h + 4 <= _win_y || y - 4 >= _win_y + _win_h) return;
  while (*str) {
    uint16_t cp = decodeUtf8(str);
    const AaGlyph *g = findAaGlyph(f, cp);
    if (x + g->x_off + g->w > clip_x0 && x + g->x_off < clip_x1) {
      drawAaGlyphClipped(_buf, _win_x, _win_y, _win_w, _win_h, x, y, f, *g, clip_x0, clip_x1, color);
    }
    x += g->adv;
    if (x >= clip_x1) break;
  }
}

void GfxCanvas::drawTextWrapped(int16_t x, int16_t y, int16_t max_w, uint8_t max_lines,
                                const char *str, uint16_t color, uint8_t scale) {
  if (!str || !*str || !_buf || max_lines == 0 || scale == 0) return;
  const AaFont &f = selectAaFont(scale);
  int16_t line_h = (int16_t)(f.line_h + 3);
  if (y + (int16_t)max_lines * line_h + 4 <= _win_y || y - 4 >= _win_y + _win_h) return;
  uint16_t line_cp[96];
  const char *p = str;

  for (uint8_t line = 0; line < max_lines && *p; ++line) {
    while (*p == ' ') p++;
    if (!*p) break;

    int len = 0;
    int32_t cur_w = 0;
    int last_space = -1;
    const char *after_space = nullptr;
    bool hit_eol = false;

    while (*p && len < 96) {
      const char *prev_p = p;
      uint16_t cp = decodeUtf8(p);
      if (cp == '\n') {
        hit_eol = true;
        break;
      }
      if (cp == '\r') continue;
      uint8_t adv = findAaGlyph(f, cp)->adv;
      if (len > 0 && cur_w + adv > max_w) {
        p = prev_p;
        break;
      }
      if (cp == ' ') {
        last_space = len;
        after_space = p;
      }
      line_cp[len++] = cp;
      cur_w += adv;
    }

    int draw_len = len;
    if (!hit_eol && *p && last_space > 0) {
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

    int16_t cx = x;
    for (int i = 0; i < draw_len; ++i) {
      const AaGlyph *g = findAaGlyph(f, line_cp[i]);
      drawAaGlyphClipped(_buf, _win_x, _win_y, _win_w, _win_h, cx, y, f, *g, _win_x, x + max_w + 4, color);
      cx += g->adv;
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
