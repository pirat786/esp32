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

/** Clear all persisted power log entries from RAM and NVS. */
void pwr_log_clear(void);
