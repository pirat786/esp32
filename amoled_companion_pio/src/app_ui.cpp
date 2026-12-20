#include "app_ui.h"
#include "board_config.h"
#include "ble_notify.h"
#include "bsp_audio.h"
#include "pwr_log.h"

#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

static constexpr uint16_t SLEEP_TIMEOUTS[5] = { 0, 15, 30, 60, 10 };

static bool hitRect(int16_t x, int16_t y, int16_t rx, int16_t ry, int16_t rw, int16_t rh) {
  return (x >= rx && x < rx + rw && y >= ry && y < ry + rh);
}

static bool hitOuterRing(int16_t x, int16_t y) {
  if (y >= 380) return false;
  float dx = (float)(x - 233);
  float dy = (float)(y - 233);
  float r = sqrtf(dx * dx + dy * dy);
  return (r >= 170.0f && r <= 235.0f);
}

static float computeDialAngleDeg(int16_t x, int16_t y) {
  float dx = (float)(x - 233);
  float dy = (float)(y - 233);
  float deg = atan2f(dx, -dy) * 57.2957795f;
  if (deg < 0.0f) deg += 360.0f;
  return deg;
}

static uint16_t moodColor(uint8_t mood) {
  static const uint16_t MOOD_COLORS[5] = {
    rgb565(0, 225, 255),   // РАДОСТЬ
    rgb565(255, 185, 35),  // ИНТЕРЕС
    rgb565(75, 255, 140),  // КРУТОЙ
    rgb565(255, 85, 175),  // ЛЮБОВЬ
    rgb565(120, 140, 255)  // СОННЫЙ
  };
  return MOOD_COLORS[mood % 5];
}

static const char *moodLabel(uint8_t mood) {
  static const char *LABELS[5] = { "РАДОСТЬ", "ИНТЕРЕС", "КРУТОЙ", "ЛЮБОВЬ", "СОННЫЙ" };
  return LABELS[mood % 5];
}

static const char *weatherCondLabel(uint8_t icon) {
  switch (icon) {
    case 0:  return "ПЕРЕМЕННО";
    case 1:  return "ЯСНО";
    case 2:  return "СНЕГ";
    case 3:  return "ДОЖДЬ";
    case 4:  return "ОБЛАЧНО";
    case 5:  return "ШТОРМ";
    case 6:  return "ВЕТЕР";
    case 7:  return "ТУМАН";
    default: return "";
  }
}

static const char *volumeLabel(uint8_t lvl) {
  static const char *LABELS[4] = { "ВЫКЛ", "ТИХО", "СРЕД", "МАКС" };
  return LABELS[lvl % 4];
}

static const char *sleepLabel(uint8_t idx) {
  static const char *LABELS[5] = { "ВЫКЛ", "15 СЕК", "30 СЕК", "60 СЕК", "ЭКО" };
  return LABELS[idx % 5];
}

static const char *dowShortRu(uint8_t dow) {
  static const char *DAYS[7] = { "ВС", "ПН", "ВТ", "СР", "ЧТ", "ПТ", "СБ" };
  return DAYS[dow % 7];
}

static bool formatDateRu(char *out, size_t out_sz) {
  static const char *MONTHS[12] = {
    "ЯНВ", "ФЕВ", "МАР", "АПР", "МАЙ", "ИЮН",
    "ИЮЛ", "АВГ", "СЕН", "ОКТ", "НОЯ", "ДЕК"
  };
  uint8_t dow = 0, day = 1, mon = 0;
  if (!bsp_date_get(dow, day, mon)) return false;
  snprintf(out, out_sz, "%s  %u %s", dowShortRu(dow), (unsigned)day, MONTHS[mon % 12]);
  return true;
}

static uint16_t formatBatteryBadge(char *out, size_t out_sz, uint8_t pct, PowerState pstate) {
  bool chg = (pstate == PowerState::CHARGING);
  bool usb = (pstate == PowerState::USB_ONLY);
  if (usb) {
    snprintf(out, out_sz, "СЕТЬ");
  } else if (chg) {
    snprintf(out, out_sz, "%u%%+", pct);
  } else {
    snprintf(out, out_sz, "%u%%", pct);
  }
  return usb         ? rgb565(0, 215, 255)
       : chg         ? rgb565(80, 250, 140)
       : (pct < 20)  ? rgb565(255, 80, 95)
                     : rgb565(225, 235, 245);
}

bool AppUI::init() {
  uint8_t sidx = bsp_nvs_get_u8("sleep_idx", 2);
  if (sidx > 4) sidx = 2;
  _sleep_idx = sidx;

  _mood = (uint8_t)(bsp_nvs_get_u8("mood", 0) % 5);
  _clock_style = (uint8_t)(bsp_nvs_get_u8("clk_sty", 0) % 3);

  uint8_t t0 = bsp_nvs_get_u8("tmr0", 25);
  uint8_t t1 = bsp_nvs_get_u8("tmr1", 5);
  if (t0 < 1 || t0 > 60) t0 = 25;
  if (t1 < 1 || t1 > 60) t1 = 5;
  _timer_custom_sec[0] = (float)t0 * 60.0f;
  _timer_custom_sec[1] = (float)t1 * 60.0f;
  _timer_sec = _timer_custom_sec[0];

  _last_activity_ms = millis();
  _last_charging = bsp_batt_is_charging();
  requestFullRedraw();
  return true;
}

const char *AppUI::currentScreenName() const {
  switch (_screen) {
    case ScreenId::EYES:     return "EYES";
    case ScreenId::TIMER:    return "TIMER";
    case ScreenId::MEDIA:    return "MEDIA";
    case ScreenId::CLOCK:    return "CLOCK";
    case ScreenId::SETTINGS: return "SETTINGS";
    default:                 return "UNKNOWN";
  }
}

void AppUI::switchScreen(int delta) {
  int next = ((int)_screen + delta + (int)ScreenId::COUNT) % (int)ScreenId::COUNT;
  setScreen((ScreenId)next);
}

static uint16_t musicAccentColor(const BleMusic &m) {
  if (!m.valid) return rgb565(0, 215, 255);
  uint32_t cols[2] = { m.fg_rgb & 0xFFFFFFu, m.bg_rgb & 0xFFFFFFu };
  for (int i = 0; i < 2; ++i) {
    uint8_t r = (uint8_t)((cols[i] >> 16) & 0xFF);
    uint8_t g = (uint8_t)((cols[i] >> 8) & 0xFF);
    uint8_t b = (uint8_t)(cols[i] & 0xFF);
    uint8_t mx = (r > g) ? ((r > b) ? r : b) : ((g > b) ? g : b);
    uint8_t mn = (r < g) ? ((r < b) ? r : b) : ((g < b) ? g : b);
    if (mx >= 60 && (mx - mn) >= 24) {
      if (mx < 180) {
        float k = 195.0f / (float)mx;
        int ri = (int)(r * k); if (ri > 255) ri = 255;
        int gi = (int)(g * k); if (gi > 255) gi = 255;
        int bi = (int)(b * k); if (bi > 255) bi = 255;
        r = (uint8_t)ri; g = (uint8_t)gi; b = (uint8_t)bi;
      }
      return rgb565(r, g, b);
    }
  }
  return m.playing ? rgb565(65, 235, 165) : rgb565(0, 215, 255);
}

static void drawMarqueeText(GfxCanvas &canvas, int16_t x0, int16_t y, int16_t box_w,
                            const char *str, uint16_t color, uint8_t scale, float anim_t) {
  if (!str || !*str) return;
  int16_t tw = canvas.measureTextWidth(str, scale);
  if (tw <= box_w) {
    canvas.drawTextCentered(x0 + box_w / 2, y, str, color, scale);
    return;
  }
  constexpr float SPEED_PX_S = 28.0f;
  constexpr float PAUSE_S = 1.6f;
  constexpr int16_t GAP_PX = 42;
  int16_t cycle_px = tw + GAP_PX;
  float scroll_s = (float)cycle_px / SPEED_PX_S;
  float period_s = PAUSE_S + scroll_s;
  float t = fmodf(anim_t, period_s);
  int16_t offset = (t > PAUSE_S) ? (int16_t)((t - PAUSE_S) * SPEED_PX_S) : 0;
  int16_t x = x0 - offset;
  canvas.drawTextClipped(x, y, x0, x0 + box_w, str, color, scale);
  if (x + tw + GAP_PX < x0 + box_w) {
    canvas.drawTextClipped(x + tw + GAP_PX, y, x0, x0 + box_w, str, color, scale);
  }
}

void AppUI::setScreen(ScreenId s) {
  _screen = s;
  _swipe_consumed = true;
  _dial_dragging = false;
  _timer_ring_dragging = false;
  _media_vol_dragging = false;
  requestFullRedraw();
}

bool AppUI::handleBottomNavTap(int16_t x, int16_t y) {
  if (y < 426 || y > 465) return false;
  if (x < 185) {
    switchScreen(-1);
    return true;
  }
  if (x > 281) {
    switchScreen(1);
    return true;
  }
  for (int i = 0; i < (int)ScreenId::COUNT; ++i) {
    int16_t dx = 193 + i * 20;
    if (x >= dx - 10 && x <= dx + 10) {
      setScreen((ScreenId)i);
      return true;
    }
  }
  return false;
}

static uint16_t timerAccentColor(uint8_t mode) {
  return (mode == 0) ? rgb565(0, 215, 255)
       : (mode == 1) ? rgb565(65, 245, 135)
                     : rgb565(255, 190, 45);
}

static void saveTimerNvs(uint8_t mode, float sec) {
  if (mode >= 2) return;
  uint8_t mins = (uint8_t)(sec / 60.0f + 0.5f);
  if (mins < 1) mins = 1;
  if (mins > 60) mins = 60;
  bsp_nvs_set_u8(mode == 0 ? "tmr0" : "tmr1", mins);
}

bool AppUI::handleTopStatusTap(int16_t x, int16_t y, uint32_t now_ms) {
  if (_screen == ScreenId::CLOCK || _screen == ScreenId::SETTINGS) return false;
  if (!hitRect(x, y, 108, 32, 250, 50)) return false;
  if (x >= 262) {
    setScreen((_timer_running || _timer_alarm_active) ? ScreenId::TIMER : ScreenId::CLOCK);
    return true;
  }
  if (ble_get_history_count() > 0) {
    ble_show_notification_popup(now_ms, 0);
    requestFullRedraw();
    return true;
  }
  return false;
}

void AppUI::update(float dt_sec, uint32_t now_ms, const TouchState &touch, bool boot_pressed) {
  bool chg_now = bsp_batt_is_charging();
  bool chg_started = (chg_now && !_last_charging);
  _last_charging = chg_now;
  if (chg_started) {
    _bounce_amt = 1.0f;
    audio_play(SoundId::CHARGE);
  }

  uint32_t ncnt = ble_get_notif_count();
  bool notif_arrived = (ncnt != _last_notif_count);
  if (notif_arrived) {
    _last_notif_count = ncnt;
    _bounce_amt = 1.0f;
    requestFullRedraw();
  }

  uint32_t nver = ble_get_nav_version();
  if (nver != _last_nav_ver) {
    _last_nav_ver = nver;
    _nav_dismissed = false;
  }

  bool call_active = ble_is_call_active();
  bool ble_wake = ble_consume_wake_event();
  bool boot_edge = (boot_pressed && !_prev_boot);
  bool boot_released = (!boot_pressed && _prev_boot);
  if (boot_edge) {
    _boot_press_ms = now_ms;
    _boot_long_handled = false;
  }
  bool boot_active = boot_pressed && !_boot_long_handled;
  bool wake_trigger = notif_arrived || ble_wake || boot_edge || chg_started || call_active;

  if (touch.pressed || boot_active || wake_trigger) {
    _last_activity_ms = now_ms;
  }

  if (_power_mode != DisplayPowerMode::ON) {
    _last_touch = {};
    TouchState no_touch = {};
    updateEyes(dt_sec, now_ms, no_touch, false, 0, 0);
    updateTimer(dt_sec, now_ms, no_touch, false, false, 0, 0);

    if (touch.pressed || wake_trigger || _timer_alarm_active) {
      if (_timer_alarm_active) _last_wake_reason = "ALARM";
      else if (call_active) _last_wake_reason = "CALL";
      else if (notif_arrived) _last_wake_reason = "NOTIF";
      else if (ble_wake) _last_wake_reason = "BLE";
      else if (chg_started) _last_wake_reason = "CHG";
      else if (boot_edge) _last_wake_reason = "BOOT";
      else _last_wake_reason = "TOUCH";
      if (bsp_usb_connected() && Serial.availableForWrite() >= 48) {
        Serial.printf("[WAKE] Pwr=%u -> ON reason=%s\n", (unsigned)_power_mode, _last_wake_reason);
      }
      pwr_log_on_wake(_last_wake_reason);
      _power_mode = DisplayPowerMode::ON;
      if (_timer_alarm_active || call_active) {
        _locked = false;
      } else {
        _locked = true;
      }
      _lock_drag = false;
      _lock_progress = 0.0f;
      _lock_last_knob_x = -1;
      bsp_set_idle_dim(false);
      bsp_set_low_power_cpu(false);
      bsp_set_display_power(DisplayPowerMode::ON);
      requestFullRedraw();
      if (touch.pressed) {
        _wake_swallow_touch = true;
      }
      if (boot_edge) {
        _boot_long_handled = true;
      }
    } else if (_power_mode == DisplayPowerMode::AOD_DIM &&
               (now_ms - _aod_enter_ms) >= (_sleep_idx == 4 ? 10000UL : 30000UL)) {
      _power_mode = DisplayPowerMode::PANEL_OFF;
      _panel_off_ms = now_ms;
      bsp_set_display_power(DisplayPowerMode::PANEL_OFF);
    }
    _prev_touch = touch.pressed;
    _prev_boot = boot_pressed;
    return;
  }

  if (_wake_swallow_touch) {
    _last_touch = {};
    TouchState no_touch = {};
    updateEyes(dt_sec, now_ms, no_touch, false, 0, 0);
    updateTimer(dt_sec, now_ms, no_touch, false, false, 0, 0);
    if (!touch.pressed) {
      _wake_swallow_touch = false;
    }
    _prev_touch = touch.pressed;
    _prev_boot = boot_pressed;
    return;
  }

  _last_touch = touch;

  if (_locked) {
    if (_timer_alarm_active || call_active) {
      _locked = false;
      _lock_drag = false;
      _lock_progress = 0.0f;
      requestFullRedraw();
    } else {
      bool lock_sleep_btn = (boot_pressed && !_boot_long_handled && (now_ms - _boot_press_ms) >= 800UL) ||
                            (boot_released && !_boot_long_handled);
      if (lock_sleep_btn) {
        _boot_long_handled = true;
        _lock_drag = false;
        _lock_progress = 0.0f;
        _power_mode = DisplayPowerMode::PANEL_OFF;
        _panel_off_ms = now_ms;
        bsp_set_idle_dim(false);
        bsp_set_low_power_cpu(true);
        bsp_set_display_power(DisplayPowerMode::PANEL_OFF);
        _prev_touch = touch.pressed;
        _prev_boot = boot_pressed;
        return;
      }

      bool lock_just_pressed = touch.pressed && !_prev_touch;
      if (lock_just_pressed && touch.x >= 72 && touch.x <= 168 && touch.y >= 294 && touch.y <= 398) {
        _lock_drag = true;
      }
      if (_lock_drag && touch.pressed) {
        float p = (float)(touch.x - 113) / 240.0f;
        if (p < 0.0f) p = 0.0f;
        if (p > 1.0f) p = 1.0f;
        _lock_progress = p;
        _last_activity_ms = now_ms;
        bsp_set_low_power_cpu(false);
        if (_lock_progress >= 0.82f) {
          _locked = false;
          _lock_drag = false;
          _lock_progress = 0.0f;
          _wake_swallow_touch = true;
          audio_play(SoundId::CLICK);
          requestFullRedraw();
          _prev_touch = touch.pressed;
          _prev_boot = boot_pressed;
          return;
        }
      } else if (_lock_drag) {
        _lock_drag = false;
        _lock_progress = 0.0f;
        requestSingleRedraw();
      } else {
        uint32_t lock_timeout_ms = ble_has_active_popup(now_ms) ? 8000UL : 6000UL;
        if ((now_ms - _last_activity_ms) >= lock_timeout_ms) {
          _lock_drag = false;
          _lock_progress = 0.0f;
          _power_mode = DisplayPowerMode::PANEL_OFF;
          _panel_off_ms = now_ms;
          bsp_set_idle_dim(false);
          bsp_set_low_power_cpu(true);
          bsp_set_display_power(DisplayPowerMode::PANEL_OFF);
        }
      }
      _prev_touch = touch.pressed;
      _prev_boot = boot_pressed;
      return;
    }
  }

  if (boot_pressed && !_boot_long_handled && (now_ms - _boot_press_ms) >= 800UL) {
    _boot_long_handled = true;
    _locked = true;
    _lock_drag = false;
    _lock_progress = 0.0f;
    _power_mode = DisplayPowerMode::PANEL_OFF;
    _panel_off_ms = now_ms;
    _dial_dragging = false;
    _timer_ring_dragging = false;
    _media_vol_dragging = false;
    bsp_set_idle_dim(false);
    bsp_set_low_power_cpu(true);
    bsp_set_display_power(DisplayPowerMode::PANEL_OFF);
    _prev_touch = touch.pressed;
    _prev_boot = boot_pressed;
    return;
  }

  if (boot_released && !_boot_long_handled) {
    if (_timer_alarm_active) {
      _timer_alarm_active = false;
      bsp_led_set(false);
      _timer_sec = _timer_custom_sec[_timer_mode];
      requestFullRedraw();
    } else if (call_active) {
      ble_dismiss_call();
      requestFullRedraw();
    } else if (_weather_popup) {
      _weather_popup = false;
      requestFullRedraw();
    } else if (ble_has_active_popup(now_ms)) {
      ble_dismiss_popup();
      requestFullRedraw();
    } else {
      switchScreen(1);
    }
  }
  _prev_boot = boot_pressed;

  bool just_pressed = touch.pressed && !_prev_touch;
  bool just_released = !touch.pressed && _prev_touch;
  bool popup_active = ble_has_active_popup(now_ms);
  BleNav nv = {};
  bool nav_active = ble_get_nav(nv) && !_nav_dismissed;

  if (just_pressed) {
    _swipe_consumed = false;
    _tap_handled_on_press = false;

    if (call_active) {
      ble_dismiss_call();
      requestFullRedraw();
      _swipe_consumed = true;
      _tap_handled_on_press = true;
    } else if (_weather_popup) {
      _weather_popup = false;
      requestFullRedraw();
      _swipe_consumed = true;
      _tap_handled_on_press = true;
    } else if (nav_active) {
      _nav_dismissed = true;
      requestFullRedraw();
      _swipe_consumed = true;
      _tap_handled_on_press = true;
    } else if (popup_active) {
      uint8_t hcnt = ble_get_history_count();
      if (hcnt > 1) {
        if (hitRect(touch.x, touch.y, 70, 320, 72, 60)) {
          ble_step_popup(-1, now_ms);
        } else if (hitRect(touch.x, touch.y, 324, 320, 72, 60)) {
          ble_step_popup(1, now_ms);
        } else if (hitRect(touch.x, touch.y, 146, 320, 174, 60)) {
          ble_clear_notifications();
          audio_play(SoundId::CLICK);
        } else {
          ble_dismiss_popup();
        }
      } else {
        if (hitRect(touch.x, touch.y, 92, 320, 138, 60)) {
          ble_clear_notifications();
          audio_play(SoundId::CLICK);
        } else {
          ble_dismiss_popup();
        }
      }
      requestFullRedraw();
      _swipe_consumed = true;
      _tap_handled_on_press = true;
    } else if (handleBottomNavTap(touch.x, touch.y)) {
      _swipe_consumed = true;
      _tap_handled_on_press = true;
    } else if (_screen == ScreenId::SETTINGS && hitOuterRing(touch.x, touch.y)) {
      _dial_dragging = true;
    } else if (_screen == ScreenId::MEDIA && hitOuterRing(touch.x, touch.y)) {
      _media_vol_dragging = true;
    } else if (_screen == ScreenId::TIMER && !_timer_running && !_timer_alarm_active &&
               (_timer_mode == 0 || _timer_mode == 1) && hitOuterRing(touch.x, touch.y)) {
      _timer_ring_dragging = true;
    }
  }

  bool any_overlay = call_active || _weather_popup || nav_active || popup_active;
  if (!any_overlay && touch.swipe_dir != 0 && !_swipe_consumed &&
      !_dial_dragging && !_timer_ring_dragging && !_media_vol_dragging) {
    switchScreen(touch.swipe_dir);
  }

  bool quick_tap = false;
  int16_t tap_x = touch.x;
  int16_t tap_y = touch.y;
  if (touch.tapped) {
    if (_tap_handled_on_press) {
      _tap_handled_on_press = false;
    } else if (call_active) {
      ble_dismiss_call();
      requestFullRedraw();
      _swipe_consumed = true;
    } else if (_weather_popup) {
      _weather_popup = false;
      requestFullRedraw();
      _swipe_consumed = true;
    } else if (popup_active) {
      ble_dismiss_popup();
      requestFullRedraw();
      _swipe_consumed = true;
    } else if (handleBottomNavTap(touch.tap_x, touch.tap_y) || handleTopStatusTap(touch.tap_x, touch.tap_y, now_ms)) {
      _swipe_consumed = true;
    } else if (!_swipe_consumed) {
      BleWeather w = {};
      bool has_w = ble_get_weather(w);
      if (has_w && _screen == ScreenId::MEDIA && !_media_vol_dragging &&
          hitRect(touch.tap_x, touch.tap_y, 70, 84, 326, 28)) {
        _weather_popup = true;
        audio_play(SoundId::CLICK);
        requestFullRedraw();
        _swipe_consumed = true;
      } else {
        quick_tap = true;
        tap_x = touch.tap_x;
        tap_y = touch.tap_y;
      }
    }
  }

  switch (_screen) {
    case ScreenId::EYES:
      updateEyes(dt_sec, now_ms, touch, quick_tap, tap_x, tap_y);
      updateTimer(dt_sec, now_ms, touch, false, false, 0, 0);
      break;
    case ScreenId::TIMER:
      updateTimer(dt_sec, now_ms, touch, just_released, quick_tap, tap_x, tap_y);
      break;
    case ScreenId::MEDIA:
      updateTimer(dt_sec, now_ms, touch, false, false, 0, 0);
      updateMedia(dt_sec, now_ms, touch, just_released, quick_tap, tap_x, tap_y);
      break;
    case ScreenId::CLOCK:
      updateTimer(dt_sec, now_ms, touch, false, false, 0, 0);
      updateClock(now_ms, quick_tap, tap_x, tap_y);
      break;
    case ScreenId::SETTINGS:
      updateTimer(dt_sec, now_ms, touch, false, false, 0, 0);
      updateSettings(now_ms, touch, just_released, quick_tap, tap_x, tap_y);
      break;
    default:
      break;
  }

  if (just_released && !touch.tapped) {
    _tap_handled_on_press = false;
  }
  _prev_touch = touch.pressed;

  bool active_interact = touch.pressed || _dial_dragging || _media_vol_dragging ||
                         _timer_ring_dragging || ((now_ms - _last_activity_ms) < 2000UL);
  bsp_set_low_power_cpu(!active_interact);

  bool idle_dim_now = !any_overlay && !_timer_alarm_active && !touch.pressed &&
                      ((now_ms - _last_activity_ms) >= 10000UL);
  bsp_set_idle_dim(idle_dim_now);

  uint16_t timeout_s = SLEEP_TIMEOUTS[_sleep_idx % 5];
  if (timeout_s > 0 && !any_overlay && !_timer_alarm_active && !touch.pressed &&
      (now_ms - _last_activity_ms) >= (uint32_t)timeout_s * 1000UL) {
    _power_mode = DisplayPowerMode::AOD_DIM;
    _aod_enter_ms = now_ms;
    _locked = true;
    _lock_drag = false;
    _lock_progress = 0.0f;
    _dial_dragging = false;
    _timer_ring_dragging = false;
    _media_vol_dragging = false;
    bsp_set_idle_dim(false);
    bsp_set_low_power_cpu(true);
    bsp_set_display_power(DisplayPowerMode::AOD_DIM);
    requestFullRedraw();
  }
}

bool AppUI::eyesAnimating() const {
  if (_last_touch.pressed ||
      fabsf(_gaze_x - _target_gaze_x) >= 0.25f ||
      fabsf(_gaze_y - _target_gaze_y) >= 0.25f ||
      (_bounce_amt > 0.01f) || (_blink_amt > 0.01f)) {
    return true;
  }
  BleMusic m = {};
  if (ble_get_music(m) && m.playing) return true;
  BleWeather w = {};
  if (ble_get_weather(w) && (w.icon == 2 || w.icon == 3 || w.icon == 5)) return true;
  return false;
}

uint16_t AppUI::recommendedFrameDelayMs(uint32_t now_ms) const {
  if (ble_has_pending_work()) {
    return 100;
  }
  if (_power_mode == DisplayPowerMode::PANEL_OFF) {
    return (_timer_running || _timer_alarm_active) ? 1000 : 5000;
  }
  if (_power_mode == DisplayPowerMode::AOD_DIM) {
    return 500;
  }
  if (_locked) {
    return _lock_drag ? 16 : 200;
  }
  bool active_anim = _last_touch.pressed || (_bounce_amt > 0.01f) || (_blink_amt > 0.01f) ||
                     _timer_alarm_active || (_timer_flash_btn != 0) ||
                     ble_is_call_active() || ((now_ms - _last_activity_ms) < 2000UL);
  if (active_anim) {
    return 16;
  }
  switch (_screen) {
    case ScreenId::EYES: {
      bool eye_motion = _last_touch.pressed ||
                        fabsf(_gaze_x - _target_gaze_x) >= 0.25f ||
                        fabsf(_gaze_y - _target_gaze_y) >= 0.25f ||
                        (_bounce_amt > 0.01f) || (_blink_amt > 0.01f);
      if (eye_motion) return 25;
      BleMusic m = {};
      if (ble_get_music(m) && m.playing) return 25;
      BleWeather w = {};
      if (ble_get_weather(w) && (w.icon == 2 || w.icon == 3 || w.icon == 5)) return 65;
      return 200;
    }
    case ScreenId::TIMER:
      return (_timer_mode == 2 && _timer_running) ? 50 : 200;
    case ScreenId::MEDIA: {
      BleMusic m = {};
      return (ble_get_music(m) && m.playing) ? 90 : 200;
    }
    default:
      return 200;
  }
}

void AppUI::updateEyes(float dt_sec, uint32_t now_ms, const TouchState &touch, bool tap_event, int16_t tap_x, int16_t tap_y) {
  if (touch.pressed && !_swipe_consumed) {
    float nx = (float)(touch.x - 233) / 170.0f;
    float ny = (float)(touch.y - 210) / 170.0f;
    if (nx < -1.0f) nx = -1.0f;
    if (nx > 1.0f) nx = 1.0f;
    if (ny < -1.0f) ny = -1.0f;
    if (ny > 1.0f) ny = 1.0f;
    _target_gaze_x = nx * 24.0f;
    _target_gaze_y = ny * 20.0f;
    _saccade_timer = 1.8f;
  } else {
    _saccade_timer -= dt_sec;
    if (_saccade_timer <= 0.0f) {
      static const int8_t SACCADE_X[8] = { 0, 12, 0, -12, 7, 0, -8, 10 };
      static const int8_t SACCADE_Y[8] = { 0, -3, 0, 2, 5, 0, -5, 4 };
      _saccade_step = (uint8_t)((_saccade_step + 1) % 8);
      _target_gaze_x = (float)SACCADE_X[_saccade_step];
      _target_gaze_y = (float)SACCADE_Y[_saccade_step];
      _saccade_timer = 2.4f + (float)(_saccade_step % 3) * 0.9f;
    }
  }

  if (tap_event) {
    if (hitRect(tap_x, tap_y, 80, 328, 148, 62)) {
      BleWeather w = {};
      if (ble_get_weather(w)) {
        _weather_popup = true;
        audio_play(SoundId::CLICK);
        requestFullRedraw();
        return;
      }
    } else if (hitRect(tap_x, tap_y, 238, 328, 148, 62)) {
      BleMusic m = {};
      if (ble_get_music(m) && m.playing) {
        audio_play(SoundId::CLICK);
        setScreen(ScreenId::MEDIA);
        return;
      }
      audio_play(SoundId::CLICK);
      setScreen(ScreenId::CLOCK);
      return;
    }
    _mood = (_mood + 1) % 5;
    _bounce_amt = 1.0f;
    bsp_nvs_set_u8("mood", _mood);
    audio_play(SoundId::CLICK);
    requestFullRedraw();
  }

  float lerp = 1.0f - expf(-dt_sec * 14.0f);
  _gaze_x += (_target_gaze_x - _gaze_x) * lerp;
  _gaze_y += (_target_gaze_y - _gaze_y) * lerp;
  if (fabsf(_target_gaze_x - _gaze_x) < 0.25f) _gaze_x = _target_gaze_x;
  if (fabsf(_target_gaze_y - _gaze_y) < 0.25f) _gaze_y = _target_gaze_y;

  if (_bounce_amt > 0.0f) {
    _bounce_amt -= dt_sec * 4.5f;
    if (_bounce_amt < 0.0f) _bounce_amt = 0.0f;
  }

  _blink_timer -= dt_sec;
  if (_blink_timer <= 0.0f) {
    _blink_amt = 1.0f;
    _blink_timer = (_mood == 4) ? 1.8f : 3.4f;
  }
  if (_blink_amt > 0.0f) {
    _blink_amt -= dt_sec * 6.5f;
    if (_blink_amt < 0.0f) _blink_amt = 0.0f;
  }
}

void AppUI::updateTimer(float dt_sec, uint32_t now_ms, const TouchState &touch, bool just_released,
                        bool tap_event, int16_t tx, int16_t ty) {
  if (_timer_flash_btn != 0 && (int32_t)(now_ms - _timer_flash_until_ms) >= 0) {
    _timer_flash_btn = 0;
  }

  if (just_released) {
    if (_timer_ring_dragging && (_timer_mode == 0 || _timer_mode == 1)) {
      saveTimerNvs(_timer_mode, _timer_custom_sec[_timer_mode]);
    }
    _timer_ring_dragging = false;
  }

  if (_timer_alarm_active) {
    if ((now_ms - _timer_alarm_start_ms) >= 30000UL) {
      _timer_alarm_active = false;
      bsp_led_set(false);
      _timer_sec = (_timer_mode < 2) ? _timer_custom_sec[_timer_mode] : 0.0f;
      requestFullRedraw();
    } else {
      bsp_led_set(((now_ms / 250u) % 2u) == 0);
      if ((now_ms - _timer_last_beep_ms) >= 2800UL) {
        _timer_last_beep_ms = now_ms;
        audio_play(SoundId::TIMER_ALARM);
      }
    }
  }

  if (_timer_running) {
    if (_timer_mode == 2) {
      _timer_sec += dt_sec;
      if (_timer_sec >= 5999.9f) _timer_sec = 0.0f;
    } else {
      _timer_sec -= dt_sec;
      if (_timer_sec <= 0.0f) {
        _timer_sec = 0.0f;
        _timer_running = false;
        _timer_alarm_active = true;
        _timer_alarm_start_ms = now_ms;
        _timer_last_beep_ms = now_ms;
        if (_timer_mode == 0 && _timer_pomo_count < 99) {
          _timer_pomo_count++;
        }
        audio_play(SoundId::TIMER_ALARM);
        if (_screen != ScreenId::TIMER) {
          setScreen(ScreenId::TIMER);
        } else {
          requestFullRedraw();
        }
      }
    }
  } else if (_timer_ring_dragging && touch.pressed && !_timer_alarm_active && (_timer_mode == 0 || _timer_mode == 1)) {
    float deg = computeDialAngleDeg(touch.x, touch.y);
    float shifted = fmodf(deg + 150.0f, 360.0f);
    if (shifted <= 315.0f) {
      float norm = shifted / 300.0f;
      if (norm > 1.0f) norm = 1.0f;
      int mins = 1 + (int)roundf(norm * 59.0f);
      if (mins < 1) mins = 1;
      if (mins > 60) mins = 60;
      float sec = (float)mins * 60.0f;
      if (_timer_sec != sec) {
        _timer_custom_sec[_timer_mode] = sec;
        _timer_sec = sec;
        requestFullRedraw();
      }
    }
    return;
  }

  if (!tap_event) return;

  if (_timer_alarm_active) {
    if (_timer_mode < 2 && hitRect(tx, ty, 272, 290, 96, 58)) {
      _timer_alarm_active = false;
      bsp_led_set(false);
      _timer_mode = (_timer_mode == 0) ? 1 : 0;
      _timer_sec = _timer_custom_sec[_timer_mode];
      _timer_running = true;
      _timer_flash_btn = 3;
      _timer_flash_until_ms = now_ms + 160;
    } else {
      _timer_alarm_active = false;
      bsp_led_set(false);
      _timer_sec = (_timer_mode < 2) ? _timer_custom_sec[_timer_mode] : 0.0f;
      _timer_flash_btn = 2;
      _timer_flash_until_ms = now_ms + 160;
    }
    audio_play(SoundId::CLICK);
    requestFullRedraw();
    return;
  }

  // Mode cycle: header tap OR right "РЕЖИМ" pill
  if (hitRect(tx, ty, 130, 98, 206, 34) || hitRect(tx, ty, 272, 290, 96, 58)) {
    _timer_running = false;
    bsp_led_set(false);
    _timer_mode = (_timer_mode + 1) % 3;
    _timer_sec = (_timer_mode < 2) ? _timer_custom_sec[_timer_mode] : 0.0f;
    _timer_lap_count = 0;
    _timer_flash_btn = 3;
    _timer_flash_until_ms = now_ms + 160;
    audio_play(SoundId::CLICK);
    requestFullRedraw();
    return;
  }

  // Center circular Play/Pause
  if (hitRect(tx, ty, 195, 281, 76, 76)) {
    if (_timer_mode < 2 && _timer_sec <= 0.0f) {
      _timer_sec = _timer_custom_sec[_timer_mode];
    }
    _timer_running = !_timer_running;
    _timer_flash_btn = 2;
    _timer_flash_until_ms = now_ms + 160;
    audio_play(SoundId::CLICK);
    requestFullRedraw();
    return;
  }

  // Left pill: Lap (stopwatch running) or Reset
  if (hitRect(tx, ty, 98, 290, 96, 58)) {
    if (_timer_mode == 2 && _timer_running) {
      _timer_laps[2] = _timer_laps[1];
      _timer_laps[1] = _timer_laps[0];
      _timer_laps[0] = _timer_sec;
      if (_timer_lap_count < 99) _timer_lap_count++;
    } else {
      _timer_running = false;
      _timer_sec = (_timer_mode < 2) ? _timer_custom_sec[_timer_mode] : 0.0f;
      if (_timer_mode == 2) _timer_lap_count = 0;
    }
    _timer_flash_btn = 1;
    _timer_flash_until_ms = now_ms + 160;
    audio_play(SoundId::CLICK);
    requestFullRedraw();
    return;
  }

  // Middle contextual pills (y = 236..276)
  if (_timer_mode < 2 && _timer_running) {
    if (hitRect(tx, ty, 141, 236, 90, 40)) {
      _timer_sec -= 60.0f;
      if (_timer_sec < 10.0f) _timer_sec = 10.0f;
      _timer_flash_btn = 4;
      _timer_flash_until_ms = now_ms + 150;
      audio_play(SoundId::CLICK);
      requestFullRedraw();
    } else if (hitRect(tx, ty, 235, 236, 90, 40)) {
      _timer_sec += 60.0f;
      if (_timer_sec > 3600.0f) _timer_sec = 3600.0f;
      _timer_flash_btn = 5;
      _timer_flash_until_ms = now_ms + 150;
      audio_play(SoundId::CLICK);
      requestFullRedraw();
    }
    return;
  }

  if (_timer_mode < 2 && !_timer_running) {
    float step = (_timer_mode == 0) ? 60.0f : 30.0f;
    float min_s = (_timer_mode == 0) ? 60.0f : 30.0f;
    float p3_s = (_timer_mode == 0) ? 600.0f : 180.0f;
    float p4_s = (_timer_mode == 0) ? 1500.0f : 300.0f;
    bool changed = false;

    if (hitRect(tx, ty, 81, 236, 70, 40)) {
      float cur = _timer_custom_sec[_timer_mode] - step;
      if (cur < min_s) cur = min_s;
      _timer_custom_sec[_timer_mode] = cur;
      _timer_flash_btn = 4;
      changed = true;
    } else if (hitRect(tx, ty, 159, 236, 70, 40)) {
      float cur = _timer_custom_sec[_timer_mode] + step;
      if (cur > 3600.0f) cur = 3600.0f;
      _timer_custom_sec[_timer_mode] = cur;
      _timer_flash_btn = 5;
      changed = true;
    } else if (hitRect(tx, ty, 237, 236, 70, 40)) {
      _timer_custom_sec[_timer_mode] = p3_s;
      _timer_flash_btn = 6;
      changed = true;
    } else if (hitRect(tx, ty, 315, 236, 70, 40)) {
      _timer_custom_sec[_timer_mode] = p4_s;
      _timer_flash_btn = 7;
      changed = true;
    }

    if (changed) {
      _timer_sec = _timer_custom_sec[_timer_mode];
      _timer_flash_until_ms = now_ms + 150;
      saveTimerNvs(_timer_mode, _timer_custom_sec[_timer_mode]);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
    }
  }
}

void AppUI::updateMedia(float dt_sec, uint32_t now_ms, const TouchState &touch, bool just_released,
                        bool tap_event, int16_t tx, int16_t ty) {
  _media_anim_t += dt_sec;
  if (_media_anim_t > 3600.0f) _media_anim_t -= 3600.0f;

  if (_media_flash_btn != 0 && (int32_t)(now_ms - _media_flash_until_ms) >= 0) {
    _media_flash_btn = 0;
  }

  if (_media_vol_dragging) {
    if (touch.pressed) {
      float deg = computeDialAngleDeg(touch.x, touch.y);
      float shifted = fmodf(deg + 150.0f, 360.0f);
      if (shifted <= 315.0f) {
        float norm = shifted / 300.0f;
        if (norm > 1.0f) norm = 1.0f;
        uint8_t pct = (uint8_t)(int)(norm * 100.0f + 0.5f);
        if (pct != _media_vol_pct) {
          _media_vol_pct = pct;
          ble_set_phone_volume(pct);
        }
      }
    }
    if (just_released) {
      _media_vol_dragging = false;
      ble_set_phone_volume(_media_vol_pct);
      requestFullRedraw();
    }
    return;
  }

  if (!tap_event) return;

  if (hitRect(tx, ty, 82, 258, 72, 72)) {
    ble_send_music_cmd(BleMusicCmd::PREV);
    _media_flash_btn = 1;
    _media_flash_until_ms = now_ms + 160;
    audio_play(SoundId::CLICK);
    requestFullRedraw();
  } else if (hitRect(tx, ty, 187, 248, 92, 92)) {
    BleMusic m = {};
    if (ble_get_music(m)) {
      ble_send_music_cmd(m.playing ? BleMusicCmd::PAUSE : BleMusicCmd::PLAY);
    } else {
      ble_send_music_cmd(BleMusicCmd::TOGGLE);
    }
    _media_flash_btn = 2;
    _media_flash_until_ms = now_ms + 160;
    audio_play(SoundId::CLICK);
    requestFullRedraw();
  } else if (hitRect(tx, ty, 312, 258, 72, 72)) {
    ble_send_music_cmd(BleMusicCmd::NEXT);
    _media_flash_btn = 3;
    _media_flash_until_ms = now_ms + 160;
    audio_play(SoundId::CLICK);
    requestFullRedraw();
  } else if (hitRect(tx, ty, 112, 350, 242, 56)) {
    ble_send_music_cmd(BleMusicCmd::VOL_MUTE);
    _media_flash_btn = 4;
    _media_flash_until_ms = now_ms + 180;
    audio_play(SoundId::CLICK);
    requestFullRedraw();
  }
}

void AppUI::updateClock(uint32_t now_ms, bool tap_event, int16_t tap_x, int16_t tap_y) {
  if (!tap_event) return;
  uint8_t hcnt = ble_get_history_count();
  BleWeather w = {};
  bool has_w = ble_get_weather(w);
  BleMusic m = {};
  bool m_play = ble_get_music(m) && m.playing;

  if (_clock_style == 0) {
    if (hitRect(tap_x, tap_y, 78, 204, 96, 96) && has_w) {
      _weather_popup = true;
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    if (hitRect(tap_x, tap_y, 185, 204, 96, 96)) {
      _clock_metric_page = (uint8_t)((_clock_metric_page + 1) % 2);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    if (hitRect(tap_x, tap_y, 292, 204, 96, 96)) {
      if (hcnt > 0) {
        ble_show_notification_popup(now_ms, 0);
        audio_play(SoundId::CLICK);
        requestFullRedraw();
      } else if (m_play) {
        audio_play(SoundId::CLICK);
        setScreen(ScreenId::MEDIA);
      }
      return;
    }
    if (hitRect(tap_x, tap_y, 90, 314, 286, 58)) {
      if (_timer_running) {
        audio_play(SoundId::CLICK);
        setScreen(ScreenId::TIMER);
      } else if (m_play) {
        audio_play(SoundId::CLICK);
        setScreen(ScreenId::MEDIA);
      } else {
        _clock_metric_page = (uint8_t)((_clock_metric_page + 1) % 2);
        audio_play(SoundId::CLICK);
        requestFullRedraw();
      }
      return;
    }
    if (hitRect(tap_x, tap_y, 88, 86, 290, 112)) {
      _clock_style = (uint8_t)((_clock_style + 1) % 3);
      bsp_nvs_set_u8("clk_sty", _clock_style);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
  } else if (_clock_style == 1) {
    if (hitRect(tap_x, tap_y, 120, 56, 226, 52) && has_w) {
      _weather_popup = true;
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    if (hitRect(tap_x, tap_y, 96, 193, 80, 80)) {
      _clock_metric_page = (uint8_t)((_clock_metric_page + 1) % 2);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    if (hitRect(tap_x, tap_y, 290, 193, 80, 80) && hcnt > 0) {
      ble_show_notification_popup(now_ms, 0);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    if (hitRect(tap_x, tap_y, 168, 168, 130, 130) || hitRect(tap_x, tap_y, 165, 320, 135, 46)) {
      _clock_style = (uint8_t)((_clock_style + 1) % 3);
      bsp_nvs_set_u8("clk_sty", _clock_style);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
  } else {
    if (hitRect(tap_x, tap_y, 110, 36, 246, 44) && has_w) {
      _weather_popup = true;
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    if (hitRect(tap_x, tap_y, 345, 195, 75, 80) && hcnt > 0) {
      ble_show_notification_popup(now_ms, 0);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    if (hitRect(tap_x, tap_y, 90, 356, 286, 46)) {
      if (_timer_running) {
        audio_play(SoundId::CLICK);
        setScreen(ScreenId::TIMER);
      } else if (m_play) {
        audio_play(SoundId::CLICK);
        setScreen(ScreenId::MEDIA);
      }
      return;
    }
    if (hitRect(tap_x, tap_y, 145, 88, 175, 262)) {
      _clock_style = (uint8_t)((_clock_style + 1) % 3);
      bsp_nvs_set_u8("clk_sty", _clock_style);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
  }
}

void AppUI::updateSettings(uint32_t now_ms, const TouchState &touch, bool just_released,
                           bool tap_event, int16_t tap_x, int16_t tap_y) {
  if (just_released) {
    _dial_dragging = false;
  }

  if (tap_event) {
    // Top-left: ЗВУК (82, 158, 146, 72)
    if (hitRect(tap_x, tap_y, 82, 158, 146, 72)) {
      uint8_t next = (uint8_t)((audio_get_volume_level() + 1) % 4);
      audio_set_volume_level(next);
      if (next > 0) {
        audio_play(SoundId::CLICK);
      }
      requestFullRedraw();
      return;
    }
    // Top-right: СОН (238, 158, 146, 72)
    if (hitRect(tap_x, tap_y, 238, 158, 146, 72)) {
      _sleep_idx = (uint8_t)((_sleep_idx + 1) % 5);
      bsp_nvs_set_u8("sleep_idx", _sleep_idx);
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    // Bottom-left: BT / УВЕДОМЛ (82, 240, 146, 72)
    if (hitRect(tap_x, tap_y, 82, 240, 146, 72)) {
      if (ble_get_history_count() > 0) {
        ble_show_notification_popup(now_ms, 0);
        requestFullRedraw();
      } else if (!ble_is_connected()) {
        ble_restart_advertising();
        audio_play(SoundId::CLICK);
      }
      return;
    }
    // Bottom-right: НАЙТИ ТЕЛ (238, 240, 146, 72)
    if (hitRect(tap_x, tap_y, 238, 240, 146, 72)) {
      ble_toggle_find_phone();
      audio_play(SoundId::CLICK);
      requestFullRedraw();
      return;
    }
    // Row 3: ПОГАСИТЬ (128, 324, 210, 50)
    if (hitRect(tap_x, tap_y, 128, 324, 210, 50)) {
      _locked = true;
      _lock_drag = false;
      _lock_progress = 0.0f;
      _power_mode = DisplayPowerMode::PANEL_OFF;
      _panel_off_ms = now_ms;
      _dial_dragging = false;
      _wake_swallow_touch = true;
      bsp_set_idle_dim(false);
      bsp_set_low_power_cpu(true);
      bsp_set_display_power(DisplayPowerMode::PANEL_OFF);
      return;
    }
  }

  if (!touch.pressed || _swipe_consumed || !_dial_dragging) return;

  float deg = computeDialAngleDeg(touch.x, touch.y);
  float shifted = fmodf(deg + 150.0f, 360.0f);
  if (shifted <= 315.0f) {
    float norm = shifted / 300.0f;
    if (norm > 1.0f) norm = 1.0f;
    uint8_t pct = (uint8_t)(10 + (int)(norm * 90.0f + 0.5f));
    bsp_set_brightness(pct);
  }
}

RenderPlan AppUI::planRender(const GfxCanvas &canvas, uint32_t now_ms) {
  uint8_t ch = 0, cm = 0, cs = 0;
  bsp_time_get(ch, cm, cs);
  int cur_min = (int)ch * 60 + (int)cm;
  uint8_t pct = bsp_batt_get_percent();
  PowerState pstate = bsp_batt_get_power_state();
  bool ble_conn = ble_is_connected();
  bool ble_sub = ble_is_chronos_ready();
  uint32_t bg_timer_s = _timer_running ? (((uint32_t)(_timer_sec + 0.5f)) | 0x80000000u) : 0u;

  if (cur_min != _last_status_min || pct != _last_status_pct || pstate != _last_status_pstate ||
      ble_conn != _last_ble_connected || ble_sub != _last_ble_subscribed ||
      bg_timer_s != _last_bg_timer_s) {
    _last_status_min = cur_min;
    _last_status_pct = pct;
    _last_status_pstate = pstate;
    _last_ble_connected = ble_conn;
    _last_ble_subscribed = ble_sub;
    _last_bg_timer_s = bg_timer_s;
    requestFullRedraw();
  }

  if (_power_mode == DisplayPowerMode::PANEL_OFF) {
    return { RenderPass::NONE, { 0, 0, 0, 0 } };
  }

  if (_power_mode == DisplayPowerMode::AOD_DIM) {
    if (_full_redraw_frames > 0) {
      _full_redraw_frames--;
      return { RenderPass::AOD, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
    }
    return { RenderPass::NONE, { 0, 0, 0, 0 } };
  }

  bool call_active = ble_is_call_active();
  if (call_active != _last_call_active || _weather_popup != _last_weather_popup) {
    _last_call_active = call_active;
    _last_weather_popup = _weather_popup;
    requestFullRedraw();
  }

  if (call_active) {
    if (_full_redraw_frames > 0) _full_redraw_frames--;
    return { RenderPass::INCOMING_CALL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
  }

  if (_locked) {
    int16_t knob_x = 113 + (int16_t)roundf(_lock_progress * 240.0f);
    uint8_t unread = ble_get_unread_count();
    if (_full_redraw_frames > 0 || unread != _lock_last_unread || cur_min != _lock_last_min) {
      _lock_last_knob_x = knob_x;
      _lock_last_unread = unread;
      _lock_last_min = cur_min;
      if (_full_redraw_frames > 0) _full_redraw_frames--;
      return { RenderPass::LOCK_FULL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
    }
    if (knob_x != _lock_last_knob_x) {
      _lock_last_knob_x = knob_x;
      return { RenderPass::LOCK_SLIDER, { 80, 314, 386, 378 } };
    }
    return { RenderPass::NONE, { 0, 0, 0, 0 } };
  }

  if (_weather_popup) {
    if (_full_redraw_frames > 0) {
      _full_redraw_frames--;
      return { RenderPass::WEATHER_POPUP, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
    }
    return { RenderPass::NONE, { 0, 0, 0, 0 } };
  }

  BleNav nv = {};
  bool nav_active = ble_get_nav(nv) && !_nav_dismissed;
  if (nav_active != _last_nav_overlay) {
    _last_nav_overlay = nav_active;
    requestFullRedraw();
  }
  if (nav_active) {
    if (_full_redraw_frames > 0) {
      _full_redraw_frames--;
      return { RenderPass::NAV_OVERLAY, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
    }
    return { RenderPass::NONE, { 0, 0, 0, 0 } };
  }

  bool popup_active = ble_has_active_popup(now_ms);
  uint8_t popup_idx = ble_get_popup_index();
  if (popup_active != _last_popup_active || (popup_active && popup_idx != _last_popup_idx)) {
    _last_popup_active = popup_active;
    _last_popup_idx = popup_idx;
    requestFullRedraw();
  }

  if (popup_active) {
    if (_full_redraw_frames > 0) _full_redraw_frames--;
    return { RenderPass::NOTIF_POPUP, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
  }

  switch (_screen) {
    case ScreenId::EYES: {
      uint32_t wver = ble_get_weather_version();
      uint32_t mver = ble_get_music_version();
      uint8_t hcnt = ble_get_history_count();
      if (wver != _last_eyes_weather_ver || mver != _last_eyes_music_ver || hcnt != _last_eyes_hcnt) {
        _last_eyes_weather_ver = wver;
        _last_eyes_music_ver = mver;
        _last_eyes_hcnt = hcnt;
        requestFullRedraw();
      }
      if (_full_redraw_frames > 0) {
        _full_redraw_frames--;
        _eyes_settle_frames = 0;
        return { RenderPass::EYES_FULL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
      }
      if (eyesAnimating()) {
        _eyes_settle_frames = 1;
        return { RenderPass::EYES_ANIM, { 56, 118, 410, 318 } };
      }
      if (_eyes_settle_frames > 0) {
        _eyes_settle_frames--;
        return { RenderPass::EYES_ANIM, { 56, 118, 410, 318 } };
      }
      return { RenderPass::NONE, { 0, 0, 0, 0 } };
    }
    case ScreenId::TIMER: {
      uint32_t disp_tick = (_timer_mode == 2 && _timer_running)
                         ? (uint32_t)(_timer_sec * 10.0f)
                         : (uint32_t)(_timer_sec + 0.5f);
      bool colon = !_timer_running || (((uint32_t)(_timer_sec * 2.0f) % 2) == 0);
      int alarm_phase = _timer_alarm_active ? (int)((now_ms / 250u) % 2u) : -1;
      if (disp_tick != _last_timer_sec_i || colon != _last_timer_colon ||
          _timer_mode != _last_timer_mode || _timer_running != _last_timer_running ||
          alarm_phase != _last_timer_alarm || _timer_flash_btn != _last_timer_flash ||
          _timer_lap_count != _last_timer_lap_cnt || _timer_pomo_count != _last_timer_pomo ||
          _timer_ring_dragging != _last_timer_dragging || _last_touch.pressed != _last_timer_pressed ||
          (_last_touch.pressed && (_last_touch.x != _last_timer_tx || _last_touch.y != _last_timer_ty))) {
        _last_timer_sec_i = disp_tick;
        _last_timer_colon = colon;
        _last_timer_mode = _timer_mode;
        _last_timer_running = _timer_running;
        _last_timer_alarm = alarm_phase;
        _last_timer_flash = _timer_flash_btn;
        _last_timer_lap_cnt = _timer_lap_count;
        _last_timer_pomo = _timer_pomo_count;
        _last_timer_dragging = _timer_ring_dragging;
        _last_timer_pressed = _last_touch.pressed;
        _last_timer_tx = _last_touch.x;
        _last_timer_ty = _last_touch.y;
        requestSingleRedraw();
      }
      if (_full_redraw_frames > 0) {
        _full_redraw_frames--;
        return { RenderPass::TIMER_FULL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
      }
      return { RenderPass::NONE, { 0, 0, 0, 0 } };
    }
    case ScreenId::MEDIA: {
      uint32_t mver = ble_get_music_version();
      uint32_t wver = ble_get_weather_version();
      if (mver != _last_media_music_ver) {
        _media_anim_t = 0.0f;
      }
      BleMusic m = {};
      bool has_m = ble_get_music(m);
      bool animated = has_m && (m.playing ||
                                canvas.measureTextWidth(m.title, 2) > 238 ||
                                canvas.measureTextWidth(m.artist, 2) > 238);
      if (mver != _last_media_music_ver || wver != _last_media_weather_ver ||
          _media_vol_pct != _last_media_vol || _media_flash_btn != _last_media_flash ||
          _media_vol_dragging || _last_touch.pressed != _last_media_pressed ||
          (_last_touch.pressed && (_last_touch.x != _last_media_tx || _last_touch.y != _last_media_ty))) {
        _last_media_music_ver = mver;
        _last_media_weather_ver = wver;
        _last_media_vol = _media_vol_pct;
        _last_media_flash = _media_flash_btn;
        _last_media_pressed = _last_touch.pressed;
        _last_media_tx = _last_touch.x;
        _last_media_ty = _last_touch.y;
        requestFullRedraw();
      }
      if (_full_redraw_frames > 0) {
        _full_redraw_frames--;
        return { RenderPass::MEDIA_FULL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
      }
      if (animated) {
        return { RenderPass::MEDIA_CARD, { 68, 118, 398, 238 } };
      }
      return { RenderPass::NONE, { 0, 0, 0, 0 } };
    }
    case ScreenId::CLOCK: {
      uint16_t mv = bsp_batt_get_mv();
      uint8_t p_pct = 0;
      bool p_chg = false;
      ble_get_phone_battery(p_pct, p_chg);
      uint32_t wver = ble_get_weather_version();
      uint32_t mver = ble_get_music_version();
      uint8_t hcnt = ble_get_history_count();
      bool full_changed = (pct != _last_clock_pct || mv != _last_clock_mv ||
                           pstate != _last_clock_pstate || _clock_metric_page != _last_clock_metric_page ||
                           _clock_style != _last_clock_style || hcnt != _last_clock_hcnt ||
                           p_pct != _last_phone_bat_pct || p_chg != _last_phone_bat_chg ||
                           wver != _last_clock_weather_ver || mver != _last_clock_music_ver ||
                           _last_touch.pressed != _last_clock_pressed ||
                           (_last_touch.pressed && (_last_touch.x != _last_clock_tx || _last_touch.y != _last_clock_ty)));
      bool sec_changed = ((int)cs != _last_clock_sec);
      if (full_changed) {
        _last_clock_pct = pct;
        _last_clock_mv = mv;
        _last_clock_pstate = pstate;
        _last_clock_metric_page = _clock_metric_page;
        _last_clock_style = _clock_style;
        _last_clock_hcnt = hcnt;
        _last_phone_bat_pct = p_pct;
        _last_phone_bat_chg = p_chg;
        _last_clock_weather_ver = wver;
        _last_clock_music_ver = mver;
        _last_clock_pressed = _last_touch.pressed;
        _last_clock_tx = _last_touch.x;
        _last_clock_ty = _last_touch.y;
        requestFullRedraw();
      }
      if (_full_redraw_frames > 0) {
        _last_clock_sec = (int)cs;
        _full_redraw_frames--;
        return { RenderPass::CLOCK_FULL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
      }
      if (sec_changed) {
        _last_clock_sec = (int)cs;
        if (_clock_style == 0) {
          return { RenderPass::CLOCK_TIME_ONLY, { 88, 94, 378, 194 } };
        }
        return { RenderPass::CLOCK_FULL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
      }
      return { RenderPass::NONE, { 0, 0, 0, 0 } };
    }
    case ScreenId::SETTINGS: {
      uint8_t br = bsp_get_brightness();
      uint8_t vol = audio_get_volume_level();
      bool find_ph = ble_is_find_phone_active();
      uint8_t hcnt = ble_get_history_count();
      if (br != _last_sys_br || vol != _last_sys_vol ||
          _sleep_idx != _last_sys_sleep_idx || find_ph != _last_sys_find_phone ||
          hcnt != _last_sys_hcnt || _last_touch.pressed != _last_sys_pressed ||
          (_last_touch.pressed && (_last_touch.x != _last_sys_tx || _last_touch.y != _last_sys_ty))) {
        _last_sys_br = br;
        _last_sys_vol = vol;
        _last_sys_sleep_idx = _sleep_idx;
        _last_sys_find_phone = find_ph;
        _last_sys_hcnt = hcnt;
        _last_sys_pressed = _last_touch.pressed;
        _last_sys_tx = _last_touch.x;
        _last_sys_ty = _last_touch.y;
        requestSingleRedraw();
      }
      if (_full_redraw_frames > 0) {
        _full_redraw_frames--;
        return { RenderPass::SETTINGS_FULL, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
      }
      return { RenderPass::NONE, { 0, 0, 0, 0 } };
    }
    default:
      return { RenderPass::FALLBACK_EMPTY, { 0, 0, LCD_WIDTH, LCD_HEIGHT } };
  }
}

void AppUI::drawPlan(GfxCanvas &canvas, const RenderPlan &plan, uint32_t now_ms) {
  switch (plan.pass) {
    case RenderPass::AOD:
      renderAod(canvas);
      break;
    case RenderPass::INCOMING_CALL:
      renderIncomingCall(canvas, now_ms);
      break;
    case RenderPass::LOCK_FULL:
      renderLockScreen(canvas, now_ms);
      break;
    case RenderPass::LOCK_SLIDER:
      renderLockSlider(canvas);
      break;
    case RenderPass::WEATHER_POPUP:
      renderWeatherPopup(canvas);
      break;
    case RenderPass::NAV_OVERLAY:
      renderNavOverlay(canvas);
      break;
    case RenderPass::NOTIF_POPUP:
      renderNotificationPopup(canvas);
      renderBottomNav(canvas);
      break;
    case RenderPass::EYES_FULL:
      renderEyes(canvas, true, now_ms);
      renderTopStatus(canvas);
      renderBottomNav(canvas);
      break;
    case RenderPass::EYES_ANIM:
      renderEyes(canvas, false, now_ms);
      break;
    case RenderPass::TIMER_FULL:
      renderTimer(canvas, now_ms);
      renderTopStatus(canvas);
      renderTouchCursor(canvas);
      renderBottomNav(canvas);
      break;
    case RenderPass::MEDIA_FULL:
      renderMedia(canvas, now_ms);
      renderTopStatus(canvas);
      renderTouchCursor(canvas);
      renderBottomNav(canvas);
      break;
    case RenderPass::MEDIA_CARD:
      renderMediaCard(canvas, now_ms);
      break;
    case RenderPass::CLOCK_FULL:
      renderClock(canvas, true);
      renderTouchCursor(canvas);
      renderBottomNav(canvas);
      break;
    case RenderPass::CLOCK_TIME_ONLY:
      renderClock(canvas, false);
      break;
    case RenderPass::SETTINGS_FULL:
      renderSettings(canvas);
      renderTouchCursor(canvas);
      renderBottomNav(canvas);
      break;
    case RenderPass::FALLBACK_EMPTY:
      canvas.clear(0);
      renderBottomNav(canvas);
      break;
    case RenderPass::NONE:
    default:
      break;
  }
}

void AppUI::renderTopClock(GfxCanvas &canvas, int16_t y) {
  uint8_t hh = 0, mm = 0, ss = 0;
  bsp_time_get(hh, mm, ss);
  char clk[10];
  snprintf(clk, sizeof(clk), "%02u:%02u", hh, mm);
  canvas.drawTextCentered(233, y, clk, rgb565(240, 248, 255), 2);
}

void AppUI::renderTopStatus(GfxCanvas &canvas) {
  bool show_bg_tmr = (_timer_running && _screen != ScreenId::TIMER);
  uint8_t hcnt = ble_get_history_count();
  uint8_t unread = ble_get_unread_count();
  uint16_t pill_bd = show_bg_tmr   ? timerAccentColor(_timer_mode)
                   : (unread > 0)  ? rgb565(245, 180, 50)
                   : (hcnt > 0)    ? rgb565(75, 130, 180)
                                   : rgb565(50, 62, 82);
  canvas.fillRoundRect(118, 38, 230, 38, 19, 0);
  canvas.drawRoundRect(118, 38, 230, 38, 19, pill_bd);

  uint8_t pct = bsp_batt_get_percent();
  PowerState pstate = bsp_batt_get_power_state();
  bool chg = (pstate == PowerState::CHARGING);
  bool usb = (pstate == PowerState::USB_ONLY);

  canvas.drawBatteryIcon(130, 48, 32, 18, pct, chg, usb);

  char bat_txt[16];
  uint16_t bat_col = formatBatteryBadge(bat_txt, sizeof(bat_txt), pct, pstate);
  canvas.drawText(166, 50, bat_txt, bat_col, 2);

  uint16_t bt_dot = ble_is_chronos_ready() ? rgb565(60, 160, 255)
                  : ble_is_connected()     ? rgb565(255, 185, 40)
                                           : rgb565(70, 80, 96);
  canvas.fillCircle(238, 57, 4, bt_dot);
  if (unread > 0) {
    canvas.fillCircle(253, 57, 4, rgb565(255, 185, 55));
  } else if (hcnt > 0) {
    canvas.fillCircle(253, 57, 3, rgb565(68, 128, 175));
  }

  if (show_bg_tmr) {
    uint32_t ts = (uint32_t)(_timer_sec + 0.5f);
    char tstr[10];
    snprintf(tstr, sizeof(tstr), "%02u:%02u", (unsigned)(ts / 60), (unsigned)(ts % 60));
    canvas.drawText(270, 50, tstr, pill_bd, 2);
  } else {
    uint8_t hh = 0, mm = 0, ss = 0;
    bsp_time_get(hh, mm, ss);
    char clk[10];
    snprintf(clk, sizeof(clk), "%02u:%02u", hh, mm);
    canvas.drawText(270, 50, clk, rgb565(240, 246, 255), 2);
  }
}

void AppUI::renderAod(GfxCanvas &canvas) {
  canvas.clear(0);
  uint8_t hh = 0, mm = 0, ss = 0;
  bsp_time_get(hh, mm, ss);
  int cur_min = (int)hh * 60 + (int)mm;
  int16_t ox = (int16_t)(((cur_min % 5) - 2) * 4);
  int16_t oy = (int16_t)((((cur_min / 5) % 5) - 2) * 4);

  char dline[24];
  if (formatDateRu(dline, sizeof(dline))) {
    canvas.drawTextCentered(233 + ox, 118 + oy, dline, rgb565(80, 96, 118), 2);
  }

  canvas.drawBigTime(233 + ox, 198 + oy, hh, mm, rgb565(120, 145, 175), true);

  char info[40];
  char bat_txt[16];
  formatBatteryBadge(bat_txt, sizeof(bat_txt), bsp_batt_get_percent(), bsp_batt_get_power_state());
  BleWeather w = {};
  uint8_t hcnt = ble_get_history_count();
  uint8_t unread = ble_get_unread_count();
  if (ble_get_weather(w) && unread > 0) {
    snprintf(info, sizeof(info), "%s  %+d°  #%u", bat_txt, (int)w.temp_c, (unsigned)unread);
  } else if (ble_get_weather(w)) {
    snprintf(info, sizeof(info), "%s  %+d°", bat_txt, (int)w.temp_c);
  } else if (unread > 0) {
    snprintf(info, sizeof(info), "%s  #%u", bat_txt, (unsigned)unread);
  } else if (hcnt > 0) {
    snprintf(info, sizeof(info), "%s", bat_txt);
  } else {
    snprintf(info, sizeof(info), "%s", bat_txt);
  }
  canvas.drawTextCentered(226 + ox, 282 + oy, info, rgb565(92, 112, 136), 2);

  uint16_t bt_dot = ble_is_chronos_ready() ? rgb565(45, 120, 195)
                  : ble_is_connected()     ? rgb565(165, 120, 30)
                                           : rgb565(50, 58, 70);
  int16_t tw = canvas.measureTextWidth(info, 2);
  canvas.fillCircle(226 + ox + tw / 2 + 12, 289 + oy, 4, bt_dot);
  canvas.drawTextCentered(233 + ox, 336 + oy, "ТАП - ПРОБУДИТЬ", rgb565(52, 62, 78), 1);
}

void AppUI::renderLockScreen(GfxCanvas &canvas, uint32_t now_ms) {
  (void)now_ms;
  canvas.clear(0);

  uint8_t hh = 0, mm = 0, ss = 0;
  bsp_time_get(hh, mm, ss);
  uint16_t accent = moodColor(_mood);

  // Top battery % + BT status dot
  char bat_txt[16];
  uint16_t bat_col = formatBatteryBadge(bat_txt, sizeof(bat_txt), bsp_batt_get_percent(), bsp_batt_get_power_state());
  canvas.drawTextCentered(225, 48, bat_txt, bat_col, 2);
  int16_t bw = canvas.measureTextWidth(bat_txt, 2);
  uint16_t bt_dot = ble_is_chronos_ready() ? rgb565(65, 195, 255)
                  : ble_is_connected()     ? rgb565(255, 185, 50)
                                           : rgb565(75, 86, 102);
  canvas.fillCircle(225 + bw / 2 + 12, 55, 4, bt_dot);

  char dline[24];
  if (formatDateRu(dline, sizeof(dline))) {
    canvas.drawTextCentered(233, 88, dline, rgb565(130, 152, 180), 2);
  }

  canvas.drawBigTime(233, 152, hh, mm, rgb565(235, 244, 255), true);

  // Compact middle preview: unread notification or weather
  uint8_t unread = ble_get_unread_count();
  BleNotification n = {};
  BleWeather w = {};
  if (unread > 0 && ble_get_notification(0, n)) {
    canvas.fillRoundRect(78, 228, 310, 54, 16, rgb565(22, 28, 40));
    canvas.drawRoundRect(78, 228, 310, 54, 16, rgb565(235, 175, 55));
    char hdr[40];
    snprintf(hdr, sizeof(hdr), "#%u  %.18s", (unsigned)unread, n.app[0] ? n.app : "УВЕД.");
    canvas.drawTextCentered(233, 236, hdr, rgb565(255, 210, 95), 1);
    const char *body = n.title[0] ? n.title : n.message;
    char preview[26];
    strncpy(preview, body, sizeof(preview) - 1);
    preview[sizeof(preview) - 1] = '\0';
    canvas.drawTextCentered(233, 254, preview, rgb565(225, 236, 248), 2);
  } else if (ble_get_weather(w)) {
    char wline[32];
    const char *cond = weatherCondLabel(w.icon);
    if (cond[0]) {
      snprintf(wline, sizeof(wline), "%+d°C  %s", (int)w.temp_c, cond);
    } else {
      snprintf(wline, sizeof(wline), "%+d°C", (int)w.temp_c);
    }
    canvas.drawTextCentered(233, 244, wline, rgb565(120, 215, 255), 2);
  }

  renderLockSlider(canvas);
  canvas.drawTextCentered(233, 396, "СВАЙП ВПРАВО", rgb565(72, 84, 102), 1);
}

void AppUI::renderLockSlider(GfxCanvas &canvas) {
  uint16_t accent = moodColor(_mood);
  // Clear only the slider bounding box (80, 314, 306x64) for fast 2D dirty-rect updates
  canvas.fillRect(80, 314, 306, 64, 0);

  // Slide-to-unlock track (x=83, y=316, w=300, h=60, r=30)
  int16_t knob_x = 113 + (int16_t)roundf(_lock_progress * 240.0f);
  canvas.fillRoundRect(83, 316, 300, 60, 30, rgb565(18, 24, 34));
  int16_t fill_w = (int16_t)((knob_x - 83) + 30);
  if (fill_w > 300) fill_w = 300;
  if (fill_w >= 60) {
    canvas.fillRoundRect(83, 316, fill_w, 60, 30, blend565(rgb565(18, 24, 34), accent, 110));
  }
  canvas.drawRoundRect(83, 316, 300, 60, 30, _lock_drag ? accent : rgb565(64, 82, 108));

  if (_lock_progress < 0.65f) {
    uint8_t txt_a = (uint8_t)((1.0f - _lock_progress / 0.65f) * 200.0f);
    uint16_t txt_col = blend565(rgb565(18, 24, 34), rgb565(200, 220, 245), txt_a);
    canvas.drawTextCentered(248, 339, "РАЗБЛОК. >>>", txt_col, 2);
  }

  uint16_t knob_bg = _lock_drag ? accent : rgb565(230, 240, 255);
  uint16_t arrow_col = rgb565(12, 18, 28);
  canvas.fillCircle(knob_x, 346, 25, knob_bg);
  canvas.fillTriangle(knob_x - 6, 336, knob_x - 6, 356, knob_x + 10, 346, arrow_col);
}

static void drawWrapArc(GfxCanvas &canvas, int16_t cx, int16_t cy, int16_t r_out, int16_t r_in,
                        float start_deg, float sweep_deg, uint16_t color) {
  if (sweep_deg <= 0.5f) return;
  if (sweep_deg >= 359.5f) {
    canvas.drawRing(cx, cy, r_out, r_in, color);
    return;
  }
  float s = fmodf(start_deg, 360.0f);
  if (s < 0.0f) s += 360.0f;
  float e = s + sweep_deg;
  if (e <= 360.0f) {
    canvas.drawArc(cx, cy, r_out, r_in, s, e, color);
  } else {
    canvas.drawArc(cx, cy, r_out, r_in, s, 360.0f, color);
    canvas.drawArc(cx, cy, r_out, r_in, 0.0f, e - 360.0f, color);
  }
}

void AppUI::renderClock(GfxCanvas &canvas, bool full_frame) {
  uint16_t accent = moodColor(_mood);
  uint8_t hh = 0, mm = 0, ss = 0;
  bsp_time_get(hh, mm, ss);
  uint16_t mv = bsp_batt_get_mv();
  uint8_t pct = bsp_batt_get_percent();
  PowerState pstate = bsp_batt_get_power_state();
  bool chg = (pstate == PowerState::CHARGING);
  bool usb = (pstate == PowerState::USB_ONLY);
  uint8_t p_pct = 0;
  bool p_chg = false;
  bool has_pbat = ble_get_phone_battery(p_pct, p_chg);
  BleWeather w = {};
  bool has_w = ble_get_weather(w);
  BleMusic m = {};
  bool m_play = ble_get_music(m) && m.playing;
  uint8_t hcnt = ble_get_history_count();
  int8_t temp_c = bsp_chip_temp_c();
  uint8_t pph = bsp_batt_get_drain_pph();
  uint16_t est = bsp_batt_est_minutes();
  uint16_t bt_dot = ble_is_chronos_ready() ? rgb565(60, 160, 255)
                  : ble_is_connected()     ? rgb565(255, 185, 40)
                                           : rgb565(70, 80, 96);
  uint16_t bat_col = usb        ? rgb565(0, 215, 255)
                   : chg        ? rgb565(75, 245, 135)
                   : (pct >= 50)? rgb565(75, 245, 135)
                   : (pct >= 20)? rgb565(255, 185, 40)
                                : rgb565(255, 75, 95);

  if (_clock_style == 0) {
    if (!full_frame) {
      canvas.fillRect(88, 94, 290, 100, 0);
      canvas.drawBigTime(214, 144, hh, mm, rgb565(245, 250, 255), (ss % 2) == 0);
      char sec_str[8];
      snprintf(sec_str, sizeof(sec_str), "%02u", (unsigned)ss);
      canvas.drawText(344, 162, sec_str, accent, 2);
      return;
    }

    canvas.clear(0);
    // Side bezel edge arcs: left = watch battery, right = phone battery (or minute progress)
    uint16_t trk = rgb565(24, 32, 44);
    canvas.drawArc(233, 233, 228, 220, 218.0f, 322.0f, trk);
    float l_sweep = ((float)pct / 100.0f) * 104.0f;
    if (l_sweep > 1.0f) {
      canvas.drawArc(233, 233, 228, 220, 218.0f, 218.0f + l_sweep, bat_col);
    }
    canvas.drawArc(233, 233, 228, 220, 38.0f, 142.0f, trk);
    float r_norm = has_pbat ? ((float)p_pct / 100.0f) : ((float)mm / 60.0f);
    float r_sweep = r_norm * 104.0f;
    uint16_t r_col = has_pbat ? rgb565(75, 185, 255) : accent;
    if (r_sweep > 1.0f) {
      canvas.drawArc(233, 233, 228, 220, 142.0f - r_sweep, 142.0f, r_col);
    }

    canvas.fillCircle(233, 36, 4, bt_dot);
    char dline[24];
    if (formatDateRu(dline, sizeof(dline))) {
      canvas.drawTextCentered(233, 52, dline, rgb565(165, 185, 210), 2);
    }

    // Hero HH:MM + SS
    canvas.drawBigTime(214, 144, hh, mm, rgb565(245, 250, 255), (ss % 2) == 0);
    char sec_str[8];
    snprintf(sec_str, sizeof(sec_str), "%02u", (unsigned)ss);
    canvas.drawText(344, 162, sec_str, accent, 2);

    // 3 Circular Complication Widgets (cy = 252, r = 46)
    constexpr int16_t WY = 252;
    constexpr int16_t WR = 46;
    char wtxt[24];

    // Left: Weather
    canvas.fillCircle(126, WY, WR, rgb565(10, 16, 26));
    canvas.drawRing(126, WY, WR, WR - 3, has_w ? rgb565(70, 185, 235) : rgb565(45, 58, 76));
    if (has_w) {
      canvas.drawWeatherIcon(126, WY - 14, w.icon, 24);
      snprintf(wtxt, sizeof(wtxt), "%+d°", (int)w.temp_c);
      canvas.drawTextCentered(126, WY + 12, wtxt, rgb565(225, 242, 255), 2);
    } else {
      canvas.drawWeatherIcon(126, WY - 14, 4, 22);
      canvas.drawTextCentered(126, WY + 12, "--°", rgb565(120, 138, 160), 2);
    }

    // Center: Battery / System Metrics
    canvas.fillCircle(233, WY, WR, rgb565(10, 16, 26));
    canvas.drawRing(233, WY, WR, WR - 4, rgb565(26, 36, 50));
    if (_clock_metric_page == 0) {
      drawWrapArc(canvas, 233, WY, WR, WR - 4, 210.0f, ((float)pct / 100.0f) * 300.0f, bat_col);
      if (usb) {
        canvas.drawTextCentered(233, WY - 20, "USB", bat_col, 2);
      } else {
        snprintf(wtxt, sizeof(wtxt), "%u%%", (unsigned)pct);
        canvas.drawTextCentered(233, WY - 22, wtxt, bat_col, 2);
      }
      if (chg) {
        snprintf(wtxt, sizeof(wtxt), "ЗАР");
      } else if (est >= 60) {
        snprintf(wtxt, sizeof(wtxt), "ОСТ %uЧ", (unsigned)(est / 60u));
      } else if (est > 0) {
        snprintf(wtxt, sizeof(wtxt), "%uМ", (unsigned)est);
      } else {
        snprintf(wtxt, sizeof(wtxt), "--");
      }
      canvas.drawTextCentered(233, WY + 2, wtxt, rgb565(180, 215, 240), 1);
      snprintf(wtxt, sizeof(wtxt), "%u%%/Ч", (unsigned)pph);
      canvas.drawTextCentered(233, WY + 18, wtxt, rgb565(120, 148, 175), 1);
    } else {
      PwrLogSummary sum = {};
      pwr_log_get_summary(sum);
      uint8_t show_slp = (sum.last_slp_pct > 0) ? sum.last_slp_pct
                       : (sum.avg_slp_pct > 0)  ? sum.avg_slp_pct
                                                : bsp_pm_sleep_pct();
      canvas.drawRing(233, WY, WR, WR - 4, rgb565(65, 165, 235));
      snprintf(wtxt, sizeof(wtxt), "SLP %u%%", (unsigned)show_slp);
      canvas.drawTextCentered(233, WY - 23, wtxt, rgb565(120, 235, 170), 1);
      snprintf(wtxt, sizeof(wtxt), "%d°C", (int)temp_c);
      uint16_t tcol = (temp_c >= 65) ? rgb565(255, 165, 60) : rgb565(235, 245, 255);
      canvas.drawTextCentered(233, WY - 6, wtxt, tcol, 2);
      snprintf(wtxt, sizeof(wtxt), "W:%u D:%u", (unsigned)sum.total_wakes, (unsigned)sum.total_ble_disc);
      canvas.drawTextCentered(233, WY + 18, wtxt, rgb565(145, 185, 225), 1);
    }

    // Right: Notifications / Playing Music
    canvas.fillCircle(340, WY, WR, rgb565(10, 16, 26));
    uint8_t unread_c = ble_get_unread_count();
    if (hcnt > 0) {
      uint16_t acol = (unread_c > 0) ? rgb565(255, 185, 55) : rgb565(82, 148, 202);
      canvas.drawRing(340, WY, WR, WR - 3, acol);
      canvas.drawBellIcon(340, WY - 14, acol);
      snprintf(wtxt, sizeof(wtxt), "%u", (unsigned)((unread_c > 0) ? unread_c : hcnt));
      canvas.drawTextCentered(340, WY + 12, wtxt, (unread_c > 0) ? rgb565(255, 238, 190) : rgb565(185, 218, 245), 2);
    } else if (m_play) {
      canvas.drawRing(340, WY, WR, WR - 3, accent);
      canvas.drawNoteIcon(340, WY - 14, accent);
      canvas.drawTextCentered(340, WY + 14, "ИГРА", rgb565(225, 240, 255), 1);
    } else {
      canvas.drawRing(340, WY, WR, WR - 3, rgb565(45, 58, 76));
      canvas.drawBellIcon(340, WY - 14, rgb565(95, 112, 134));
      canvas.drawTextCentered(340, WY + 12, "0", rgb565(115, 132, 155), 2);
    }

    // Bottom Context Pill (92, 316, 282, 54, r=22)
    uint16_t pill_bd = _timer_running ? timerAccentColor(_timer_mode)
                     : m_play         ? blend565(rgb565(40, 52, 70), accent, 180)
                                      : rgb565(46, 60, 80);
    canvas.fillRoundRect(92, 316, 282, 54, 22, rgb565(10, 15, 24));
    canvas.drawRoundRect(92, 316, 282, 54, 22, pill_bd);
    if (_timer_running) {
      uint32_t ts = (uint32_t)(_timer_sec + 0.5f);
      const char *tname = (_timer_mode == 0) ? "ФОКУС" : (_timer_mode == 1) ? "ОТДЫХ" : "СЕК";
      snprintf(wtxt, sizeof(wtxt), "%s  %02u:%02u", tname, (unsigned)(ts / 60), (unsigned)(ts % 60));
      canvas.drawTextCentered(233, 336, wtxt, timerAccentColor(_timer_mode), 2);
    } else if (m_play) {
      canvas.drawNoteIcon(122, 343, accent);
      const char *title = m.title[0] ? m.title : "МУЗЫКА";
      canvas.drawTextClipped(144, 336, 144, 358, title, rgb565(235, 244, 255), 2);
    } else if (_clock_metric_page == 1) {
      PwrLogSummary sum = {};
      pwr_log_get_summary(sum);
      // Mini battery discharge sparkline (108..258, y=326..360)
      canvas.fillRect(108, 343, 150, 1, rgb565(34, 46, 64));
      uint16_t line_col = rgb565(90, 225, 165);
      if (sum.sample_count >= 2) {
        int16_t px_prev = 0, py_prev = 0;
        for (uint8_t i = 0; i < sum.sample_count; ++i) {
          int16_t px = (int16_t)(108 + ((int32_t)i * 150) / (sum.sample_count - 1));
          uint8_t bp = (sum.bat_pct[i] > 100) ? 100 : sum.bat_pct[i];
          int16_t py = (int16_t)(359 - ((int32_t)bp * 32) / 100);
          if (i > 0) {
            canvas.drawThickLine(px_prev, py_prev, px, py, 2, line_col);
          }
          px_prev = px;
          py_prev = py;
        }
        canvas.fillCircle(px_prev, py_prev, 3, rgb565(225, 255, 235));
      } else if (sum.sample_count == 1) {
        uint8_t bp = (sum.bat_pct[0] > 100) ? 100 : sum.bat_pct[0];
        int16_t py = (int16_t)(359 - ((int32_t)bp * 32) / 100);
        canvas.fillCircle(183, py, 3, rgb565(225, 255, 235));
      }
      snprintf(wtxt, sizeof(wtxt), "СОН %u%%/Ч", (unsigned)bsp_batt_get_sleep_drain_pph());
      canvas.drawText(268, 327, wtxt, rgb565(120, 235, 170), 1);
      snprintf(wtxt, sizeof(wtxt), "АКТ %u%%/Ч", (unsigned)bsp_batt_get_active_drain_pph());
      canvas.drawText(268, 345, wtxt, rgb565(255, 195, 95), 1);
    } else {
      uint32_t up_min = millis() / 60000UL;
      char bline[48];
      if (has_pbat) {
        snprintf(bline, sizeof(bline), "%.2fВ  ТЕЛ %u%%%s  %d°C",
                 mv / 1000.0f, (unsigned)p_pct, p_chg ? "+" : "", (int)temp_c);
      } else {
        snprintf(bline, sizeof(bline), "%.2fВ  АПТ %02lu:%02lu  %d°C",
                 mv / 1000.0f, (unsigned long)(up_min / 60UL), (unsigned long)(up_min % 60UL), (int)temp_c);
      }
      canvas.drawTextCentered(233, 336, bline, rgb565(175, 202, 228), 2);
    }

    canvas.drawTextCentered(233, 386, "ТАП ПО ЧАСАМ: СТИЛЬ", rgb565(92, 108, 128), 1);
  } else if (_clock_style == 1) {
    // Style 1: Analog classic dial
    canvas.clear(0);
    constexpr float DEG = 0.0174532925f;
    for (int i = 0; i < 60; ++i) {
      float rad = (float)i * 6.0f * DEG;
      float s = sinf(rad), c = cosf(rad);
      bool is_hr = (i % 5) == 0;
      bool is_card = (i % 15) == 0;
      int16_t r_in = is_card ? 208 : (is_hr ? 213 : 221);
      int16_t r_out = 228;
      uint16_t tc = is_card ? accent : (is_hr ? rgb565(200, 215, 232) : rgb565(58, 70, 88));
      canvas.drawThickLine(233 + (int16_t)roundf(s * r_in), 233 - (int16_t)roundf(c * r_in),
                           233 + (int16_t)roundf(s * r_out), 233 - (int16_t)roundf(c * r_out),
                           is_card ? 4 : (is_hr ? 3 : 1), tc);
    }

    // Top date + weather badge
    char dline[24];
    if (formatDateRu(dline, sizeof(dline))) {
      canvas.drawTextCentered(has_w ? 202 : 233, 72, dline, rgb565(165, 185, 210), 2);
    }
    if (has_w) {
      canvas.drawWeatherIcon(268, 78, w.icon, 18);
      char wt[12];
      snprintf(wt, sizeof(wt), "%+d°", (int)w.temp_c);
      canvas.drawText(286, 72, wt, rgb565(120, 225, 255), 2);
    }

    // Left sub-dial: Watch battery
    canvas.fillCircle(136, 233, 36, rgb565(10, 16, 26));
    canvas.drawRing(136, 233, 36, 33, rgb565(26, 36, 50));
    drawWrapArc(canvas, 136, 233, 36, 33, 0.0f, ((float)pct / 100.0f) * 360.0f, bat_col);
    char st[16];
    snprintf(st, sizeof(st), "%u%%", (unsigned)pct);
    canvas.drawTextCentered(136, 226, st, bat_col, 2);

    // Right sub-dial: Notifications / Phone battery / Temp
    canvas.fillCircle(330, 233, 36, rgb565(10, 16, 26));
    uint8_t unread_a = ble_get_unread_count();
    if (hcnt > 0) {
      uint16_t acol = (unread_a > 0) ? rgb565(255, 185, 55) : rgb565(82, 148, 202);
      canvas.drawRing(330, 233, 36, 33, acol);
      canvas.drawBellIcon(330, 220, acol);
      snprintf(st, sizeof(st), "%u", (unsigned)((unread_a > 0) ? unread_a : hcnt));
      canvas.drawTextCentered(330, 240, st, (unread_a > 0) ? rgb565(255, 238, 190) : rgb565(185, 218, 245), 2);
    } else if (has_pbat) {
      canvas.drawRing(330, 233, 36, 33, rgb565(70, 175, 255));
      canvas.drawTextCentered(330, 214, "ТЕЛ", rgb565(125, 175, 215), 1);
      snprintf(st, sizeof(st), "%u%%", (unsigned)p_pct);
      canvas.drawTextCentered(330, 230, st, rgb565(160, 225, 255), 2);
    } else {
      canvas.drawRing(330, 233, 36, 33, rgb565(52, 68, 88));
      snprintf(st, sizeof(st), "%d°", (int)temp_c);
      canvas.drawTextCentered(330, 226, st, rgb565(175, 200, 225), 2);
    }

    // Bottom digital pill
    canvas.fillRoundRect(173, 326, 120, 34, 17, rgb565(10, 15, 24));
    canvas.drawRoundRect(173, 326, 120, 34, 17, rgb565(56, 70, 92));
    snprintf(st, sizeof(st), "%02u:%02u", hh, mm);
    canvas.drawTextCentered(226, 336, st, rgb565(235, 245, 255), 2);
    canvas.fillCircle(276, 343, 4, bt_dot);

    // Hands: Hour, Minute, Second
    float h_rad = ((float)(hh % 12) + (float)mm / 60.0f) * 30.0f * DEG;
    float m_rad = ((float)mm + (float)ss / 60.0f) * 6.0f * DEG;
    float s_rad = (float)ss * 6.0f * DEG;

    canvas.drawThickLine(233, 233,
                         233 + (int16_t)roundf(sinf(h_rad) * 104.0f),
                         233 - (int16_t)roundf(cosf(h_rad) * 104.0f),
                         9, rgb565(205, 218, 235));
    canvas.drawThickLine(233, 233,
                         233 + (int16_t)roundf(sinf(m_rad) * 154.0f),
                         233 - (int16_t)roundf(cosf(m_rad) * 154.0f),
                         6, rgb565(248, 252, 255));
    canvas.drawThickLine(233 - (int16_t)roundf(sinf(s_rad) * 28.0f),
                         233 + (int16_t)roundf(cosf(s_rad) * 28.0f),
                         233 + (int16_t)roundf(sinf(s_rad) * 176.0f),
                         233 - (int16_t)roundf(cosf(s_rad) * 176.0f),
                         3, rgb565(255, 85, 70));
    canvas.fillCircle(233, 233, 9, rgb565(255, 85, 70));
    canvas.fillCircle(233, 233, 4, rgb565(12, 16, 24));
  } else {
    // Style 2: Giant stacked HH / MM with outer seconds ring
    canvas.clear(0);
    canvas.drawRing(233, 233, 228, 221, rgb565(22, 30, 42));
    drawWrapArc(canvas, 233, 233, 228, 221, 0.0f, ((float)ss / 60.0f) * 360.0f, accent);

    // Top row: Date + weather
    char dline[24];
    if (formatDateRu(dline, sizeof(dline))) {
      canvas.drawTextCentered(has_w ? 202 : 233, 48, dline, rgb565(165, 185, 210), 2);
    }
    if (has_w) {
      canvas.drawWeatherIcon(270, 54, w.icon, 18);
      char wt[12];
      snprintf(wt, sizeof(wt), "%+d°", (int)w.temp_c);
      canvas.drawText(288, 48, wt, rgb565(120, 225, 255), 2);
    }

    canvas.drawBigNumber2(233, 148, hh, 70, 118, 14, 14, rgb565(245, 250, 255));
    canvas.drawBigNumber2(233, 286, mm, 70, 118, 14, 14, accent);

    // Left flank: Watch battery + BT dot
    char fl[16];
    snprintf(fl, sizeof(fl), "%u%%", (unsigned)pct);
    canvas.drawTextCentered(80, 206, fl, bat_col, 2);
    canvas.fillCircle(80, 236, 5, bt_dot);

    // Right flank: Seconds + bell count
    snprintf(fl, sizeof(fl), ":%02u", (unsigned)ss);
    canvas.drawTextCentered(386, 206, fl, accent, 2);
    if (hcnt > 0) {
      uint16_t acol = rgb565(255, 185, 55);
      canvas.drawBellIcon(378, 240, acol);
      snprintf(fl, sizeof(fl), "%u", (unsigned)hcnt);
      canvas.drawText(394, 234, fl, acol, 2);
    }

    // Bottom info
    if (_timer_running) {
      uint32_t ts = (uint32_t)(_timer_sec + 0.5f);
      snprintf(fl, sizeof(fl), "%02u:%02u", (unsigned)(ts / 60), (unsigned)(ts % 60));
      canvas.drawTextCentered(233, 368, fl, timerAccentColor(_timer_mode), 2);
    } else if (m_play) {
      const char *title = m.title[0] ? m.title : "МУЗЫКА";
      canvas.drawTextClipped(110, 368, 110, 356, title, rgb565(225, 240, 255), 2);
    } else if (est >= 60 && !usb && !chg) {
      snprintf(fl, sizeof(fl), "ОСТ %uЧ%02uМ", (unsigned)(est / 60u), (unsigned)(est % 60u));
      canvas.drawTextCentered(233, 368, fl, rgb565(135, 185, 225), 2);
    } else if (chg) {
      canvas.drawTextCentered(233, 368, "ЗАРЯДКА", rgb565(80, 245, 135), 2);
    }
  }
}

void AppUI::renderIncomingCall(GfxCanvas &canvas, uint32_t now_ms) {
  canvas.clear(0);
  bool pulse = ((now_ms / 320) % 2) == 0;
  uint16_t ring_col = pulse ? rgb565(75, 255, 140) : rgb565(20, 115, 65);
  canvas.drawRing(233, 233, 231, 218, ring_col);

  canvas.fillCircle(233, 126, 36, rgb565(24, 75, 48));
  canvas.drawCircle(233, 126, 36, rgb565(80, 250, 145));
  canvas.fillRoundRect(216, 114, 34, 24, 8, rgb565(110, 255, 165));

  canvas.drawTextCentered(233, 184, "ВХОДЯЩИЙ ЗВОНОК", rgb565(100, 245, 160), 2);

  char caller[48] = {};
  ble_get_caller(caller, sizeof(caller));
  const char *name = caller[0] ? caller : "ВЫЗОВ";
  canvas.drawTextWrapped(64, 224, 338, 2, name, rgb565(250, 252, 255), 2);

  canvas.fillRoundRect(138, 304, 190, 44, 16, rgb565(55, 28, 34));
  canvas.drawRoundRect(138, 304, 190, 44, 16, rgb565(240, 85, 100));
  canvas.drawTextCentered(233, 318, "СКРЫТЬ", rgb565(255, 175, 185), 2);
}

void AppUI::renderWeatherPopup(GfxCanvas &canvas) {
  canvas.clear(0);
  canvas.drawRing(233, 233, 231, 226, rgb565(0, 185, 235));

  BleWeather w = {};
  if (!ble_get_weather(w)) {
    canvas.drawTextCentered(233, 220, "НЕТ ПОГОДЫ", rgb565(200, 215, 230), 2);
    return;
  }

  canvas.drawTextCentered(233, 68, w.city[0] ? w.city : "ПОГОДА", rgb565(110, 225, 255), 2);

  char line[56];
  snprintf(line, sizeof(line), "%+d°C  %s", (int)w.temp_c, weatherCondLabel(w.icon));
  canvas.drawTextCentered(233, 104, line, rgb565(245, 250, 255), 3);

  snprintf(line, sizeof(line), "МИН %+d°   МАКС %+d°", (int)w.low_c, (int)w.high_c);
  canvas.drawTextCentered(233, 146, line, rgb565(175, 200, 220), 2);

  if (w.wind_kmh > 0 || w.humidity > 0 || w.pressure > 0) {
    if (w.pressure > 0) {
      snprintf(line, sizeof(line), "ВЛАЖ %u%%  ВЕТ %u  ДАВ %u",
               (unsigned)w.humidity, (unsigned)w.wind_kmh, (unsigned)w.pressure);
    } else {
      snprintf(line, sizeof(line), "ВЛАЖНОСТЬ %u%%   ВЕТЕР %u",
               (unsigned)w.humidity, (unsigned)w.wind_kmh);
    }
    canvas.drawTextCentered(233, 174, line, rgb565(120, 155, 180), 1);
  }

  int start_y = 204;
  int shown = 0;
  for (uint8_t i = 0; i < w.day_count && shown < 4; ++i) {
    const BleWeatherDay &d = w.days[i];
    int16_t y = (int16_t)(start_y + shown * 38);
    canvas.fillRoundRect(74, y, 318, 32, 10, rgb565(18, 24, 34));
    canvas.drawRoundRect(74, y, 318, 32, 10, rgb565(42, 56, 76));
    snprintf(line, sizeof(line), "%s: %+d..%+d°C  %s",
             (i == 0) ? "СЕГ" : dowShortRu(d.dow),
             (int)d.low_c, (int)d.high_c, weatherCondLabel(d.icon));
    canvas.drawTextCentered(233, y + 9, line, rgb565(225, 238, 250), 2);
    shown++;
  }

  canvas.drawTextCentered(233, 382, "ТАП - ЗАКРЫТЬ", rgb565(125, 145, 168), 1);
}

void AppUI::renderNavOverlay(GfxCanvas &canvas) {
  canvas.clear(0);
  canvas.drawRing(233, 233, 231, 222, rgb565(65, 235, 150));

  BleNav nv = {};
  ble_get_nav(nv);

  canvas.drawTextCentered(233, 74, "НАВИГАЦИЯ", rgb565(80, 245, 165), 2);
  if (nv.distance[0]) {
    canvas.drawTextCentered(233, 108, nv.distance, rgb565(245, 252, 255), 3);
  }
  if (nv.title[0]) {
    canvas.drawTextCentered(233, 150, nv.title, rgb565(255, 215, 100), 2);
  }

  canvas.fillRoundRect(68, 184, 330, 114, 18, rgb565(16, 24, 34));
  canvas.drawRoundRect(68, 184, 330, 114, 18, rgb565(60, 195, 130));
  if (nv.directions[0]) {
    canvas.drawTextWrapped(86, 200, 294, 4, nv.directions, rgb565(235, 245, 255), 2);
  }

  if (nv.eta[0]) {
    canvas.drawTextCentered(233, 320, nv.eta, rgb565(120, 220, 255), 2);
  }
  canvas.drawTextCentered(233, 368, "ТАП - СКРЫТЬ", rgb565(120, 135, 155), 1);
}

void AppUI::renderNotificationPopup(GfxCanvas &canvas) {
  uint8_t hcnt = ble_get_history_count();
  uint8_t idx = ble_get_popup_index();
  if (hcnt == 0) return;
  if (idx >= hcnt) idx = hcnt - 1;

  BleNotification n = {};
  if (!ble_get_notification(idx, n)) return;

  canvas.clear(0);
  canvas.drawRing(233, 233, 231, 226, rgb565(0, 200, 245));

  // Header pill
  canvas.fillRoundRect(92, 62, 282, 38, 16, rgb565(0, 125, 175));
  canvas.drawBellIcon(112, 81, rgb565(255, 255, 255));
  const char *app_name = n.app[0] ? n.app : "УВЕДОМЛЕНИЕ";
  canvas.drawTextClipped(132, 74, 132, (hcnt > 1) ? 314 : 364, app_name, rgb565(255, 255, 255), 2);
  if (hcnt > 1) {
    char pg[12];
    snprintf(pg, sizeof(pg), "%u/%u", (unsigned)(idx + 1), (unsigned)hcnt);
    canvas.drawText(322, 74, pg, rgb565(215, 245, 255), 2);
  }

  // Message card
  canvas.fillRoundRect(58, 112, 350, 204, 22, rgb565(12, 18, 28));
  canvas.drawRoundRect(58, 112, 350, 204, 22, rgb565(0, 195, 235));
  if (n.title[0]) {
    canvas.drawTextWrapped(78, 126, 310, 1, n.title, rgb565(255, 220, 110), 2);
  }
  const char *body = n.message[0] ? n.message : "...";
  canvas.drawTextWrapped(78, n.title[0] ? 156 : 132, 310, 5, body, rgb565(235, 245, 255), 2);

  // Action buttons row
  if (hcnt > 1) {
    uint16_t prev_col = (idx > 0) ? rgb565(210, 235, 255) : rgb565(65, 78, 95);
    uint16_t next_col = (idx + 1 < hcnt) ? rgb565(210, 235, 255) : rgb565(65, 78, 95);
    canvas.fillRoundRect(78, 328, 58, 44, 14, rgb565(20, 28, 42));
    canvas.drawRoundRect(78, 328, 58, 44, 14, prev_col);
    canvas.drawTextCentered(107, 343, "<", prev_col, 2);

    canvas.fillRoundRect(150, 328, 166, 44, 14, rgb565(46, 22, 28));
    canvas.drawRoundRect(150, 328, 166, 44, 14, rgb565(215, 82, 98));
    canvas.drawTextCentered(233, 343, "ОЧИСТИТЬ", rgb565(255, 190, 200), 2);

    canvas.fillRoundRect(330, 328, 58, 44, 14, rgb565(20, 28, 42));
    canvas.drawRoundRect(330, 328, 58, 44, 14, next_col);
    canvas.drawTextCentered(359, 343, ">", next_col, 2);

    canvas.drawTextCentered(233, 386, "ТАП ПО КАРТОЧКЕ - ЗАКРЫТЬ", rgb565(120, 138, 160), 1);
  } else {
    canvas.fillRoundRect(96, 328, 130, 44, 14, rgb565(46, 22, 28));
    canvas.drawRoundRect(96, 328, 130, 44, 14, rgb565(215, 82, 98));
    canvas.drawTextCentered(161, 343, "ОЧИСТИТЬ", rgb565(255, 190, 200), 2);

    canvas.fillRoundRect(240, 328, 130, 44, 14, rgb565(18, 34, 52));
    canvas.drawRoundRect(240, 328, 130, 44, 14, rgb565(70, 185, 240));
    canvas.drawTextCentered(305, 343, "ЗАКРЫТЬ", rgb565(210, 238, 255), 2);
  }
}

void AppUI::renderTouchCursor(GfxCanvas &canvas) {
  if (!_last_touch.pressed) return;
  canvas.drawCircle(_last_touch.x, _last_touch.y, 14, rgb565(255, 255, 255));
  canvas.drawCircle(_last_touch.x, _last_touch.y, 16, rgb565(0, 225, 255));
}

void AppUI::renderEyes(GfxCanvas &canvas, bool full_frame, uint32_t now_ms) {
  uint16_t accent = moodColor(_mood);
  uint16_t dim_ring = blend565(0, accent, 80);

  if (full_frame) {
    canvas.clear(0);
    canvas.drawRing(233, 233, 231, 226, accent);
    canvas.drawRing(233, 233, 222, 220, dim_ring);
    canvas.drawTextCentered(233, 86, moodLabel(_mood), accent, 2);

    // Left glass pill: Weather
    BleWeather w = {};
    bool has_w = ble_get_weather(w);
    canvas.fillRoundRect(80, 330, 148, 56, 18, rgb565(10, 16, 26));
    canvas.drawRoundRect(80, 330, 148, 56, 18, has_w ? rgb565(56, 130, 175) : rgb565(42, 54, 70));
    if (has_w) {
      canvas.drawWeatherIcon(108, 358, w.icon, 20);
      char wt[16];
      snprintf(wt, sizeof(wt), "%+d°C", (int)w.temp_c);
      canvas.drawText(134, 342, wt, rgb565(220, 240, 255), 2);
      const char *sub = weatherCondLabel(w.icon);
      if (!sub || !sub[0]) sub = w.city;
      if (sub && sub[0]) {
        canvas.drawTextClipped(134, 366, 134, 218, sub, rgb565(125, 170, 200), 1);
      }
    } else {
      canvas.drawWeatherIcon(108, 358, 4, 18);
      canvas.drawText(134, 346, "ПОГОДА", rgb565(120, 138, 160), 1);
      canvas.drawText(134, 360, "--°C", rgb565(155, 172, 195), 2);
    }

    // Right glass pill: Playing music or remaining battery runtime (always visible)
    BleMusic mp = {};
    bool m_play = ble_get_music(mp) && mp.playing;
    uint16_t r_bd = m_play ? blend565(rgb565(40, 54, 72), accent, 180)
                           : rgb565(42, 54, 70);
    canvas.fillRoundRect(238, 330, 148, 56, 18, rgb565(10, 16, 26));
    canvas.drawRoundRect(238, 330, 148, 56, 18, r_bd);
    if (m_play) {
      canvas.drawNoteIcon(266, 358, accent);
      const char *title = mp.title[0] ? mp.title : "МУЗЫКА";
      canvas.drawTextClipped(290, 350, 290, 378, title, rgb565(230, 242, 255), 2);
    } else {
      uint16_t est = bsp_batt_est_minutes();
      PowerState pst = bsp_batt_get_power_state();
      char rt[16];
      if (pst == PowerState::USB_ONLY) {
        snprintf(rt, sizeof(rt), "USB");
      } else if (pst == PowerState::CHARGING) {
        snprintf(rt, sizeof(rt), "ЗАРЯД");
      } else if (est >= 60) {
        snprintf(rt, sizeof(rt), "ОСТ %uЧ", (unsigned)(est / 60u));
      } else if (est > 0) {
        snprintf(rt, sizeof(rt), "%u МИН", (unsigned)est);
      } else {
        snprintf(rt, sizeof(rt), "--");
      }
      canvas.drawTextCentered(312, 341, rt, rgb565(145, 215, 245), 2);
      snprintf(rt, sizeof(rt), "%d°C", (int)bsp_chip_temp_c());
      canvas.drawTextCentered(312, 366, rt, rgb565(115, 138, 162), 1);
    }
  } else {
    canvas.fillRect(78, 118, 310, 200, 0);
  }

  // Living reactions: sleepy below 20% battery, rhythmic bounce during music, weather ambiance
  uint8_t pct = bsp_batt_get_percent();
  PowerState ps = bsp_batt_get_power_state();
  bool low_bat_sleepy = (ps == PowerState::BATTERY && pct < 20);

  BleMusic m = {};
  float music_beat = (ble_get_music(m) && m.playing)
                   ? (sinf((float)now_ms * 0.011f) + 1.0f) * 0.06f
                   : 0.0f;

  BleWeather w = {};
  if (ble_get_weather(w) && (w.icon == 2 || w.icon == 3 || w.icon == 5)) {
    bool snow = (w.icon == 2);
    uint16_t pcol = snow ? rgb565(200, 230, 255) : rgb565(65, 165, 255);
    uint32_t t_step = now_ms / (snow ? 45u : 22u);
    for (int i = 0; i < 6; ++i) {
      int16_t px = (int16_t)(88 + ((i * 57) % 290));
      int16_t py = (int16_t)(122 + ((t_step + (uint32_t)i * 31u) % 184u));
      if (snow) {
        canvas.fillCircle(px, py, 2, pcol);
      } else {
        canvas.fillRect(px, py, 2, 7, pcol);
      }
    }
  }

  float open_scale = 1.0f - _blink_amt;
  if (_mood == 4 || low_bat_sleepy) open_scale *= 0.48f;
  float bounce_w = 1.0f + _bounce_amt * 0.14f + music_beat * 0.5f;
  float bounce_h = 1.0f - _bounce_amt * 0.18f - music_beat * 0.5f;

  int16_t base_w = (int16_t)(104 * bounce_w);
  int16_t base_h = (int16_t)(136 * open_scale * bounce_h);
  if (base_h < 8) base_h = 8;

  int16_t left_cx = 154 + (int16_t)(_gaze_x * 0.45f);
  int16_t right_cx = 312 + (int16_t)(_gaze_x * 0.45f);
  int16_t eye_cy = 200 + (int16_t)(_gaze_y * 0.45f);

  int16_t left_h = (_mood == 1) ? (int16_t)(base_h * 1.12f) : base_h;
  int16_t right_h = (_mood == 1) ? (int16_t)(base_h * 0.85f) : base_h;

  uint16_t glow_col = blend565(0, accent, 65);
  canvas.fillRoundRect(left_cx - base_w / 2 - 6, eye_cy - left_h / 2 - 6, base_w + 12, left_h + 12, 36, glow_col);
  canvas.fillRoundRect(right_cx - base_w / 2 - 6, eye_cy - right_h / 2 - 6, base_w + 12, right_h + 12, 36, glow_col);

  canvas.fillRoundRect(left_cx - base_w / 2, eye_cy - left_h / 2, base_w, left_h, 32, accent);
  canvas.fillRoundRect(right_cx - base_w / 2, eye_cy - right_h / 2, base_w, right_h, 32, accent);

  if (base_h > 34) {
    int16_t px_off = (int16_t)(_gaze_x * 0.65f);
    int16_t py_off = (int16_t)(_gaze_y * 0.65f);
    uint16_t pupil_col = rgb565(12, 16, 26);
    uint16_t shine_col = rgb565(255, 255, 255);

    if (_mood == 2) {
      canvas.fillRect(left_cx + base_w / 2 - 4, eye_cy - 10, (right_cx - left_cx) - base_w + 8, 18, accent);
      canvas.fillRoundRect(left_cx - 30, eye_cy - 18, 60, 26, 9, pupil_col);
      canvas.fillRoundRect(right_cx - 30, eye_cy - 18, 60, 26, 9, pupil_col);
    } else {
      canvas.fillCircle(left_cx + px_off, eye_cy + py_off, 21, pupil_col);
      canvas.fillCircle(right_cx + px_off, eye_cy + py_off, 21, pupil_col);
      canvas.fillCircle(left_cx + px_off - 8, eye_cy + py_off - 8, 7, shine_col);
      canvas.fillCircle(right_cx + px_off - 8, eye_cy + py_off - 8, 7, shine_col);
      canvas.fillCircle(left_cx + px_off + 6, eye_cy + py_off + 6, 3, shine_col);
      canvas.fillCircle(right_cx + px_off + 6, eye_cy + py_off + 6, 3, shine_col);
    }
  }

  if (_mood == 3) {
    canvas.drawArc(233, 278, 30, 24, 120.0f, 240.0f, accent);
  } else {
    canvas.fillRoundRect(208, 298, 50, 6, 3, dim_ring);
  }
}

void AppUI::renderTimer(GfxCanvas &canvas, uint32_t now_ms) {
  canvas.clear(0);

  uint16_t accent = timerAccentColor(_timer_mode);
  bool alarm_pulse = _timer_alarm_active && (((now_ms / 250u) % 2u) == 0);
  if (_timer_alarm_active) {
    accent = alarm_pulse ? rgb565(255, 70, 90) : rgb565(185, 45, 65);
  }

  // 300-deg open-bottom ring (210 -> 150 via top, r = 215..227, safely outside top pill)
  uint16_t track_col = rgb565(24, 30, 42);
  canvas.drawArc(233, 233, 227, 215, 210.0f, 360.0f, track_col);
  canvas.drawArc(233, 233, 227, 215, 0.0f, 150.0f, track_col);

  float frac = 0.0f;
  if (_timer_alarm_active) {
    frac = alarm_pulse ? 1.0f : 0.0f;
  } else if (_timer_ring_dragging && _timer_mode < 2) {
    frac = (_timer_sec - 60.0f) / 3540.0f;
  } else if (_timer_mode < 2) {
    float max_s = (_timer_custom_sec[_timer_mode] > 1.0f) ? _timer_custom_sec[_timer_mode] : 60.0f;
    if (_timer_sec > max_s) max_s = _timer_sec;
    frac = _timer_sec / max_s;
  } else {
    frac = fmodf(_timer_sec, 60.0f) / 60.0f;
  }
  if (frac < 0.0f) frac = 0.0f;
  if (frac > 1.0f) frac = 1.0f;

  float sweep = frac * 300.0f;
  if (sweep > 1.0f) {
    if (sweep <= 150.0f) {
      canvas.drawArc(233, 233, 227, 215, 210.0f, 210.0f + sweep, accent);
    } else {
      canvas.drawArc(233, 233, 227, 215, 210.0f, 360.0f, accent);
      canvas.drawArc(233, 233, 227, 215, 0.0f, sweep - 150.0f, accent);
    }
  }

  if (!_timer_alarm_active && (_timer_ring_dragging || _timer_running || _timer_mode < 2)) {
    float knob_rad = fmodf(210.0f + sweep, 360.0f) * 0.0174532925f;
    int16_t kx = 233 + (int16_t)roundf(sinf(knob_rad) * 221.0f);
    int16_t ky = 233 - (int16_t)roundf(cosf(knob_rad) * 221.0f);
    canvas.fillCircle(kx, ky, _timer_ring_dragging ? 10 : 8, rgb565(255, 255, 255));
    canvas.fillCircle(kx, ky, _timer_ring_dragging ? 7 : 5, accent);
  }

  // Mode header (tappable)
  char mode_txt[32];
  if (_timer_alarm_active) {
    snprintf(mode_txt, sizeof(mode_txt), "ВРЕМЯ ВЫШЛО!");
  } else if (_timer_mode == 0) {
    if (_timer_pomo_count > 0) {
      snprintf(mode_txt, sizeof(mode_txt), "ФОКУС #%u", (unsigned)(_timer_pomo_count + 1));
    } else {
      snprintf(mode_txt, sizeof(mode_txt), "ФОКУС");
    }
  } else if (_timer_mode == 1) {
    if (_timer_pomo_count > 0) {
      snprintf(mode_txt, sizeof(mode_txt), "ОТДЫХ #%u", (unsigned)_timer_pomo_count);
    } else {
      snprintf(mode_txt, sizeof(mode_txt), "ОТДЫХ");
    }
  } else {
    snprintf(mode_txt, sizeof(mode_txt), "СЕКУНДОМЕР");
  }
  canvas.drawTextCentered(233, 104, mode_txt, accent, 2);

  // Main big time readout
  uint16_t time_col = _timer_alarm_active ? accent : rgb565(245, 250, 255);
  if (_timer_mode == 2) {
    uint32_t total_ds = (uint32_t)(_timer_sec * 10.0f);
    uint8_t mm = (uint8_t)(total_ds / 600u);
    uint8_t ss = (uint8_t)((total_ds / 10u) % 60u);
    uint8_t ds = (uint8_t)(total_ds % 10u);
    canvas.drawBigTime(218, 180, mm, ss, time_col, true);
    char dec[6];
    snprintf(dec, sizeof(dec), ".%u", (unsigned)ds);
    canvas.drawText(346, 198, dec, accent, 3);
  } else {
    uint32_t total_s = (uint32_t)(_timer_sec + 0.5f);
    uint8_t mm = (uint8_t)(total_s / 60u);
    uint8_t ss = (uint8_t)(total_s % 60u);
    bool colon = !_timer_running || (((uint32_t)(_timer_sec * 2.0f) % 2) == 0);
    canvas.drawBigTime(233, 180, mm, ss, time_col, colon);
  }

  // Contextual middle area (y = 240..272)
  uint16_t p_bg = rgb565(22, 28, 40);
  uint16_t p_bd = rgb565(66, 82, 106);
  if (_timer_alarm_active) {
    const char *msg = (_timer_mode == 0) ? "ПОРА ОТДОХНУТЬ!" : "ПОРА В ФОКУС!";
    canvas.drawTextCentered(233, 248, msg, rgb565(245, 250, 255), 2);
  } else if (_timer_mode == 2) {
    if (_timer_lap_count == 0) {
      canvas.drawTextCentered(233, 252, "КРУГ - ЗАСЕЧЬ ВРЕМЯ", rgb565(115, 130, 150), 1);
    } else {
      char ltxt[32];
      uint32_t d0 = (uint32_t)(_timer_laps[0] * 10.0f);
      snprintf(ltxt, sizeof(ltxt), "#%u  %02u:%02u.%u",
               (unsigned)_timer_lap_count, (unsigned)(d0 / 600u), (unsigned)((d0 / 10u) % 60u), (unsigned)(d0 % 10u));
      canvas.drawTextCentered(233, 238, ltxt, accent, 2);
      if (_timer_lap_count >= 2) {
        uint32_t d1 = (uint32_t)(_timer_laps[1] * 10.0f);
        snprintf(ltxt, sizeof(ltxt), "#%u  %02u:%02u.%u",
                 (unsigned)(_timer_lap_count - 1), (unsigned)(d1 / 600u), (unsigned)((d1 / 10u) % 60u), (unsigned)(d1 % 10u));
        canvas.drawTextCentered(233, 260, ltxt, rgb565(145, 165, 188), 1);
      }
    }
  } else if (_timer_running) {
    const int16_t rx[2] = { 145, 239 };
    const char *rlbl[2] = { "-1М", "+1М" };
    for (int i = 0; i < 2; ++i) {
      bool fl = (_timer_flash_btn == (uint8_t)(4 + i));
      uint16_t bg = fl ? blend565(p_bg, accent, 140) : p_bg;
      uint16_t bd = fl ? accent : p_bd;
      canvas.fillRoundRect(rx[i], 240, 82, 32, 12, bg);
      canvas.drawRoundRect(rx[i], 240, 82, 32, 12, bd);
      canvas.drawTextCentered(rx[i] + 41, 249, rlbl[i], rgb565(225, 236, 248), 2);
    }
  } else {
    const int16_t px[4] = { 81, 159, 237, 315 };
    const char *lbl_f[4] = { "-1М", "+1М", "10М", "25М" };
    const char *lbl_b[4] = { "-30С", "+30С", "3М", "5М" };
    const float match_s[4] = { -1.0f, -1.0f, (_timer_mode == 0) ? 600.0f : 180.0f, (_timer_mode == 0) ? 1500.0f : 300.0f };
    for (int i = 0; i < 4; ++i) {
      bool fl = (_timer_flash_btn == (uint8_t)(4 + i));
      bool active_preset = (match_s[i] > 0.0f && fabsf(_timer_custom_sec[_timer_mode] - match_s[i]) < 1.0f);
      uint16_t bg = fl ? blend565(p_bg, accent, 140) : active_preset ? blend565(p_bg, accent, 45) : p_bg;
      uint16_t bd = (fl || active_preset) ? accent : p_bd;
      const char *lbl = (_timer_mode == 0) ? lbl_f[i] : lbl_b[i];
      uint8_t sc = (strlen(lbl) <= 3) ? 2 : 1;
      int16_t ty = (sc == 2) ? 249 : 252;
      canvas.fillRoundRect(px[i], 240, 70, 32, 12, bg);
      canvas.drawRoundRect(px[i], 240, 70, 32, 12, bd);
      canvas.drawTextCentered(px[i] + 35, ty, lbl, active_preset ? accent : rgb565(225, 236, 248), sc);
    }
  }

  // Transport row (cy = 319, strictly inside r < 170)
  uint16_t l_bg = (_timer_flash_btn == 1) ? blend565(p_bg, accent, 140) : p_bg;
  uint16_t l_bd = (_timer_flash_btn == 1) ? accent : rgb565(76, 92, 118);
  const char *l_txt = _timer_alarm_active                   ? "СТОП"
                    : (_timer_mode == 2 && _timer_running)  ? "КРУГ"
                                                            : "СБРОС";
  canvas.fillRoundRect(104, 296, 86, 46, 22, l_bg);
  canvas.drawRoundRect(104, 296, 86, 46, 22, l_bd);
  canvas.drawTextCentered(147, 312, l_txt, rgb565(230, 240, 250), 2);

  // Center circular Play / Pause / Stop button (cx = 233, cy = 319, r = 32)
  uint16_t c_bg = (_timer_flash_btn == 2) ? rgb565(255, 255, 255)
                : _timer_running          ? rgb565(215, 70, 82)
                                          : accent;
  uint16_t c_fg = rgb565(10, 14, 20);
  canvas.fillCircle(233, 319, 32, c_bg);
  if (_timer_alarm_active) {
    canvas.fillRoundRect(221, 307, 24, 24, 4, c_fg);
  } else if (_timer_running) {
    canvas.fillRoundRect(222, 307, 7, 24, 2, c_fg);
    canvas.fillRoundRect(237, 307, 7, 24, 2, c_fg);
  } else {
    canvas.fillTriangle(224, 306, 224, 332, 248, 319, c_fg);
  }

  uint16_t r_bg = (_timer_flash_btn == 3) ? blend565(p_bg, accent, 140) : p_bg;
  uint16_t r_bd = (_timer_flash_btn == 3) ? accent : rgb565(76, 92, 118);
  const char *r_txt = (_timer_alarm_active && _timer_mode < 2) ? "ДАЛЕЕ" : "РЕЖИМ";
  canvas.fillRoundRect(276, 296, 86, 46, 22, r_bg);
  canvas.drawRoundRect(276, 296, 86, 46, 22, r_bd);
  canvas.drawTextCentered(319, 312, r_txt, rgb565(230, 240, 250), 2);

  if (!_timer_running && !_timer_alarm_active && _timer_mode < 2) {
    canvas.drawTextCentered(233, 366, "КОЛЬЦО: 1-60 МИН", rgb565(105, 120, 140), 1);
  }
}

void AppUI::renderMediaCard(GfxCanvas &canvas, uint32_t now_ms) {
  BleMusic m = {};
  bool has_m = ble_get_music(m);
  uint16_t accent = musicAccentColor(m);

  canvas.fillRect(68, 118, 330, 120, 0);
  uint16_t card_bg = has_m ? blend565(0, accent, 18) : rgb565(8, 12, 18);
  uint16_t card_bd = has_m ? blend565(rgb565(40, 50, 66), accent, m.playing ? 210 : 120) : rgb565(55, 68, 88);
  canvas.fillRoundRect(68, 118, 330, 120, 20, card_bg);
  canvas.drawRoundRect(68, 118, 330, 120, 20, card_bd);

  // Stylized spinning vinyl disc on the left
  constexpr int16_t VX = 108;
  constexpr int16_t VY = 178;
  canvas.fillCircle(VX, VY, 26, rgb565(18, 22, 30));
  canvas.drawRing(VX, VY, 26, 21, has_m ? accent : rgb565(56, 68, 86));
  canvas.drawRing(VX, VY, 17, 15, rgb565(42, 50, 64));
  canvas.fillCircle(VX, VY, 8, has_m ? accent : rgb565(70, 82, 100));
  canvas.fillCircle(VX, VY, 3, 0);
  if (has_m) {
    float ang = m.playing ? ((float)now_ms * 0.004f) : 0.6f;
    canvas.fillCircle(VX + (int16_t)roundf(cosf(ang) * 19.0f),
                      VY + (int16_t)roundf(sinf(ang) * 19.0f), 2, rgb565(255, 255, 255));
  }

  if (has_m) {
    if (m.app[0]) {
      canvas.drawTextClipped(146, 130, 146, 316, m.app, accent, 1);
    } else {
      canvas.drawText(146, 130, m.playing ? "ИГРАЕТ" : "ПАУЗА", accent, 1);
    }

    // 9-bar live equalizer top-right
    for (int i = 0; i < 9; ++i) {
      int16_t bx = 326 + i * 6;
      int16_t bh = m.playing
                 ? (int16_t)(3 + (int)((sinf((float)now_ms * 0.011f + (float)i * 0.95f) + 1.0f) * 6.5f))
                 : 3;
      canvas.fillRoundRect(bx, 146 - bh, 4, bh, 1, accent);
    }

    const char *title = m.title[0] ? m.title : "МУЗЫКА";
    drawMarqueeText(canvas, 146, 154, 238, title, rgb565(245, 250, 255), 2, _media_anim_t);

    if (m.artist[0]) {
      drawMarqueeText(canvas, 146, 190, 238, m.artist, rgb565(188, 206, 228), 2, _media_anim_t);
    }
  } else {
    canvas.drawText(148, 158, "НЕТ ТРЕКА", rgb565(190, 205, 225), 2);
    canvas.drawText(148, 192, "ВКЛЮЧИ МУЗЫКУ", rgb565(115, 130, 150), 1);
  }
}

void AppUI::renderMedia(GfxCanvas &canvas, uint32_t now_ms) {
  canvas.clear(0);

  BleMusic m = {};
  bool has_m = ble_get_music(m);
  uint16_t accent = musicAccentColor(m);

  // Outer 300-deg phone volume ring (r = 215..227, safely outside top status pill <= 210.5)
  uint16_t track_col = rgb565(24, 30, 42);
  canvas.drawArc(233, 233, 227, 215, 210.0f, 360.0f, track_col);
  canvas.drawArc(233, 233, 227, 215, 0.0f, 150.0f, track_col);

  float sweep = ((float)_media_vol_pct / 100.0f) * 300.0f;
  if (sweep <= 150.0f) {
    if (sweep > 1.0f) {
      canvas.drawArc(233, 233, 227, 215, 210.0f, 210.0f + sweep, accent);
    }
  } else {
    canvas.drawArc(233, 233, 227, 215, 210.0f, 360.0f, accent);
    canvas.drawArc(233, 233, 227, 215, 0.0f, sweep - 150.0f, accent);
  }

  float knob_rad = fmodf(210.0f + sweep, 360.0f) * 0.0174532925f;
  int16_t kx = 233 + (int16_t)roundf(sinf(knob_rad) * 221.0f);
  int16_t ky = 233 - (int16_t)roundf(cosf(knob_rad) * 221.0f);
  canvas.fillCircle(kx, ky, _media_vol_dragging ? 10 : 8, rgb565(255, 255, 255));
  canvas.fillCircle(kx, ky, _media_vol_dragging ? 7 : 5, accent);

  if (_media_vol_dragging) {
    char vline[24];
    snprintf(vline, sizeof(vline), "ГРОМКОСТЬ %u%%", (unsigned)_media_vol_pct);
    canvas.drawTextCentered(233, 90, vline, accent, 2);
  } else {
    BleWeather w = {};
    if (ble_get_weather(w)) {
      char wline[64];
      const char *cond = weatherCondLabel(w.icon);
      if (w.city[0] && cond[0]) {
        snprintf(wline, sizeof(wline), "%s %+d°C %s", w.city, (int)w.temp_c, cond);
      } else {
        snprintf(wline, sizeof(wline), "%+d°C %s", (int)w.temp_c, cond);
      }
      canvas.drawTextCentered(233, 90, wline, rgb565(120, 225, 255), 2);
    } else {
      canvas.drawTextCentered(233, 90,
                              ble_is_chronos_ready() ? "ПОГОДА: ОЖИДАНИЕ" : "ПОДКЛЮЧИ CHRONOS",
                              rgb565(135, 150, 170), 2);
    }
  }

  renderMediaCard(canvas, now_ms);

  // Larger circular transport buttons with vector icons
  constexpr int16_t CY = 294;
  uint16_t icon_col = rgb565(235, 244, 255);
  uint16_t c_bg = rgb565(22, 28, 40);
  uint16_t c_bd = rgb565(72, 88, 114);

  // Prev button (cx = 118, r = 32)
  uint16_t prev_bg = (_media_flash_btn == 1) ? blend565(c_bg, accent, 140) : c_bg;
  uint16_t prev_bd = (_media_flash_btn == 1) ? accent : c_bd;
  canvas.fillCircle(118, CY, 32, prev_bg);
  canvas.drawCircle(118, CY, 32, prev_bd);
  canvas.fillRect(105, CY - 10, 4, 20, icon_col);
  canvas.fillTriangle(110, CY, 129, CY - 10, 129, CY + 10, icon_col);

  // Center Play/Pause button (cx = 233, r = 42)
  uint16_t play_bg = (_media_flash_btn == 2) ? rgb565(255, 255, 255) : accent;
  uint16_t play_fg = rgb565(10, 14, 20);
  canvas.fillCircle(233, CY, 42, play_bg);
  if (has_m && m.playing) {
    canvas.fillRoundRect(219, CY - 15, 9, 30, 2, play_fg);
    canvas.fillRoundRect(238, CY - 15, 9, 30, 2, play_fg);
  } else {
    canvas.fillTriangle(221, CY - 16, 221, CY + 16, 252, CY, play_fg);
  }

  // Next button (cx = 348, r = 32)
  uint16_t next_bg = (_media_flash_btn == 3) ? blend565(c_bg, accent, 140) : c_bg;
  uint16_t next_bd = (_media_flash_btn == 3) ? accent : c_bd;
  canvas.fillCircle(348, CY, 32, next_bg);
  canvas.drawCircle(348, CY, 32, next_bd);
  canvas.fillTriangle(356, CY, 337, CY - 10, 337, CY + 10, icon_col);
  canvas.fillRect(357, CY - 10, 4, 20, icon_col);

  // Bottom Volume + Mute pill (118, 354, 230, 48, r=24)
  uint16_t m_bg = (_media_flash_btn == 4) ? rgb565(90, 36, 46) : rgb565(16, 22, 32);
  uint16_t m_bd = (_media_flash_btn == 4) ? rgb565(255, 110, 130) : rgb565(64, 78, 102);
  canvas.fillRoundRect(118, 354, 230, 48, 24, m_bg);
  canvas.drawRoundRect(118, 354, 230, 48, 24, m_bd);
  uint8_t lvl = (_media_vol_pct == 0) ? 0 : (_media_vol_pct < 35 ? 1 : (_media_vol_pct < 70 ? 2 : 3));
  canvas.drawSpeakerIcon(146, 378, lvl, (_media_vol_pct == 0) ? rgb565(255, 105, 120) : icon_col);
  canvas.fillRoundRect(170, 373, 110, 10, 5, rgb565(34, 44, 60));
  int16_t fill_w = (int16_t)((int32_t)110 * _media_vol_pct / 100);
  if (fill_w > 0) {
    canvas.fillRoundRect(170, 373, fill_w, 10, 5, accent);
  }
  char vpct[8];
  snprintf(vpct, sizeof(vpct), "%u%%", (unsigned)_media_vol_pct);
  canvas.drawText(290, 371, vpct, rgb565(225, 236, 248), 2);
}

void AppUI::renderSettings(GfxCanvas &canvas) {
  canvas.clear(0);

  uint8_t br = bsp_get_brightness();
  uint16_t track_col = rgb565(26, 30, 40);
  uint16_t dial_col = rgb565(255, 185, 40);

  canvas.drawArc(233, 233, 224, 204, 210.0f, 360.0f, track_col);
  canvas.drawArc(233, 233, 224, 204, 0.0f, 150.0f, track_col);

  float norm = (float)(br - 10) / 90.0f;
  if (norm < 0.0f) norm = 0.0f;
  if (norm > 1.0f) norm = 1.0f;
  float sweep = norm * 300.0f;
  if (sweep <= 150.0f) {
    if (sweep > 1.0f) {
      canvas.drawArc(233, 233, 224, 204, 210.0f, 210.0f + sweep, dial_col);
    }
  } else {
    canvas.drawArc(233, 233, 224, 204, 210.0f, 360.0f, dial_col);
    canvas.drawArc(233, 233, 224, 204, 0.0f, sweep - 150.0f, dial_col);
  }

  float knob_deg = fmodf(210.0f + sweep, 360.0f);
  float knob_rad = knob_deg * 0.0174532925f;
  int16_t kx = 233 + (int16_t)roundf(sinf(knob_rad) * 214.0f);
  int16_t ky = 233 - (int16_t)roundf(cosf(knob_rad) * 214.0f);
  canvas.fillCircle(kx, ky, 13, rgb565(255, 255, 255));
  canvas.fillCircle(kx, ky, 9, dial_col);

  renderTopClock(canvas, 40);
  canvas.drawTextCentered(233, 62, "НАСТРОЙКИ", rgb565(135, 155, 180), 2);
  canvas.drawTextCentered(233, 82, "ЯРКОСТЬ", rgb565(145, 158, 175), 1);

  char br_str[16];
  snprintf(br_str, sizeof(br_str), "%u%%", br);
  canvas.drawTextCentered(233, 96, br_str, dial_col, 4);

  // Row 1: ЗВУК (82, 158, 146, 72) & СОН (238, 158, 146, 72)
  uint8_t vol = audio_get_volume_level();
  uint16_t vol_bg = (vol > 0) ? rgb565(18, 46, 38) : rgb565(42, 22, 28);
  uint16_t vol_bd = (vol > 0) ? rgb565(70, 235, 145) : rgb565(185, 75, 90);
  uint16_t vol_fg = (vol > 0) ? rgb565(120, 255, 175) : rgb565(255, 125, 140);
  canvas.fillRoundRect(82, 158, 146, 72, 18, vol_bg);
  canvas.drawRoundRect(82, 158, 146, 72, 18, vol_bd);
  canvas.drawSpeakerIcon(110, 194, vol, vol_fg);
  canvas.drawTextCentered(176, 176, "ЗВУК", rgb565(150, 185, 170), 1);
  canvas.drawTextCentered(176, 196, volumeLabel(vol), vol_fg, 2);

  bool slp_on = (_sleep_idx > 0);
  uint16_t slp_bg = slp_on ? rgb565(22, 36, 56) : rgb565(28, 30, 38);
  uint16_t slp_bd = slp_on ? rgb565(90, 170, 255) : rgb565(70, 80, 96);
  uint16_t slp_fg = slp_on ? rgb565(160, 215, 255) : rgb565(165, 175, 190);
  canvas.fillRoundRect(238, 158, 146, 72, 18, slp_bg);
  canvas.drawRoundRect(238, 158, 146, 72, 18, slp_bd);
  canvas.drawMoonIcon(266, 194, slp_fg, slp_bg);
  canvas.drawTextCentered(332, 176, "СОН", rgb565(145, 170, 200), 1);
  canvas.drawTextCentered(332, 196, sleepLabel(_sleep_idx), slp_fg, 2);

  // Row 2: BT / УВЕД (82, 240, 146, 72) & ТЕЛ (238, 240, 146, 72)
  bool bt_conn = ble_is_connected();
  bool bt_ready = ble_is_chronos_ready();
  uint8_t hcnt = ble_get_history_count();
  uint16_t bt_bg = (hcnt > 0) ? rgb565(46, 36, 16) : bt_ready ? rgb565(18, 44, 62) : (bt_conn ? rgb565(48, 34, 14) : rgb565(24, 28, 38));
  uint16_t bt_bd = (hcnt > 0) ? rgb565(255, 185, 55) : bt_ready ? rgb565(60, 185, 255) : (bt_conn ? rgb565(255, 185, 40) : rgb565(65, 78, 95));
  uint16_t bt_fg = (hcnt > 0) ? rgb565(255, 215, 110) : bt_ready ? rgb565(100, 225, 255) : (bt_conn ? rgb565(255, 205, 80) : rgb565(175, 190, 210));
  canvas.fillRoundRect(82, 240, 146, 72, 18, bt_bg);
  canvas.drawRoundRect(82, 240, 146, 72, 18, bt_bd);
  if (hcnt > 0) {
    canvas.drawBellIcon(110, 276, bt_fg);
  } else {
    canvas.drawBluetoothIcon(110, 276, bt_fg);
  }
  canvas.drawTextCentered(176, 258, (hcnt > 0) ? "УВЕД." : "BT", rgb565(145, 175, 205), 1);

  char line[24];
  if (hcnt > 0) {
    snprintf(line, sizeof(line), "%u ШТ", (unsigned)hcnt);
  } else if (bt_ready) {
    snprintf(line, sizeof(line), "OK");
  } else if (bt_conn) {
    snprintf(line, sizeof(line), "СВЯЗЬ");
  } else {
    snprintf(line, sizeof(line), "ЖДЕТ");
  }
  canvas.drawTextCentered(176, 278, line, bt_fg, 2);

  bool fp = ble_is_find_phone_active();
  uint16_t fp_bg = fp ? rgb565(75, 36, 16) : rgb565(24, 28, 40);
  uint16_t fp_bd = fp ? rgb565(255, 160, 50) : (bt_ready ? rgb565(75, 95, 125) : rgb565(50, 58, 72));
  uint16_t fp_fg = fp ? rgb565(255, 205, 95) : (bt_ready ? rgb565(215, 230, 245) : rgb565(115, 128, 145));
  canvas.fillRoundRect(238, 240, 146, 72, 18, fp_bg);
  canvas.drawRoundRect(238, 240, 146, 72, 18, fp_bd);
  canvas.drawPhoneIcon(266, 276, fp_fg, fp);
  canvas.drawTextCentered(332, 258, "ТЕЛ.", rgb565(150, 168, 190), 1);
  canvas.drawTextCentered(332, 278, fp ? "ЗВОНИТ!" : "НАЙТИ", fp_fg, 2);

  // Row 3: Quick Screen-Off pill (128, 324, 210, 50, r=24)
  uint16_t off_bg = rgb565(18, 24, 38);
  uint16_t off_bd = rgb565(82, 118, 168);
  uint16_t off_fg = rgb565(185, 212, 245);
  canvas.fillRoundRect(128, 324, 210, 50, 24, off_bg);
  canvas.drawRoundRect(128, 324, 210, 50, 24, off_bd);
  canvas.drawMoonIcon(158, 349, off_fg, off_bg);
  canvas.drawTextCentered(244, 342, "ПОГАСИТЬ", off_fg, 2);
}

void AppUI::renderBottomNav(GfxCanvas &canvas) {
  for (int i = 0; i < (int)ScreenId::COUNT; ++i) {
    int16_t cx = 193 + i * 20;
    bool active = (i == (int)_screen);
    if (active) {
      canvas.fillRoundRect(cx - 9, 443, 18, 6, 3, rgb565(0, 230, 255));
    } else {
      canvas.fillCircle(cx, 446, 3, rgb565(65, 78, 96));
    }
  }
}
