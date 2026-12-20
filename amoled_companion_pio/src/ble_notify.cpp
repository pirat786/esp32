#include "ble_notify.h"
#include "bsp_hw.h"
#include "bsp_audio.h"
#include "pwr_log.h"

#include <Arduino.h>
#include <ChronosESP32.h>
#include <freertos/FreeRTOS.h>
#include <string.h>
#include <strings.h>

static ChronosESP32 s_watch;
static portMUX_TYPE s_ble_mux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool s_connected = false;
static volatile bool s_conn_changed = false;
static volatile bool s_time_sync_pending = false;
static volatile bool s_weather_dirty = false;
static volatile bool s_music_dirty = false;
static volatile bool s_music_complete = false;
static volatile uint32_t s_music_dirty_ms = 0;
static volatile bool s_find_watch_pending = false;
static volatile bool s_wake_event = false;

struct PendingNotif {
  BleNotification notif;
  uint32_t commit_at_ms;
  bool used;
};

static BleNotification s_notif_hist[BLE_NOTIF_HISTORY_MAX] = {};
static uint8_t s_notif_head = 0;   // Next write slot
static uint8_t s_notif_stored = 0; // Count up to BLE_NOTIF_HISTORY_MAX
static uint8_t s_unread_count = 0;
static uint8_t s_popup_age_idx = 0;
static uint32_t s_popup_until_ms = 0;
static uint32_t s_notif_count = 0;
static PendingNotif s_pend[4] = {};
static uint8_t s_pend_next_slot = 0;

static BleWeather s_weather = {};
static uint32_t s_weather_ver = 0;

static BleMusic s_music = {};
static uint32_t s_music_ver = 0;
static char s_prev_music_title[sizeof(s_music.title)] = {};
static char s_prev_music_artist[sizeof(s_music.artist)] = {};
static uint32_t s_last_music_update_ms = 0;
static uint32_t s_last_music_cmd_ms = 0;

static BleNav s_nav = {};
static uint32_t s_nav_ver = 0;
static volatile bool s_nav_dirty = false;

static volatile bool s_call_active = false;
static char s_caller_name[48] = {};
static uint32_t s_call_started_ms = 0;

static volatile bool s_phone_bat_valid = false;
static volatile uint8_t s_phone_bat_pct = 0;
static volatile bool s_phone_bat_chg = false;

static volatile uint8_t s_pending_music_cmd = 0;
static volatile int16_t s_pending_phone_vol = -1;
static volatile bool s_pending_find_toggle = false;
static bool s_find_phone_active = false;
static uint32_t s_find_phone_until_ms = 0;

static void onData(uint8_t *data, int len) {
  if (!data || len < 6) return;
  if (data[0] == 0xEA && (data[4] == 0x7E || data[4] == 0x7F)) {
    s_weather_dirty = true;
    bsp_wake_loop();
  }
}

static void copyStrField(char *dst, size_t dst_sz, const String &src) {
  if (!dst || dst_sz == 0) return;
  strncpy(dst, src.c_str(), dst_sz - 1);
  dst[dst_sz - 1] = '\0';
}

static bool containsCI(const char *haystack, const char *needle) {
  if (!haystack || !needle || needle[0] == '\0') return false;
  size_t nlen = strlen(needle);
  size_t hlen = strlen(haystack);
  if (nlen > hlen) return false;
  for (size_t i = 0; i + nlen <= hlen; ++i) {
    size_t j = 0;
    for (; j < nlen; ++j) {
      unsigned char a = (unsigned char)haystack[i + j];
      unsigned char b = (unsigned char)needle[j];
      if (a < 0x80 && a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
      if (b < 0x80 && b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
      if (a != b) break;
    }
    if (j == nlen) return true;
  }
  return false;
}

static bool isDedicatedMusicApp(const char *app) {
  if (!app || app[0] == '\0') return false;
  if (strcasecmp(app, "Music") == 0) return true;
  static const char *const kMusicApps[] = {
    "Spotify",
    "Yandex Music",
    "Яндекс Музыка",
    "YouTube Music",
    "YT Music",
    "VK Music",
    "VK Музыка",
    "VK X",
    "Apple Music",
    "SoundCloud",
    "Zvuk",
    "Звук",
    "МТС Музыка",
    "AIMP",
    "Poweramp",
    "VLC",
    "Deezer",
    "Tidal",
    "Player",
    "Музыка"
  };
  for (const char *pat : kMusicApps) {
    if (containsCI(app, pat)) return true;
  }
  return false;
}

static bool pairMatchesCI(const char *a, const char *b) {
  if (!a || !b) return false;
  size_t la = strlen(a);
  size_t lb = strlen(b);
  if (la < 2 || lb < 2) return false;
  return containsCI(a, b) || containsCI(b, a);
}

static bool isMusicMetaMatch(const BleNotification &n, const char *title, const char *artist) {
  if (pairMatchesCI(n.title, title) || pairMatchesCI(n.message, title)) return true;
  if (pairMatchesCI(n.title, artist) || pairMatchesCI(n.message, artist)) return true;
  return false;
}

static void onConnection(bool state) {
  s_connected = state;
  s_conn_changed = true;
  bsp_wake_loop();
}

static void onRinger(String caller, bool active) {
  char tmp[48] = {};
  strncpy(tmp, caller.c_str(), sizeof(tmp) - 1);
  tmp[sizeof(tmp) - 1] = '\0';

  portENTER_CRITICAL(&s_ble_mux);
  if (active) {
    strncpy(s_caller_name, tmp, sizeof(s_caller_name) - 1);
    s_caller_name[sizeof(s_caller_name) - 1] = '\0';
    s_call_active = true;
    s_call_started_ms = millis();
    s_wake_event = true;
    portEXIT_CRITICAL(&s_ble_mux);
    bsp_wake_loop();
  } else {
    s_call_active = false;
    portEXIT_CRITICAL(&s_ble_mux);
  }
}

static void onConfiguration(Config config, uint32_t a, uint32_t b) {
  if (config == CF_TIME && a == 1) {
    s_time_sync_pending = true;
  } else if (config == CF_WEATHER) {
    s_weather_dirty = true;
  } else if (config == CF_MUSIC) {
    s_music_dirty = true;
    s_music_dirty_ms = millis();
    if (a == 2) {
      s_music_complete = true;
    }
  } else if (config == CF_FIND) {
    s_find_watch_pending = true;
  } else if (config == CF_PBAT) {
    s_phone_bat_chg = (a == 1);
    s_phone_bat_pct = (uint8_t)b;
    s_phone_bat_valid = true;
  } else if (config == CF_NAV_DATA) {
    s_nav_dirty = true;
    if (a == 1) {
      s_wake_event = true;
    }
  }
  bsp_wake_loop();
}

static void onNotification(Notification n) {
  uint32_t now_ms = millis();
  BleNotification tmp = {};
  copyStrField(tmp.app, sizeof(tmp.app), n.app);
  copyStrField(tmp.title, sizeof(tmp.title), n.title);
  copyStrField(tmp.message, sizeof(tmp.message), n.message);
  copyStrField(tmp.time_str, sizeof(tmp.time_str), n.time);
  tmp.received_ms = now_ms;
  tmp.valid = true;

  portENTER_CRITICAL(&s_ble_mux);
  int slot = -1;
  for (int i = 0; i < 4; ++i) {
    if (!s_pend[i].used) {
      slot = i;
      break;
    }
  }
  if (slot < 0) {
    slot = s_pend_next_slot;
    s_pend_next_slot = (uint8_t)((s_pend_next_slot + 1) % 4);
  }
  s_pend[slot].notif = tmp;
  s_pend[slot].commit_at_ms = now_ms + 450UL;
  s_pend[slot].used = true;
  portEXIT_CRITICAL(&s_ble_mux);
  bsp_wake_loop();
}

static uint32_t s_fast_adv_until_ms = 0;
static uint8_t s_adv_mode = 0; // 0=fast (20-40ms), 1=slow (160-240ms), 2=deep idle (500-800ms)

static void applyAdvParams(uint8_t mode, bool restart_now) {
  NimBLEAdvertising *adv = NimBLEDevice::getAdvertising();
  if (!adv) return;
  if (restart_now) {
    adv->stop();
  }
  if (mode == 0) {
    NimBLEDevice::setPower(6);
    adv->setMinInterval(0x20); // 20 ms
    adv->setMaxInterval(0x40); // 40 ms
  } else if (mode == 1) {
    NimBLEDevice::setPower(3);
    adv->setMinInterval(0x0100); // 160 ms
    adv->setMaxInterval(0x0180); // 240 ms
  } else {
    NimBLEDevice::setPower(3);
    adv->setMinInterval(0x0320); // 500 ms
    adv->setMaxInterval(0x0500); // 800 ms
  }
  s_adv_mode = mode;
  if (restart_now || !adv->isAdvertising()) {
    adv->start();
  }
}

void ble_init(void) {
  s_watch.setName("AMOLED 1.43C");
  s_watch.setScreen(CF_ESP32_466x466);
  s_watch.set24Hour(true);
  s_watch.setConnectionCallback(onConnection);
  s_watch.setConfigurationCallback(onConfiguration);
  s_watch.setNotificationCallback(onNotification);
  s_watch.setRingerCallback(onRinger);
  s_watch.setDataCallback(onData);
  s_watch.begin();
  s_fast_adv_until_ms = millis() + 30000UL;
  applyAdvParams(0, true);
  Serial.println("[BLE] Advertising as AMOLED 1.43C (eco-adaptive)");
}

void ble_restart_advertising(void) {
  if (!s_connected) {
    s_fast_adv_until_ms = millis() + 30000UL;
    applyAdvParams(0, true);
    if (Serial.availableForWrite() >= 48) {
      Serial.println("[BLE] Advertising restarted");
    }
  }
}

void ble_loop(uint32_t now_ms, uint8_t batt_pct, bool charging) {
  static uint32_t last_batt_ms = 0;
  static uint32_t last_adv_check_ms = 0;
  static uint32_t sync_nudge_ms = 0;
  static uint32_t eco_conn_ms = 0;
  static uint32_t panel_off_since_ms = 0;
  static uint32_t last_conn_upd_ms = 0;
  static uint8_t conn_eco_tier = 0; // 0=init, 1=active (40-80ms,lat=1), 2=eco (100-150ms,lat=2)
  static bool last_sub = false;
  static uint8_t last_sent_pct = 255;
  static bool last_sent_chg = false;

  s_watch.loop();

  bool is_panel_off = (bsp_get_display_power() == DisplayPowerMode::PANEL_OFF);
  if (is_panel_off) {
    if (panel_off_since_ms == 0) panel_off_since_ms = now_ms;
  } else {
    panel_off_since_ms = 0;
  }
  bool deep_idle = is_panel_off && ((now_ms - panel_off_since_ms) >= 60000UL);

  if (s_conn_changed) {
    s_conn_changed = false;
    if (!s_connected) {
      pwr_log_on_ble_disconnect();
      last_sub = false;
      sync_nudge_ms = 0;
      eco_conn_ms = 0;
      conn_eco_tier = 0;
      last_conn_upd_ms = 0;
      s_find_phone_active = false;
      s_call_active = false;
      s_fast_adv_until_ms = now_ms + 30000UL;
      applyAdvParams(0, true);
    } else {
      NimBLEDevice::setPower(6);
    }
    if (bsp_usb_connected() && Serial.availableForWrite() >= 48) {
      Serial.printf("[BLE] %s\n", s_connected ? "Connected" : "Disconnected");
    }
  }

  if (!s_connected) {
    if (s_adv_mode == 0 && (int32_t)(now_ms - s_fast_adv_until_ms) >= 0) {
      applyAdvParams(deep_idle ? 2 : 1, true);
    } else if (s_adv_mode == 1 && deep_idle) {
      applyAdvParams(2, true);
    } else if (s_adv_mode == 2 && !is_panel_off) {
      applyAdvParams(1, true);
    } else if (now_ms - last_adv_check_ms >= 5000) {
      last_adv_check_ms = now_ms;
      applyAdvParams(s_adv_mode, false);
    }
  }

  bool sub_ready = ble_is_chronos_ready();
  bool first_sub = (sub_ready && !last_sub);
  if (first_sub) {
    last_sub = true;
    conn_eco_tier = 0;
    last_conn_upd_ms = 0;
    sync_nudge_ms = now_ms + 4500;
    eco_conn_ms = now_ms + 8000;
    if (bsp_usb_connected() && Serial.availableForWrite() >= 48) {
      Serial.println("[BLE] Chronos subscribed");
    }
  } else if (!sub_ready) {
    last_sub = false;
    sync_nudge_ms = 0;
    eco_conn_ms = 0;
    conn_eco_tier = 0;
    last_conn_upd_ms = 0;
    s_find_phone_active = false;
  }

  if (sub_ready && eco_conn_ms != 0 && (int32_t)(now_ms - eco_conn_ms) >= 0) {
    eco_conn_ms = 0;
    NimBLEServer *srv = NimBLEDevice::getServer();
    if (srv && srv->getConnectedCount() > 0) {
      std::vector<uint16_t> peers = srv->getPeerDevices();
      for (uint16_t handle : peers) {
        srv->updateConnParams(handle, 32, 64, 1, 600);
      }
      conn_eco_tier = 1;
      last_conn_upd_ms = now_ms;
      if (bsp_usb_connected() && Serial.availableForWrite() >= 48) {
        Serial.println("[BLE] Eco conn params requested (40-80ms, lat=1)");
      }
    }
  } else if (sub_ready && conn_eco_tier == 1 && is_panel_off &&
             (now_ms - panel_off_since_ms) >= 20000UL && (now_ms - last_conn_upd_ms) >= 15000UL) {
    NimBLEServer *srv = NimBLEDevice::getServer();
    if (srv && srv->getConnectedCount() > 0) {
      std::vector<uint16_t> peers = srv->getPeerDevices();
      for (uint16_t handle : peers) {
        srv->updateConnParams(handle, 80, 120, 2, 600);
      }
      conn_eco_tier = 2;
      last_conn_upd_ms = now_ms;
      if (bsp_usb_connected() && Serial.availableForWrite() >= 48) {
        Serial.println("[BLE] Eco conn params (100-150ms, lat=2)");
      }
    }
  } else if (sub_ready && conn_eco_tier == 2 && !is_panel_off &&
             (now_ms - last_conn_upd_ms) >= 10000UL) {
    NimBLEServer *srv = NimBLEDevice::getServer();
    if (srv && srv->getConnectedCount() > 0) {
      std::vector<uint16_t> peers = srv->getPeerDevices();
      for (uint16_t handle : peers) {
        srv->updateConnParams(handle, 32, 64, 1, 600);
      }
      conn_eco_tier = 1;
      last_conn_upd_ms = now_ms;
      if (bsp_usb_connected() && Serial.availableForWrite() >= 48) {
        Serial.println("[BLE] Active conn params (40-80ms, lat=1)");
      }
    }
  }

  if (sub_ready && sync_nudge_ms != 0 && (int32_t)(now_ms - sync_nudge_ms) >= 0) {
    sync_nudge_ms = 0;
    s_watch.syncRequest();
    if (Serial.availableForWrite() >= 48) {
      Serial.println("[BLE] Sent syncRequest");
    }
  }

  if (s_time_sync_pending) {
    s_time_sync_pending = false;
    uint16_t yr = (uint16_t)s_watch.getYear();
    uint8_t hh = (uint8_t)s_watch.getHour(true);
    uint8_t mm = (uint8_t)s_watch.getMinute();
    uint8_t ss = (uint8_t)s_watch.getSecond();
    uint8_t dow = (uint8_t)s_watch.getDayofWeek();
    uint8_t day = (uint8_t)s_watch.getDay();
    uint8_t mon = (uint8_t)s_watch.getMonth();

    bsp_datetime_set(yr, mon, day, hh, mm, ss);
    if (Serial.availableForWrite() >= 64) {
      Serial.printf("[BLE] Time synced: %02u:%02u:%02u (%u/%u dow=%u)\n",
                    hh, mm, ss, (unsigned)day, (unsigned)(mon + 1), (unsigned)dow);
    }
  }

  if (s_weather_dirty) {
    s_weather_dirty = false;
    int wcnt = s_watch.getWeatherCount();
    String city = s_watch.getWeatherCity();
    if (city.length() == 0) {
      city = s_watch.getWeatherLocation().city;
    }
    if (wcnt > 0) {
      uint8_t hh = 0, mm = 0, ss = 0;
      bsp_time_get(hh, mm, ss);
      HourlyForecast hf = s_watch.getForecastHour(hh % 24);
      Weather w0 = s_watch.getWeatherAt(0);
      copyStrField(s_weather.city, sizeof(s_weather.city), city);
      s_weather.temp_c = (int16_t)w0.temp;
      s_weather.high_c = (int16_t)w0.high;
      s_weather.low_c = (int16_t)w0.low;
      s_weather.icon = (uint8_t)w0.icon;
      s_weather.pressure = (uint16_t)w0.pressure;
      s_weather.humidity = (uint8_t)hf.humidity;
      s_weather.wind_kmh = (uint16_t)hf.wind;
      int cnt = (wcnt > BLE_WEATHER_DAYS_MAX) ? BLE_WEATHER_DAYS_MAX : wcnt;
      s_weather.day_count = (uint8_t)cnt;
      for (int k = 0; k < cnt; ++k) {
        Weather wk = s_watch.getWeatherAt(k);
        s_weather.days[k].temp_c = (int16_t)wk.temp;
        s_weather.days[k].high_c = (int16_t)wk.high;
        s_weather.days[k].low_c = (int16_t)wk.low;
        s_weather.days[k].icon = (uint8_t)wk.icon;
        s_weather.days[k].dow = (uint8_t)wk.day;
      }
      s_weather.valid = true;
      s_weather_ver++;
      if (Serial.availableForWrite() >= 64) {
        Serial.printf("[BLE] Weather: count=%d city=%s temp=%dC icon=%u\n",
                      wcnt, s_weather.city, (int)s_weather.temp_c, (unsigned)s_weather.icon);
      }
    } else if (city.length() > 0) {
      uint8_t hh = 0, mm = 0, ss = 0;
      bsp_time_get(hh, mm, ss);
      HourlyForecast hf = s_watch.getForecastHour(hh % 24);
      copyStrField(s_weather.city, sizeof(s_weather.city), city);
      s_weather.temp_c = (int16_t)hf.temp;
      s_weather.high_c = (int16_t)hf.temp;
      s_weather.low_c = (int16_t)hf.temp;
      s_weather.icon = (uint8_t)hf.icon;
      s_weather.humidity = (uint8_t)hf.humidity;
      s_weather.wind_kmh = (uint16_t)hf.wind;
      s_weather.day_count = 0;
      s_weather.valid = true;
      s_weather_ver++;
      if (Serial.availableForWrite() >= 64) {
        Serial.printf("[BLE] Weather(hf): city=%s temp=%dC icon=%u\n",
                      s_weather.city, (int)s_weather.temp_c, (unsigned)s_weather.icon);
      }
    }
  }

  if (s_music_dirty && (s_music_complete || (now_ms - s_music_dirty_ms >= 150))) {
    s_music_dirty = false;
    s_music_complete = false;
    MusicInfo mi = s_watch.getMusicInfo();
    if (s_music.title[0] != '\0' || s_music.artist[0] != '\0') {
      strncpy(s_prev_music_title, s_music.title, sizeof(s_prev_music_title) - 1);
      s_prev_music_title[sizeof(s_prev_music_title) - 1] = '\0';
      strncpy(s_prev_music_artist, s_music.artist, sizeof(s_prev_music_artist) - 1);
      s_prev_music_artist[sizeof(s_prev_music_artist) - 1] = '\0';
    }
    copyStrField(s_music.app, sizeof(s_music.app), mi.appName);
    copyStrField(s_music.title, sizeof(s_music.title), mi.title);
    copyStrField(s_music.artist, sizeof(s_music.artist), mi.artist);
    s_music.bg_rgb = mi.backgroundColor;
    s_music.fg_rgb = mi.textColor;
    s_music.playing = (mi.state == 1);
    bool is_placeholder = (strcasecmp(s_music.title, "No media") == 0);
    s_music.valid = !is_placeholder &&
                    (s_music.title[0] != '\0' || s_music.artist[0] != '\0' || s_music.app[0] != '\0');
    s_last_music_update_ms = now_ms;
    s_music_ver++;
    if (Serial.availableForWrite() >= 96) {
      Serial.printf("[BLE] Music: [%s] %s - %s (play=%d)\n",
                    s_music.app, s_music.title, s_music.artist, s_music.playing ? 1 : 0);
    }
  }

  if (s_nav_dirty) {
    s_nav_dirty = false;
    Navigation &nv = s_watch.getNavigation();
    copyStrField(s_nav.title, sizeof(s_nav.title), nv.title);
    copyStrField(s_nav.directions, sizeof(s_nav.directions), nv.directions);
    copyStrField(s_nav.eta, sizeof(s_nav.eta), nv.eta);
    copyStrField(s_nav.distance, sizeof(s_nav.distance), nv.distance);
    s_nav.active = nv.active;
    s_nav_ver++;
  }

  static uint32_t last_ring_ms = 0;
  if (s_call_active) {
    if ((now_ms - s_call_started_ms) >= 45000UL) {
      s_call_active = false;
    } else if ((now_ms - last_ring_ms) >= 2400UL) {
      last_ring_ms = now_ms;
      audio_play(SoundId::RING);
    }
  } else {
    last_ring_ms = 0;
  }

  if (s_find_watch_pending) {
    s_find_watch_pending = false;
    s_wake_event = true;
    bsp_wake_loop();
    audio_play(SoundId::TIMER_ALARM);
  }

  // Process staged notifications (450ms window catches media notifs arriving before/after CF_MUSIC)
  for (int i = 0; i < 4; ++i) {
    BleNotification snap = {};
    uint32_t commit_at = 0;
    bool have = false;
    portENTER_CRITICAL(&s_ble_mux);
    if (s_pend[i].used) {
      snap = s_pend[i].notif;
      commit_at = s_pend[i].commit_at_ms;
      have = true;
    }
    portEXIT_CRITICAL(&s_ble_mux);
    if (!have) continue;

    bool recent_cmd_app = (s_last_music_cmd_ms != 0) &&
                          (now_ms - s_last_music_cmd_ms <= 2500UL) &&
                          (s_music.app[0] != '\0') &&
                          containsCI(snap.app, s_music.app);
    bool recent_music_meta = (s_last_music_update_ms != 0 && (now_ms - s_last_music_update_ms <= 10000UL)) &&
                             (isMusicMetaMatch(snap, s_music.title, s_music.artist) ||
                              isMusicMetaMatch(snap, s_prev_music_title, s_prev_music_artist));
    bool is_media = isDedicatedMusicApp(snap.app) ||
                    isMusicMetaMatch(snap, s_music.title, s_music.artist) ||
                    isMusicMetaMatch(snap, s_prev_music_title, s_prev_music_artist) ||
                    recent_cmd_app ||
                    recent_music_meta;

    if (is_media) {
      portENTER_CRITICAL(&s_ble_mux);
      s_pend[i].used = false;
      portEXIT_CRITICAL(&s_ble_mux);
      if (Serial.availableForWrite() >= 96) {
        Serial.printf("[BLE] Filtered media notif [%s] %s: %s\n",
                      snap.app, snap.title, snap.message);
      }
      continue;
    }

    if ((int32_t)(now_ms - commit_at) >= 0) {
      uint32_t cnt = 0;
      portENTER_CRITICAL(&s_ble_mux);
      s_pend[i].used = false;
      s_notif_hist[s_notif_head] = snap;
      s_notif_head = (uint8_t)((s_notif_head + 1) % BLE_NOTIF_HISTORY_MAX);
      if (s_notif_stored < BLE_NOTIF_HISTORY_MAX) {
        s_notif_stored++;
      }
      if (s_unread_count < BLE_NOTIF_HISTORY_MAX) {
        s_unread_count++;
      }
      s_popup_age_idx = 0;
      s_popup_until_ms = now_ms + 8000UL;
      s_notif_count++;
      cnt = s_notif_count;
      s_wake_event = true;
      portEXIT_CRITICAL(&s_ble_mux);
      bsp_wake_loop();
      audio_play(SoundId::NOTIFICATION);
      if (Serial.availableForWrite() >= 96) {
        Serial.printf("[BLE] Notif #%lu [%s] %s: %s\n",
                      (unsigned long)cnt, snap.app, snap.title, snap.message);
      }
    }
  }

  uint8_t mcmd = s_pending_music_cmd;
  if (mcmd != 0) {
    s_pending_music_cmd = 0;
    if (sub_ready) {
      Control ctrl = MUSIC_TOGGLE;
      switch ((BleMusicCmd)mcmd) {
        case BleMusicCmd::TOGGLE:
          ctrl = MUSIC_TOGGLE;
          if (s_music.valid) {
            s_music.playing = !s_music.playing;
            s_music_ver++;
          }
          break;
        case BleMusicCmd::PLAY:
          ctrl = MUSIC_PLAY;
          if (s_music.valid) {
            s_music.playing = true;
            s_music_ver++;
          }
          break;
        case BleMusicCmd::PAUSE:
          ctrl = MUSIC_PAUSE;
          if (s_music.valid) {
            s_music.playing = false;
            s_music_ver++;
          }
          break;
        case BleMusicCmd::PREV:     ctrl = MUSIC_PREVIOUS; break;
        case BleMusicCmd::NEXT:     ctrl = MUSIC_NEXT; break;
        case BleMusicCmd::VOL_UP:   ctrl = VOLUME_UP; break;
        case BleMusicCmd::VOL_DOWN: ctrl = VOLUME_DOWN; break;
        case BleMusicCmd::VOL_MUTE: ctrl = VOLUME_MUTE; break;
        default: break;
      }
      if ((BleMusicCmd)mcmd == BleMusicCmd::TOGGLE ||
          (BleMusicCmd)mcmd == BleMusicCmd::PLAY ||
          (BleMusicCmd)mcmd == BleMusicCmd::PAUSE ||
          (BleMusicCmd)mcmd == BleMusicCmd::PREV ||
          (BleMusicCmd)mcmd == BleMusicCmd::NEXT) {
        s_last_music_cmd_ms = now_ms;
      }
      s_watch.musicControl(ctrl);
      if (Serial.availableForWrite() >= 48) {
        Serial.printf("[BLE] MusicCmd: %u\n", (unsigned)mcmd);
      }
    }
  }

  static uint32_t last_vol_send_ms = 0;
  int16_t pvol = s_pending_phone_vol;
  if (pvol >= 0 && sub_ready && (now_ms - last_vol_send_ms >= 250)) {
    s_pending_phone_vol = -1;
    last_vol_send_ms = now_ms;
    s_watch.setVolume((uint8_t)pvol);
    if (Serial.availableForWrite() >= 48) {
      Serial.printf("[BLE] PhoneVol: %d%%\n", (int)pvol);
    }
  }

  if (s_pending_find_toggle) {
    s_pending_find_toggle = false;
    if (sub_ready) {
      s_find_phone_active = !s_find_phone_active;
      s_watch.findPhone(s_find_phone_active);
      if (s_find_phone_active) {
        s_find_phone_until_ms = now_ms + 15000;
      }
      if (Serial.availableForWrite() >= 48) {
        Serial.printf("[BLE] FindPhone: %s\n", s_find_phone_active ? "ON" : "OFF");
      }
    } else {
      s_find_phone_active = false;
    }
  }

  if (s_find_phone_active && (int32_t)(now_ms - s_find_phone_until_ms) >= 0) {
    s_find_phone_active = false;
    if (sub_ready) {
      s_watch.findPhone(false);
    }
  }

  if (sub_ready && (first_sub || ((batt_pct != last_sent_pct || charging != last_sent_chg) && (now_ms - last_batt_ms >= 15000)))) {
    last_batt_ms = now_ms;
    last_sent_pct = batt_pct;
    last_sent_chg = charging;
    s_watch.setBattery(batt_pct, charging);
  }
}

bool ble_has_pending_work(void) {
  if (s_conn_changed || s_time_sync_pending || s_weather_dirty || s_music_dirty ||
      s_nav_dirty || s_find_watch_pending || s_pending_music_cmd != 0 ||
      s_pending_phone_vol >= 0 || s_pending_find_toggle) {
    return true;
  }
  bool any_pend = false;
  portENTER_CRITICAL(&s_ble_mux);
  for (int i = 0; i < 4; ++i) {
    if (s_pend[i].used) {
      any_pend = true;
      break;
    }
  }
  portEXIT_CRITICAL(&s_ble_mux);
  return any_pend;
}

bool ble_is_connected(void) {
  return s_connected;
}

bool ble_is_chronos_ready(void) {
  return s_connected && s_watch.isSubscribed();
}

bool ble_has_active_popup(uint32_t now_ms) {
  bool active = false;
  portENTER_CRITICAL(&s_ble_mux);
  active = (s_notif_stored > 0) && (int32_t)(s_popup_until_ms - now_ms) > 0;
  portEXIT_CRITICAL(&s_ble_mux);
  return active;
}

void ble_dismiss_popup(void) {
  portENTER_CRITICAL(&s_ble_mux);
  s_popup_until_ms = 0;
  s_unread_count = 0;
  portEXIT_CRITICAL(&s_ble_mux);
}

uint8_t ble_get_unread_count(void) {
  uint8_t cnt = 0;
  portENTER_CRITICAL(&s_ble_mux);
  cnt = s_unread_count;
  portEXIT_CRITICAL(&s_ble_mux);
  return cnt;
}

void ble_mark_all_read(void) {
  portENTER_CRITICAL(&s_ble_mux);
  s_unread_count = 0;
  portEXIT_CRITICAL(&s_ble_mux);
}

void ble_clear_notifications(void) {
  portENTER_CRITICAL(&s_ble_mux);
  s_notif_head = 0;
  s_notif_stored = 0;
  s_unread_count = 0;
  s_popup_age_idx = 0;
  s_popup_until_ms = 0;
  portEXIT_CRITICAL(&s_ble_mux);
}

void ble_show_notification_popup(uint32_t now_ms, uint8_t age_idx) {
  portENTER_CRITICAL(&s_ble_mux);
  if (s_notif_stored > 0) {
    if (age_idx >= s_notif_stored) age_idx = s_notif_stored - 1;
    s_popup_age_idx = age_idx;
    s_popup_until_ms = now_ms + 8000;
  }
  portEXIT_CRITICAL(&s_ble_mux);
}

void ble_step_popup(int8_t delta, uint32_t now_ms) {
  portENTER_CRITICAL(&s_ble_mux);
  if (s_notif_stored > 0) {
    int next = (int)s_popup_age_idx + (int)delta;
    if (next < 0) next = 0;
    if (next >= (int)s_notif_stored) next = (int)s_notif_stored - 1;
    s_popup_age_idx = (uint8_t)next;
    s_popup_until_ms = now_ms + 8000;
  }
  portEXIT_CRITICAL(&s_ble_mux);
}

uint8_t ble_get_popup_index(void) {
  uint8_t idx = 0;
  portENTER_CRITICAL(&s_ble_mux);
  idx = s_popup_age_idx;
  portEXIT_CRITICAL(&s_ble_mux);
  return idx;
}

uint8_t ble_get_history_count(void) {
  uint8_t cnt = 0;
  portENTER_CRITICAL(&s_ble_mux);
  cnt = s_notif_stored;
  portEXIT_CRITICAL(&s_ble_mux);
  return cnt;
}

bool ble_get_notification(uint8_t age_idx, BleNotification &out) {
  bool ok = false;
  portENTER_CRITICAL(&s_ble_mux);
  if (age_idx < s_notif_stored) {
    uint8_t slot = (uint8_t)((s_notif_head + BLE_NOTIF_HISTORY_MAX - 1 - age_idx) % BLE_NOTIF_HISTORY_MAX);
    out = s_notif_hist[slot];
    ok = out.valid;
  } else {
    memset(&out, 0, sizeof(out));
  }
  portEXIT_CRITICAL(&s_ble_mux);
  return ok;
}

uint32_t ble_get_notif_count(void) {
  uint32_t cnt = 0;
  portENTER_CRITICAL(&s_ble_mux);
  cnt = s_notif_count;
  portEXIT_CRITICAL(&s_ble_mux);
  return cnt;
}

bool ble_get_weather(BleWeather &out) {
  out = s_weather;
  return out.valid;
}

uint32_t ble_get_weather_version(void) {
  return s_weather_ver;
}

bool ble_get_music(BleMusic &out) {
  out = s_music;
  return out.valid;
}

uint32_t ble_get_music_version(void) {
  return s_music_ver;
}

void ble_send_music_cmd(BleMusicCmd cmd) {
  s_pending_music_cmd = (uint8_t)cmd;
}

void ble_set_phone_volume(uint8_t pct) {
  if (pct > 100) pct = 100;
  s_pending_phone_vol = (int16_t)pct;
}

void ble_toggle_find_phone(void) {
  s_pending_find_toggle = true;
}

bool ble_is_find_phone_active(void) {
  return s_find_phone_active;
}

bool ble_consume_wake_event(void) {
  bool w = false;
  portENTER_CRITICAL(&s_ble_mux);
  w = s_wake_event;
  s_wake_event = false;
  portEXIT_CRITICAL(&s_ble_mux);
  return w;
}

void ble_stop(void) {
  s_watch.stop(false);
}

bool ble_is_call_active(void) {
  return s_call_active;
}

bool ble_get_caller(char *out, size_t out_sz) {
  if (!out || out_sz == 0) return false;
  bool active = false;
  portENTER_CRITICAL(&s_ble_mux);
  active = s_call_active;
  strncpy(out, s_caller_name, out_sz - 1);
  out[out_sz - 1] = '\0';
  portEXIT_CRITICAL(&s_ble_mux);
  return active;
}

void ble_dismiss_call(void) {
  portENTER_CRITICAL(&s_ble_mux);
  s_call_active = false;
  portEXIT_CRITICAL(&s_ble_mux);
}

bool ble_get_phone_battery(uint8_t &pct, bool &charging) {
  if (!s_phone_bat_valid) return false;
  pct = s_phone_bat_pct;
  charging = s_phone_bat_chg;
  return true;
}

bool ble_get_nav(BleNav &out) {
  out = s_nav;
  return out.active;
}

uint32_t ble_get_nav_version(void) {
  return s_nav_ver;
}
