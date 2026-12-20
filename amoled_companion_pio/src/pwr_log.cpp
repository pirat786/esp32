#include "pwr_log.h"
#include "bsp_hw.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_timer.h>
#include <string.h>

static constexpr uint32_t PWRLOG_MAGIC = 0x50575231u; // "PWR1"
static constexpr uint8_t PWRLOG_CAP = 32;
static constexpr char PWRLOG_NS[] = "pwrlog";
static constexpr char PWRLOG_KEY[] = "ring";

struct __attribute__((packed)) PwrLogEntry {
  uint8_t hh;
  uint8_t mm;
  uint8_t bat_pct;
  uint8_t slp_pct;
  uint16_t bat_mv;
  uint16_t ls_cnt;
  uint16_t pwr0_s;
  uint16_t pwr1_s;
  uint16_t pwr2_s;
  uint8_t wake_touch;
  uint8_t wake_notif;
  uint8_t wake_other;
  uint8_t ble_disc;
  uint8_t flags; // bit0=usb, bit1=chg, bit2=ble_conn, bit3=boot_marker, bits4..7=rst_code
  int8_t temp_c;
};

struct PwrLogRing {
  uint32_t magic;
  uint8_t head;
  uint8_t count;
  uint16_t seq;
  PwrLogEntry entries[PWRLOG_CAP];
};

static_assert(sizeof(PwrLogEntry) == 20, "PwrLogEntry must be 20 bytes");
static_assert(sizeof(PwrLogRing) == 648, "PwrLogRing must be 648 bytes");

static PwrLogRing s_ring = {};
static Preferences s_prefs;
static bool s_ready = false;

static uint32_t s_last_tick_ms = 0;
static uint32_t s_win_start_ms = 0;
static int64_t s_win_wall_us = 0;
static uint64_t s_win_ls_us = 0;
static uint32_t s_win_ls_cnt = 0;

static uint16_t s_acc_pwr_s[3] = { 0, 0, 0 };
static uint8_t s_acc_wake_touch = 0;
static uint8_t s_acc_wake_notif = 0;
static uint8_t s_acc_wake_other = 0;
static uint8_t s_acc_ble_disc = 0;
static bool s_last_ble_conn = false;

static uint8_t sat_inc_u8(uint8_t v) {
  return (v < 255) ? (uint8_t)(v + 1) : 255;
}

static uint16_t sat_add_u16(uint16_t v, uint32_t add) {
  uint32_t sum = (uint32_t)v + add;
  return (sum > 65535u) ? 65535u : (uint16_t)sum;
}

static void save_ring(void) {
  if (!s_ready) return;
  s_prefs.putBytes(PWRLOG_KEY, &s_ring, sizeof(s_ring));
}

static void append_entry(const PwrLogEntry &e) {
  s_ring.entries[s_ring.head] = e;
  s_ring.head = (uint8_t)((s_ring.head + 1) % PWRLOG_CAP);
  if (s_ring.count < PWRLOG_CAP) {
    s_ring.count++;
  }
  s_ring.seq++;
  save_ring();
}

static void reset_window(uint32_t now_ms) {
  s_last_tick_ms = now_ms;
  s_win_start_ms = now_ms;
  s_win_wall_us = esp_timer_get_time();
  s_win_ls_us = bsp_pm_sleep_us();
  s_win_ls_cnt = bsp_pm_sleep_count();
  s_acc_pwr_s[0] = 0;
  s_acc_pwr_s[1] = 0;
  s_acc_pwr_s[2] = 0;
  s_acc_wake_touch = 0;
  s_acc_wake_notif = 0;
  s_acc_wake_other = 0;
  s_acc_ble_disc = 0;
}

static void snapshot_current(PwrLogEntry &e, bool ble_conn, bool is_boot, uint8_t rst_code) {
  memset(&e, 0, sizeof(e));
  uint8_t hh = 0, mm = 0, ss = 0;
  bsp_time_get(hh, mm, ss);
  e.hh = hh;
  e.mm = mm;
  e.bat_pct = bsp_batt_get_percent();
  e.bat_mv = bsp_batt_get_mv();
  e.temp_c = bsp_chip_temp_c();

  int64_t now_us = esp_timer_get_time();
  uint64_t ls_us = bsp_pm_sleep_us();
  uint32_t ls_cnt = bsp_pm_sleep_count();
  int64_t d_wall = now_us - s_win_wall_us;
  uint64_t d_ls = (ls_us >= s_win_ls_us) ? (ls_us - s_win_ls_us) : 0;
  uint32_t d_cnt = (ls_cnt >= s_win_ls_cnt) ? (ls_cnt - s_win_ls_cnt) : 0;
  if (!is_boot && d_wall > 0) {
    uint64_t pct = (d_ls * 100ULL) / (uint64_t)d_wall;
    if (pct > 100ULL) pct = 100ULL;
    e.slp_pct = (uint8_t)pct;
  }
  e.ls_cnt = (d_cnt > 65535u) ? 65535u : (uint16_t)d_cnt;
  e.pwr0_s = s_acc_pwr_s[0];
  e.pwr1_s = s_acc_pwr_s[1];
  e.pwr2_s = s_acc_pwr_s[2];
  e.wake_touch = s_acc_wake_touch;
  e.wake_notif = s_acc_wake_notif;
  e.wake_other = s_acc_wake_other;
  e.ble_disc = s_acc_ble_disc;

  uint8_t f = 0;
  if (bsp_usb_connected()) f |= 0x01;
  if (bsp_batt_is_charging()) f |= 0x02;
  if (ble_conn) f |= 0x04;
  if (is_boot) f |= (uint8_t)(0x08 | ((rst_code & 0x0F) << 4));
  e.flags = f;
}

static void print_entry(const char *tag, const PwrLogEntry &e) {
  bool usb = (e.flags & 0x01) != 0;
  bool chg = (e.flags & 0x02) != 0;
  bool ble = (e.flags & 0x04) != 0;
  bool is_boot = (e.flags & 0x08) != 0;
  uint8_t rst = (uint8_t)((e.flags >> 4) & 0x0F);
  if (is_boot) {
    Serial.printf("%s %02u:%02u BOOT Rst=%u Bat=%umV(%u%%) T=%dC USB=%u CHG=%u\n",
                  tag, e.hh, e.mm, (unsigned)rst,
                  (unsigned)e.bat_mv, (unsigned)e.bat_pct,
                  (int)e.temp_c, usb ? 1u : 0u, chg ? 1u : 0u);
  } else {
    Serial.printf("%s %02u:%02u INT Bat=%umV(%u%%) Slp=%u%%(cnt=%u) Pwr=%us/%us/%us Wake=%u/%u/%u BLE=%u(disc=%u) T=%dC USB=%u CHG=%u\n",
                  tag, e.hh, e.mm,
                  (unsigned)e.bat_mv, (unsigned)e.bat_pct,
                  (unsigned)e.slp_pct, (unsigned)e.ls_cnt,
                  (unsigned)e.pwr0_s, (unsigned)e.pwr1_s, (unsigned)e.pwr2_s,
                  (unsigned)e.wake_touch, (unsigned)e.wake_notif, (unsigned)e.wake_other,
                  ble ? 1u : 0u, (unsigned)e.ble_disc,
                  (int)e.temp_c, usb ? 1u : 0u, chg ? 1u : 0u);
  }
}

void pwr_log_init(uint8_t rst_code) {
  s_ready = s_prefs.begin(PWRLOG_NS, false);
  bool loaded = false;
  if (s_ready) {
    size_t sz = s_prefs.getBytes(PWRLOG_KEY, &s_ring, sizeof(s_ring));
    if (sz == sizeof(s_ring) && s_ring.magic == PWRLOG_MAGIC &&
        s_ring.head < PWRLOG_CAP && s_ring.count <= PWRLOG_CAP) {
      loaded = true;
    }
  }
  if (!loaded) {
    memset(&s_ring, 0, sizeof(s_ring));
    s_ring.magic = PWRLOG_MAGIC;
  }

  reset_window(millis());
  PwrLogEntry boot = {};
  snapshot_current(boot, false, true, rst_code);
  append_entry(boot);
}

void pwr_log_on_wake(const char *reason) {
  if (!reason) {
    s_acc_wake_other = sat_inc_u8(s_acc_wake_other);
    return;
  }
  if (strcmp(reason, "TOUCH") == 0) {
    s_acc_wake_touch = sat_inc_u8(s_acc_wake_touch);
  } else if (strcmp(reason, "NOTIF") == 0 || strcmp(reason, "BLE") == 0 ||
             strcmp(reason, "CALL") == 0 || strcmp(reason, "ALARM") == 0) {
    s_acc_wake_notif = sat_inc_u8(s_acc_wake_notif);
  } else {
    s_acc_wake_other = sat_inc_u8(s_acc_wake_other);
  }
}

void pwr_log_on_ble_disconnect(void) {
  s_acc_ble_disc = sat_inc_u8(s_acc_ble_disc);
}

void pwr_log_tick(uint32_t now_ms, uint8_t pwr_mode, bool ble_conn) {
  s_last_ble_conn = ble_conn;
  uint32_t dt_ms = now_ms - s_last_tick_ms;
  if (dt_ms >= 1000UL) {
    uint32_t add_s = dt_ms / 1000UL;
    if (add_s > 10UL) add_s = 10UL;
    s_last_tick_ms += (dt_ms / 1000UL) * 1000UL;
    if (pwr_mode <= 2) {
      s_acc_pwr_s[pwr_mode] = sat_add_u16(s_acc_pwr_s[pwr_mode], add_s);
    }
  }

  bool active_log = (bsp_batt_get_power_state() == PowerState::BATTERY) ||
                    (s_acc_wake_touch > 0) || (s_acc_wake_notif > 0) ||
                    (s_acc_wake_other > 0) || (s_acc_ble_disc > 0);
  uint32_t interval_ms = active_log ? 300000UL : 900000UL;
  if ((now_ms - s_win_start_ms) >= interval_ms) {
    PwrLogEntry e = {};
    snapshot_current(e, ble_conn, false, 0);
    append_entry(e);
    reset_window(now_ms);
  }
}

void pwr_log_dump(void) {
  Serial.printf("[PWRLOG] entries=%u seq=%u\n", (unsigned)s_ring.count, (unsigned)s_ring.seq);
  uint8_t start = (s_ring.count == PWRLOG_CAP) ? s_ring.head : 0;
  for (uint8_t i = 0; i < s_ring.count; ++i) {
    uint8_t idx = (uint8_t)((start + i) % PWRLOG_CAP);
    char tag[12];
    snprintf(tag, sizeof(tag), "#%u", (unsigned)i);
    print_entry(tag, s_ring.entries[idx]);
    if ((i & 3) == 3) {
      Serial.flush();
      delay(5);
    }
  }
  PwrLogEntry live = {};
  snapshot_current(live, s_last_ble_conn, false, 0);
  print_entry("[PWRLOG] LIVE", live);
  Serial.flush();
}

void pwr_log_get_summary(PwrLogSummary &out) {
  memset(&out, 0, sizeof(out));
  uint8_t start = (s_ring.count == PWRLOG_CAP) ? s_ring.head : 0;
  uint8_t keep = (s_ring.count > 15) ? 15 : s_ring.count;
  uint8_t skip = (uint8_t)(s_ring.count - keep);

  uint32_t slp_sum = 0;
  uint16_t slp_n = 0;
  uint8_t last_slp = 0;
  uint16_t wakes = 0;
  uint16_t discs = 0;

  for (uint8_t i = 0; i < s_ring.count; ++i) {
    uint8_t idx = (uint8_t)((start + i) % PWRLOG_CAP);
    const PwrLogEntry &e = s_ring.entries[idx];
    if (i >= skip && out.sample_count < 15) {
      out.bat_pct[out.sample_count++] = e.bat_pct;
    }
    bool is_boot = (e.flags & 0x08) != 0;
    if (!is_boot) {
      slp_sum += e.slp_pct;
      slp_n++;
      last_slp = e.slp_pct;
    }
    wakes = sat_add_u16(wakes, (uint32_t)e.wake_touch + e.wake_notif + e.wake_other);
    discs = sat_add_u16(discs, e.ble_disc);
  }

  // Append current live battery reading as newest sparkline point
  if (out.sample_count < 16) {
    out.bat_pct[out.sample_count++] = bsp_batt_get_percent();
  }
  wakes = sat_add_u16(wakes, (uint32_t)s_acc_wake_touch + s_acc_wake_notif + s_acc_wake_other);
  discs = sat_add_u16(discs, s_acc_ble_disc);

  out.avg_slp_pct = (slp_n > 0) ? (uint8_t)(slp_sum / slp_n) : 0;
  out.last_slp_pct = last_slp;
  out.total_wakes = wakes;
  out.total_ble_disc = discs;
}

void pwr_log_clear(void) {
  memset(&s_ring, 0, sizeof(s_ring));
  s_ring.magic = PWRLOG_MAGIC;
  save_ring();
  reset_window(millis());
  Serial.println("[PWRLOG] Cleared");
}
