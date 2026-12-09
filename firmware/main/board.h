// Pins and parts of the Waveshare ESP32-S3-Knob-Touch-LCD-1.8.
// Source: Waveshare demo code and schematic, see docs/hardware.md.
#pragma once

#include "driver/gpio.h"
#include "driver/i2c_master.h"

// Display: ST77916, QSPI, 360x360 RGB565
#define BOARD_LCD_HOST      SPI2_HOST
#define BOARD_LCD_W         360
#define BOARD_LCD_H         360
#define BOARD_LCD_CS        GPIO_NUM_14
#define BOARD_LCD_PCLK      GPIO_NUM_13
#define BOARD_LCD_D0        GPIO_NUM_15
#define BOARD_LCD_D1        GPIO_NUM_16
#define BOARD_LCD_D2        GPIO_NUM_17
#define BOARD_LCD_D3        GPIO_NUM_18
#define BOARD_LCD_RST       GPIO_NUM_21
#define BOARD_LCD_BL        GPIO_NUM_47   // active high, PWM

// I2C bus shared by touch (CST816S, 0x15) and haptics (DRV2605L, 0x5A)
#define BOARD_I2C_PORT      I2C_NUM_0
#define BOARD_I2C_SDA       GPIO_NUM_11
#define BOARD_I2C_SCL       GPIO_NUM_12
#define BOARD_I2C_HZ        300000
#define BOARD_TOUCH_ADDR    0x15
#define BOARD_TOUCH_INT     GPIO_NUM_9
#define BOARD_TOUCH_RST     GPIO_NUM_10
#define BOARD_HAPTIC_ADDR   0x5A

// Knob: a "bidirectional switch" that pulses A for one direction and B for the other.
// There is no push button.
#define BOARD_KNOB_A        GPIO_NUM_8
#define BOARD_KNOB_B        GPIO_NUM_7
#define BOARD_KNOB_INVERT   0             // set to 1 if turning right scrolls the wrong way

i2c_master_bus_handle_t board_i2c(void);
