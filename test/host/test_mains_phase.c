/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/* Host test for mains_phase.c: a synthetic grid with known phase, seen
 * through the station's edge path (ESP crystal error, interrupt jitter, a
 * timestamp distortion locked to the reference second, glitch and missed
 * edges), against the old slope frequency and the new phase frequency. */

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mains_phase.h"

#define T_S      7200            /* seconds simulated */
#define ESP_PPM  2.4             /* ESP crystal fast */
#define JIT_US   11.0            /* edge jitter rms, as fit_rms_us on the station */
#define UTC0     1796300000LL    /* UTC of reference second 0 */

static uint64_t s_rng = 88172645463325252ULL;
static double urand(void)
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 7; s_rng ^= s_rng << 17;
    return (double)(s_rng >> 11) / 9007199254740992.0;
}
static double grand(void)
{
    double u1 = urand(), u2 = urand();
    if (u1 < 1e-12) u1 = 1e-12;
    return sqrt(-2 * log(u1)) * cos(6.283185307179586 * u2);
}

/* Grid frequency and its phase (cycles), analytic. */
static double freq(double t)
{
    return 60.0 + 0.015 * sin(2 * M_PI * t / 290) + 0.008 * sin(2 * M_PI * t / 37) + 0.003 * sin(2 * M_PI * t / 3600);
}
static double phase(double t)
{
    return 60.0 * t - 0.015 * 290 / (2 * M_PI) * cos(2 * M_PI * t / 290)
                    - 0.008 * 37 / (2 * M_PI) * cos(2 * M_PI * t / 37)
                    - 0.003 * 3600 / (2 * M_PI) * cos(2 * M_PI * t / 3600);
}

static int64_t esp_us(double t) { return (int64_t)llround(t * (1 + ESP_PPM * 1e-6) * 1e6) + 123456789; }

/* Timestamp distortion locked to the reference second (us, late). */
static int s_distort;
static double distortion(double pos)
{
    if (!s_distort) return 0;
    return pos < 0.1 ? 60.0 : 0.0;          /* first ~6 edges after the reference edge stamped late */
}

typedef struct { int64_t t; } edge_t;
static edge_t *s_edges;
static int s_nedges;

static void make_edges(double glitch_p, double miss_p)
{
    free(s_edges);
    s_edges = malloc(sizeof(edge_t) * (size_t)(T_S + 2) * 62);
    s_nedges = 0;
    /* crossings: phase(t) = k, Newton from the previous one */
    double t = 0;
    long k = (long)ceil(phase(0));
    for (;;) {
        for (int it = 0; it < 4; it++) t -= (phase(t) - k) / freq(t);
        if (t > T_S + 1) break;
        if (urand() >= miss_p) {
            const double pos = t - floor(t);
            double d = 12.5 + 4.0 + JIT_US * grand() + distortion(pos);   /* filter + latency */
            int64_t te = esp_us(t) + (int64_t)llround(d);
            if (urand() < glitch_p) te -= (int64_t)llround(500 + 2100 * urand());   /* glitch counted instead */
            s_edges[s_nedges++].t = te;
        }
        k++;
        t += 1.0 / freq(t);
    }
    /* keep ascending (a glitch can move an edge before its neighbour only by
     * < 2.7 ms, never past it, but sort to be safe) */
    for (int i = 1; i < s_nedges; i++) {
        edge_t e = s_edges[i];
        int j = i - 1;
        while (j >= 0 && s_edges[j].t > e.t) { s_edges[j + 1] = s_edges[j]; j--; }
        s_edges[j + 1] = e;
    }
}

typedef struct {
    double old_bias_mhz, old_rms_mhz;
    double new_bias_mhz, new_rms_mhz;
    double te_max_err_us;
    int new_runs, freqs, refused;
    double bins[MP_BINS];
} result_t;

static void run(int skip_from, int skip_len, result_t *r)
{
    static mp_work_t w;
    mp_track_t tr;
    memset(&tr, 0, sizeof(tr));
    memset(r, 0, sizeof(*r));
    double so = 0, so2 = 0, sn = 0, sn2 = 0;
    int no = 0, nn = 0;
    double bsum[MP_BINS] = {0};
    uint32_t bcnt[MP_BINS] = {0};
    double period = 1e6 / 60;
    int ei = 0;
    int64_t te_anchor_n = -1;
    double pend_x[MP_WIN_MAX], pend_y[MP_WIN_MAX];
    int pend_n = 0;
    double pend_win = 0;
    int64_t pend_a = 0;
    for (int n = 0; n < T_S; n++) {
        const int64_t a = esp_us(n), b = esp_us(n + 1);
        int64_t win[MP_WIN_MAX];
        int m = 0;
        while (ei < s_nedges && s_edges[ei].t < a) ei++;
        while (ei < s_nedges && s_edges[ei].t < b) { if (m < MP_WIN_MAX) win[m++] = s_edges[ei].t; ei++; }
        if (n >= skip_from && n < skip_from + skip_len) continue;
        mp_fit_t f;
        if (!mp_fit(win, m, a, period, &w, &f)) continue;
        period = f.period_us;
        const double truth = phase(n + 1) - phase(n);

        /* old: slope, corrected by the (here exact) crystal error */
        const double old_hz = 1e6 / f.period_us * (1 + ESP_PPM * 1e-6);
        so += (old_hz - truth) * 1e3; so2 += pow((old_hz - truth) * 1e3, 2); no++;

        mp_step_t st;
        if (!mp_track(&tr, a, &f, (UTC0 + n) * 1000000LL, &st)) { r->refused++; continue; }
        if (st.new_run) { r->new_runs++; te_anchor_n = n; }
        if (st.has_freq) {
            const double tr_prev = phase(n) - phase(n - 1);   /* window n-1 */
            sn += (st.freq_hz - tr_prev) * 1e3; sn2 += pow((st.freq_hz - tr_prev) * 1e3, 2); nn++;
            r->freqs++;
            if (pend_n && pend_a == esp_us(n - 1)) mp_resid_bins(pend_x, pend_y, pend_n, pend_win, st.freq_hz, bsum, bcnt);
        }
        if (!isnan(st.te_us) && te_anchor_n >= 0) {
            const double te_true = ((phase(n) - phase((double)te_anchor_n)) / 60.0 - (n - te_anchor_n)) * 1e6;
            const double e = fabs(st.te_us - te_true);
            if (e > r->te_max_err_us) r->te_max_err_us = e;
        }
        pend_n = f.points;
        memcpy(pend_x, w.x, sizeof(double) * (size_t)pend_n);
        memcpy(pend_y, w.y, sizeof(double) * (size_t)pend_n);
        pend_win = (double)(b - a);
        pend_a = a;
    }
    r->old_bias_mhz = so / no; r->old_rms_mhz = sqrt(so2 / no - pow(so / no, 2));
    r->new_bias_mhz = sn / nn; r->new_rms_mhz = sqrt(sn2 / nn - pow(sn / nn, 2));
    for (int i = 0; i < MP_BINS; i++) r->bins[i] = bcnt[i] ? bsum[i] / bcnt[i] : NAN;
}

static void show(const char *name, const result_t *r)
{
    printf("%-34s old %+8.4f mHz (rms %.3f)  new %+8.4f mHz (rms %.3f)  te max err %6.2f us  runs %d  freqs %d\n",
           name, r->old_bias_mhz, r->old_rms_mhz, r->new_bias_mhz, r->new_rms_mhz, r->te_max_err_us, r->new_runs, r->freqs);
}

int main(void)
{
    result_t r;
    setvbuf(stdout, NULL, _IONBF, 0);

    /* 1. Clean edges, no distortion: both methods unbiased. */
    s_distort = 0;
    make_edges(0, 0);
    run(-1, 0, &r);
    show("clean", &r);
    assert(fabs(r.new_bias_mhz) < 0.02);
    assert(fabs(r.old_bias_mhz) < 0.05);
    assert(r.new_rms_mhz < 0.6);
    assert(r.te_max_err_us < 30);
    assert(r.new_runs == 1);

    /* 2. Distortion locked to the second: the slope is biased, the phase is not. */
    s_distort = 1;
    make_edges(0, 0);
    run(-1, 0, &r);
    show("second-locked distortion", &r);
    assert(r.old_bias_mhz > 1.5 && r.old_bias_mhz < 2.5);   /* reproduces the station: about +1.9 mHz */
    assert(fabs(r.new_bias_mhz) < 0.02);
    assert(r.te_max_err_us < 30);
    printf("  residual bins against the true period, us:");
    for (int i = 0; i < MP_BINS; i++) printf(" %+.1f", r.bins[i]);
    printf("\n");
    assert(r.bins[0] - r.bins[MP_BINS - 1] > 40);   /* the 60 us early block shows */

    /* 3. Plus glitch edges and missed edges: the count from timing holds. */
    make_edges(0.005, 0.002);
    run(-1, 0, &r);
    show("distortion + glitches + misses", &r);
    assert(fabs(r.new_bias_mhz) < 0.02);
    assert(r.te_max_err_us < 30);
    assert(r.new_runs == 1);

    /* 4. Five seconds without a fit: bridged, time error continuous. */
    run(3000, 5, &r);
    show("5 s gap", &r);
    assert(r.new_runs == 1);
    assert(r.te_max_err_us < 30);

    /* 5. Fifteen seconds without a fit: a new run, no false cycle count. */
    run(3000, 15, &r);
    show("15 s gap", &r);
    assert(r.new_runs == 2);
    assert(fabs(r.new_bias_mhz) < 0.02);

    printf("mains_phase: all tests passed\n");
    free(s_edges);
    return 0;
}
