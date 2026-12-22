/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/** @file mains_pcnt_diag.c
 *  @brief GPIO3 mains counter; the 1 Hz reference defines the gate.
 *
 *  Two free-running PCNT units count rising edges: raw, and through a
 *  glitch filter that removes the us-scale chatter in hardware. The
 *  filtered unit raises one step interrupt per edge. Once the task has a
 *  period, the ISR keeps the edge closest to the predicted crossing within
 *  +-1.5 ms and drops the rest (acceptance window, mains_phase.h); before
 *  that, and after the window lets go, a lockout: an edge less than
 *  MAINS_DIAG_LOCKOUT_US after the last accepted one is a glitch. The gate
 *  counts accepted edges, so a comparator that switches twice at a
 *  crossing, or a spike in a half-cycle, adds nothing.
 *  The accepted edges' times give the mains phase at each reference edge,
 *  and from it the frequency and the time error (mains_phase.c).
 *  A storm guard stops the filtered unit if its rate runs away. No GPIO
 *  interrupt, no counter resets at the gate. A low-priority task anchors
 *  the cycle clock to UTC and services the storm guard; UTC lookups and
 *  fault bookkeeping never run in an ISR.
 *  When the reference stops, the task goes on fitting against seconds laid
 *  out on the ESP timer at its last measured rate (holdover, below).
 */

#include "mains.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fault.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "io_map.h"
#include "mains_phase.h"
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

/* Acceptance window (mains_phase.h). The ISR owns it; the task sets enabled
 * and period_q with interrupts off. Internal RAM: used with the cache off. */
static mp_gate_t s_gate;

/* Accepted edge times for the frequency fit. The ISR writes the slot, then
 * advances the head; the task reads behind it. 256 edges is 4 s at 60 Hz,
 * four times the task's period. Internal RAM: written with the cache off. */
#define EDGE_RING 256
static int64_t s_edge_ring[EDGE_RING];
static volatile uint32_t s_edge_head;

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

/* An edge that counts: one per mains cycle. */
static inline void IRAM_ATTR accept_edge(int64_t t)
{
    s_accept_t = t;
    s_accepted++;
    s_edge_ring[s_edge_head & (EDGE_RING - 1)] = t;
    s_edge_head = s_edge_head + 1;
}

/* One filtered edge. Two edges inside one interrupt latency arrive as one
 * call; the second would be inside the lockout anyway. Once the task has a
 * period, the acceptance window decides (the candidate closest to the
 * predicted crossing, published a cycle later); before that, and after it
 * lets go, the lockout. */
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
    int64_t pub;
    const int gate = mp_gate_edge(&s_gate, t, &pub);
    if (pub) accept_edge(pub);
    if (gate == MP_GATE_HELD) return false;
    if (gate == MP_GATE_SPUR) {
        s_rejected++;
        return false;
    }
    /* Not retriggerable: a rejected edge doesn't extend the lockout, so a
     * glitch can't push the next real crossing out of the count. */
    if (s_accept_t && t - s_accept_t < MAINS_DIAG_LOCKOUT_US) {
        s_rejected++;
        return false;
    }
    accept_edge(t);
    mp_gate_anchor(&s_gate, t);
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

/* ── Edge-timing frequency, one value per reference second ───────────────
 * The reference ISR keeps the times of its accepted edges. For each pair of
 * consecutive reference edges the task fits the accepted mains edges between
 * them (mp_fit: numbered by cycle, least squares, two outlier passes). The
 * fit's job is the phase: where the first crossing falls after the reference
 * edge. mp_track turns consecutive phases into cycles per reference second
 * and a time error to about a microsecond (mains_phase.h). Until 2026-12 the
 * frequency was the fit's slope; a timestamp distortion locked to the
 * reference second biased that by +32 ppm. The slope is still computed, as
 * slope_hz, with the bias against the phase frequency as fit_bias_mhz.
 * A window's record waits for the next window, which closes its second, so
 * the history keeps exactly one value per second. */
#define FIT_FRESH_US    3500000     /* a 1 s value older than this is stale (it closes one window late) */
#define HIST_MIN_VALID  10          /* 1 s values needed for the 60 s figures */
#define WIN_MAX         MP_WIN_MAX  /* edges in one window; 60 normal, the storm guard caps it */
#define REF_RING        8           /* reference edges the task may lag behind */
#define DIAG_BLOCK      60          /* windows per published diagnostic block */

static volatile int64_t s_ref_ring[REF_RING];    /* written by the reference ISR */
static volatile uint32_t s_ref_head;
static uint32_t s_ref_tail;                      /* task only */
static uint32_t s_edge_tail;                     /* task only */
static double s_period_us = 1e6 / MAINS_NOMINAL_HZ;
static int64_t s_win[WIN_MAX];                   /* task only */
static mp_work_t s_work;                         /* task only */
static mp_track_t s_track;                       /* task only */
static uint32_t s_phase_runs;                    /* task only, published in s_diag */

/* The last fitted window, waiting for the next one to close its second. Task only. */
static struct {
    bool valid;
    int64_t a, b;
    mains_rec_t rec;                             /* all but seq and f_uhz */
    double slope_hz;
    int n;
    double x[WIN_MAX], y[WIN_MAX];               /* kept points, for the residual bins */
} s_pend;

/* Diagnostic block being filled. Task only. */
static struct {
    double sum[MP_BINS];
    uint32_t cnt[MP_BINS], drop[MP_BINS];
    double bias_sum;
    uint32_t bias_n, windows;
} s_blk;

/* Record ring, written by the task, read by the HTTP handler. Guarded by s_mux. */
static mains_rec_t *s_recs;
static uint32_t s_rec_n, s_rec_seq;

/* Published under s_mux */
static struct {
    bool valid, corrected;
    double hz;
    int64_t t;
    uint16_t points;
    float rms_us;
} s_fit1;
static struct {
    double v[MAINS_HIST_S];                      /* NAN for a second without a fit */
    uint8_t next, used;
} s_hist;
static struct {
    bool valid;
    double te_us;                                /* mains minus UTC at a_us */
    int64_t a_us, utc_us, anchor_us;
} s_phase;
static struct {
    bool valid;                                  /* a full block has been published */
    float resid_us[MP_BINS];
    uint16_t drop[MP_BINS];
    double bias_mhz, slope_hz;
    uint32_t runs;
} s_diag;

/* ── Reference holdover ──────────────────────────────────────────────────
 * Without reference edges (GPS fix lost) there would be no windows and a
 * hole in the record. Instead the task lays the seconds out itself: from the
 * last good edge on, one every 1e6 + esp_ppm us of the ESP timer, with the
 * crystal error the rate fit measured last. 1 ppm of crystal drift since
 * then is 0.06 mHz, and 3.6 ms an hour in the time error.
 *
 * UTC is counted on from the last good edge too, not read from the station
 * clock, whose SNTP corrections would show as phase steps of the grid. The
 * records' time quality is never better than ntp, so PPS-only statistics
 * leave them out. If the count and the station clock part by more than
 * HOLD_UTC_TOL_US, the seconds are laid out again from the station clock:
 * a new run, a second or two lost.
 *
 * Real edges end it once they are a second apart again and, for GPS, the
 * timebase is back to pps quality. The phase run carries on: its last window
 * is moved onto the real second grid (track_shift).
 *
 * Needs one measured rate since boot, so not after a boot without PPS. All
 * of it is task only, except s_hold.on, written under s_mux. The counters,
 * the gate and the count's clock still follow real edges alone. */
#define HOLD_AFTER_US    2500000    /* no good edge for this long; the edge ring holds 4 s */
#define HOLD_SETTLE_US     50000    /* let a window's last edge be published first */
#define HOLD_UTC_TOL_US   250000    /* the label is the nearest second: well under 0.5 s */
#define HOLD_MAX_PPM       200.0    /* a measured crystal error beyond this is not used */
#define HOLD_EXIT_PAIRS       60    /* good pairs that end it even without pps quality */

static struct {
    bool on;
    int64_t t0_us, utc0_us;                      /* where the count started */
    int64_t n;                                   /* seconds since then, the next window's start */
    double step_us;                              /* ESP timer us per reference second */
    int pairs;                                   /* real edges a second apart, in a row */
} s_hold;
static bool s_rate_known;
static double s_rate_ppm;                        /* last valid esp_ppm */
static int64_t s_good_us;                        /* last edge that closed a good second */
static int64_t s_done_us;                        /* mains edges before this are used up */

static bool good_second(int64_t a, int64_t b)
{
    return b - a >= GATE_MIN_US && b - a <= GATE_MAX_US;
}

static int64_t hold_edge(int64_t n)
{
    return s_hold.t0_us + llround((double)n * s_hold.step_us);
}

/* UTC of a real reference edge. Under PPS the edge is a UTC second: take it
 * whole. The conversion goes through the steered system offset, whose tens
 * of us of steering noise would otherwise land in the time error. */
static int64_t edge_utc(int64_t t, bool pps)
{
    const int64_t utc = timebase_esp_to_utc_us(t);
    return utc > 0 && pps ? (utc + 500000) / 1000000 * 1000000 : utc;
}

/* Move the phase run's last window start by d_us, less than a second. The
 * crossing it found stays where it is, so nothing is lost or counted twice. */
static void track_shift(mp_track_t *tr, int64_t d_us)
{
    tr->a_us += d_us;
    tr->u -= (double)d_us / tr->period_us;
}

static void hold_set(bool on)
{
    portENTER_CRITICAL(&s_mux);
    s_hold.on = on;
    portEXIT_CRITICAL(&s_mux);
}

/* No good edge lately: start laying out seconds. Kept out of line, like
 * hold_exit, so its tb_status_t isn't on the stack under window_pass. */
static void __attribute__((noinline)) hold_enter(int64_t now)
{
    if (!s_rate_known || !s_good_us || now - s_good_us <= HOLD_AFTER_US) return;
    tb_status_t tb;
    timebase_get_status(&tb);
    const int64_t utc = edge_utc(s_good_us, tb.quality == TB_TQ_PPS);
    if (!utc) return;
    s_hold.t0_us = s_good_us;
    s_hold.utc0_us = utc;
    s_hold.step_us = 1e6 + s_rate_ppm;
    /* Normally 0. Later only if UTC came late: those mains edges are gone. */
    const int64_t late = (int64_t)((double)(now - s_good_us) / s_hold.step_us) - 4;
    s_hold.n = late > 0 ? late : 0;
    s_hold.pairs = 0;
    hold_set(true);
    ESP_LOGW(TAG, "1 Hz reference stopped: seconds from the ESP timer at %+.3f ppm", s_rate_ppm);
}

/* Back to the real edges, the last one at b, once they can be trusted. */
static void __attribute__((noinline)) hold_exit(int64_t b, int64_t now)
{
    if (!s_hold.pairs || now - b >= GATE_STALE_US) return;
    tb_status_t tb;
    timebase_get_status(&tb);
    if (tb.ref == TB_REF_GPS && tb.quality != TB_TQ_PPS && s_hold.pairs < HOLD_EXIT_PAIRS) return;

    int64_t shift = 0;
    if (s_track.run) {
        const double secs = (double)llround((double)(s_track.a_us - b) / s_hold.step_us);
        shift = b + llround(secs * s_hold.step_us) - s_track.a_us;
        track_shift(&s_track, shift);
    }
    s_pend.valid = false;                        /* its second ended on the old grid */
    s_done_us = hold_edge(s_hold.n);
    s_good_us = b;
    hold_set(false);
    ESP_LOGI(TAG, "1 Hz reference back after %lld s, %+lld us from the held seconds",
             (long long)s_hold.n, (long long)shift);
}

/* Mains clock minus station UTC from the whole-cycle count, at the latest
 * reference edge: the cross-check for the phase time error. False before an
 * anchor. Caller holds nothing; reads under s_mux. */
static bool count_te_now(double *te_ms)
{
    portENTER_CRITICAL(&s_mux);
    const struct clock_anchor anchor = s_anchor;
    const uint32_t run = s_run;
    const uint64_t cycles = s_run_cycles;
    const int64_t last_ref = s_last.ref_us;
    portEXIT_CRITICAL(&s_mux);
    if (!anchor.ref_us || anchor.run != run || !last_ref) return false;
    const int64_t utc = timebase_esp_to_utc_us(last_ref);
    if (!utc) return false;
    const int64_t grid = anchor.utc_us + (int64_t)((cycles - anchor.cycles) * 1000000 / MAINS_NOMINAL_HZ);
    *te_ms = (double)(grid - utc) / 1000.0;
    return true;
}

/* Accepted edges in [a, b) from the edge ring, oldest first. */
static int take_window(int64_t a, int64_t b)
{
    const uint32_t head = s_edge_head;
    if (head - s_edge_tail > EDGE_RING) s_edge_tail = head - EDGE_RING;   /* task held off: oldest lost */
    int n = 0;
    while (s_edge_tail != head) {
        const int64_t t = s_edge_ring[s_edge_tail & (EDGE_RING - 1)];
        if (t >= b) break;                       /* the next window's */
        if (t >= a && n < WIN_MAX) s_win[n++] = t;
        s_edge_tail++;
    }
    return n;
}

/* One finished diagnostic block into s_diag. Task only. */
static void diag_publish(double slope_hz)
{
    float resid[MP_BINS];
    uint16_t drop[MP_BINS];
    for (int i = 0; i < MP_BINS; i++) {
        resid[i] = s_blk.cnt[i] ? (float)(s_blk.sum[i] / s_blk.cnt[i]) : NAN;
        drop[i] = (uint16_t)(s_blk.drop[i] > 65535 ? 65535 : s_blk.drop[i]);
    }
    const double bias = s_blk.bias_n ? s_blk.bias_sum / s_blk.bias_n : NAN;
    portENTER_CRITICAL(&s_mux);
    s_diag.valid = s_blk.bias_n > 0;
    for (int i = 0; i < MP_BINS; i++) { s_diag.resid_us[i] = resid[i]; s_diag.drop[i] = drop[i]; }
    s_diag.bias_mhz = bias;
    s_diag.slope_hz = slope_hz;
    s_diag.runs = s_phase_runs;
    portEXIT_CRITICAL(&s_mux);
    s_blk = (typeof(s_blk)){ 0 };
}

/* One second [a, b). held_utc_us: UTC of a when it's a held second, 0 for a
 * real one. */
static void window_pass(int64_t a, int64_t b, int64_t held_utc_us, int64_t now)
{
    const int n = take_window(a, b);
    const double win_us = (double)(b - a);

    mp_fit_t fit;
    const bool ok = mp_fit(s_win, n, a, s_period_us, &s_work, &fit);
    s_period_us = ok ? fit.period_us : 1e6 / MAINS_NOMINAL_HZ;
    tb_status_t tb;
    timebase_get_status(&tb);
    const bool held = held_utc_us != 0;
    const bool pps = !held && tb.quality == TB_TQ_PPS;
    const tb_tq_t quality = held && tb.quality > TB_TQ_NTP ? TB_TQ_NTP : tb.quality;
    if (!held && tb.rate_valid && fabs(tb.esp_ppm) < HOLD_MAX_PPM) {
        s_rate_ppm = tb.esp_ppm;
        s_rate_known = true;
    }
    double slope_hz = NAN;
    if (ok) {
        /* The old estimate, kept for the bias meter. A fast ESP timer
         * (esp_ppm > 0) reads periods long. */
        slope_hz = 1e6 / fit.period_us;
        if (held) slope_hz *= s_hold.step_us * 1e-6;
        else if (tb.rate_valid) slope_hz *= 1.0 + tb.esp_ppm * 1e-6;
    }

    /* The window starts at the reference edge, which is the second boundary
     * to within the reference's offset (ms with the DS3231, us with GPS). */
    const int64_t utc_us = !ok ? 0 : held ? held_utc_us : edge_utc(a, pps);
    mp_step_t st = { 0 };
    const bool tracked = ok && mp_track(&s_track, a, &fit, utc_us, &st);
    if (tracked && st.new_run) s_phase_runs++;

    /* A run anchored before the time was PPS-grade (the first seconds after
     * boot) carries its anchor's NTP error, a few ms, in the time error.
     * Move the anchor once, when PPS quality first arrives; the frequency
     * runs on. A run anchored under PPS keeps its anchor through a lapse. */
    static bool s_anchor_pps;
    if (tracked && st.new_run) {
        s_anchor_pps = pps;
    } else if (tracked && !s_anchor_pps && pps && utc_us > 0) {
        mp_track_reanchor(&s_track, utc_us);
        st.te_us = 0;
        s_anchor_pps = true;
        s_phase_runs++;
        ESP_LOGI(TAG, "Time error re-anchored at PPS quality");
    }

    /* This window closes the pending one's second: its frequency is known. */
    const bool closes = tracked && st.has_freq && s_pend.valid && s_pend.b == a;
    mains_rec_t rec = { 0 };
    if (closes) {
        rec = s_pend.rec;
        rec.f_uhz = (int32_t)llround((st.freq_hz - MAINS_NOMINAL_HZ) * 1e6);
        mp_resid_bins(s_pend.x, s_pend.y, s_pend.n, (double)(s_pend.b - s_pend.a), st.freq_hz,
                      s_blk.sum, s_blk.cnt);
        if (!isnan(s_pend.slope_hz)) {
            s_blk.bias_sum += (s_pend.slope_hz - st.freq_hz) * 1e3;
            s_blk.bias_n++;
        }
    }
    if (ok) {                                    /* outliers dropped by the fit, by position */
        uint16_t all[MP_BINS] = { 0 };
        for (int i = 0; i < n; i++) all[mp_bin((double)(s_win[i] - a), win_us)]++;
        for (int i = 0; i < fit.points; i++) all[mp_bin(s_work.y[i], win_us)]--;
        for (int i = 0; i < MP_BINS; i++) s_blk.drop[i] += all[i];
    }
    if (++s_blk.windows >= DIAG_BLOCK) diag_publish(slope_hz);

    /* This window becomes the pending one. */
    s_pend.valid = tracked && utc_us > 0;
    if (s_pend.valid) {
        s_pend.a = a;
        s_pend.b = b;
        s_pend.slope_hz = slope_hz;
        s_pend.n = fit.points;
        memcpy(s_pend.x, s_work.x, sizeof(double) * fit.points);
        memcpy(s_pend.y, s_work.y, sizeof(double) * fit.points);
        s_pend.rec = (mains_rec_t){
            .utc_s = (uint32_t)((utc_us + 500000) / 1000000),
            .te_us = isnan(st.te_us) || fabs(st.te_us) > (double)INT32_MAX ? MAINS_REC_NO_TE
                                                                           : (int32_t)llround(st.te_us),
            .rms_10ns = (uint16_t)fminf(65535.0f, fit.rms_us * 100.0f),
            .points = (uint8_t)(fit.points > 255 ? 255 : fit.points),
            .edges = (uint8_t)(n > 255 ? 255 : n),
            /* Phase frequency: cycles per reference second by construction. */
            .flags = (uint8_t)(MAINS_REC_CORRECTED | MAINS_REC_PHASE |
                               (((unsigned)quality & 3u) << MAINS_REC_TQ_SHIFT)),
        };
    }

    portENTER_CRITICAL(&s_mux);
    s_fit1.valid = closes;
    s_fit1.corrected = closes;
    s_fit1.hz = closes ? st.freq_hz : NAN;
    s_fit1.t = now;
    s_fit1.points = ok ? fit.points : 0;
    s_fit1.rms_us = ok ? fit.rms_us : 0;
    s_hist.v[s_hist.next] = closes ? st.freq_hz : NAN;
    s_hist.next = (uint8_t)((s_hist.next + 1) % MAINS_HIST_S);
    if (s_hist.used < MAINS_HIST_S) s_hist.used++;
    if (tracked && !isnan(st.te_us)) {
        s_phase = (typeof(s_phase)){ .valid = true, .te_us = st.te_us, .a_us = a, .utc_us = utc_us,
                                     .anchor_us = s_track.a0_us };
    }
    if (closes && s_recs) {
        rec.seq = s_rec_seq;
        s_recs[s_rec_seq % s_rec_n] = rec;
        s_rec_seq++;
    }
    portEXIT_CRITICAL(&s_mux);

    /* Feed the acceptance window: the period of a run in progress, or off
     * when the run has gone (more than MP_BRIDGE_S windows without a fit). */
    static int s_no_fit;
    s_no_fit = ok ? 0 : s_no_fit + 1;
    const bool on = s_track.run && s_no_fit <= MP_BRIDGE_S;
    portENTER_CRITICAL(&s_mux);
    if (ok) s_gate.period_q = llround(fit.period_us * (double)(1 << MP_Q));
    if (!on) s_gate.anchored = false;
    s_gate.enabled = on && s_gate.period_q > 0;
    portEXIT_CRITICAL(&s_mux);
}

/* The held seconds that are over by now. */
static void hold_pass(int64_t now)
{
    for (;;) {
        const int64_t a = hold_edge(s_hold.n), b = hold_edge(s_hold.n + 1);
        if (b > now - HOLD_SETTLE_US) return;
        const int64_t held = s_hold.utc0_us + s_hold.n * 1000000;
        const int64_t utc = timebase_esp_to_utc_us(a);
        if (utc && llabs(utc - held) > HOLD_UTC_TOL_US) {
            /* Start again on the station clock's next whole second. */
            const int64_t up = 1000000 - utc % 1000000;
            s_hold.t0_us = a + up;
            s_hold.utc0_us = utc + up;
            s_hold.n = 0;
            s_track.run = false;
            s_pend.valid = false;
            ESP_LOGW(TAG, "Held seconds %+lld ms from the station clock: laid out again",
                     (long long)((held - utc) / 1000));
            continue;
        }
        window_pass(a, b, held, now);
        s_hold.n++;
    }
}

/* Every reference second not yet fitted. */
static void freq_pass(int64_t now)
{
    const uint32_t head = s_ref_head;
    if (head - s_ref_tail > REF_RING) s_ref_tail = head - REF_RING;
    while (head - s_ref_tail >= 2) {
        const int64_t a = s_ref_ring[s_ref_tail % REF_RING];
        const int64_t b = s_ref_ring[(s_ref_tail + 1) % REF_RING];
        s_ref_tail++;
        if (s_hold.on) {
            s_hold.pairs = good_second(a, b) ? s_hold.pairs + 1 : 0;
            continue;
        }
        /* A missed or false reference edge: leave the mains edges, the
         * holdover may still want them. */
        if (!good_second(a, b)) continue;
        s_good_us = b;
        if (a >= s_done_us) window_pass(a, b, 0, now);   /* else the holdover had these edges */
    }
    if (!s_hold.on) hold_enter(now);
    if (!s_hold.on) return;
    hold_pass(now);
    if (head != s_ref_tail) hold_exit(s_ref_ring[s_ref_tail % REF_RING], now);
}

int mains_records(uint32_t since, mains_rec_t *out, int max, uint32_t *first, uint32_t *next)
{
    portENTER_CRITICAL(&s_mux);
    const uint32_t seq = s_rec_seq;
    const uint32_t held = s_recs ? (seq < s_rec_n ? seq : s_rec_n) : 0;
    const uint32_t oldest = seq - held;
    uint32_t start = since < oldest ? oldest : since > seq ? seq : since;
    int cnt = 0;
    while (cnt < max && start + (uint32_t)cnt < seq) {
        out[cnt] = s_recs[(start + (uint32_t)cnt) % s_rec_n];
        cnt++;
    }
    portEXIT_CRITICAL(&s_mux);
    *first = start;
    *next = seq;
    return cnt;
}

static void mains_clock_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        storm_service(esp_timer_get_time());
        freq_pass(esp_timer_get_time());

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
    /* Pad hysteresis stays at the eFuse default (off). On (2026-12-04, with
     * 220k feedback on the comparator and its threshold centred) the raw
     * count fell to exactly 60/s, but the edge timing got six times noisier
     * (fit residual 15 -> 95 us rms, ADEV at 1 s 1.7e-5 -> 4.9e-5): the pad
     * switched at a varying point inside the comparator's burst. Off, the
     * 12.5 us filter passes one edge of each burst consistently, and the
     * acceptance window picks the right one. Tried 2026-11-29 too, with the
     * comparator switching twice at some crossings: over-counted. */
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
    /* Record history: 34 minutes in PSRAM, or a few minutes in internal RAM. */
    s_rec_n = MAINS_REC_N;
    s_recs = heap_caps_calloc(s_rec_n, sizeof(mains_rec_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_recs) {
        s_rec_n = 256;
        s_recs = calloc(s_rec_n, sizeof(mains_rec_t));
    }
    if (!s_recs) ESP_LOGW(TAG, "No memory for the per-second mains history");
    portENTER_CRITICAL(&s_mux);
    s_ready = true;
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "GPIO%d PCNT: raw and %d ns filter, %d us lockout and acceptance window, gated by 1 Hz reference",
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
    s_ref_ring[s_ref_head % REF_RING] = t;
    s_ref_head = s_ref_head + 1;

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
    const uint32_t trips = s_storm_trips;
    const bool latched = s_storm_latched;
    const typeof(s_fit1) fit = s_fit1;
    const typeof(s_phase) ph = s_phase;
    const typeof(s_diag) dg = s_diag;
    const mp_gate_t gt = s_gate;
    const bool held = s_hold.on;
    double sum = 0, lo = INFINITY, hi = -INFINITY;
    int valid = 0;
    for (int i = 0; i < s_hist.used; i++) {
        const double v = s_hist.v[i];
        if (isnan(v)) continue;
        sum += v;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
        valid++;
    }
    portEXIT_CRITICAL(&s_mux);

    *out = (mains_status_t){ .enabled = ready };
    if (!ready) return;
    out->freq_hz = out->freq_avg_hz = out->freq_min_hz = out->freq_max_hz = NAN;
    out->diag_count_freq_hz = NAN;
    out->diag_count_te_ms = NAN;
    out->diag_slope_hz = out->diag_bias_mhz = NAN;
    out->time_error_ms = NAN;
    out->anchor_age_s = -1;
    out->glitches = s_rejected;
    out->storm_trips = trips;
    out->storm_latched = latched;

    /* Edge-timing frequency: independent of the gate, only fresh. */
    const int64_t now = esp_timer_get_time();
    out->diag_fit_points = fit.points;
    out->diag_fit_rms_us = fit.rms_us;
    out->diag_resid_valid = dg.valid;
    for (int i = 0; i < MP_BINS; i++) { out->diag_resid_us[i] = dg.resid_us[i]; out->diag_drop[i] = dg.drop[i]; }
    out->diag_bias_mhz = dg.valid ? dg.bias_mhz : NAN;
    out->diag_slope_hz = dg.valid ? dg.slope_hz : NAN;
    out->diag_phase_runs = dg.runs;
    out->diag_win_on = gt.enabled && gt.anchored;
    out->diag_win_hits = gt.hits;
    out->diag_win_spurs = gt.spurs;
    out->diag_win_empty = gt.empty;
    if (fit.t && now - fit.t < FIT_FRESH_US) {
        if (fit.valid) {
            out->freq_hz = fit.hz;
            out->corrected = fit.corrected;
        }
        if (valid >= HIST_MIN_VALID) {
            out->freq_avg_hz = sum / valid;
            out->freq_min_hz = lo;
            out->freq_max_hz = hi;
        }
    }

    const int64_t gate_us = last.ref_us - prev.ref_us;
    const bool gate_ok = prev.ref_us && gate_us >= GATE_MIN_US && gate_us <= GATE_MAX_US &&
                         esp_timer_get_time() - last.ref_us < GATE_STALE_US;
    if (!gate_ok && !held) return;

    /* Time error from the phase tracker, at the newest fitted reference
     * edge or held second; the mains clock is that edge's UTC plus it. */
    if (ph.valid && now - ph.a_us < FIT_FRESH_US) {
        out->time_error_ms = ph.te_us / 1000.0;
        out->time_error_valid = true;
        out->clock_utc_ms = (ph.utc_us + (int64_t)llround(ph.te_us)) / 1000;
        out->anchor_age_s = (now - ph.anchor_us) / 1000000;
    }
    if (!gate_ok) {                              /* no gate in holdover: the fits stand in */
        out->present = !isnan(out->freq_hz);
        return;
    }

    out->diag_gate_valid = true;
    out->diag_gate_us = (uint32_t)gate_us;
    out->diag_raw_pulses = delta(last.raw, prev.raw);
    out->diag_filtered_pulses = delta(last.filtered, prev.filtered);
    out->diag_accepted_pulses = last.accepted - prev.accepted;
    out->present = out->diag_accepted_pulses != 0;
    out->diag_avg_gates = avg_gates;
    if (avg_gates == MAINS_DIAG_AVG_GATES) {
        /* Gate duration is one reference second, not one ESP timer second. */
        out->diag_count_freq_hz = (double)avg_sum / MAINS_DIAG_AVG_GATES;
    }
    /* The whole-cycle count's own time error, as the cross-check. */
    double cte;
    if (count_te_now(&cte)) out->diag_count_te_ms = cte;
}
