#include "bsp_audio.h"
#include "board_config.h"
#include "bsp_hw.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/i2s_std.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

static constexpr uint32_t AUDIO_SAMPLE_RATE = 16000;
static constexpr float TWO_PI_F = 6.2831853f;

static i2c_master_dev_handle_t s_es8311_dev = nullptr;
static i2s_chan_handle_t s_tx_chan = nullptr;
static QueueHandle_t s_sound_queue = nullptr;
static bool s_audio_ready = false;
static bool s_ldo_gated = false;
static volatile uint8_t s_vol_level = 2; // 0=OFF, 1=LOW, 2=MED, 3=HIGH
static volatile bool s_vol_dirty = false;
static constexpr uint8_t VOL_REGS[4] = { 0x00, 0x90, 0xA8, 0xBC };

static esp_err_t es8311_write_reg(uint8_t reg, uint8_t val) {
  if (!s_es8311_dev) return ESP_ERR_INVALID_STATE;
  uint8_t buf[2] = { reg, val };
  return i2c_master_transmit(s_es8311_dev, buf, sizeof(buf), 50);
}

static bool es8311_init_registers(void) {
  struct RegVal { uint8_t reg; uint8_t val; };
  static const RegVal INIT_SEQ[] = {
    { 0x44, 0x08 }, // Enhance I2C noise immunity (twice per Espressif es8311.c)
    { 0x44, 0x08 },
    { 0x01, 0x30 }, // Clock manager baseline
    { 0x02, 0x00 }, // Pre-div=1, Mult=1 (4.096 MHz MCLK -> 16 kHz)
    { 0x03, 0x10 },
    { 0x16, 0x24 },
    { 0x04, 0x10 },
    { 0x05, 0x00 },
    { 0x0B, 0x00 },
    { 0x0C, 0x00 },
    { 0x10, 0x1F }, // Analog bias / VMID
    { 0x11, 0x7F },
    { 0x00, 0x80 }, // CSM ON, Slave mode
    { 0x01, 0x3F }, // All internal clocks ON
    { 0x06, 0x03 }, // BCLK div = 4
    { 0x07, 0x00 },
    { 0x08, 0xFF }, // LRCK = 256
    { 0x09, 0x0C }, // 16-bit I2S Philips DAC input, unmuted
    { 0x13, 0x10 }, // Output driver power
    { 0x1B, 0x0A },
    { 0x1C, 0x6A },
    { 0x0E, 0x02 },
    { 0x12, 0x00 }, // Enable DAC output path
    { 0x14, 0x1A },
    { 0x0D, 0x01 }, // Power up DAC & processing
    { 0x31, 0x00 }, // Unmute DAC
    { 0x37, 0x08 },
    { 0x32, 0xB8 }, // Clear loud volume without clipping
  };

  for (size_t i = 0; i < sizeof(INIT_SEQ) / sizeof(INIT_SEQ[0]); ++i) {
    if (es8311_write_reg(INIT_SEQ[i].reg, INIT_SEQ[i].val) != ESP_OK) {
      return false;
    }
  }
  return true;
}

static void play_silence_ms(uint16_t ms) {
  int16_t zeros[256 * 2] = {};
  uint32_t remaining = (AUDIO_SAMPLE_RATE * ms) / 1000;
  while (remaining > 0) {
    uint32_t chunk = (remaining > 256) ? 256 : remaining;
    size_t written = 0;
    i2s_channel_write(s_tx_chan, zeros, chunk * 4, &written, 200);
    remaining -= chunk;
  }
}

static void play_tone(float freq_hz, uint16_t duration_ms, int16_t amp) {
  int16_t pcm[256 * 2];
  uint32_t total = (AUDIO_SAMPLE_RATE * duration_ms) / 1000;
  if (total == 0) return;

  constexpr uint32_t FADE_FRAMES = 128; // 8 ms smooth fade-in/out
  float phase = 0.0f;
  float phase_inc = TWO_PI_F * freq_hz / (float)AUDIO_SAMPLE_RATE;

  uint32_t done = 0;
  while (done < total) {
    uint32_t chunk = total - done;
    if (chunk > 256) chunk = 256;

    for (uint32_t i = 0; i < chunk; ++i) {
      uint32_t idx = done + i;
      float env = 1.0f;
      if (idx < FADE_FRAMES) {
        env = (float)idx / (float)FADE_FRAMES;
      } else if (total - idx < FADE_FRAMES) {
        env = (float)(total - idx) / (float)FADE_FRAMES;
      }
      int16_t s = (int16_t)(sinf(phase) * (float)amp * env);
      pcm[i * 2] = s;
      pcm[i * 2 + 1] = s;
      phase += phase_inc;
      if (phase >= TWO_PI_F) phase -= TWO_PI_F;
    }

    size_t written = 0;
    i2s_channel_write(s_tx_chan, pcm, chunk * 4, &written, 200);
    done += chunk;
  }
}

static void es8311_standby(void) {
  es8311_write_reg(0x12, 0x02); // Disable DAC output
  es8311_write_reg(0x0D, 0xFA); // Power down DAC & analog bias
  es8311_write_reg(0x01, 0x00); // Stop internal clocks
  es8311_write_reg(0x00, 0x00); // CSM standby
}

static void es8311_resume(void) {
  es8311_write_reg(0x00, 0x80); // CSM ON, Slave mode
  es8311_write_reg(0x01, 0x3F); // Internal clocks ON
  es8311_write_reg(0x0D, 0x01); // Power up DAC
  es8311_write_reg(0x12, 0x00); // Enable DAC output
}

static void es7210_power_down(i2c_master_bus_handle_t bus, bool quiet = false) {
  if (!bus || i2c_master_probe(bus, 0x40, 10) != ESP_OK) return;
  i2c_device_config_t dev_cfg = {};
  dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dev_cfg.scl_speed_hz = 400000;
  dev_cfg.device_address = 0x40;
  i2c_master_dev_handle_t es7210_dev = nullptr;
  if (i2c_master_bus_add_device(bus, &dev_cfg, &es7210_dev) != ESP_OK) return;

  const uint8_t regs[][2] = {
    { 0x01, 0x7F }, // Clocks off
    { 0x06, 0x04 }, // DLL power down
    { 0x4B, 0xFF }, // MIC1/2 + ADC1/2 power down
    { 0x4C, 0xFF }, // MIC3/4 + ADC3/4 power down
  };
  for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); ++i) {
    uint8_t buf[2] = { regs[i][0], regs[i][1] };
    i2c_master_transmit(es7210_dev, buf, 2, 30);
  }
  i2c_master_bus_rm_device(es7210_dev);
  if (!quiet) {
    Serial.println("[AUDIO] ES7210 powered down");
  }
}

static void audio_task(void *arg) {
  (void)arg;
  SoundId id;
  while (true) {
    if (xQueueReceive(s_sound_queue, &id, portMAX_DELAY) == pdTRUE) {
      uint8_t lvl = s_vol_level;
      if (lvl == 0) continue;
      if (lvl > 3) lvl = 3;

      if (s_ldo_gated) {
        gpio_set_level(CODEC_LDO_EN_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(15));
        es8311_init_registers();
        es8311_write_reg(0x32, VOL_REGS[lvl]);
        s_vol_dirty = false;
        es7210_power_down(bsp_get_i2c_bus(), true);
      } else {
        es8311_resume();
        if (s_vol_dirty) {
          s_vol_dirty = false;
          es8311_write_reg(0x32, VOL_REGS[lvl]);
        }
      }
      i2s_channel_enable(s_tx_chan);

      gpio_set_level(CODEC_NS415_PA_PIN, 1);
      vTaskDelay(pdMS_TO_TICKS(10));

      switch (id) {
        case SoundId::BOOT:
          play_tone(587.3f, 90, 14000);
          play_tone(880.0f, 130, 16000);
          break;
        case SoundId::NOTIFICATION:
          play_tone(1046.5f, 90, 18000);
          play_tone(1568.0f, 150, 20000);
          break;
        case SoundId::TIMER_ALARM:
          for (int rep = 0; rep < 3; ++rep) {
            play_tone(880.0f, 140, 22000);
            play_tone(1174.7f, 140, 22000);
            play_tone(1760.0f, 260, 24000);
            if (rep < 2) play_silence_ms(120);
          }
          break;
        case SoundId::CLICK:
          play_tone(1046.5f, 45, 14000);
          break;
        case SoundId::CHARGE:
          play_tone(659.3f, 70, 15000);
          play_tone(987.8f, 110, 17000);
          break;
        case SoundId::RING:
          play_tone(1318.5f, 90, 20000);
          play_tone(1568.0f, 90, 20000);
          play_tone(1318.5f, 90, 20000);
          play_tone(1568.0f, 130, 22000);
          break;
      }

      play_silence_ms(20);
      gpio_set_level(CODEC_NS415_PA_PIN, 0);
      i2s_channel_disable(s_tx_chan);
      es8311_standby();
      if (s_ldo_gated) {
        gpio_set_level(CODEC_LDO_EN_PIN, 0);
      }
    }
  }
}

bool audio_init(void) {
  i2c_master_bus_handle_t bus = bsp_get_i2c_bus();
  if (!bus) return false;

  gpio_config_t out_cfg = {};
  out_cfg.mode = GPIO_MODE_OUTPUT;
  out_cfg.pin_bit_mask = (1ULL << CODEC_LDO_EN_PIN) | (1ULL << CODEC_NS415_PA_PIN);
  gpio_config(&out_cfg);
  gpio_set_level(CODEC_NS415_PA_PIN, 0);
  gpio_set_level(CODEC_LDO_EN_PIN, 1);
  vTaskDelay(pdMS_TO_TICKS(15));

  i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(CODEC_I2S_NUM, I2S_ROLE_MASTER);
  if (i2s_new_channel(&chan_cfg, &s_tx_chan, nullptr) != ESP_OK) {
    return false;
  }

  i2s_std_config_t std_cfg = {};
  std_cfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE);
  std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
  std_cfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO);
  std_cfg.gpio_cfg.mclk = CODEC_I2S_MCLK_PIN;
  std_cfg.gpio_cfg.bclk = CODEC_I2S_SCLK_PIN;
  std_cfg.gpio_cfg.ws = CODEC_I2S_LRCK_PIN;
  std_cfg.gpio_cfg.dout = CODEC_I2S_DOUT_PIN;
  std_cfg.gpio_cfg.din = I2S_GPIO_UNUSED;

  if (i2s_channel_init_std_mode(s_tx_chan, &std_cfg) != ESP_OK ||
      i2s_channel_enable(s_tx_chan) != ESP_OK) {
    i2s_del_channel(s_tx_chan);
    s_tx_chan = nullptr;
    return false;
  }

  i2c_device_config_t dev_cfg = {};
  dev_cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dev_cfg.scl_speed_hz = 400000;
  dev_cfg.device_address = ES8311_I2C_ADDR;
  if (i2c_master_bus_add_device(bus, &dev_cfg, &s_es8311_dev) != ESP_OK) {
    i2s_channel_disable(s_tx_chan);
    i2s_del_channel(s_tx_chan);
    s_tx_chan = nullptr;
    return false;
  }

  if (!es8311_init_registers()) {
    Serial.println("[AUDIO] ES8311 not found");
    i2c_master_bus_rm_device(s_es8311_dev);
    s_es8311_dev = nullptr;
    i2s_channel_disable(s_tx_chan);
    i2s_del_channel(s_tx_chan);
    s_tx_chan = nullptr;
    return false;
  }

  uint8_t lvl = bsp_nvs_get_u8("vol", 2);
  if (lvl > 3) lvl = 2;
  s_vol_level = lvl;
  if (lvl > 0) {
    es8311_write_reg(0x32, VOL_REGS[lvl]);
  }
  i2s_channel_disable(s_tx_chan);
  es8311_standby();
  es7210_power_down(bus, false);

  // Self-test dynamic audio LDO power-gating (verify touch I2C stays alive when GPIO18=0)
  gpio_set_level(CODEC_LDO_EN_PIN, 0);
  vTaskDelay(pdMS_TO_TICKS(15));
  if (i2c_master_probe(bus, TP_I2C_ADDR, 15) == ESP_OK) {
    s_ldo_gated = true;
    Serial.println("[AUDIO] Dynamic LDO power-gating: OK");
  } else {
    gpio_set_level(CODEC_LDO_EN_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(15));
    es8311_init_registers();
    if (lvl > 0) es8311_write_reg(0x32, VOL_REGS[lvl]);
    es8311_standby();
    es7210_power_down(bus, true);
    s_ldo_gated = false;
    Serial.println("[AUDIO] LDO kept ON (shared I2C)");
  }

  s_sound_queue = xQueueCreate(4, sizeof(SoundId));
  if (!s_sound_queue) return false;
  xTaskCreatePinnedToCore(audio_task, "audio_task", 3072, nullptr, 3, nullptr, 0);

  s_audio_ready = true;
  return true;
}

void audio_play(SoundId id) {
  if (!s_audio_ready || !s_sound_queue || s_vol_level == 0) return;
  xQueueSend(s_sound_queue, &id, 0);
}

void audio_set_volume_level(uint8_t level) {
  if (level > 3) level = 3;
  if (s_vol_level == level) return;
  s_vol_level = level;
  if (level == 0 && s_sound_queue) {
    xQueueReset(s_sound_queue);
  } else if (level > 0) {
    s_vol_dirty = true;
  }
  bsp_nvs_set_u8("vol", level);
}

uint8_t audio_get_volume_level(void) {
  return s_vol_level;
}

bool audio_is_enabled(void) {
  return s_vol_level > 0;
}

bool audio_is_ready(void) {
  return s_audio_ready;
}
