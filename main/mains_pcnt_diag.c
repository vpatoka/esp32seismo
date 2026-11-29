/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) */
/** @file mains_pcnt_diag.c
 *  @brief GPIO3 mains counter; the 1 Hz reference defines the gate.
 *
 *  Two free-running PCNT units count rising edges: raw, and through a
 *  glitch filter that removes the us-scale chatter in hardware. The
 *  filtered unit raises one step interrupt per edge, and the ISR applies a
 *  lockout: an edge less than MAINS_DIAG_LOCKOUT_US after the last accepted
 *  one is a glitch. The gate counts accepted edges, so a comparator that
 *  switches twice at a crossing, or a spike in a half-cycle, adds nothing.
 *  A storm guard stops the filtered unit if its rate runs away. No GPIO
 *  interrupt, no counter resets at the gate. A low-priority task anchors
 *  the cycle clock to UTC and services the storm guard; UTC lookups and
 *  fault bookkeeping never run in an ISR.
 */

#include "mains.h"

#include <math.h>

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fault.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "io_map.h"
#include "sdkconfig.h"
#include "timebase.h"

#if !CONFIG_PCNT_CTRL_FUNC_IN_IRAM
#error "The PCNT counter snapshots counters from the cache-safe reference ISR"
#endif
#if !CONFIG_PCNT_ISR_IRAM_SAFE
#error "The PCNT lockout ISR must keep running with the flash cache off"
#endif

/* Real gates measure 999 998 to 1 000 004 us on the capture timer. +-5 ms
 * still covers the GPIO-interrupt fallback and any ESP crystal error, and
 * rejects the gate in which a DS3231 rewrite (only past a 20 ms offset)
 * restarts the SQW countdown: that gate would hold 1 to 3 wrong pulses. */
#define GATE_MIN_US    995000
#define GATE_MAX_US   1005000
#define GATE_STALE_US 1500000
#define GATE_MIN_PULSES 45
#define GATE_MAX_PULSES 75
#define STORM_CLEAR_US (60 * 1000000LL)   /* clean running before fault 17 clears */

static const char *TAG = "MAINS_PCNT";

static struct counter {
    pcnt_unit_handle_t unit;
    pcnt_channel_handle_t channel;
    bool enabled;
    bool started;
} s_raw, s_filtered;

static struct snapshot {
    int64_t ref_us;
    int raw;
    int filtered;
    uint32_t accepted;
} s_prev, s_last;

/* Lockout, written only by the step ISR. Readers take 32-bit loads, which
 * are atomic on the C5, and only ever difference them. */
static volatile uint32_t s_accepted;
static volatile uint32_t s_rejected;
static int64_t s_accept_t;

/* Storm guard. The ISR counts filtered edges per MAINS_STORM_BUCKET_US and
 * stops the unit past MAINS_STORM_EDGES (normal is 6, 12 with one glitch per
 * cycle); the task retries and keeps the fault bookkeeping. */
static int64_t s_bucket_t;
static uint32_t s_bucket_n;
static volatile bool s_storm_off;
static uint32_t s_storm_trips;
static bool s_storm_latched;

/* The reference ISR maintains a bounded integer sum. HTTP can poll at any
 * rate without skipping a gate in the average. Never divide in the ISR. */
static struct {
    uint8_t counts[MAINS_DIAG_AVG_GATES];
    uint8_t used, next;
    uint32_t sum;
} s_avg;

/* A new run starts after a bad pulse count or a nonconsecutive reference.
 * The generation keeps an old UTC anchor from being reused in a new run. */
static uint32_t s_run;
static uint64_t s_run_cycles;
static struct clock_anchor {
    uint32_t run;
    uint64_t cycles;
    int64_t ref_us, utc_us;
} s_anchor;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
/* Published once, after both handles are set up, on the single-core C5. */
static volatile bool s_ready;

/* One filtered edge. Two edges inside one interrupt latency arrive as one
 * call; the second would be inside the lockout anyway. */
static bool IRAM_ATTR on_filtered_edge(pcnt_unit_handle_t unit, const pcnt_watch_event_data_t *e, void *ctx)
{
    (void)e;
    (void)ctx;
    const int64_t t = esp_timer_get_time();
    if (t - s_bucket_t >= MAINS_STORM_BUCKET_US) {
        s_bucket_t = t;
        s_bucket_n = 0;
    }
    if (++s_bucket_n > MAINS_STORM_EDGES) {
        (void)pcnt_unit_stop(unit);
        s_storm_off = true;
        return false;
    }
    /* Not retriggerable: a rejected edge doesn't extend the lockout, so a
     * glitch can't push the next real crossing out of the count. */
    if (s_accept_t && t - s_accept_t < MAINS_DIAG_LOCKOUT_US) {
        s_rejected++;
        return false;
    }
    s_accept_t = t;
    s_accepted++;
    return false;
}

static esp_err_t counter_start(struct counter *c, unsigned filter_ns, pcnt_watch_cb_t on_edge)
{
    const pcnt_unit_config_t unit = {
        .low_limit = -1,
        .high_limit = MAINS_DIAG_COUNTER_MODULUS,
        .flags.en_step_notify_up = on_edge != NULL,
        /* No accumulation. The raw unit has no ISR at all. */
    };
    esp_err_t err = pcnt_new_unit(&unit, &c->unit);
    if (err != ESP_OK) return err;

    if (filter_ns) {
        const pcnt_glitch_filter_config_t filter = { .max_glitch_ns = filter_ns };
        err = pcnt_unit_set_glitch_filter(c->unit, &filter);
        if (err != ESP_OK) return err;
    }
    const pcnt_chan_config_t chan = { .edge_gpio_num = MAINS_ZC_GPIO, .level_gpio_num = -1 };
    err = pcnt_new_channel(c->unit, &chan, &c->channel);
    if (err != ESP_OK) return err;
    err = pcnt_channel_set_edge_action(c->channel, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                      PCNT_CHANNEL_EDGE_ACTION_HOLD);
    if (err != ESP_OK) return err;
    err = pcnt_channel_set_level_action(c->channel, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                       PCNT_CHANNEL_LEVEL_ACTION_KEEP);
    if (err != ESP_OK) return err;

    if (on_edge) {
        /* Callbacks before enable (driver rule), then a step of one count. */
        const pcnt_event_callbacks_t cbs = { .on_reach = on_edge };
        err = pcnt_unit_register_event_callbacks(c->unit, &cbs, NULL);
        if (err != ESP_OK) return err;
        err = pcnt_unit_add_watch_step(c->unit, 1);
        if (err != ESP_OK) return err;
    }

    err = pcnt_unit_enable(c->unit);
    if (err != ESP_OK) return err;
    c->enabled = true;
    err = pcnt_unit_clear_count(c->unit);
    if (err != ESP_OK) return err;
    err = pcnt_unit_start(c->unit);
    c->started = err == ESP_OK;
    return err;
}

static void counter_dispose(struct counter *c)
{
    if (c->started) (void)pcnt_unit_stop(c->unit);
    if (c->enabled) (void)pcnt_unit_disable(c->unit);
    if (c->channel) (void)pcnt_del_channel(c->channel);
    if (c->unit) (void)pcnt_del_unit(c->unit);
}

/* Once a second: trip bookkeeping, retry after MAINS_STORM_RETRY_S, latch
 * after MAINS_STORM_MAX_TRIPS, clear fault 17 after a clean minute. */
static void storm_service(int64_t now)
{
    static bool s_counted;       /* this trip already counted */
    static int64_t s_off_t, s_on_t;
    static bool s_fault;

    if (s_storm_off) {
        if (!s_counted) {
            s_counted = true;
            s_off_t = now;
            portENTER_CRITICAL(&s_mux);
            s_storm_trips++;
            s_storm_latched = s_storm_trips >= MAINS_STORM_MAX_TRIPS;
            portEXIT_CRITICAL(&s_mux);
            fault_raise(FAULT_MAINS_STORM);
            s_fault = true;
            ESP_LOGW(TAG, "Edge storm on GPIO%d: filtered counter stopped%s", MAINS_ZC_GPIO,
                     s_storm_latched ? " until reboot" : "");
        }
        if (!s_storm_latched && now - s_off_t >= (int64_t)MAINS_STORM_RETRY_S * 1000000) {
            s_bucket_n = 0;          /* unit stopped: the ISR can't run here */
            s_bucket_t = 0;
            s_counted = false;
            s_on_t = now;
            s_storm_off = false;
            (void)pcnt_unit_start(s_filtered.unit);
            ESP_LOGI(TAG, "Filtered counter back on");
        }
        return;
    }
    if (s_fault && now - s_on_t >= STORM_CLEAR_US) {
        s_fault = false;
        fault_clear(FAULT_MAINS_STORM);
    }
}

static void mains_clock_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        storm_service(esp_timer_get_time());

        portENTER_CRITICAL(&s_mux);
        const uint32_t run = s_run;
        const uint64_t cycles = s_run_cycles;
        const int64_t ref_us = s_last.ref_us;
        const bool needs_anchor = s_ready && s_avg.used == MAINS_DIAG_AVG_GATES &&
                                  (!s_anchor.ref_us || s_anchor.run != run);
        portEXIT_CRITICAL(&s_mux);
        if (!needs_anchor || esp_timer_get_time() - ref_us >= GATE_STALE_US) continue;

        const int64_t utc_us = timebase_esp_to_utc_us(ref_us);
        if (!utc_us) continue;
        portENTER_CRITICAL(&s_mux);
        if (s_run == run && s_avg.used == MAINS_DIAG_AVG_GATES) {
            s_anchor = (struct clock_anchor){ .run = run, .cycles = cycles,
                                               .ref_us = ref_us, .utc_us = utc_us };
        }
        portEXIT_CRITICAL(&s_mux);
    }
}

esp_err_t mains_init(void)
{
    /* Pad hysteresis stays at the eFuse default (off). Tried 2026-11-29 with
     * the pull-up off: raw edges fell from about 9000/s to about 73/s, but the
     * few transitions left at a crossing were spaced wider than the glitch
     * filter and counted, 60.1 Hz and more. Without it the chatter is a dense
     * burst the filter turns into one edge; the lockout handles the rest. */
    const gpio_config_t io = {
        .pin_bit_mask = 1ULL << MAINS_ZC_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&io);
    if (err == ESP_OK) err = counter_start(&s_raw, 0, NULL);
    if (err == ESP_OK) err = counter_start(&s_filtered, MAINS_DIAG_FILTER_NS, on_filtered_edge);
    if (err == ESP_OK) err = gpio_pullup_en(MAINS_ZC_GPIO); /* after PCNT GPIO setup */
    if (err == ESP_OK && xTaskCreate(mains_clock_task, "mains", 3072, NULL, PRIO_MAINS, NULL) != pdPASS) {
        err = ESP_ERR_NO_MEM;
    }
    if (err != ESP_OK) {
        counter_dispose(&s_filtered);
        counter_dispose(&s_raw);
        ESP_LOGE(TAG, "GPIO%d PCNT counter setup: %s", MAINS_ZC_GPIO, esp_err_to_name(err));
        return err;
    }
    portENTER_CRITICAL(&s_mux);
    s_ready = true;
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "GPIO%d PCNT: raw and %d ns filter, %d us lockout, gated by 1 Hz reference",
             MAINS_ZC_GPIO, MAINS_DIAG_FILTER_NS, MAINS_DIAG_LOCKOUT_US);
    return ESP_OK;
}

/* Counts reset to zero at the high limit. This delta cannot distinguish
 * an extra complete wrap in a gate. */
static uint32_t IRAM_ATTR delta(int last, int prev)
{
    const int d = last - prev;
    return (uint32_t)(d < 0 ? d + MAINS_DIAG_COUNTER_MODULUS : d);
}

void IRAM_ATTR mains_diag_ref_edge(int64_t t)
{
    if (!s_ready) return;

    int raw, filtered;
    const esp_err_t a = pcnt_unit_get_count(s_raw.unit, &raw);
    const esp_err_t b = pcnt_unit_get_count(s_filtered.unit, &filtered);
    const uint32_t accepted = s_accepted;
    portENTER_CRITICAL_ISR(&s_mux);
    bool usable = false;
    if (a == ESP_OK && b == ESP_OK) {
        const int64_t dt = t - s_last.ref_us;
        const uint32_t pulses = accepted - s_last.accepted;   /* wraps cleanly */
        usable = s_last.ref_us && !s_storm_off && dt >= GATE_MIN_US && dt <= GATE_MAX_US &&
                 pulses >= GATE_MIN_PULSES && pulses <= GATE_MAX_PULSES;
        if (usable) {
            const uint8_t slot = s_avg.next;
            if (s_avg.used == MAINS_DIAG_AVG_GATES) s_avg.sum -= s_avg.counts[slot];
            else s_avg.used++;
            s_avg.counts[slot] = (uint8_t)pulses;
            s_avg.sum += pulses;
            s_avg.next = slot + 1 == MAINS_DIAG_AVG_GATES ? 0 : slot + 1;
            s_run_cycles += pulses;
        }
        s_prev = s_last;
        s_last.raw = raw;
        s_last.filtered = filtered;
        s_last.accepted = accepted;
        s_last.ref_us = t;
    } else {
        s_last.ref_us = 0;
    }
    if (!usable) {
        s_avg.used = s_avg.next = 0;
        s_avg.sum = 0;
        s_run++;
        s_run_cycles = 0;
    }
    portEXIT_CRITICAL_ISR(&s_mux);
}

void mains_get_status(mains_status_t *out)
{
    portENTER_CRITICAL(&s_mux);
    const bool ready = s_ready;
    const struct snapshot prev = s_prev;
    const struct snapshot last = s_last;
    const uint32_t avg_gates = s_avg.used;
    const uint32_t avg_sum = s_avg.sum;
    const uint32_t run = s_run;
    const uint64_t cycles = s_run_cycles;
    const struct clock_anchor anchor = s_anchor;
    const uint32_t trips = s_storm_trips;
    const bool latched = s_storm_latched;
    portEXIT_CRITICAL(&s_mux);

    *out = (mains_status_t){ .enabled = ready };
    if (!ready) return;
    out->freq_hz = out->freq_avg_hz = out->freq_min_hz = out->freq_max_hz = NAN;
    out->time_error_ms = NAN;
    out->anchor_age_s = -1;
    out->glitches = s_rejected;
    out->storm_trips = trips;
    out->storm_latched = latched;

    const int64_t gate_us = last.ref_us - prev.ref_us;
    if (!prev.ref_us || gate_us < GATE_MIN_US || gate_us > GATE_MAX_US ||
        esp_timer_get_time() - last.ref_us >= GATE_STALE_US) return;

    out->diag_gate_valid = true;
    out->diag_gate_us = (uint32_t)gate_us;
    out->diag_raw_pulses = delta(last.raw, prev.raw);
    out->diag_filtered_pulses = delta(last.filtered, prev.filtered);
    out->diag_accepted_pulses = last.accepted - prev.accepted;
    out->present = out->diag_accepted_pulses != 0;
    out->diag_avg_gates = avg_gates;
    if (avg_gates == MAINS_DIAG_AVG_GATES) {
        /* Gate duration is one reference second, not one ESP timer second. */
        out->freq_hz = out->freq_avg_hz = (double)avg_sum / MAINS_DIAG_AVG_GATES;
    }
    if (anchor.ref_us && anchor.run == run) {
        const uint64_t elapsed_cycles = cycles - anchor.cycles;
        const int64_t grid_us = anchor.utc_us + (int64_t)(elapsed_cycles * 1000000 / MAINS_NOMINAL_HZ);
        out->clock_utc_ms = grid_us / 1000;
        out->anchor_age_s = (esp_timer_get_time() - anchor.ref_us) / 1000000;
        const int64_t utc_us = timebase_esp_to_utc_us(last.ref_us);
        if (utc_us) {
            out->time_error_ms = (double)(grid_us - utc_us) / 1000.0;
            out->time_error_valid = true;
        }
    }
}
