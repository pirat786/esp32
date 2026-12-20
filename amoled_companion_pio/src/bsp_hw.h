#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <driver/i2c_master.h>

enum class DisplayPowerMode : uint8_t {
  ON = 0,
  AOD_DIM = 1,
  PANEL_OFF = 2
};

enum class PowerState : uint8_t {
  USB_ONLY = 0,
  CHARGING = 1,
  FULL = 2,
  BATTERY = 3
};

struct TouchState {
  bool pressed;
  int16_t x;
  int16_t y;
  int8_t swipe_dir;      // latched: -1 (right/prev), +1 (left/next), 0 (none)
  bool tapped;           // latched quick tap
  int16_t tap_x;
  int16_t tap_y;
  uint32_t sample_count; // diagnostic count of valid touch samples
};

/** Strip-render callback drawing [wx, wx+ww) x [wy, wy+wh) into internal DMA buffer. */
typedef void (*BspStripDrawCb)(uint16_t *buf, int16_t wx, int16_t wy, int16_t ww, int16_t wh, void *ctx);

/** Initialize display, touch task, battery ADC, LED, and BOOT button (no PSRAM framebuffer). */
bool bsp_init(void);

/** Apply pending display power-mode (ON/AOD_DIM/PANEL_OFF) and brightness updates without rendering. */
void bsp_display_sync_controls(void);

/** Render dirty 2D rectangle [x0,x1)x[y0,y1) directly in round-clipped SRAM DMA strips; returns CPU draw us. */
uint64_t bsp_display_render_rect(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                                 BspStripDrawCb cb, void *ctx);

/** Schedule AMOLED panel brightness change (clamped 10..100) + debounced NVS save. */
void bsp_set_brightness(uint8_t percent);

/** Return current AMOLED brightness percentage. */
uint8_t bsp_get_brightness(void);

/** Set display power mode (ON, AOD_DIM, or PANEL_OFF with SLPIN/DISPOFF). */
void bsp_set_display_power(DisplayPowerMode mode);

/** Temporarily dim active display brightness by ~50% while idle (does not modify NVS). */
void bsp_set_idle_dim(bool dim);

/** Return true if active display is currently idle-dimmed. */
bool bsp_is_idle_dim(void);

/** Atomically read and reset QSPI bytes flushed since the previous call (for profiling). */
uint32_t bsp_perf_take_spi_bytes(void);

/** Return requested display power mode. */
DisplayPowerMode bsp_get_display_power(void);

/** Switch CPU frequency between active (80 MHz) and eco sleep (40 MHz DFS). */
void bsp_set_low_power_cpu(bool low_power);

/** Return true if kernel ESP-IDF PM (DFS + Auto Light Sleep) configured successfully. */
bool bsp_pm_is_enabled(void);

/** Return true if Auto Light Sleep is currently armed (not blocked by USB guard). */
bool bsp_pm_ls_armed(void);

/** Register the main Arduino loop task handle so ISRs and BLE can wake it immediately. */
void bsp_register_loop_task(void *task_handle);

/** Immediately wake the main loop task from sleep/delay. */
void bsp_wake_loop(void);

/** Return true if USB-Serial/JTAG host is currently attached. */
bool bsp_usb_connected(void);

/** Return rolling 10-second Light Sleep residency percentage (0..100). */
uint8_t bsp_pm_sleep_pct(void);

/** Return cumulative Light Sleep entry count since boot. */
uint32_t bsp_pm_sleep_count(void);

/** Return cumulative Light Sleep duration in microseconds since boot. */
uint64_t bsp_pm_sleep_us(void);

/** Print PM sleep stats and active esp_pm_dump_locks() to stdout. */
void bsp_pm_dump_diagnostics(void);

/** Power off panel + LED and enter ESP32 Deep Sleep (BOOT button wakes). */
void bsp_enter_deep_sleep(void);

/** Persist pending settings (e.g. brightness) to NVS after debounce delay. */
void bsp_service_persistence(uint32_t now_ms);

/** Read an unsigned 8-bit preference from unified NVS namespace. */
uint8_t bsp_nvs_get_u8(const char *key, uint8_t default_val);

/** Write an unsigned 8-bit preference to unified NVS namespace. */
void bsp_nvs_set_u8(const char *key, uint8_t val);

/** Atomically read debounced touch state and consume latched tap/swipe events. */
void bsp_touch_consume(TouchState &out);

/** Return EMA-filtered calibrated battery voltage in millivolts. */
uint16_t bsp_batt_get_mv(void);

/** Return estimated 1S Li-Po battery percentage (0..100). */
uint8_t bsp_batt_get_percent(void);

/** Return classified power state (USB_ONLY, CHARGING, FULL, BATTERY). */
PowerState bsp_batt_get_power_state(void);

/** Return true if ETA6098 indicates active battery charging. */
bool bsp_batt_is_charging(void);

/** Return estimated remaining battery runtime in minutes (0 if USB_ONLY or CHARGING). */
uint16_t bsp_batt_est_minutes(void);

/** Return current estimated/learned mixed battery drain rate in percent per hour. */
uint8_t bsp_batt_get_drain_pph(void);

/** Return calibrated active (screen ON) drain rate in percent per hour. */
uint8_t bsp_batt_get_active_drain_pph(void);

/** Return calibrated sleep (PANEL_OFF) drain rate in percent per hour. */
uint8_t bsp_batt_get_sleep_drain_pph(void);

/** Return cached ESP32-S3 internal chip temperature in Celsius (updated every 5s). */
int8_t bsp_chip_temp_c(void);

/** Control onboard user LED (GPIO 5). */
void bsp_led_set(bool on);

/** Return true if onboard BOOT button (GPIO 0) is currently held low. */
bool bsp_boot_button_pressed(void);

/** Return shared I2C master bus handle (GPIO 47/48). */
i2c_master_bus_handle_t bsp_get_i2c_bus(void);

/** Scan I2C bus 0x08..0x77 and log detected peripherals (touch, audio, IMU, RTC). */
void bsp_i2c_scan(void);

/** Initialize internal clock from __TIME__ ("HH:MM:SS"). */
void bsp_time_init_from_str(const char *hhmmss);

/** Set full calendar date and time in ESP32 RTC (preserved across Deep Sleep). */
void bsp_datetime_set(uint16_t year, uint8_t month, uint8_t day, uint8_t hh, uint8_t mm, uint8_t ss);

/** Set internal clock time (24h). */
void bsp_time_set(uint8_t hh, uint8_t mm, uint8_t ss);

/** Read current internal clock time (24h). */
void bsp_time_get(uint8_t &hh, uint8_t &mm, uint8_t &ss);

/** Return true if wall-clock time has been synced from phone/host. */
bool bsp_time_is_valid(void);

/** Set calendar date synced from phone (dow 0=Sun..6=Sat, day 1..31, month 0..11). */
void bsp_date_set(uint8_t dow, uint8_t day, uint8_t month);

/** Read current calendar date with midnight rollover; returns false until synced. */
bool bsp_date_get(uint8_t &dow, uint8_t &day, uint8_t &month);
