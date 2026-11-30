/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/**
 * @file rtc_disc.c
 * @brief DS3231 drift fit and aging decision. See rtc_disc.h.
 */

#include "rtc_disc.h"

#include <math.h>
#include <string.h>

static struct {
    double t[RTCD_SAMPLES];     /* s */
    double y[RTCD_SAMPLES];     /* folded offset, us */
    int    head, n;
    double fold_us;
    double k;
    /* last aging change, waiting for a clean fit to measure k */
    bool   learn;
    int    learn_steps;
    double learn_ppm_before;
} s;

void rtcd_init(double k_ppm_per_step)
{
    memset(&s, 0, sizeof(s));
    s.k = (k_ppm_per_step >= RTCD_K_MIN && k_ppm_per_step <= RTCD_K_MAX) ? k_ppm_per_step : RTCD_K_DEFAULT;
}

void rtcd_restart(void)
{
    s.head = 0;
    s.n = 0;
    s.fold_us = 0;
}

void rtcd_sample(double t_s, double off_us)
{
    s.t[s.head] = t_s;
    s.y[s.head] = off_us + s.fold_us;
    s.head = (s.head + 1) % RTCD_SAMPLES;
    if (s.n < RTCD_SAMPLES) s.n++;
}

void rtcd_fold(double removed_us)
{
    s.fold_us += removed_us;
}

void rtcd_fit(rtcd_fit_t *out)
{
    memset(out, 0, sizeof(*out));
    const int n = s.n;
    out->n = (uint16_t)n;
    if (n < 3) return;
    double mt = 0, my = 0, tmin = INFINITY, tmax = -INFINITY;
    for (int i = 0; i < n; i++) {
        mt += s.t[i];
        my += s.y[i];
        if (s.t[i] < tmin) tmin = s.t[i];
        if (s.t[i] > tmax) tmax = s.t[i];
    }
    mt /= n;
    my /= n;
    double stt = 0, sty = 0;
    for (int i = 0; i < n; i++) {
        const double dt = s.t[i] - mt;
        stt += dt * dt;
        sty += dt * (s.y[i] - my);
    }
    if (stt <= 0) return;
    const double b = sty / stt;            /* us per s = ppm */
    double ss = 0;
    for (int i = 0; i < n; i++) {
        const double r = s.y[i] - my - b * (s.t[i] - mt);
        ss += r * r;
    }
    out->ppm = b;
    out->span_h = (tmax - tmin) / 3600.0;
    out->rms_ms = sqrt(ss / (n - 2)) / 1000.0;
    out->valid = n >= RTCD_FIT_MIN_N && out->span_h >= RTCD_FIT_MIN_H;
}

bool rtcd_aging_due(int8_t current, int8_t *next)
{
    rtcd_fit_t f;
    rtcd_fit(&f);
    if (!f.valid || f.n < RTCD_AGING_MIN_N || f.span_h < RTCD_AGING_MIN_H ||
        f.rms_ms > RTCD_AGING_MAX_RMS_MS) {
        return false;
    }
    if (s.learn) {
        s.learn = false;
        const double k = (f.ppm - s.learn_ppm_before) / s.learn_steps;
        if (k >= RTCD_K_MIN && k <= RTCD_K_MAX) s.k = k;
    }
    if (fabs(f.ppm) < RTCD_AGING_DEADBAND_PPM) return false;
    long steps = lround(-f.ppm / s.k);
    if (steps > RTCD_AGING_MAX_STEP) steps = RTCD_AGING_MAX_STEP;
    if (steps < -RTCD_AGING_MAX_STEP) steps = -RTCD_AGING_MAX_STEP;
    long v = (long)current + steps;
    if (v > 127) v = 127;
    if (v < -127) v = -127;
    if (v == current) return false;
    /* Remember the rate before the move for the k measurement. */
    s.learn_ppm_before = f.ppm;
    *next = (int8_t)v;
    return true;
}

void rtcd_aging_applied(int8_t from, int8_t to)
{
    const int steps = (int)to - (int)from;
    s.learn = steps >= 2 || steps <= -2;
    s.learn_steps = steps;
    rtcd_restart();
}

double rtcd_k(void)
{
    return s.k;
}
