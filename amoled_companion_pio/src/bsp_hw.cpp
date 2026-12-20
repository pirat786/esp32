#include "bsp_hw.h"
#include "board_config.h"
#include "esp_lcd_sh8601.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <driver/spi_master.h>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#ifdef CONFIG_PM_ENABLE
#include <esp_pm.h>
#include <driver/usb_serial_jtag.h>
#endif

static constexpr int STRIPE_LINES = 32; // 466 = 14*32 + 18 (saves 26KB internal DMA RAM for NimBLE)
static constexpr size_t DMA_BUF_PIXELS = LCD_WIDTH * STRIPE_LINES;
static constexpr size_t DMA_BUF_BYTES = DMA_BUF_PIXELS * sizeof(uint16_t);

static esp_lcd_panel_io_handle_t io_handle = nullptr;
static esp_lcd_panel_handle_t panel_handle = nullptr;
static i2c_master_bus_handle_t i2c_bus = nullptr;
static i2c_master_dev_handle_t touch_dev = nullptr;

static adc_oneshot_unit_handle_t adc1_handle = nullptr;
static adc_cali_handle_t cali_handle = nullptr;
static bool adc_cali_ok = false;

static SemaphoreHandle_t dma_sem = nullptr;

static uint16_t *dma_buf[2] = { nullptr, nullptr };
static DisplayPowerMode s_applied_mode = DisplayPowerMode::ON;
static bool s_idle_mode_on = false;
static int16_t s_circ_x0[LCD_HEIGHT];
static int16_t s_circ_x1[LCD_HEIGHT];

static uint8_t current_brightness = 85;
static volatile DisplayPowerMode s_disp_mode = DisplayPowerMode::ON;
static volatile bool s_disp_mode_dirty = false;
static volatile bool s_brightness_dirty = false;
static volatile bool s_idle_dim = false;
static volatile uint32_t s_perf_spi_bytes = 0;
static bool s_nvs_dirty = false;
static bool s_prefs_ready = false;
static uint32_t s_bright_change_ms = 0;
static bool s_last_night_cap = false;
static Preferences s_prefs;
RTC_DATA_ATTR static bool s_rtc_time_valid = false;
RTC_DATA_ATTR static bool s_rtc_date_valid = false;

#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_pm_cpu_lock = nullptr;
static esp_pm_lock_handle_t s_pm_no_ls_lock = nullptr;
static bool s_pm_cpu_held = false;
static bool s_pm_no_ls_held = false;
static bool s_pm_active = false;
#endif

static float s_drain_act_pph = 24.0f;  // Active (screen ON) drain rate (%/h)
static float s_drain_slp_pph = 3.5f;   // Sleep (PANEL_OFF) drain rate (%/h)
static bool s_act_cal = false;
static bool s_slp_cal = false;
static uint32_t s_est_on_ms = 0;
static uint32_t s_est_off_ms = 0;
static bool s_anchor_valid = false;
static uint8_t s_anchor_pct = 0;
static uint32_t s_anchor_ms = 0;
static uint32_t s_bat_enter_ms = 0;
static uint32_t s_last_est_svc_ms = 0;
static bool s_pct_init = false;
static uint8_t s_filt_pct = 100;
static uint32_t s_last_pct_step_ms = 0;
static bool s_last_pct_chg = false;

static portMUX_TYPE s_touch_mux = portMUX_INITIALIZER_UNLOCKED;
static TouchState s_touch_shared = {};
static SemaphoreHandle_t s_touch_int_sem = nullptr;
DRAM_ATTR static TaskHandle_t s_loop_task = nullptr;

#ifdef CONFIG_PM_LIGHT_SLEEP_CALLBACKS
DRAM_ATTR static volatile uint64_t s_ls_acc_us = 0;
DRAM_ATTR static volatile uint32_t s_ls_cnt = 0;
static uint8_t s_ls_pct = 0;
static uint64_t s_ls_win_acc_prev = 0;
static int64_t s_ls_win_ts_prev = 0;

static esp_err_t IRAM_ATTR on_ls_exit_cb(int64_t sleep_time_us, void *arg) {
  (void)arg;
  if (sleep_time_us > 0) {
    s_ls_acc_us += (uint64_t)sleep_time_us;
  }
  s_ls_cnt++;
  return ESP_OK;
}
#endif

static void IRAM_ATTR wake_loop_isr(BaseType_t *hp_woken) {
  if (s_loop_task != nullptr) {
    vTaskNotifyGiveFromISR(s_loop_task, hp_woken);
  }
}

static void IRAM_ATTR on_boot_btn_isr(void *arg) {
  (void)arg;
  BaseType_t hp_woken = pdFALSE;
  wake_loop_isr(&hp_woken);
  if (hp_woken == pdTRUE) {
    portYIELD_FROM_ISR();
  }
}

static void IRAM_ATTR on_touch_int_isr(void *arg) {
  (void)arg;
  BaseType_t hp_woken = pdFALSE;
  if (s_touch_int_sem != nullptr) {
    xSemaphoreGiveFromISR(s_touch_int_sem, &hp_woken);
  }
  wake_loop_isr(&hp_woken);
  if (hp_woken == pdTRUE) {
    portYIELD_FROM_ISR();
  }
}

static const sh8601_lcd_init_cmd_t lcd_init_cmds[] = {
  { 0xFE, (uint8_t[]){ 0x00 }, 1, 0 },
  { 0xC4, (uint8_t[]){ 0x80 }, 1, 0 },
  { 0x3A, (uint8_t[]){ 0x55 }, 1, 0 },
  { 0x34, (uint8_t[]){ 0x00 }, 0, 0 }, // TEOFF (TE pin unused)
  { 0x53, (uint8_t[]){ 0x20 }, 1, 0 },
  { 0x51, (uint8_t[]){ 0xFF }, 1, 0 },
  { 0x36, (uint8_t[]){ 0xC0 }, 1, 0 },
  { 0x63, (uint8_t[]){ 0xFF }, 1, 0 },
  { 0x2A, (uint8_t[]){ 0x00, 0x06, 0x01, 0xD7 }, 4, 0 },
  { 0x2B, (uint8_t[]){ 0x00, 0x00, 0x01, 0xD1 }, 4, 0 },
  { 0x11, (uint8_t[]){ 0x00 }, 0, 100 },
  { 0x29, (uint8_t[]){ 0x00 }, 0, 0 },
};

static bool IRAM_ATTR on_color_trans_done(esp_lcd_panel_io_handle_t panel_io,
                                            esp_lcd_panel_io_event_data_t *edata,
                                            void *user_ctx) {
  (void)panel_io;
  (void)edata;
  (void)user_ctx;
  BaseType_t hp_woken = pdFALSE;
  if (dma_sem != nullptr) {
    xSemaphoreGiveFromISR(dma_sem, &hp_woken);
  }
  return (hp_woken == pdTRUE);
}

static void send_lcd_cmd0(uint8_t cmd) {
  if (!io_handle) return;
  uint32_t lcd_cmd = (0x02UL << 24) | ((uint32_t)cmd << 8);
  esp_lcd_panel_io_tx_param(io_handle, lcd_cmd, nullptr, 0);
}

static void apply_brightness_hw_raw(uint8_t val) {
  if (!io_handle) return;
  uint32_t lcd_cmd = (0x02UL << 24) | (0x51UL << 8);
  esp_lcd_panel_io_tx_param(io_handle, lcd_cmd, &val, 1);
}

static void apply_brightness_hw(uint8_t percent) {
  uint8_t val = (uint8_t)((uint16_t)percent * 255 / 100);
  apply_brightness_hw_raw(val);
}

static bool is_night_cap_active(void) {
  if (!s_rtc_time_valid) return false;
  if (s_bright_change_ms != 0 && (millis() - s_bright_change_ms) < 300000UL) {
    return false;
  }
  uint8_t hh = 0, mm = 0, ss = 0;
  bsp_time_get(hh, mm, ss);
  return (hh >= 22 || hh < 7);
}

static uint8_t compute_active_brightness(void) {
  uint8_t br = current_brightness;
  if (is_night_cap_active() && br > 25) {
    br = 25;
  }
  if (s_idle_dim) {
    br = (uint8_t)(br / 2);
    if (br < 8) br = 8;
  }
  return br;
}

static void apply_display_controls_if_needed(void) {
  DisplayPowerMode req_mode = s_disp_mode;
  if (s_disp_mode_dirty || req_mode != s_applied_mode) {
    s_disp_mode_dirty = false;
    if (req_mode == DisplayPowerMode::PANEL_OFF && s_applied_mode != DisplayPowerMode::PANEL_OFF) {
      apply_brightness_hw_raw(0);
      esp_lcd_panel_disp_on_off(panel_handle, false);
      vTaskDelay(pdMS_TO_TICKS(10));
      send_lcd_cmd0(0x10); // SLPIN
      vTaskDelay(pdMS_TO_TICKS(5));
      s_idle_mode_on = false;
    } else if (req_mode != DisplayPowerMode::PANEL_OFF && s_applied_mode == DisplayPowerMode::PANEL_OFF) {
      send_lcd_cmd0(0x11); // SLPOUT
      vTaskDelay(pdMS_TO_TICKS(100));
      if (req_mode == DisplayPowerMode::AOD_DIM) {
        send_lcd_cmd0(0x39); // CO5300 IDMON (8-color low-power AOD)
        s_idle_mode_on = true;
      } else {
        send_lcd_cmd0(0x38); // CO5300 IDMOFF
        s_idle_mode_on = false;
      }
      esp_lcd_panel_disp_on_off(panel_handle, true);
      s_brightness_dirty = true;
    } else if (req_mode != s_applied_mode) {
      if (req_mode == DisplayPowerMode::AOD_DIM && !s_idle_mode_on) {
        send_lcd_cmd0(0x39); // IDMON
        s_idle_mode_on = true;
      } else if (req_mode == DisplayPowerMode::ON && s_idle_mode_on) {
        send_lcd_cmd0(0x38); // IDMOFF
        s_idle_mode_on = false;
      }
      s_brightness_dirty = true;
    }
    s_applied_mode = req_mode;
  }

  if (s_applied_mode != DisplayPowerMode::PANEL_OFF && s_brightness_dirty) {
    s_brightness_dirty = false;
    if (s_applied_mode == DisplayPowerMode::AOD_DIM) {
      apply_brightness_hw_raw(8); // ~3% ultra-low AOD brightness
    } else {
      apply_brightness_hw(compute_active_brightness());
    }
  }
}

static void touch_poll_task(void *arg) {
  (void)arg;
  bool active = false;
  uint32_t last_seen_ms = 0;
  int16_t start_x = 0;
  int16_t start_y = 0;
  int16_t cur_x = 0;
  int16_t cur_y = 0;
  bool swiped = false;
  uint8_t sleep_touch_confirm = 0;

  while (true) {
    uint8_t reg = 0x02;
    uint8_t data[5] = {};
    esp_err_t err = i2c_master_transmit_receive(touch_dev, &reg, 1, data, 5, 10);
    uint32_t now_ms = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);

    bool raw_pressed = (err == ESP_OK && (data[0] & 0x0F) == 1);
    int16_t x = 0;
    int16_t y = 0;
    if (raw_pressed) {
      int16_t raw_x = (int16_t)(((uint16_t)(data[1] & 0x0F) << 8) | data[2]);
      int16_t raw_y = (int16_t)(((uint16_t)(data[3] & 0x0F) << 8) | data[4]);
      if (raw_x >= LCD_WIDTH || raw_y >= LCD_HEIGHT) {
        raw_pressed = false;
      } else {
        x = (LCD_WIDTH - 1) - raw_x;
        y = (LCD_HEIGHT - 1) - raw_y;
      }
    }

    if (raw_pressed) {
      if (s_disp_mode != DisplayPowerMode::ON && !active) {
        if (++sleep_touch_confirm < 2) {
          vTaskDelay(pdMS_TO_TICKS(15));
          continue;
        }
      }
      if (!active) {
        active = true;
        start_x = x;
        start_y = y;
        cur_x = x;
        cur_y = y;
        swiped = false;
      } else {
        cur_x = x;
        cur_y = y;
      }
      last_seen_ms = now_ms;

      int8_t detected_swipe = 0;
      if (!swiped) {
        int16_t dx = cur_x - start_x;
        int16_t dy = cur_y - start_y;
        if (abs(dx) >= 50 && abs(dx) > (int)(abs(dy) * 1.15f)) {
          detected_swipe = (dx < 0) ? 1 : -1;
          swiped = true;
        }
      }

      portENTER_CRITICAL(&s_touch_mux);
      s_touch_shared.pressed = true;
      s_touch_shared.x = cur_x;
      s_touch_shared.y = cur_y;
      s_touch_shared.sample_count++;
      if (detected_swipe != 0) {
        s_touch_shared.swipe_dir = detected_swipe;
      }
      portEXIT_CRITICAL(&s_touch_mux);
      bsp_wake_loop();
    } else if (active) {
      if ((now_ms - last_seen_ms) >= 45) {
        bool is_tap = (!swiped && abs(cur_x - start_x) < 30 && abs(cur_y - start_y) < 30);
        active = false;
        portENTER_CRITICAL(&s_touch_mux);
        s_touch_shared.pressed = false;
        if (is_tap) {
          s_touch_shared.tapped = true;
          s_touch_shared.tap_x = start_x;
          s_touch_shared.tap_y = start_y;
        }
        portEXIT_CRITICAL(&s_touch_mux);
        if (is_tap) bsp_wake_loop();
      }
    } else {
      sleep_touch_confirm = 0;
    }

    if (active || (last_seen_ms != 0 && (now_ms - last_seen_ms) < 2000)) {
      vTaskDelay(pdMS_TO_TICKS(10));
    } else if (s_disp_mode == DisplayPowerMode::PANEL_OFF) {
      if (s_touch_int_sem) {
        xSemaphoreTake(s_touch_int_sem, portMAX_DELAY);
      } else {
        vTaskDelay(pdMS_TO_TICKS(250));
      }
    } else if (s_disp_mode == DisplayPowerMode::ON) {
      if (s_touch_int_sem) {
        xSemaphoreTake(s_touch_int_sem, pdMS_TO_TICKS(250));
      } else {
        vTaskDelay(pdMS_TO_TICKS(25));
      }
    } else if (s_touch_int_sem) {
      xSemaphoreTake(s_touch_int_sem, pdMS_TO_TICKS(1000));
    } else {
      vTaskDelay(pdMS_TO_TICKS(100));
    }
  }
}

static bool init_i2c_and_touch(void) {
  i2c_master_bus_config_t bus_cfg = {};
  bus_cfg.clk_source = I2C_CLK_SRC_DEFAULT;
  bus_cfg.i2c_port = BSP_I2C_HOST;
  bus_cfg.scl_io_num = I2C_SCL_PIN;
  bus_cfg.sda_io_num = I2C_SDA_PIN;
  bus_cfg.glitch_ignore_cnt = 7;
  bus_cfg.flags.enable_internal_pullup = true;
  if (i2c_new_master_bus(&bus_cfg, &i2c_bus) != ESP_OK) {
    return false;
  }

  i2c_device_config_t dev_cfg = {};
  dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dev_cfg.scl_speed_hz = 400000;
  dev_cfg.device_address = TP_I2C_ADDR;
  if (i2c_master_bus_add_device(i2c_bus, &dev_cfg, &touch_dev) != ESP_OK) {
    return false;
  }

  gpio_config_t tp_rst_cfg = {};
  tp_rst_cfg.intr_type = GPIO_INTR_DISABLE;
  tp_rst_cfg.mode = GPIO_MODE_OUTPUT;
  tp_rst_cfg.pin_bit_mask = (1ULL << TP_RST_PIN);
  tp_rst_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&tp_rst_cfg);

  // Validated CST820 power-up reset timing from Waveshare factory BSP
  gpio_set_level(TP_RST_PIN, 1);
  vTaskDelay(pdMS_TO_TICKS(200));
  gpio_set_level(TP_RST_PIN, 0);
  vTaskDelay(pdMS_TO_TICKS(200));
  gpio_set_level(TP_RST_PIN, 1);
  vTaskDelay(pdMS_TO_TICKS(200));

  // Best-effort CST820 auto-sleep after 2s idle (do not modify 0xFA IrqCtl)
  uint8_t cst_auto_sleep[2] = { 0xFE, 0x00 };
  uint8_t cst_sleep_time[2] = { 0xF9, 2 };
  i2c_master_transmit(touch_dev, cst_auto_sleep, 2, 20);
  i2c_master_transmit(touch_dev, cst_sleep_time, 2, 20);

  s_touch_int_sem = xSemaphoreCreateBinary();
  gpio_config_t tp_int_cfg = {};
  tp_int_cfg.intr_type = GPIO_INTR_NEGEDGE;
  tp_int_cfg.mode = GPIO_MODE_INPUT;
  tp_int_cfg.pin_bit_mask = (1ULL << TP_INT_PIN);
  tp_int_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&tp_int_cfg);

  esp_err_t isr_err = gpio_install_isr_service(0);
  if (isr_err == ESP_OK || isr_err == ESP_ERR_INVALID_STATE) {
    gpio_isr_handler_add(TP_INT_PIN, on_touch_int_isr, nullptr);
    gpio_isr_handler_add(BOOT_BTN_PIN, on_boot_btn_isr, nullptr);
  }

  xTaskCreatePinnedToCore(touch_poll_task, "touch_poll", 3072, nullptr, 4, nullptr, 0);
  return true;
}

static void init_gpio_and_adc(void) {
  bsp_led_set(false);

  gpio_config_t in_cfg = {};
  in_cfg.mode = GPIO_MODE_INPUT;
  in_cfg.pin_bit_mask = (1ULL << BAT_STAT_PIN);
  in_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&in_cfg);

  gpio_config_t btn_cfg = {};
  btn_cfg.intr_type = GPIO_INTR_NEGEDGE;
  btn_cfg.mode = GPIO_MODE_INPUT;
  btn_cfg.pin_bit_mask = (1ULL << BOOT_BTN_PIN);
  btn_cfg.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&btn_cfg);

  adc_oneshot_unit_init_cfg_t unit_cfg = {};
  unit_cfg.unit_id = ADC_UNIT_1;
  if (adc_oneshot_new_unit(&unit_cfg, &adc1_handle) == ESP_OK) {
    adc_oneshot_chan_cfg_t chan_cfg = {};
    chan_cfg.bitwidth = ADC_BITWIDTH_12;
    chan_cfg.atten = ADC_ATTEN_DB_12;
    adc_oneshot_config_channel(adc1_handle, BAT_ADC_CHANNEL, &chan_cfg);

    adc_cali_curve_fitting_config_t cali_cfg = {};
    cali_cfg.unit_id = ADC_UNIT_1;
    cali_cfg.atten = ADC_ATTEN_DB_12;
    cali_cfg.bitwidth = ADC_BITWIDTH_12;
    adc_cali_ok = (adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali_handle) == ESP_OK);
  }
}

static bool init_display(void) {
  dma_sem = xSemaphoreCreateCounting(2, 2);
  if (!dma_sem) {
    return false;
  }

  dma_buf[0] = (uint16_t *)heap_caps_malloc(DMA_BUF_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  dma_buf[1] = (uint16_t *)heap_caps_malloc(DMA_BUF_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  if (!dma_buf[0] || !dma_buf[1]) {
    return false;
  }

  // Precompute visible horizontal bounds for round 466x466 AMOLED (r=234, even-aligned)
  for (int y = 0; y < LCD_HEIGHT; ++y) {
    int32_t dy = y - 233;
    int32_t rem = 234 * 234 - dy * dy;
    if (rem <= 0) {
      s_circ_x0[y] = LCD_WIDTH / 2;
      s_circ_x1[y] = LCD_WIDTH / 2;
    } else {
      int32_t dx = (int32_t)sqrtf((float)rem);
      int16_t lx = (int16_t)(233 - dx);
      int16_t rx = (int16_t)(233 + dx + 1);
      if (lx < 0) lx = 0;
      if (rx > LCD_WIDTH) rx = LCD_WIDTH;
      s_circ_x0[y] = (int16_t)(lx & ~1);
      s_circ_x1[y] = (int16_t)((rx + 1) & ~1);
      if (s_circ_x1[y] > LCD_WIDTH) s_circ_x1[y] = LCD_WIDTH;
    }
  }

  spi_bus_config_t buscfg = {};
  buscfg.sclk_io_num = LCD_SCK_PIN;
  buscfg.data0_io_num = LCD_D0_PIN;
  buscfg.data1_io_num = LCD_D1_PIN;
  buscfg.data2_io_num = LCD_D2_PIN;
  buscfg.data3_io_num = LCD_D3_PIN;
  buscfg.data4_io_num = -1;
  buscfg.data5_io_num = -1;
  buscfg.data6_io_num = -1;
  buscfg.data7_io_num = -1;
  buscfg.max_transfer_sz = DMA_BUF_BYTES + 64;
  buscfg.flags = SPICOMMON_BUSFLAG_QUAD;
  if (spi_bus_initialize(BSP_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO) != ESP_OK) {
    return false;
  }

  esp_lcd_panel_io_spi_config_t io_cfg = {};
  io_cfg.cs_gpio_num = (gpio_num_t)LCD_CS_PIN;
  io_cfg.dc_gpio_num = GPIO_NUM_NC;
  io_cfg.spi_mode = 0;
  io_cfg.pclk_hz = 80 * 1000 * 1000;
  io_cfg.trans_queue_depth = 4;
  io_cfg.on_color_trans_done = on_color_trans_done;
  io_cfg.user_ctx = nullptr;
  io_cfg.lcd_cmd_bits = 32;
  io_cfg.lcd_param_bits = 8;
  io_cfg.flags.quad_mode = true;
  if (esp_lcd_new_panel_io_spi(BSP_SPI_HOST, &io_cfg, &io_handle) != ESP_OK) {
    return false;
  }

  sh8601_vendor_config_t vendor_cfg = {};
  vendor_cfg.init_cmds = lcd_init_cmds;
  vendor_cfg.init_cmds_size = sizeof(lcd_init_cmds) / sizeof(lcd_init_cmds[0]);
  vendor_cfg.flags.use_qspi_interface = 1;

  esp_lcd_panel_dev_config_t panel_cfg = {};
  panel_cfg.reset_gpio_num = LCD_RST_PIN;
  panel_cfg.rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB;
  panel_cfg.bits_per_pixel = 16;
  panel_cfg.vendor_config = &vendor_cfg;
  if (esp_lcd_new_panel_sh8601(io_handle, &panel_cfg, &panel_handle) != ESP_OK) {
    return false;
  }

  if (esp_lcd_panel_reset(panel_handle) != ESP_OK) return false;
  if (esp_lcd_panel_init(panel_handle) != ESP_OK) return false;
  if (esp_lcd_panel_set_gap(panel_handle, LCD_X_GAP, LCD_Y_GAP) != ESP_OK) return false;

  if (s_prefs.begin("amoled", false)) {
    s_prefs_ready = true;
    uint8_t saved = s_prefs.getUChar("bright", 85);
    if (saved < 10) saved = 10;
    if (saved > 100) saved = 100;
    current_brightness = saved;

    uint8_t saved_act = s_prefs.getUChar("bat_act", 0);
    if (saved_act >= 8 && saved_act <= 90) {
      s_drain_act_pph = (float)saved_act;
      s_act_cal = true;
    }
    uint8_t saved_slp = s_prefs.getUChar("bat_slp", 0);
    if (saved_slp >= 2 && saved_slp <= 100) {
      s_drain_slp_pph = (float)saved_slp * 0.25f;
      s_slp_cal = true;
    }
  }
  apply_brightness_hw(current_brightness);
  return true;
}

bool bsp_init(void) {
  init_gpio_and_adc();
  if (!init_i2c_and_touch()) {
    return false;
  }
  if (!init_display()) {
    return false;
  }
  // Prime initial filtered battery reading and drop default 240->80 MHz to save power
  bsp_batt_get_mv();
#ifdef CONFIG_PM_ENABLE
  const gpio_num_t keep_pins[] = {
    LCD_RST_PIN, LCD_CS_PIN, TP_RST_PIN, TP_INT_PIN,
    BOOT_BTN_PIN, BAT_STAT_PIN, CODEC_LDO_EN_PIN, CODEC_NS415_PA_PIN, BAT_LED_PIN
  };
  for (gpio_num_t pin : keep_pins) {
    gpio_sleep_sel_dis(pin);
  }
  gpio_wakeup_enable(TP_INT_PIN, GPIO_INTR_LOW_LEVEL);
  gpio_wakeup_enable(BOOT_BTN_PIN, GPIO_INTR_LOW_LEVEL);
  esp_sleep_enable_gpio_wakeup();
  esp_pm_lock_create(ESP_PM_APB_FREQ_MAX, 0, "ui_cpu", &s_pm_cpu_lock);
  esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "usb_guard", &s_pm_no_ls_lock);
  if (s_pm_no_ls_lock) {
    esp_pm_lock_acquire(s_pm_no_ls_lock);
    s_pm_no_ls_held = true;
  }
  esp_pm_config_t pm_cfg = {};
  pm_cfg.max_freq_mhz = 80;
  pm_cfg.min_freq_mhz = 40;
  pm_cfg.light_sleep_enable = true;
  s_pm_active = (esp_pm_configure(&pm_cfg) == ESP_OK);
#ifdef CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  if (s_pm_active) {
    esp_pm_sleep_cbs_register_config_t cbs = {};
    cbs.exit_cb = on_ls_exit_cb;
    esp_pm_light_sleep_register_cbs(&cbs);
    s_ls_win_ts_prev = esp_timer_get_time();
  }
#endif
#else
  setCpuFrequencyMhz(80);
#endif
  return true;
}

void bsp_display_sync_controls(void) {
  if (!panel_handle || !io_handle) return;
  apply_display_controls_if_needed();
}

uint64_t bsp_display_render_rect(int16_t x0, int16_t y0, int16_t x1, int16_t y1,
                                 BspStripDrawCb cb, void *ctx) {
  if (!panel_handle || !io_handle || !dma_sem) return 0;
  apply_display_controls_if_needed();
  if (s_applied_mode == DisplayPowerMode::PANEL_OFF || !cb || x1 <= x0 || y1 <= y0) {
    return 0;
  }

  if (x0 < 0) x0 = 0;
  if (y0 < 0) y0 = 0;
  if (x1 > LCD_WIDTH) x1 = LCD_WIDTH;
  if (y1 > LCD_HEIGHT) y1 = LCD_HEIGHT;
  x0 &= ~1;
  y0 &= ~1;
  x1 = (x1 + 1) & ~1;
  y1 = (y1 + 1) & ~1;
  if (x1 > LCD_WIDTH) x1 = LCD_WIDTH;
  if (y1 > LCD_HEIGHT) y1 = LCD_HEIGHT;
  if (x1 <= x0 || y1 <= y0) return 0;

  int req_w = x1 - x0;
  int max_h = (int)(DMA_BUF_PIXELS / (size_t)req_w);
  if (max_h > 64) max_h = 64;
  max_h &= ~1;
  if (max_h < 2) max_h = 2;

  uint64_t cpu_draw_us = 0;
  int buf_idx = 0;
  for (int y = y0; y < y1; ) {
    int h = (y + max_h <= y1) ? max_h : (y1 - y);
    int16_t sx0 = LCD_WIDTH;
    int16_t sx1 = 0;
    for (int r = y; r < y + h; ++r) {
      if (s_circ_x0[r] < sx0) sx0 = s_circ_x0[r];
      if (s_circ_x1[r] > sx1) sx1 = s_circ_x1[r];
    }
    if (sx0 < x0) sx0 = x0;
    if (sx1 > x1) sx1 = x1;
    sx0 &= ~1;
    sx1 = (sx1 + 1) & ~1;
    if (sx1 > LCD_WIDTH) sx1 = LCD_WIDTH;
    if (sx1 <= sx0) {
      y += h;
      continue;
    }
    int w = sx1 - sx0;
    while ((size_t)w * (size_t)h > DMA_BUF_PIXELS && h > 2) {
      h -= 2;
    }

    xSemaphoreTake(dma_sem, portMAX_DELAY);
    uint16_t *dst = dma_buf[buf_idx];
    int64_t td0 = esp_timer_get_time();
    memset(dst, 0, (size_t)w * (size_t)h * sizeof(uint16_t));
    cb(dst, sx0, (int16_t)y, (int16_t)w, (int16_t)h, ctx);
    cpu_draw_us += (uint64_t)(esp_timer_get_time() - td0);

    esp_err_t err = esp_lcd_panel_draw_bitmap(panel_handle, sx0, y, sx1, y + h, dst);
    if (err == ESP_OK) {
      s_perf_spi_bytes += (uint32_t)w * (uint32_t)h * sizeof(uint16_t);
      buf_idx ^= 1;
    } else {
      xSemaphoreGive(dma_sem);
    }
    y += h;
  }

  // Wait for both ping-pong DMA slots so SPI bus is idle before returning.
  xSemaphoreTake(dma_sem, portMAX_DELAY);
  xSemaphoreTake(dma_sem, portMAX_DELAY);
  xSemaphoreGive(dma_sem);
  xSemaphoreGive(dma_sem);
  return cpu_draw_us;
}

void bsp_set_brightness(uint8_t percent) {
  if (percent < 10) percent = 10;
  if (percent > 100) percent = 100;
  if (percent != current_brightness) {
    current_brightness = percent;
    s_brightness_dirty = true;
    s_nvs_dirty = true;
    s_bright_change_ms = millis();
  }
}

uint8_t bsp_get_brightness(void) {
  return current_brightness;
}

void bsp_set_display_power(DisplayPowerMode mode) {
  if (s_disp_mode != mode) {
    s_disp_mode = mode;
    s_disp_mode_dirty = true;
    if (mode == DisplayPowerMode::ON && s_touch_int_sem) {
      xSemaphoreGive(s_touch_int_sem);
    }
  }
}

void bsp_set_idle_dim(bool dim) {
  if (s_idle_dim != dim) {
    s_idle_dim = dim;
    s_brightness_dirty = true;
  }
}

bool bsp_is_idle_dim(void) {
  return s_idle_dim;
}

uint32_t bsp_perf_take_spi_bytes(void) {
  uint32_t v = s_perf_spi_bytes;
  s_perf_spi_bytes = 0;
  return v;
}

DisplayPowerMode bsp_get_display_power(void) {
  return s_disp_mode;
}

void bsp_set_low_power_cpu(bool low_power) {
#ifdef CONFIG_PM_ENABLE
  if (!s_pm_cpu_lock) return;
  if (!low_power && !s_pm_cpu_held) {
    esp_pm_lock_acquire(s_pm_cpu_lock);
    s_pm_cpu_held = true;
  } else if (low_power && s_pm_cpu_held) {
    esp_pm_lock_release(s_pm_cpu_lock);
    s_pm_cpu_held = false;
  }
#else
  uint32_t target = low_power ? 40 : 80;
  if (getCpuFrequencyMhz() != target) {
    setCpuFrequencyMhz(target);
  }
#endif
}

bool bsp_pm_is_enabled(void) {
#ifdef CONFIG_PM_ENABLE
  return s_pm_active;
#else
  return false;
#endif
}

bool bsp_pm_ls_armed(void) {
#ifdef CONFIG_PM_ENABLE
  return s_pm_active && !s_pm_no_ls_held;
#else
  return false;
#endif
}

void bsp_register_loop_task(void *task_handle) {
  s_loop_task = (TaskHandle_t)task_handle;
}

void bsp_wake_loop(void) {
  if (s_loop_task != nullptr) {
    xTaskNotifyGive(s_loop_task);
  }
}

bool bsp_usb_connected(void) {
#ifdef CONFIG_PM_ENABLE
  return usb_serial_jtag_is_connected();
#else
  return true;
#endif
}

uint8_t bsp_pm_sleep_pct(void) {
#ifdef CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  return s_ls_pct;
#else
  return 0;
#endif
}

uint32_t bsp_pm_sleep_count(void) {
#ifdef CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  return s_ls_cnt;
#else
  return 0;
#endif
}

uint64_t bsp_pm_sleep_us(void) {
#ifdef CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  return s_ls_acc_us;
#else
  return 0;
#endif
}

void bsp_pm_dump_diagnostics(void) {
#ifdef CONFIG_PM_ENABLE
  printf("[PM] active=%d usb=%d ls_armed=%d ls_cnt=%lu slp=%u%%\n",
         s_pm_active ? 1 : 0,
         usb_serial_jtag_is_connected() ? 1 : 0,
         bsp_pm_ls_armed() ? 1 : 0,
         (unsigned long)bsp_pm_sleep_count(),
         (unsigned)bsp_pm_sleep_pct());
  esp_pm_dump_locks(stdout);
  fflush(stdout);
#else
  Serial.println("[PM] disabled");
#endif
}

static float effective_drain_pph(void) {
  float act = s_drain_act_pph * (0.75f + 0.50f * ((float)current_brightness / 100.0f));
  float mixed = 0.12f * act + 0.88f * s_drain_slp_pph;
  if (mixed < 0.5f) mixed = 0.5f;
  if (mixed > 90.0f) mixed = 90.0f;
  return mixed;
}

static void service_batt_estimator(uint32_t now_ms) {
  if (now_ms - s_last_est_svc_ms < 5000UL) return;
  uint32_t step_ms = now_ms - s_last_est_svc_ms;
  if (step_ms > 15000UL) step_ms = 5000UL;
  s_last_est_svc_ms = now_ms;

  PowerState ps = bsp_batt_get_power_state();
  uint8_t pct = bsp_batt_get_percent();
  if (ps == PowerState::USB_ONLY || ps == PowerState::CHARGING) {
    s_anchor_valid = false;
    s_bat_enter_ms = 0;
    s_est_on_ms = 0;
    s_est_off_ms = 0;
    return;
  }
  if (s_bat_enter_ms == 0) {
    s_bat_enter_ms = now_ms;
    return;
  }
  if (now_ms - s_bat_enter_ms < 30000UL) return;
  if (!s_anchor_valid) {
    s_anchor_valid = true;
    s_anchor_pct = pct;
    s_anchor_ms = now_ms;
    s_est_on_ms = 0;
    s_est_off_ms = 0;
    return;
  }
  if (s_disp_mode != DisplayPowerMode::PANEL_OFF) {
    s_est_on_ms += step_ms;
  } else {
    s_est_off_ms += step_ms;
  }
  if (pct > s_anchor_pct) {
    s_anchor_pct = pct;
    s_anchor_ms = now_ms;
    s_est_on_ms = 0;
    s_est_off_ms = 0;
    return;
  }

  uint32_t dt = now_ms - s_anchor_ms;
  uint8_t drop = (uint8_t)(s_anchor_pct - pct);
  uint32_t tot_m = s_est_on_ms + s_est_off_ms;
  if (drop >= 2 && tot_m > 0) {
    float on_frac = (float)s_est_on_ms / (float)tot_m;
    if (dt >= 600000UL && drop >= 3 && on_frac >= 0.60f) {
      float inst = (float)drop * 3600000.0f / (float)dt;
      if (inst < 8.0f) inst = 8.0f;
      if (inst > 90.0f) inst = 90.0f;
      s_drain_act_pph = s_act_cal ? (s_drain_act_pph * 0.70f + inst * 0.30f) : inst;
      s_act_cal = true;
      if (s_prefs_ready) {
        s_prefs.putUChar("bat_act", (uint8_t)(s_drain_act_pph + 0.5f));
      }
      s_anchor_pct = pct;
      s_anchor_ms = now_ms;
      s_est_on_ms = 0;
      s_est_off_ms = 0;
    } else if (dt >= 900000UL && drop >= 2 && on_frac <= 0.20f) {
      float inst = (float)drop * 3600000.0f / (float)dt;
      if (inst < 0.5f) inst = 0.5f;
      if (inst > 25.0f) inst = 25.0f;
      s_drain_slp_pph = s_slp_cal ? (s_drain_slp_pph * 0.65f + inst * 0.35f) : inst;
      s_slp_cal = true;
      if (s_prefs_ready) {
        uint8_t q = (uint8_t)(s_drain_slp_pph * 4.0f + 0.5f);
        if (q < 2) q = 2;
        if (q > 100) q = 100;
        s_prefs.putUChar("bat_slp", q);
      }
      s_anchor_pct = pct;
      s_anchor_ms = now_ms;
      s_est_on_ms = 0;
      s_est_off_ms = 0;
    } else if (dt >= 1800000UL) {
      s_anchor_pct = pct;
      s_anchor_ms = now_ms;
      s_est_on_ms = 0;
      s_est_off_ms = 0;
    }
  }
}

void bsp_service_persistence(uint32_t now_ms) {
#ifdef CONFIG_PM_ENABLE
  if (s_pm_no_ls_lock) {
    bool keep_awake_for_usb = (now_ms < 10000UL) || usb_serial_jtag_is_connected();
    if (keep_awake_for_usb && !s_pm_no_ls_held) {
      esp_pm_lock_acquire(s_pm_no_ls_lock);
      s_pm_no_ls_held = true;
    } else if (!keep_awake_for_usb && s_pm_no_ls_held) {
      esp_pm_lock_release(s_pm_no_ls_lock);
      s_pm_no_ls_held = false;
    }
  }
#endif
#ifdef CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  int64_t now_us = esp_timer_get_time();
  if (now_us - s_ls_win_ts_prev >= 10000000LL) {
    uint64_t cur_acc = s_ls_acc_us;
    uint64_t delta_sleep = cur_acc - s_ls_win_acc_prev;
    int64_t delta_wall = now_us - s_ls_win_ts_prev;
    s_ls_win_acc_prev = cur_acc;
    s_ls_win_ts_prev = now_us;
    if (delta_wall > 0) {
      uint32_t pct = (uint32_t)((delta_sleep * 100ULL) / (uint64_t)delta_wall);
      if (pct > 100) pct = 100;
      s_ls_pct = (uint8_t)pct;
    }
  }
#endif
  if (s_nvs_dirty && s_prefs_ready && (now_ms - s_bright_change_ms >= 600)) {
    s_nvs_dirty = false;
    s_prefs.putUChar("bright", current_brightness);
  }
  bool night_now = is_night_cap_active();
  if (night_now != s_last_night_cap) {
    s_last_night_cap = night_now;
    s_brightness_dirty = true;
  }
  service_batt_estimator(now_ms);
}

uint8_t bsp_nvs_get_u8(const char *key, uint8_t default_val) {
  if (!s_prefs_ready || !key) return default_val;
  return s_prefs.getUChar(key, default_val);
}

void bsp_nvs_set_u8(const char *key, uint8_t val) {
  if (!s_prefs_ready || !key) return;
  s_prefs.putUChar(key, val);
}

void bsp_touch_consume(TouchState &out) {
  portENTER_CRITICAL(&s_touch_mux);
  out = s_touch_shared;
  s_touch_shared.tapped = false;
  s_touch_shared.swipe_dir = 0;
  portEXIT_CRITICAL(&s_touch_mux);
}

uint16_t bsp_batt_get_mv(void) {
  static uint32_t last_sample_ms = 0;
  static float ema_mv = 0.0f;
  static bool has_ema = false;

  if (!adc1_handle) return 0;

  uint32_t now = millis();
  uint32_t interval_ms = (s_disp_mode == DisplayPowerMode::PANEL_OFF) ? 30000UL : 3000UL;
  if (!has_ema || (now - last_sample_ms >= interval_ms)) {
    last_sample_ms = now;
    int32_t sum = 0;
    int valid = 0;
    for (int i = 0; i < 16; ++i) {
      int raw = 0;
      if (adc_oneshot_read(adc1_handle, BAT_ADC_CHANNEL, &raw) == ESP_OK) {
        sum += raw;
        valid++;
      }
    }
    if (valid > 0) {
      int avg_raw = (int)(sum / valid);
      int mv = 0;
      uint16_t sample_mv = 0;
      if (adc_cali_ok && adc_cali_raw_to_voltage(cali_handle, avg_raw, &mv) == ESP_OK) {
        sample_mv = (uint16_t)(mv * 2);
      } else {
        sample_mv = (uint16_t)((avg_raw * 3300 / 4095) * 2);
      }
      if (!has_ema) {
        ema_mv = (float)sample_mv;
        has_ema = true;
      } else {
        ema_mv = ema_mv * 0.75f + (float)sample_mv * 0.25f;
      }
    }
  }
  return (uint16_t)(ema_mv + 0.5f);
}

static uint8_t raw_mv_to_pct(uint16_t mv, bool charging) {
  uint16_t raw_mv = mv;
  if (charging && mv > 3400) {
    uint16_t comp = 75;
    if (mv >= 4185) {
      comp = 20;
    } else if (mv > 4050) {
      comp = (uint16_t)(75 - (uint32_t)(mv - 4050) * 55 / (4185 - 4050));
    }
    mv = (uint16_t)(mv - comp);
  }
  static const struct { uint16_t mv; uint8_t pct; } CURVE[] = {
    { 4110, 100 },
    { 4050,  95 },
    { 3970,  85 },
    { 3890,  72 },
    { 3810,  56 },
    { 3750,  40 },
    { 3690,  22 },
    { 3600,   8 },
    { 3350,   0 }
  };
  uint8_t pct = 0;
  constexpr size_t N = sizeof(CURVE) / sizeof(CURVE[0]);
  if (mv >= CURVE[0].mv) {
    pct = 100;
  } else if (mv <= CURVE[N - 1].mv) {
    pct = 0;
  } else {
    for (size_t i = 0; i + 1 < N; ++i) {
      if (mv >= CURVE[i + 1].mv) {
        uint16_t hi_mv = CURVE[i].mv, lo_mv = CURVE[i + 1].mv;
        uint8_t hi_p = CURVE[i].pct, lo_p = CURVE[i + 1].pct;
        pct = (uint8_t)(lo_p + (uint32_t)(mv - lo_mv) * (hi_p - lo_p) / (hi_mv - lo_mv));
        break;
      }
    }
  }
  if (charging && pct == 100 && raw_mv < 4175) {
    pct = 99;
  }
  return pct;
}

uint8_t bsp_batt_get_percent(void) {
  uint16_t mv = bsp_batt_get_mv();
  if (mv < 2500) return 0;

  bool chg = bsp_batt_is_charging();
  uint8_t raw = raw_mv_to_pct(mv, chg);
  uint32_t now = millis();

  if (!s_pct_init) {
    s_filt_pct = raw;
    s_last_pct_chg = chg;
    s_last_pct_step_ms = now;
    s_pct_init = true;
    return s_filt_pct;
  }

  if (chg != s_last_pct_chg) {
    s_last_pct_chg = chg;
    s_last_pct_step_ms = now;
  }

  if (chg) {
    if (raw > s_filt_pct) {
      if (raw >= s_filt_pct + 10) {
        s_filt_pct = (uint8_t)(s_filt_pct + (raw - s_filt_pct) / 2);
        s_last_pct_step_ms = now;
      } else if (now - s_last_pct_step_ms >= 10000UL) {
        s_filt_pct++;
        s_last_pct_step_ms = now;
      }
    }
  } else {
    if (raw < s_filt_pct) {
      if (s_filt_pct >= raw + 12 && (now - s_last_pct_step_ms) >= 10000UL) {
        s_filt_pct = (s_filt_pct >= 2) ? (uint8_t)(s_filt_pct - 2) : 0;
        s_last_pct_step_ms = now;
      } else if (now - s_last_pct_step_ms >= 20000UL) {
        s_filt_pct--;
        s_last_pct_step_ms = now;
      }
    }
  }
  return s_filt_pct;
}

PowerState bsp_batt_get_power_state(void) {
  uint16_t mv = bsp_batt_get_mv();
  if (mv < 2500) return PowerState::USB_ONLY;
  if (bsp_batt_is_charging()) return PowerState::CHARGING;
  if (mv >= 4110) return PowerState::FULL;
  return PowerState::BATTERY;
}

bool bsp_batt_is_charging(void) {
  static bool init = false;
  static bool debounced = false;
  static bool last_raw = false;
  static uint32_t change_ms = 0;
  bool raw = (gpio_get_level(BAT_STAT_PIN) == 0);
  uint32_t now = millis();
  if (!init) {
    init = true;
    debounced = raw;
    last_raw = raw;
    change_ms = now;
  } else if (raw != last_raw) {
    last_raw = raw;
    change_ms = now;
  } else if (debounced != raw && (now - change_ms) >= 250UL) {
    debounced = raw;
  }
  return debounced;
}

uint16_t bsp_batt_est_minutes(void) {
  PowerState ps = bsp_batt_get_power_state();
  if (ps == PowerState::USB_ONLY || ps == PowerState::CHARGING) return 0;
  uint8_t pct = bsp_batt_get_percent();
  if (pct == 0) return 0;
  uint32_t mins = (uint32_t)((float)pct * 60.0f / effective_drain_pph() + 0.5f);
  if (mins < 1) mins = 1;
  if (mins > 5999) mins = 5999;
  return (uint16_t)mins;
}

uint8_t bsp_batt_get_drain_pph(void) {
  return (uint8_t)(effective_drain_pph() + 0.5f);
}

uint8_t bsp_batt_get_active_drain_pph(void) {
  return (uint8_t)(s_drain_act_pph + 0.5f);
}

uint8_t bsp_batt_get_sleep_drain_pph(void) {
  return (uint8_t)(s_drain_slp_pph + 0.5f);
}

int8_t bsp_chip_temp_c(void) {
  static uint32_t last_ms = 0;
  static int8_t cached = 0;
  static bool has_temp = false;
  uint32_t now = millis();
  if (has_temp && s_disp_mode == DisplayPowerMode::PANEL_OFF) {
    return cached;
  }
  if (!has_temp || (now - last_ms >= 5000UL)) {
    last_ms = now;
    float tc = temperatureRead();
    if (tc < -40.0f) tc = -40.0f;
    if (tc > 125.0f) tc = 125.0f;
    cached = (int8_t)(tc + 0.5f);
    has_temp = true;
  }
  return cached;
}

void bsp_led_set(bool on) {
  gpio_config_t led_cfg = {};
  led_cfg.pin_bit_mask = (1ULL << BAT_LED_PIN);
  led_cfg.pull_up_en = GPIO_PULLUP_DISABLE;
  led_cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
  if (on) {
    led_cfg.mode = GPIO_MODE_OUTPUT;
    gpio_config(&led_cfg);
    gpio_set_level(BAT_LED_PIN, 1);
  } else {
    // True high-Z off state regardless of active-HIGH or active-LOW LED wiring
    led_cfg.mode = GPIO_MODE_DISABLE;
    gpio_config(&led_cfg);
  }
}

bool bsp_boot_button_pressed(void) {
  return gpio_get_level(BOOT_BTN_PIN) == 0;
}

void bsp_enter_deep_sleep(void) {
  if (s_nvs_dirty && s_prefs_ready) {
    s_nvs_dirty = false;
    s_prefs.putUChar("bright", current_brightness);
  }
  bsp_led_set(false);
  gpio_set_level(CODEC_NS415_PA_PIN, 0);
  gpio_set_level(CODEC_LDO_EN_PIN, 0);
  if (panel_handle && io_handle) {
    esp_lcd_panel_disp_on_off(panel_handle, false);
    vTaskDelay(pdMS_TO_TICKS(10));
    uint32_t slpin_cmd = (0x02UL << 24) | (0x10UL << 8);
    esp_lcd_panel_io_tx_param(io_handle, slpin_cmd, nullptr, 0);
  }
  if (Serial.availableForWrite() >= 48) {
    Serial.println("[AMOLED] Entering Deep Sleep (press BOOT to wake)");
    Serial.flush();
  }
  delay(50);
  rtc_gpio_pullup_en(BOOT_BTN_PIN);
  rtc_gpio_pulldown_dis(BOOT_BTN_PIN);
  esp_sleep_enable_ext0_wakeup(BOOT_BTN_PIN, 0);
  esp_deep_sleep_start();
}

i2c_master_bus_handle_t bsp_get_i2c_bus(void) {
  return i2c_bus;
}

void bsp_i2c_scan(void) {
  if (!i2c_bus) return;
  int found = 0;
  bool has_imu = false;
  bool has_rtc = false;

  for (uint16_t addr = 0x08; addr <= 0x77; ++addr) {
    if (i2c_master_probe(i2c_bus, addr, 10) == ESP_OK) {
      const char *name = "UNKNOWN";
      switch (addr) {
        case 0x15: name = "CST820_TOUCH"; break;
        case 0x18: name = "ES8311_DAC"; break;
        case 0x40:
        case 0x41: name = "ES7210_ADC"; break;
        case 0x51: name = "PCF85063_RTC"; has_rtc = true; break;
        case 0x6A:
        case 0x6B: name = "QMI8658_IMU"; has_imu = true; break;
        default: break;
      }
      Serial.printf("[I2C] 0x%02X (%s)\n", (unsigned)addr, name);
      found++;
    }
  }
  Serial.printf("[I2C] Scan done: %d devices | IMU=%s RTC=%s\n",
                found, has_imu ? "YES" : "NO", has_rtc ? "YES" : "NO");
}

static void set_rtc_tm(struct tm &t) {
  time_t epoch = mktime(&t);
  if (epoch >= 0) {
    struct timeval tv = { epoch, 0 };
    settimeofday(&tv, nullptr);
  }
}

void bsp_datetime_set(uint16_t year, uint8_t month, uint8_t day, uint8_t hh, uint8_t mm, uint8_t ss) {
  struct tm t = {};
  t.tm_year = (year >= 2020) ? (int)(year - 1900) : 126;
  t.tm_mon = month % 12;
  t.tm_mday = (day >= 1 && day <= 31) ? day : 1;
  t.tm_hour = hh % 24;
  t.tm_min = mm % 60;
  t.tm_sec = ss % 60;
  t.tm_isdst = 0;
  set_rtc_tm(t);
  s_rtc_time_valid = true;
  s_rtc_date_valid = true;
}

void bsp_time_set(uint8_t hh, uint8_t mm, uint8_t ss) {
  time_t now = time(nullptr);
  struct tm t = {};
  localtime_r(&now, &t);
  if (t.tm_year < 120) {
    t.tm_year = 126;
    t.tm_mon = 0;
    t.tm_mday = 1;
  }
  t.tm_hour = hh % 24;
  t.tm_min = mm % 60;
  t.tm_sec = ss % 60;
  t.tm_isdst = 0;
  set_rtc_tm(t);
  s_rtc_time_valid = true;
}

void bsp_time_init_from_str(const char *hhmmss) {
  if (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_UNDEFINED && s_rtc_time_valid) {
    return;
  }
  unsigned h = 12, m = 0, s = 0;
  if (hhmmss && sscanf(hhmmss, "%u:%u:%u", &h, &m, &s) == 3) {
    struct tm t = {};
    t.tm_year = 126;
    t.tm_mon = 0;
    t.tm_mday = 1;
    t.tm_hour = h % 24;
    t.tm_min = m % 60;
    t.tm_sec = s % 60;
    t.tm_isdst = 0;
    set_rtc_tm(t);
  }
  s_rtc_time_valid = false;
  s_rtc_date_valid = false;
}

void bsp_time_get(uint8_t &hh, uint8_t &mm, uint8_t &ss) {
  time_t now = time(nullptr);
  struct tm t = {};
  localtime_r(&now, &t);
  hh = (uint8_t)t.tm_hour;
  mm = (uint8_t)t.tm_min;
  ss = (uint8_t)t.tm_sec;
}

bool bsp_time_is_valid(void) {
  return s_rtc_time_valid;
}

void bsp_date_set(uint8_t dow, uint8_t day, uint8_t month) {
  (void)dow;
  time_t now = time(nullptr);
  struct tm t = {};
  localtime_r(&now, &t);
  if (t.tm_year < 120) {
    t.tm_year = 126;
  }
  t.tm_mon = month % 12;
  t.tm_mday = (day >= 1 && day <= 31) ? day : 1;
  t.tm_isdst = 0;
  set_rtc_tm(t);
  s_rtc_date_valid = true;
}

bool bsp_date_get(uint8_t &dow, uint8_t &day, uint8_t &month) {
  if (!s_rtc_date_valid) return false;
  time_t now = time(nullptr);
  struct tm t = {};
  localtime_r(&now, &t);
  dow = (uint8_t)(t.tm_wday % 7);
  day = (uint8_t)t.tm_mday;
  month = (uint8_t)(t.tm_mon % 12);
  return true;
}
