#pragma once

namespace pins {
constexpr int LCD_SCLK = 12;
constexpr int LCD_MOSI = 11;
constexpr int LCD_MISO = 13;
constexpr int LCD_CS   = 10;
constexpr int LCD_DC   = 46;
constexpr int LCD_RST  = -1;
constexpr int LCD_BL   = 45;

constexpr int I2C_SDA = 16;
constexpr int I2C_SCL = 15;
constexpr uint8_t ES8311_ADDR = 0x18;

constexpr int I2S_MCLK = 4;
constexpr int I2S_BCLK = 5;
constexpr int I2S_LRCK = 7;
constexpr int I2S_DOUT = 8;
constexpr int I2S_DIN  = 6;

constexpr int AMP_EN = 1;

constexpr int LED_ONBOARD = 42;
constexpr int BAT_ADC     = 9;
constexpr int BOOT_BTN    = 0;

constexpr int TOUCH    = 14;
constexpr int LED_RING = 21;
constexpr int RING_LEDS = 12;
}
