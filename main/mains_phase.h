/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/**
 * @file mains_phase.h
 * @brief Mains phase at each 1 Hz reference edge. Pure logic, no I/O, host tested.
 *
 * The counting build's 1 s frequency used to be the slope of a least-squares
 * line through one reference second of edge times. A timestamp distortion
 * that repeats every second (interrupt load or pickup locked to the
 * reference edge) tilts that line the same way every second and biases the
 * frequency: +32 ppm on the station (2026-12-04, four days against the
 * exact cycle count).
 *
 * Here the line is used only for what it measures well: where the mains
 * crossing falls against the reference edge. Per window [a, b):
 *
 *   E = fitted time of the first crossing at or after a
 *   u = (E - a) / P               phase, cycles from a to that crossing
 *
 * Between two windows the whole cycles come from timing, so a missed or a
 * glitch edge can't change them:
 *
 *   K = llround((E2 - E1) / P)    exact while the period estimate is good to
 *                                 better than 1/(120 s) per second spanned
 *   cycles over [a1, a2) = K + u1 - u2
 *
 * which is the frequency in cycles per reference second when a2 - a1 is one
 * reference second. A distortion that repeats every second moves u1 and u2
 * alike and cancels; the ESP crystal error cancels in the ratios. Summed
 * since an anchor, the same cycles give the time error to about a
 * microsecond instead of whole 16.7 ms cycles.
 */

#ifndef MAINS_PHASE_H
#define MAINS_PHASE_H

#include <stdbool.h>
#include <stdint.h>

#define MP_NOMINAL_HZ     60.0
#define MP_WIN_MAX        128       /* edges in one window; 60 normal */
#define MP_FIT_MIN_POINTS 40        /* of about 60 a second */
#define MP_FIT_MIN_SPAN   40        /* cycles between first and last point */
#define MP_FIT_COARSE_US  2000.0    /* glitch counted in place of the real edge */
#define MP_FIT_OUTLIER_US 300.0     /* interrupt latency spikes */
#define MP_MIN_HZ         45.0
#define MP_MAX_HZ         75.0
#define MP_BRIDGE_S       10        /* reference seconds a run may skip without a fit */
#define MP_K_TOL_HZ       0.3       /* |cycles/s - 1/P| beyond this: K is suspect, new run */
#define MP_BINS           20        /* diagnostic bins across the reference second */

/** Scratch for one fit; large, keep it static. */
typedef struct {
    double x[MP_WIN_MAX], y[MP_WIN_MAX], tmp[MP_WIN_MAX];
} mp_work_t;

typedef struct {
    double   period_us;   /* fitted period on the edge timer */
    double   e_us;        /* fitted first crossing, us after the reference edge */
    uint16_t points;      /* edges kept */
    float    rms_us;      /* residual rms */
} mp_fit_t;

/**
 * @brief Fit edge times t[0..n) (ascending, all >= a) of one window.
 * On success w->x / w->y hold the kept points: x cycle number from t[0],
 * y = t - a in us.
 */
bool mp_fit(const int64_t *t, int n, int64_t a, double period_guess_us, mp_work_t *w, mp_fit_t *out);

/** Phase tracking from window to window. Zero it to start. */
typedef struct {
    bool    run;          /* a run is in progress */
    int64_t a_us;         /* reference edge of the last fitted window (edge timer) */
    double  u;            /* its phase, cycles */
    double  period_us;    /* its period */
    int64_t k_sum;        /* whole cycles from the anchor window's crossing to the last one */
    double  u0;           /* anchor window's phase */
    int64_t utc0_us;      /* UTC of the anchor window's reference edge */
    int64_t a0_us;        /* its edge-timer time */
    double  te_us;        /* time error at a_us */
} mp_track_t;

typedef struct {
    bool    new_run;      /* this window started a run (anchor, time error 0) */
    bool    has_freq;     /* freq_hz covers [previous a, this a), one reference second */
    double  freq_hz;      /* cycles in that reference second */
    double  cycles;       /* cycles since the previous fitted window (any span) */
    int     secs;         /* reference seconds since the previous fitted window */
    double  te_us;        /* mains minus UTC since the anchor, at this a */
} mp_step_t;

/**
 * @brief Feed one fitted window. utc_us is the UTC of a (0 when unknown: no
 * run can start then). Returns false when the window was refused (it then
 * starts nothing and the run, if any, continues from the last good window).
 */
bool mp_track(mp_track_t *tr, int64_t a, const mp_fit_t *fit, int64_t utc_us, mp_step_t *out);

/**
 * @brief Residuals of a window's kept points against a line of the true mean
 * period (window_us / cycles), binned by position in the window. A linear
 * timestamp distortion vanishes into a window's own fit; against this line
 * it shows as a tilt across the bins.
 */
void mp_resid_bins(const double *x, const double *y, int n, double window_us, double cycles,
                   double *sum, uint32_t *cnt);

/** @brief Bin of a time y (us after a) in a window of window_us. */
int mp_bin(double y, double window_us);

#endif /* MAINS_PHASE_H */
