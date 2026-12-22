/* SPDX-License-Identifier: MIT */
/* Host stub: just enough of the ESP-IDF header for test_mains_holdover.c. */
#pragma once
/* The test counts and prints these. */
void test_log(char level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define ESP_LOGE(tag, ...) ((void)(tag), test_log('E', __VA_ARGS__))
#define ESP_LOGW(tag, ...) ((void)(tag), test_log('W', __VA_ARGS__))
#define ESP_LOGI(tag, ...) ((void)(tag), test_log('I', __VA_ARGS__))
