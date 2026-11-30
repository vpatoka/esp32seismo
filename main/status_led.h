/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/**
 * @file status_led.h
 * @brief On-board addressable RGB status LED: colour order per board, test.
 *
 * Boards fit different pixels: the ESP32-C5-DevKitC-1 takes WS2812 byte
 * order (G, R, B), the Waveshare ESP32-C5-WIFI6-KIT takes R, G, B, so the
 * same bytes show green on one and red on the other. The order is a
 * setting ("led_order"); "auto" picks it from the flash chip's real size:
 * 32 MB or more is the Waveshare, anything smaller a DevKitC-1.
 * Implemented in vseismo.c.
 */

#ifndef STATUS_LED_H
#define STATUS_LED_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    LED_ORDER_AUTO = 0,
    LED_ORDER_GRB  = 1,
    LED_ORDER_RGB  = 2,
} led_order_t;

#define LED_AUTO_RGB_FLASH_MB  32   /* auto: flash this big or bigger means R, G, B */

/** @brief Name of a setting value: "auto", "grb", "rgb". */
const char *led_order_name(uint8_t mode);

/** @brief Set the colour order setting; takes effect on the next LED update. Any task. */
void status_led_set_mode(uint8_t mode);

/** @brief Current setting (led_order_t). */
uint8_t status_led_mode(void);

/** @brief Order in use after auto: true for R, G, B. */
bool status_led_rgb(void);

/** @brief Physical flash size auto went by, MB (0 before the LED is set up). */
uint32_t status_led_flash_mb(void);

/** @brief Show red, green and blue for 1 s each, then go back to the status pattern. */
void status_led_test(void);

#endif /* STATUS_LED_H */
