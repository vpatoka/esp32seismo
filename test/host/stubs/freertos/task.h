/* SPDX-License-Identifier: MIT */
/* Host stub: just enough of the ESP-IDF header for test_mains_holdover.c. */
#pragma once
#define vTaskDelay(t) ((void)(t))
/* The test calls the task's passes itself. */
#define xTaskCreate(fn, name, stack, arg, prio, out) ((void)(fn), pdPASS)
