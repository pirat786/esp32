#pragma once

#include <driver/gpio.h>
#include <driver/spi_master.h>
#include <driver/i2c_master.h>
#include <esp_adc/adc_oneshot.h>

// Waveshare ESP32-S3-Touch-AMOLED-1.43C verified hardware configuration
#define LCD_WIDTH           466
#define LCD_HEIGHT          466
#define LCD_X_GAP           0x08
#define LCD_Y_GAP           0

#define BSP_SPI_HOST        SPI2_HOST
#define BSP_I2C_HOST        I2C_NUM_0

// QSPI CO5300 AMOLED Display
#define LCD_D0_PIN          GPIO_NUM_9
#define LCD_D1_PIN          GPIO_NUM_10
#define LCD_D2_PIN          GPIO_NUM_11
#define LCD_D3_PIN          GPIO_NUM_12
#define LCD_RST_PIN         GPIO_NUM_13
#define LCD_SCK_PIN         GPIO_NUM_14
#define LCD_CS_PIN          GPIO_NUM_15
#define LCD_TE_PIN          GPIO_NUM_8

// Shared I2C Bus (CST820 Touch & Audio Codecs)
#define I2C_SDA_PIN         GPIO_NUM_47
#define I2C_SCL_PIN         GPIO_NUM_48

// CST820 Capacitive Touch
#define TP_RST_PIN          GPIO_NUM_16
#define TP_INT_PIN          GPIO_NUM_17
#define TP_I2C_ADDR         0x15

// Battery, User LED & BOOT Button
#define BAT_ADC_CHANNEL     ADC_CHANNEL_3   // GPIO_NUM_4
#define BAT_LED_PIN         GPIO_NUM_5
#define BAT_STAT_PIN        GPIO_NUM_7
#define BOOT_BTN_PIN        GPIO_NUM_0

// Audio Subsystem (ES8311 DAC + NS415 Speaker Amp)
#define CODEC_I2S_NUM       I2S_NUM_0
#define CODEC_I2S_MCLK_PIN  GPIO_NUM_38
#define CODEC_I2S_SCLK_PIN  GPIO_NUM_39
#define CODEC_I2S_LRCK_PIN  GPIO_NUM_40
#define CODEC_I2S_DOUT_PIN  GPIO_NUM_41
#define CODEC_NS415_PA_PIN  GPIO_NUM_46
#define CODEC_LDO_EN_PIN    GPIO_NUM_18
#define ES8311_I2C_ADDR     0x18
