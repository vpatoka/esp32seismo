/* SPDX-License-Identifier: MIT */
/* Host stub: just enough of the ESP-IDF header for test_mains_holdover.c. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"
typedef struct pcnt_unit { int id; } *pcnt_unit_handle_t;
typedef void *pcnt_channel_handle_t;
typedef struct { int watch_point_value; } pcnt_watch_event_data_t;
typedef bool (*pcnt_watch_cb_t)(pcnt_unit_handle_t, const pcnt_watch_event_data_t *, void *);
typedef struct { pcnt_watch_cb_t on_reach; } pcnt_event_callbacks_t;
typedef struct { int low_limit, high_limit; struct { unsigned en_step_notify_up : 1; } flags; } pcnt_unit_config_t;
typedef struct { unsigned max_glitch_ns; } pcnt_glitch_filter_config_t;
typedef struct { int edge_gpio_num, level_gpio_num; } pcnt_chan_config_t;
enum { PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD, PCNT_CHANNEL_LEVEL_ACTION_KEEP };
static inline esp_err_t pcnt_new_unit(const pcnt_unit_config_t *c, pcnt_unit_handle_t *u)
{
    static struct pcnt_unit units[2];
    *u = &units[c->flags.en_step_notify_up];
    return ESP_OK;
}
static inline esp_err_t pcnt_new_channel(pcnt_unit_handle_t u, const pcnt_chan_config_t *c, pcnt_channel_handle_t *ch)
{
    (void)c;
    *ch = u;
    return ESP_OK;
}
static inline esp_err_t pcnt_unit_get_count(pcnt_unit_handle_t u, int *v) { (void)u; *v = 0; return ESP_OK; }
#define pcnt_unit_set_glitch_filter(u, f)               ((void)(u), (void)(f), ESP_OK)
#define pcnt_channel_set_edge_action(c, a, b)           ((void)(c), ESP_OK)
#define pcnt_channel_set_level_action(c, a, b)          ((void)(c), ESP_OK)
#define pcnt_unit_register_event_callbacks(u, c, x)     ((void)(u), (void)(c), ESP_OK)
#define pcnt_unit_add_watch_step(u, n)                  ((void)(u), ESP_OK)
#define pcnt_unit_enable(u)                             ((void)(u), ESP_OK)
#define pcnt_unit_disable(u)                            ((void)(u), ESP_OK)
#define pcnt_unit_clear_count(u)                        ((void)(u), ESP_OK)
#define pcnt_unit_start(u)                              ((void)(u), ESP_OK)
#define pcnt_unit_stop(u)                               ((void)(u), ESP_OK)
#define pcnt_del_channel(c)                             ((void)(c), ESP_OK)
#define pcnt_del_unit(u)                                ((void)(u), ESP_OK)
