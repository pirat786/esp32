#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "bsp_hw.h"
#include "gfx_canvas.h"

enum class ScreenId : uint8_t {
  EYES = 0,
  TIMER = 1,
  MEDIA = 2,
  CLOCK = 3,
  SETTINGS = 4,
  COUNT = 5
};

struct DirtyRect {
  int16_t x0;
  int16_t y0;
  int16_t x1;
  int16_t y1;
  bool empty() const { return x1 <= x0 || y1 <= y0; }
};

enum class RenderPass : uint8_t {
  NONE = 0,
  AOD,
  INCOMING_CALL,
  LOCK_FULL,
  LOCK_SLIDER,
  WEATHER_POPUP,
  NAV_OVERLAY,
  NOTIF_POPUP,
  EYES_FULL,
  EYES_ANIM,
  TIMER_FULL,
  MEDIA_FULL,
  MEDIA_CARD,
  CLOCK_FULL,
  CLOCK_TIME_ONLY,
  SETTINGS_FULL,
  FALLBACK_EMPTY
};

struct RenderPlan {
  RenderPass pass;
  DirtyRect rect;
};

class AppUI {
public:
  bool init();
  void update(float dt_sec, uint32_t now_ms, const TouchState &touch, bool boot_pressed);
  RenderPlan planRender(const GfxCanvas &canvas, uint32_t now_ms);
  void drawPlan(GfxCanvas &canvas, const RenderPlan &plan, uint32_t now_ms);

  ScreenId currentScreen() const { return _screen; }
  const char *currentScreenName() const;
  bool isSleeping() const { return _power_mode != DisplayPowerMode::ON; }
  uint8_t powerModeCode() const { return (uint8_t)_power_mode; }
  const char *lastWakeReason() const { return _last_wake_reason; }
  uint8_t sleepIdx() const { return _sleep_idx; }
  bool isLocked() const { return _locked; }
  uint16_t recommendedFrameDelayMs(uint32_t now_ms) const;

private:
  ScreenId _screen = ScreenId::EYES;
  TouchState _last_touch = {};
  bool _prev_touch = false;
  bool _swipe_consumed = false;
  bool _tap_handled_on_press = false;
  bool _wake_swallow_touch = false;
  bool _prev_boot = false;
  uint32_t _boot_press_ms = 0;
  bool _boot_long_handled = false;
  bool _last_charging = false;
  const char *_last_wake_reason = "BOOT";

  // Auto-dim / 2-stage AOD -> PanelOff sleep state
  uint8_t _sleep_idx = 2; // 0=OFF, 1=15s, 2=30s, 3=60s, 4=ECO(deep sleep)
  DisplayPowerMode _power_mode = DisplayPowerMode::ON;
  uint32_t _aod_enter_ms = 0;
  uint32_t _panel_off_ms = 0;
  uint32_t _last_activity_ms = 0;

  // Pocket-proof slide-to-unlock lock screen state
  bool _locked = false;
  bool _lock_drag = false;
  float _lock_progress = 0.0f;
  int16_t _lock_last_knob_x = -1;
  uint8_t _lock_last_unread = 255;
  int _lock_last_min = -1;

  // Screen 0: Companion Eyes
  uint8_t _mood = 0;
  float _gaze_x = 0.0f;
  float _gaze_y = 0.0f;
  float _target_gaze_x = 0.0f;
  float _target_gaze_y = 0.0f;
  float _blink_timer = 2.8f;
  float _blink_amt = 0.0f;
  float _bounce_amt = 0.0f;
  float _saccade_timer = 1.6f;
  uint8_t _saccade_step = 0;
  uint8_t _eyes_settle_frames = 0;

  // Screen 1: Timer / Pomodoro / Stopwatch
  uint8_t _timer_mode = 0; // 0 = FOCUS, 1 = BREAK, 2 = STOPWATCH
  bool _timer_running = false;
  bool _timer_ring_dragging = false;
  float _timer_custom_sec[2] = { 25.0f * 60.0f, 5.0f * 60.0f };
  float _timer_sec = 25.0f * 60.0f;
  uint8_t _timer_pomo_count = 0;
  bool _timer_alarm_active = false;
  uint32_t _timer_alarm_start_ms = 0;
  uint32_t _timer_last_beep_ms = 0;
  uint8_t _timer_flash_btn = 0; // 1=left, 2=center, 3=right, 4..7=presets
  uint32_t _timer_flash_until_ms = 0;
  float _timer_laps[3] = { 0.0f, 0.0f, 0.0f };
  uint8_t _timer_lap_count = 0;

  // Screen 2: Media Player & Phone Volume Ring
  bool _media_vol_dragging = false;
  uint8_t _media_vol_pct = 50;
  uint8_t _media_flash_btn = 0; // 1=prev, 2=play, 3=next, 4=mute
  uint32_t _media_flash_until_ms = 0;
  float _media_anim_t = 0.0f;

  // Overlays
  bool _weather_popup = false;
  bool _nav_dismissed = false;
  uint32_t _last_nav_ver = 0;

  // Screen 4: Brightness Dial & Settings
  bool _dial_dragging = false;
  uint8_t _clock_style = 0;       // 0 = Dashboard, 1 = Analog, 2 = Giant stacked
  uint8_t _clock_metric_page = 0; // 0 = Battery & runtime, 1 = System metrics

  // Single-buffer sync & dirty-region tracking
  int _full_redraw_frames = 1;
  int _last_status_min = -1;
  uint8_t _last_status_pct = 255;
  PowerState _last_status_pstate = PowerState::USB_ONLY;
  uint32_t _last_eyes_weather_ver = 0;
  uint32_t _last_eyes_music_ver = 0xFFFFFFFFu;
  uint8_t _last_eyes_hcnt = 255;

  uint32_t _last_timer_sec_i = 0xFFFFFFFFu;
  bool _last_timer_colon = false;
  uint8_t _last_timer_mode = 255;
  bool _last_timer_running = false;
  int _last_timer_alarm = -1;
  uint8_t _last_timer_flash = 0;
  uint8_t _last_timer_lap_cnt = 0;
  uint8_t _last_timer_pomo = 0;
  bool _last_timer_dragging = false;
  bool _last_timer_pressed = false;
  int16_t _last_timer_tx = -1;
  int16_t _last_timer_ty = -1;
  uint32_t _last_bg_timer_s = 0xFFFFFFFFu;

  uint32_t _last_media_music_ver = 0xFFFFFFFFu;
  uint32_t _last_media_weather_ver = 0xFFFFFFFFu;
  uint8_t _last_media_vol = 255;
  uint8_t _last_media_flash = 0;
  bool _last_media_pressed = false;
  int16_t _last_media_tx = -1;
  int16_t _last_media_ty = -1;

  uint8_t _last_sys_br = 255;
  uint8_t _last_sys_vol = 255;
  uint8_t _last_sys_sleep_idx = 255;
  bool _last_sys_find_phone = false;
  uint8_t _last_sys_hcnt = 255;
  bool _last_sys_pressed = false;
  int16_t _last_sys_tx = -1;
  int16_t _last_sys_ty = -1;

  int _last_clock_sec = -1;
  uint32_t _last_clock_weather_ver = 0xFFFFFFFFu;
  uint32_t _last_clock_music_ver = 0xFFFFFFFFu;
  uint8_t _last_clock_pct = 255;
  uint16_t _last_clock_mv = 0xFFFFu;
  PowerState _last_clock_pstate = PowerState::USB_ONLY;
  uint8_t _last_clock_metric_page = 255;
  uint8_t _last_clock_style = 255;
  uint8_t _last_clock_hcnt = 255;
  uint8_t _last_phone_bat_pct = 255;
  bool _last_phone_bat_chg = false;
  bool _last_clock_pressed = false;
  int16_t _last_clock_tx = -1;
  int16_t _last_clock_ty = -1;

  bool _last_ble_connected = false;
  bool _last_ble_subscribed = false;
  bool _last_popup_active = false;
  uint8_t _last_popup_idx = 255;
  bool _last_call_active = false;
  bool _last_weather_popup = false;
  bool _last_nav_overlay = false;
  uint32_t _last_notif_count = 0;

  void requestFullRedraw() { _full_redraw_frames = 1; }
  void requestSingleRedraw() { if (_full_redraw_frames < 1) _full_redraw_frames = 1; }
  bool eyesAnimating() const;
  void switchScreen(int delta);
  void setScreen(ScreenId s);
  bool handleBottomNavTap(int16_t x, int16_t y);
  bool handleTopStatusTap(int16_t x, int16_t y, uint32_t now_ms);

  void updateEyes(float dt_sec, uint32_t now_ms, const TouchState &touch, bool tap_event, int16_t tap_x, int16_t tap_y);
  void updateTimer(float dt_sec, uint32_t now_ms, const TouchState &touch, bool just_released, bool tap_event, int16_t tx, int16_t ty);
  void updateMedia(float dt_sec, uint32_t now_ms, const TouchState &touch, bool just_released, bool tap_event, int16_t tx, int16_t ty);
  void updateClock(uint32_t now_ms, bool tap_event, int16_t tap_x, int16_t tap_y);
  void updateSettings(uint32_t now_ms, const TouchState &touch, bool just_released, bool tap_event, int16_t tap_x, int16_t tap_y);

  void renderEyes(GfxCanvas &canvas, bool full_frame, uint32_t now_ms);
  void renderTimer(GfxCanvas &canvas, uint32_t now_ms);
  void renderMedia(GfxCanvas &canvas, uint32_t now_ms);
  void renderMediaCard(GfxCanvas &canvas, uint32_t now_ms);
  void renderClock(GfxCanvas &canvas, bool full_frame);
  void renderSettings(GfxCanvas &canvas);
  void renderAod(GfxCanvas &canvas);
  void renderLockScreen(GfxCanvas &canvas, uint32_t now_ms);
  void renderLockSlider(GfxCanvas &canvas);
  void renderIncomingCall(GfxCanvas &canvas, uint32_t now_ms);
  void renderWeatherPopup(GfxCanvas &canvas);
  void renderNavOverlay(GfxCanvas &canvas);
  void renderNotificationPopup(GfxCanvas &canvas);
  void renderTopClock(GfxCanvas &canvas, int16_t y);
  void renderTopStatus(GfxCanvas &canvas);
  void renderBottomNav(GfxCanvas &canvas);
  void renderTouchCursor(GfxCanvas &canvas);
};
