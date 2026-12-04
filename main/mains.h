/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/**
 * @file mains.h
 * @brief Mains (60 Hz) frequency from a zero-cross edge on MAINS_ZC_GPIO.
 *
 * A transformer at the mains end of the enclosure feeds a TLV3501 comparator
 * front end on 3.3 V; its push-pull rising edge reaches carrier P8-2 (GPIO3)
 * through a 1k series resistor. Each edge is timed
 * on the acquisition MCPWM capture timer when capture=mcpwm (the same counter
 * as DRDY and the 1 Hz reference), otherwise by a GPIO interrupt reading
 * esp_timer. A task fits the period once a second and corrects it for the ESP
 * crystal error measured by timebase when the rate fit is valid.
 *
 * Never in the sample path: nothing here touches acquisition or timestamps.
 *
 * Storm breaker: more than MAINS_STORM_EDGES edges in one MAINS_STORM_BUCKET_US
 * window (normal is 6) turns the pad input off from inside the ISR, so a
 * noisy or oscillating input cannot starve acquisition on the single core.
 * The task turns it back on after MAINS_STORM_RETRY_S and gives up for good
 * after MAINS_STORM_MAX_TRIPS trips, until reboot.
 *
 * Off by default; enabled by the "mains" setting, which lives in its own NVS
 * key so that firmware without this module keeps its config on rollback.
 *
 * Counting build (-D VSEISMO_MAINS_PCNT_DIAG=ON): mains_pcnt_diag.c replaces
 * mains.c. GPIO3 feeds two free-running PCNT units, raw and through a
 * MAINS_DIAG_FILTER_NS glitch filter, with no GPIO interrupt. The filtered
 * unit raises one step interrupt per edge. Once a period is known, an
 * acceptance window keeps one edge per crossing, the one closest to the
 * predicted time (mains_phase.h); before that, and when it lets go, an edge
 * less than MAINS_DIAG_LOCKOUT_US after the last accepted one counts as a
 * glitch.
 * The accepted 1 Hz reference edge snapshots the counts
 * (mains_diag_ref_edge); the accepted count over MAINS_DIAG_AVG_GATES
 * consecutive reference seconds is a cross-check (1/60 Hz steps), and the
 * clock advances one second per 60 accepted pulses from a UTC anchor (the
 * cross-check, count_te_ms). The frequency and the time error come from the
 * accepted edges' times: once a second a least-squares fit gives the mains
 * phase at the reference edge, and consecutive phases give cycles per
 * reference second and a time error to about a microsecond (mains_phase.h);
 * 60 s mean, min and max of the 1 s values.
 * A storm guard (MAINS_STORM_*) stops the filtered unit if its rate runs
 * away. cycles, missed and dips are not measured there.
 */

#ifndef MAINS_H
#define MAINS_H

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#ifdef VSEISMO_MAINS_PCNT_DIAG
#include "mains_phase.h"
#endif

#define MAINS_NOMINAL_HZ        60
#define MAINS_GATE_US           12000     /* edges closer than this are glitches (0.72 period) */
#define MAINS_DIP_US            100000    /* a gap this long between edges is a dip */
#define MAINS_ABSENT_US         1000000   /* no edge for this long: not present */
#define MAINS_STORM_BUCKET_US   100000
#define MAINS_STORM_EDGES       30        /* per bucket; 6 is normal */
#define MAINS_STORM_RETRY_S     30
#define MAINS_STORM_MAX_TRIPS   3
#define MAINS_HIST_S            60

typedef struct {
    bool     enabled;         /* mains_init() ran and the edge path is set up */
    bool     capture_hw;      /* MCPWM capture (true) or GPIO interrupt (false) */
    bool     present;         /* an edge within MAINS_ABSENT_US and the input is on */
    bool     corrected;       /* freq_hz in reference seconds (esp_ppm, or the phase method) */
    double   freq_hz;         /* last 1 s value; NAN when none */
    double   freq_avg_hz;     /* mean of the valid 1 s values over MAINS_HIST_S; NAN when none */
    double   freq_min_hz, freq_max_hz;
    bool     time_error_valid;
    double   time_error_ms;   /* grid time minus UTC since the anchor; positive: grid ahead */
    int64_t  anchor_age_s;    /* seconds since the time-error anchor, -1 = none */
    int64_t  clock_utc_ms;    /* anchor UTC plus observed cycles / 60, 0 if unavailable */
    uint64_t cycles;          /* counted since boot, missed edges included */
    uint32_t missed;          /* edges inferred from gaps of 2 to 6 periods */
    uint32_t glitches;        /* edges inside the glitch gate */
    uint32_t dips;            /* gaps of MAINS_DIP_US or longer */
    uint32_t last_dip_ms;     /* length of the last one */
    uint32_t storm_trips;
    bool     storm_latched;   /* MAINS_STORM_MAX_TRIPS reached: input off until reboot */
#ifdef VSEISMO_MAINS_PCNT_DIAG
    bool     diag_gate_valid; /* fresh window between consecutive 1 Hz reference edges */
    uint32_t diag_gate_us;
    uint32_t diag_raw_pulses; /* PCNT delta modulo MAINS_DIAG_COUNTER_MODULUS */
    uint32_t diag_filtered_pulses;
    uint32_t diag_accepted_pulses; /* filtered edges past the lockout, the count that is used */
    double   diag_count_freq_hz;   /* accepted count over MAINS_DIAG_AVG_GATES gates / 60; NAN until full */
    uint16_t diag_fit_points;      /* edges in the last 1 s fit after outlier removal */
    float    diag_fit_rms_us;      /* fit residual rms */
    uint32_t diag_avg_gates;  /* consecutive usable gates, limited to the rolling window */
    double   diag_count_te_ms;     /* time error from the whole-cycle count, own anchor; NAN when none */
    double   diag_slope_hz;        /* last 1 s fit slope, corrected: the old, biased estimate */
    double   diag_bias_mhz;        /* slope minus phase frequency, mean over the last block; NAN until one */
    bool     diag_resid_valid;     /* a diagnostic block has been published */
    float    diag_resid_us[MP_BINS]; /* mean edge residual against the true period, by position in the second */
    uint16_t diag_drop[MP_BINS];   /* edges the fit dropped as outliers, by position, over the block */
    uint32_t diag_phase_runs;      /* phase runs started since boot (each restarts the time error) */
    bool     diag_win_on;          /* the acceptance window is locked and deciding */
    uint32_t diag_win_hits;        /* crossings it published since boot */
    uint32_t diag_win_spurs;       /* edges it dropped (outside, or a candidate that lost) */
    uint32_t diag_win_empty;       /* crossings with no edge in the window */
#endif
} mains_status_t;

#ifdef VSEISMO_MAINS_PCNT_DIAG
#define MAINS_DIAG_FILTER_NS        12500
#define MAINS_DIAG_COUNTER_MODULUS  32767
#define MAINS_DIAG_AVG_GATES        60
/* Filtered edges closer than this to the last accepted one are glitches.
 * 0.84 of a 60 Hz period: rejects a spike in the low half-cycle (seen about
 * 12.8 ms after the real edge) and still accepts a grid up to 71 Hz. */
#define MAINS_DIAG_LOCKOUT_US       14000

/** @brief Snapshot both free-running counters on a reference edge. ISR and cache-off safe. */
void mains_diag_ref_edge(int64_t t);
#endif

/* Per-second mains records, the history behind /api/mains. One record per
 * reference second: the edges between two consecutive 1 Hz reference edges,
 * fitted, labelled with the UTC second the window starts. Kept in a ring
 * (MAINS_REC_N, PSRAM when present); the counting build fills it, the
 * default build has none. */
typedef struct {
    uint32_t seq;            /* 0 at boot, +1 per record */
    uint32_t utc_s;          /* UTC second the window starts at */
    int32_t  f_uhz;          /* frequency minus MAINS_NOMINAL_HZ, uHz */
    int32_t  te_us;          /* time error at the window start, us; MAINS_REC_NO_TE = none */
    uint16_t rms_10ns;       /* fit residual rms, 10 ns units */
    uint8_t  points;         /* edges in the fit after outlier removal */
    uint8_t  edges;          /* accepted edges in the window */
    uint8_t  flags;          /* MAINS_REC_CORRECTED | time quality << MAINS_REC_TQ_SHIFT */
} mains_rec_t;

#define MAINS_REC_N          2048          /* about 34 minutes */
#define MAINS_REC_NO_TE      INT32_MIN
#define MAINS_REC_CORRECTED  0x01          /* frequency in reference seconds */
#define MAINS_REC_PHASE      0x02          /* frequency from the phase at consecutive reference edges */
#define MAINS_REC_TQ_SHIFT   4             /* tb_tq_t of the UTC label */

/**
 * @brief Copy held records from seq `since` on, oldest first.
 * @param first  seq of the first record copied (or *next when none)
 * @param next   seq the next record will get
 * @return number copied, at most max
 */
int mains_records(uint32_t since, mains_rec_t *out, int max, uint32_t *first, uint32_t *next);

/**
 * @brief Set up the edge path and start the task. Call after timebase_init(),
 *        so the capture timer's DRDY and reference channels are taken first.
 */
esp_err_t mains_init(void);

/** @brief Copy of the latest status. Safe from any task; zeroed when not enabled. */
void mains_get_status(mains_status_t *out);

#endif /* MAINS_H */
