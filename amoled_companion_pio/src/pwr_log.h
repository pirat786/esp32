#pragma once

#include <stdint.h>
#include <stdbool.h>

/** Initialize NVS-backed overnight power blackbox and append a BOOT marker. */
void pwr_log_init(uint8_t rst_code);

/** Record a wake event reason ("TOUCH", "NOTIF", "BLE", "CALL", "ALARM", "BOOT", "CHG"). */
void pwr_log_on_wake(const char *reason);

/** Record a BLE disconnection event in the active window. */
void pwr_log_on_ble_disconnect(void);

/** Accumulate time in display power modes and flush a snapshot to NVS periodically. */
void pwr_log_tick(uint32_t now_ms, uint8_t pwr_mode, bool ble_conn);

/** Print all persisted power log entries (oldest to newest) plus live window to Serial. */
void pwr_log_dump(void);

struct PwrLogSummary {
  uint8_t sample_count;
  uint8_t bat_pct[16];
  uint8_t avg_slp_pct;
  uint8_t last_slp_pct;
  uint16_t total_wakes;
  uint16_t total_ble_disc;
};

/** Build compact discharge curve and sleep/wake summary for the watch UI. */
void pwr_log_get_summary(PwrLogSummary &out);

/** Clear all persisted power log entries from RAM and NVS. */
void pwr_log_clear(void);
