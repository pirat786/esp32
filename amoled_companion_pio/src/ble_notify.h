#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

static constexpr uint8_t BLE_NOTIF_HISTORY_MAX = 5;
static constexpr uint8_t BLE_WEATHER_DAYS_MAX = 5;

struct BleNotification {
  char app[32];
  char title[48];
  char message[160];
  char time_str[12];
  uint32_t received_ms;
  bool valid;
};

struct BleWeatherDay {
  int16_t temp_c;
  int16_t high_c;
  int16_t low_c;
  uint8_t icon;
  uint8_t dow;
};

struct BleWeather {
  char city[32];
  int16_t temp_c;
  int16_t high_c;
  int16_t low_c;
  uint8_t icon;
  uint8_t day_count;
  BleWeatherDay days[BLE_WEATHER_DAYS_MAX];
  uint16_t pressure;
  uint8_t humidity;
  uint16_t wind_kmh;
  bool valid;
};

struct BleNav {
  char title[48];
  char directions[96];
  char eta[32];
  char distance[24];
  bool active;
};

struct BleMusic {
  char app[24];
  char title[64];
  char artist[48];
  uint32_t bg_rgb;
  uint32_t fg_rgb;
  bool playing;
  bool valid;
};

enum class BleMusicCmd : uint8_t {
  NONE = 0,
  TOGGLE,
  PLAY,
  PAUSE,
  PREV,
  NEXT,
  VOL_UP,
  VOL_DOWN,
  VOL_MUTE
};

/** Initialize ChronosESP32 BLE GATT server for Android notifications, time sync, weather, and media. */
void ble_init(void);

/** Run BLE loop, apply pending phone time/weather/music updates, and send queued phone commands. */
void ble_loop(uint32_t now_ms, uint8_t batt_pct, bool charging);

/** Return true if BLE has queued callbacks, events, or staged notifications awaiting processing. */
bool ble_has_pending_work(void);

/** Return true if a BLE client is currently connected. */
bool ble_is_connected(void);

/** Return true if Chronos app has subscribed to TX notifications. */
bool ble_is_chronos_ready(void);

/** Return true if an incoming or browsed notification popup is currently active. */
bool ble_has_active_popup(uint32_t now_ms);

/** Dismiss the active notification popup. */
void ble_dismiss_popup(void);

/** Open the notification popup for the given history age index (0 = newest). */
void ble_show_notification_popup(uint32_t now_ms, uint8_t age_idx = 0);

/** Step backward (+1 = older) or forward (-1 = newer) through stored notifications. */
void ble_step_popup(int8_t delta, uint32_t now_ms);

/** Return the currently displayed notification age index (0 = newest). */
uint8_t ble_get_popup_index(void);

/** Return number of stored notifications in history (0..BLE_NOTIF_HISTORY_MAX). */
uint8_t ble_get_history_count(void);

/** Return number of unread notifications (cleared when dismissed/marked read). */
uint8_t ble_get_unread_count(void);

/** Mark all stored notifications as read (clears unread badge without wiping history). */
void ble_mark_all_read(void);

/** Clear notification history, unread count, and dismiss active popup. */
void ble_clear_notifications(void);

/** Copy stored notification at age_idx (0 = newest) into out; returns true if valid. */
bool ble_get_notification(uint8_t age_idx, BleNotification &out);

/** Return total notifications received since boot. */
uint32_t ble_get_notif_count(void);

/** Copy latest weather snapshot into out; returns true if valid. */
bool ble_get_weather(BleWeather &out);

/** Return monotonically incremented version counter for weather updates. */
uint32_t ble_get_weather_version(void);

/** Copy latest music metadata into out; returns true if valid. */
bool ble_get_music(BleMusic &out);

/** Return monotonically incremented version counter for music metadata updates. */
uint32_t ble_get_music_version(void);

/** Queue a remote music/volume command to be sent to the phone via Chronos. */
void ble_send_music_cmd(BleMusicCmd cmd);

/** Queue setting absolute phone media volume percentage (0..100) via Chronos (throttled). */
void ble_set_phone_volume(uint8_t pct);

/** Queue toggling the Find Phone ringer on/off. */
void ble_toggle_find_phone(void);

/** Return true while Find Phone ring request is active. */
bool ble_is_find_phone_active(void);

/** Restart fast BLE advertising if currently disconnected. */
void ble_restart_advertising(void);

/** Stop NimBLE stack cleanly before Deep Sleep. */
void ble_stop(void);

/** Consume any pending BLE-triggered display wake event (notification, find-watch, call, nav). */
bool ble_consume_wake_event(void);

/** Return true while an incoming phone call alert is active. */
bool ble_is_call_active(void);

/** Copy caller name into out; returns true if call active. */
bool ble_get_caller(char *out, size_t out_sz);

/** Dismiss the active incoming call overlay and stop ringing. */
void ble_dismiss_call(void);

/** Read last reported phone battery level and charging flag; returns false until received. */
bool ble_get_phone_battery(uint8_t &pct, bool &charging);

/** Copy current Google Maps navigation card data; returns true if active. */
bool ble_get_nav(BleNav &out);

/** Return monotonically incremented version counter for navigation updates. */
uint32_t ble_get_nav_version(void);
