/* SPDX-License-Identifier: MIT */
/* Host stub: just enough of the ESP-IDF header for test_mains_holdover.c. */
#pragma once
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(m)     ((void)(m))
#define portEXIT_CRITICAL(m)      ((void)(m))
#define portENTER_CRITICAL_ISR(m) ((void)(m))
#define portEXIT_CRITICAL_ISR(m)  ((void)(m))
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
