/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/** @file mains_phase.c
 *  @brief Mains edge fit and phase tracking. Pure logic; see mains_phase.h.
 */

#include "mains_phase.h"

#include <math.h>
#include <string.h>

static bool ls_fit(const double *x, const double *y, int n, double *a, double *b)
{
    double mx = 0, my = 0;
    for (int i = 0; i < n; i++) { mx += x[i]; my += y[i]; }
    mx /= n; my /= n;
    double sxx = 0, sxy = 0;
    for (int i = 0; i < n; i++) {
        const double dx = x[i] - mx;
        sxx += dx * dx;
        sxy += dx * (y[i] - my);
    }
    if (sxx <= 0) return false;
    *b = sxy / sxx;
    *a = my - *b * mx;
    return true;
}

/* Keep points within lim of y = a + b x; returns the new count. */
static int keep_near(double *x, double *y, int n, double a, double b, double lim)
{
    int k = 0;
    for (int i = 0; i < n; i++) {
        if (fabs(y[i] - (a + b * x[i])) <= lim) { x[k] = x[i]; y[k] = y[i]; k++; }
    }
    return k;
}

static void sort_small(double *v, int n)
{
    for (int i = 1; i < n; i++) {
        const double key = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > key) { v[j + 1] = v[j]; j--; }
        v[j + 1] = key;
    }
}

/* Number the edges by cycle with the period estimate, then two passes: a
 * coarse line (the estimate through the median offset, so a few glitch
 * edges can't pull it) drops edges over MP_FIT_COARSE_US off, a first fit
 * drops edges over MP_FIT_OUTLIER_US off, and the second fit is the result. */
bool mp_fit(const int64_t *t, int n, int64_t a, double period_guess_us, mp_work_t *w, mp_fit_t *out)
{
    if (n < MP_FIT_MIN_POINTS || n > MP_WIN_MAX) return false;
    const int64_t t0 = t[0];
    for (int i = 0; i < n; i++) {
        const double c = (double)llround((double)(t[i] - t0) / period_guess_us);
        w->x[i] = c;
        w->y[i] = (double)(t[i] - a);
        w->tmp[i] = w->y[i] - c * period_guess_us;
    }
    sort_small(w->tmp, n);
    n = keep_near(w->x, w->y, n, w->tmp[n / 2], period_guess_us, MP_FIT_COARSE_US);
    double ia, b;
    if (n < MP_FIT_MIN_POINTS || !ls_fit(w->x, w->y, n, &ia, &b)) return false;
    n = keep_near(w->x, w->y, n, ia, b, MP_FIT_OUTLIER_US);
    if (n < MP_FIT_MIN_POINTS || !ls_fit(w->x, w->y, n, &ia, &b)) return false;
    if (w->x[n - 1] - w->x[0] < MP_FIT_MIN_SPAN) return false;
    if (b < 1e6 / MP_MAX_HZ || b > 1e6 / MP_MIN_HZ) return false;
    double ss = 0;
    for (int i = 0; i < n; i++) {
        const double r = w->y[i] - (ia + b * w->x[i]);
        ss += r * r;
    }
    out->period_us = b;
    out->e_us = ia;                 /* x = 0 is t[0]'s cycle, the first at or after a */
    out->points = (uint16_t)n;
    out->rms_us = (float)sqrt(ss / n);
    return true;
}

static void start_run(mp_track_t *tr, int64_t a, double u, double period_us, int64_t utc_us, mp_step_t *out)
{
    *tr = (mp_track_t){ .run = true, .a_us = a, .u = u, .period_us = period_us,
                        .k_sum = 0, .u0 = u, .utc0_us = utc_us, .a0_us = a, .te_us = 0 };
    out->new_run = true;
    out->te_us = 0;
}

bool mp_track(mp_track_t *tr, int64_t a, const mp_fit_t *fit, int64_t utc_us, mp_step_t *out)
{
    memset(out, 0, sizeof(*out));
    out->te_us = NAN;
    out->freq_hz = NAN;
    const double u = fit->e_us / fit->period_us;

    if (!tr->run) {
        if (!utc_us) return false;
        start_run(tr, a, u, fit->period_us, utc_us, out);
        return true;
    }

    const int64_t span = a - tr->a_us;
    const int secs = (int)llround((double)span / 1e6);
    if (secs < 1) return false;                         /* same window twice */
    if (secs > MP_BRIDGE_S) {
        tr->run = false;
        if (!utc_us) return false;
        start_run(tr, a, u, fit->period_us, utc_us, out);
        return true;
    }

    /* Whole cycles between the two first crossings, from timing. */
    const double pbar = 0.5 * (tr->period_us + fit->period_us);
    const double de = (double)span + fit->e_us - tr->u * tr->period_us;
    const int64_t k = llround(de / pbar);
    const double cycles = (double)k + tr->u - u;
    const double rate = cycles / secs;
    if (fabs(rate - 1e6 / pbar) > MP_K_TOL_HZ || rate < MP_MIN_HZ || rate > MP_MAX_HZ) {
        tr->run = false;                                /* timing and count disagree */
        if (!utc_us) return false;
        start_run(tr, a, u, fit->period_us, utc_us, out);
        return true;
    }

    tr->k_sum += k;
    tr->a_us = a;
    tr->u = u;
    tr->period_us = fit->period_us;
    out->cycles = cycles;
    out->secs = secs;
    if (secs == 1) {
        out->has_freq = true;
        out->freq_hz = cycles;
    }
    if (utc_us) {
        const double c = (double)tr->k_sum + tr->u0 - u;   /* cycles since the anchor edge */
        tr->te_us = c * (1e6 / MP_NOMINAL_HZ) - (double)(utc_us - tr->utc0_us);
        out->te_us = tr->te_us;
    }
    return true;
}

void mp_track_reanchor(mp_track_t *tr, int64_t utc_us)
{
    if (!tr->run || !utc_us) return;
    tr->k_sum = 0;
    tr->u0 = tr->u;
    tr->utc0_us = utc_us;
    tr->a0_us = tr->a_us;
    tr->te_us = 0;
}

int mp_bin(double y, double window_us)
{
    int b = (int)(y / window_us * MP_BINS);
    return b < 0 ? 0 : b >= MP_BINS ? MP_BINS - 1 : b;
}

void mp_resid_bins(const double *x, const double *y, int n, double window_us, double cycles,
                   double *sum, uint32_t *cnt)
{
    if (n < 2 || cycles <= 0) return;
    const double p = window_us / cycles;
    double alpha = 0;
    for (int i = 0; i < n; i++) alpha += y[i] - p * x[i];
    alpha /= n;
    for (int i = 0; i < n; i++) {
        const int b = mp_bin(y[i], window_us);
        sum[b] += y[i] - alpha - p * x[i];
        cnt[b]++;
    }
}
