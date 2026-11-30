/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/**
 * @file rtc_disc.h
 * @brief DS3231 discipline: drift fit of UTC minus RTC and the aging decision.
 *
 * Pure logic, no I/O, so it builds on the host (test/host). The timebase
 * task measures UTC minus RTC at each accepted SNTP sample (SQW falling
 * edge against the freshly set system clock) and feeds it here.
 *
 * Fit: least squares of the offset against time over the last
 * RTCD_SAMPLES samples. The slope is the RTC rate against UTC in ppm,
 * positive = RTC slow. A rewrite measured on both sides is folded in
 * (rtcd_fold) and the fit goes on; a reboot, OSF, whole-second fix or aging
 * change starts a new segment (rtcd_restart).
 *
 * Aging: from a clean fit (RTCD_AGING_MIN_H, RTCD_AGING_MIN_N, rms under
 * RTCD_AGING_MAX_RMS_MS), outside the RTCD_AGING_DEADBAND_PPM deadband,
 * move the register by round(ppm / k), at most RTCD_AGING_MAX_STEP.
 * Positive aging slows the oscillator, so a slow RTC gets a lower value.
 * k (ppm per step) starts at the datasheet's 0.1, which under-corrects a
 * less sensitive part, and is re-measured from the fit after each change
 * of two steps or more.
 *
 * Single writer (the timebase task); readers take a copy through rtcd_fit().
 */

#ifndef RTC_DISC_H
#define RTC_DISC_H

#include <stdbool.h>
#include <stdint.h>

#define RTCD_SAMPLES            168     /* a week of hourly SNTP samples */
#define RTCD_FIT_MIN_N          6
#define RTCD_FIT_MIN_H          6.0
#define RTCD_AGING_MIN_N        24
#define RTCD_AGING_MIN_H        48.0
#define RTCD_AGING_MAX_RMS_MS   5.0
#define RTCD_AGING_DEADBAND_PPM 0.05    /* 4 ms a day: below NTP's own reach */
#define RTCD_AGING_MAX_STEP     10
#define RTCD_K_DEFAULT          0.1     /* ppm per aging step, datasheet typical at 25 C */
#define RTCD_K_MIN              0.02
#define RTCD_K_MAX              0.25

typedef struct {
    bool     valid;         /* RTCD_FIT_MIN_N samples over RTCD_FIT_MIN_H */
    double   ppm;           /* RTC rate against UTC; + = RTC slow */
    uint16_t n;
    double   span_h;
    double   rms_ms;
} rtcd_fit_t;

/** @brief Reset everything. k <= 0 selects RTCD_K_DEFAULT. */
void rtcd_init(double k_ppm_per_step);

/** @brief Start a new fit segment (the offset history no longer applies). */
void rtcd_restart(void);

/** @brief One measured UTC minus RTC offset (us) at monotonic time t_s (s). */
void rtcd_sample(double t_s, double off_us);

/**
 * @brief The RTC was rewritten and removed removed_us of offset (offset
 * before minus offset after). Later samples get it added back, so the fit
 * sees one continuous line.
 */
void rtcd_fold(double removed_us);

void rtcd_fit(rtcd_fit_t *out);

/**
 * @brief Aging decision on the current fit. True with *next when the
 * register should change. May update k from the previous change first.
 */
bool rtcd_aging_due(int8_t current, int8_t *next);

/** @brief The register moved from -> to: remember it for k, start a new segment. */
void rtcd_aging_applied(int8_t from, int8_t to);

/** @brief Current ppm per aging step. */
double rtcd_k(void);

#endif /* RTC_DISC_H */
