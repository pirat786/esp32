#include <Arduino.h>
#include <esp_system.h>
#include <esp_timer.h>
#include "board_config.h"
#include "bsp_hw.h"
#include "gfx_canvas.h"
#include "app_ui.h"
#include "ble_notify.h"
#include "bsp_audio.h"
#include "pwr_log.h"

static GfxCanvas *g_canvas = nullptr;
static AppUI g_app;

struct StripRenderCtx {
  RenderPlan plan;
  uint32_t now;
};

static void stripDrawTrampoline(uint16_t *buf, int16_t wx, int16_t wy, int16_t ww, int16_t wh, void *ctx_ptr) {
  StripRenderCtx *ctx = static_cast<StripRenderCtx *>(ctx_ptr);
  g_canvas->setWindow(buf, wx, wy, ww, wh, true);
  g_app.drawPlan(*g_canvas, ctx->plan, ctx->now);
}

static uint32_t g_last_frame_ms = 0;
static uint32_t g_last_fps_ms = 0;
static uint32_t g_last_log_ms = 0;
static uint32_t g_fps_frames = 0;
static float g_fps = 0.0f;
static uint64_t g_perf_busy_us = 0;
static uint64_t g_perf_render_us = 0;
static uint32_t g_perf_render_cnt = 0;

static const char *resetReasonStr(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:   return "PWR";
    case ESP_RST_SW:        return "SW";
    case ESP_RST_PANIC:     return "PANIC";
    case ESP_RST_INT_WDT:   return "INT_WDT";
    case ESP_RST_TASK_WDT:  return "TASK_WDT";
    case ESP_RST_WDT:       return "WDT";
    case ESP_RST_DEEPSLEEP: return "DEEPSLP";
    case ESP_RST_BROWNOUT:  return "BROWNOUT";
    case ESP_RST_USB:       return "USB";
    default:                return "OTH";
  }
}

static const char *powerStateStr(PowerState s) {
  switch (s) {
    case PowerState::USB_ONLY: return "USB";
    case PowerState::CHARGING: return "CHG";
    case PowerState::FULL:     return "FULL";
    case PowerState::BATTERY:  return "BAT";
    default:                   return "?";
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println("[AMOLED] Initializing Waveshare ESP32-S3-Touch-AMOLED-1.43C...");
  bsp_register_loop_task((void *)xTaskGetCurrentTaskHandle());
  if (!bsp_init()) {
    Serial.println("[AMOLED] ERROR: bsp_init() failed!");
    while (true) {
      delay(1000);
    }
  }

  g_canvas = new GfxCanvas(nullptr, LCD_WIDTH, LCD_HEIGHT);
  g_app.init();
  bsp_time_init_from_str(__TIME__);
  pwr_log_init((uint8_t)esp_reset_reason());

  bool audio_ok = audio_init();
  Serial.printf("[AUDIO] %s\n", audio_ok ? "ES8311 OK" : "FAIL");
  bsp_i2c_scan();
  if (audio_ok) {
    audio_play(SoundId::BOOT);
  }

  ble_init();

  Serial.printf("[PM] DFS(40-80MHz) + AutoLightSleep + BLE ModemSleep: %s\n",
                bsp_pm_is_enabled() ? "OK" : "OFF");

  uint8_t hh = 0, mm = 0, ss = 0;
  bsp_time_get(hh, mm, ss);
  Serial.printf("[AMOLED] Boot OK | Rst=%s | SlpIdx=%u | Flash: %u MB | SRAM: %u KB free | Bat: %u mV (%u%%, %s) | Bright: %u%% | Time: %02u:%02u:%02u\n",
                resetReasonStr(esp_reset_reason()),
                (unsigned)g_app.sleepIdx(),
                (unsigned)(ESP.getFlashChipSize() / (1024 * 1024)),
                (unsigned)(ESP.getFreeHeap() / 1024),
                bsp_batt_get_mv(),
                bsp_batt_get_percent(),
                powerStateStr(bsp_batt_get_power_state()),
                bsp_get_brightness(),
                hh, mm, ss);

  g_last_frame_ms = millis();
  g_last_fps_ms = g_last_frame_ms;
  g_last_log_ms = g_last_frame_ms;
}

static void pollSerialCommands() {
  static char buf[32];
  static uint8_t len = 0;

  while (Serial.available() > 0) {
    char c = (char)Serial.read();
    if (c == '\r' || c == '\n') {
      if (len > 0) {
        buf[len] = '\0';
        unsigned h = 0, m = 0, s = 0;
        if (strcmp(buf, "BEEP") == 0) {
          if (audio_is_enabled()) {
            audio_play(SoundId::TIMER_ALARM);
            if (Serial.availableForWrite() >= 32) {
              Serial.println("[AUDIO] Beep test");
            }
          } else if (Serial.availableForWrite() >= 32) {
            Serial.println("[AUDIO] Muted");
          }
        } else if (strcmp(buf, "PM") == 0) {
          bsp_pm_dump_diagnostics();
        } else if (strcmp(buf, "LOG") == 0) {
          pwr_log_dump();
        } else if (strcmp(buf, "LOGCLR") == 0) {
          pwr_log_clear();
        } else if (sscanf(buf, "TIME=%u:%u:%u", &h, &m, &s) == 3) {
          bsp_time_set((uint8_t)h, (uint8_t)m, (uint8_t)s);
          if (Serial.availableForWrite() >= 48) {
            Serial.printf("[AMOLED] Time synced: %02u:%02u:%02u\n", h % 24, m % 60, s % 60);
          }
        }
        len = 0;
      }
    } else if (len < sizeof(buf) - 1) {
      buf[len++] = c;
    }
  }
}

void loop() {
  int64_t t0_us = esp_timer_get_time();
  uint32_t now = millis();
  float dt = (float)(now - g_last_frame_ms) / 1000.0f;
  if (dt > 0.1f) dt = 0.1f;
  g_last_frame_ms = now;

  pollSerialCommands();
  bsp_service_persistence(now);
  ble_loop(now, bsp_batt_get_percent(), bsp_batt_is_charging());

  TouchState touch = {};
  bsp_touch_consume(touch);
  bool boot_btn = bsp_boot_button_pressed();

  g_app.update(dt, now, touch, boot_btn);
  pwr_log_tick(now, g_app.powerModeCode(), ble_is_connected());
  RenderPlan plan = g_app.planRender(*g_canvas, now);
  if (plan.pass == RenderPass::NONE || plan.rect.empty()) {
    bsp_display_sync_controls();
  } else {
    StripRenderCtx ctx = { plan, now };
    uint64_t draw_us = bsp_display_render_rect(plan.rect.x0, plan.rect.y0, plan.rect.x1, plan.rect.y1,
                                               stripDrawTrampoline, &ctx);
    g_perf_render_us += draw_us;
    g_perf_render_cnt++;
  }

  g_fps_frames++;
  if (now - g_last_fps_ms >= 500) {
    g_fps = (float)g_fps_frames * 1000.0f / (float)(now - g_last_fps_ms);
    g_fps_frames = 0;
    g_last_fps_ms = now;
  }

  g_perf_busy_us += (uint64_t)(esp_timer_get_time() - t0_us);

  uint32_t log_dt_ms = now - g_last_log_ms;
  if (log_dt_ms >= 2000) {
    g_last_log_ms = now;
    uint32_t spi_bytes = bsp_perf_take_spi_bytes();
    float spi_kbps = (float)spi_bytes / (float)log_dt_ms;
    unsigned long avg_rend_us = (g_perf_render_cnt > 0) ? (unsigned long)(g_perf_render_us / g_perf_render_cnt) : 0UL;
    float act_pct = (float)g_perf_busy_us * 100.0f / ((float)log_dt_ms * 1000.0f);
    g_perf_busy_us = 0;
    g_perf_render_us = 0;
    g_perf_render_cnt = 0;

    if (bsp_usb_connected() && Serial.availableForWrite() >= 96) {
      uint8_t hh = 0, mm = 0, ss = 0;
      bsp_time_get(hh, mm, ss);
      const char *ble_st = ble_is_chronos_ready() ? "CHRONOS" : (ble_is_connected() ? "RAW" : "ADV");
      Serial.printf("[AMOLED] Screen=%s FPS=%.1f Cpu=%u LS=%u Slp=%u%% Temp=%dC Dim=%u SPI=%.1fKB/s Rend=%luus Act=%.1f%% Time=%02u:%02u:%02u BLE=%s Pwr=%u Wake=%s SlpIdx=%u Bat=%umV(%u%%,%s) Drain=%u%%/h Bright=%u%%\n",
                    g_app.currentScreenName(),
                    g_fps,
                    (unsigned)getCpuFrequencyMhz(),
                    bsp_pm_ls_armed() ? 1u : 0u,
                    (unsigned)bsp_pm_sleep_pct(),
                    (int)bsp_chip_temp_c(),
                    bsp_is_idle_dim() ? 1u : 0u,
                    spi_kbps,
                    avg_rend_us,
                    act_pct,
                    hh, mm, ss,
                    ble_st,
                    (unsigned)g_app.powerModeCode(),
                    g_app.lastWakeReason(),
                    (unsigned)g_app.sleepIdx(),
                    bsp_batt_get_mv(),
                    bsp_batt_get_percent(),
                    powerStateStr(bsp_batt_get_power_state()),
                    (unsigned)bsp_batt_get_drain_pph(),
                    bsp_get_brightness());
    }
  }

  // Adaptive frame pacing without busy-waiting so FreeRTOS hits idle/low power cleanly
  uint32_t target_ms = g_app.recommendedFrameDelayMs(now);
  int64_t elapsed_ms = (esp_timer_get_time() - t0_us) / 1000LL;
  if (elapsed_ms < (int64_t)target_ms) {
    TickType_t wait_ticks = pdMS_TO_TICKS((uint32_t)(target_ms - elapsed_ms));
    if (wait_ticks == 0) wait_ticks = 1;
    ulTaskNotifyTake(pdTRUE, wait_ticks);
  } else {
    taskYIELD();
  }
}
