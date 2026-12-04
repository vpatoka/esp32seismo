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

/* ── Acceptance window: the interrupt path, emulated ───────────────────── */
typedef struct { int64_t t, t_true; long cyc; } fedge_t;

static int cmp_fedge(const void *a, const void *b)
{
    const fedge_t *x = a, *y = b;
    return x->t < y->t ? -1 : x->t > y->t;
}

typedef struct { long good, missed, bad, spurs, empty, hits; } gate_res_t;

#define GOOD_US 200     /* an edge this close to the true crossing is a usable timestamp */

/* One filtered-edge stream through the lockout alone (use_gate 0) or the
 * window with the lockout as its fallback (use_gate 1). */
static void gate_run(const fedge_t *e, int n, long ncyc, int use_gate, int64_t first_anchor, gate_res_t *r)
{
    memset(r, 0, sizeof(*r));
    mp_gate_t g = { .enabled = use_gate != 0, .period_q = (int64_t)llround(1e6 / 60.0 * (1 << MP_Q)) };
    if (use_gate && first_anchor) mp_gate_anchor(&g, first_anchor);
    int64_t last = 0;
    char *got = calloc((size_t)ncyc + 2, 1);
    /* used edges are looked up by time to judge them */
    #define USE(tt) do { \
        int lo_ = 0, hi_ = n - 1; while (lo_ < hi_) { int m_ = (lo_ + hi_) / 2; if (e[m_].t < (tt)) lo_ = m_ + 1; else hi_ = m_; } \
        const fedge_t *u_ = &e[lo_]; \
        if (llabs(u_->t - u_->t_true) <= GOOD_US && !got[u_->cyc]) { got[u_->cyc] = 1; r->good++; } else r->bad++; \
        last = (tt); } while (0)
    for (int i = 0; i < n; i++) {
        const int64_t t = e[i].t;
        int64_t pub;
        const int gr = mp_gate_edge(&g, t, &pub);
        if (pub) USE(pub);
        if (gr == MP_GATE_HELD || gr == MP_GATE_SPUR) continue;
        if (!last || t - last >= 14000) {                         /* lockout */
            USE(t);
            mp_gate_anchor(&g, t);
        }
    }
    #undef USE
    for (long c = 0; c < ncyc; c++) if (!got[c]) r->missed++;
    r->spurs = g.spurs; r->empty = g.empty; r->hits = g.hits;
    free(got);
}

static void test_gate(void)
{
    const int secs = 3600;
    const long ncyc_max = (long)(secs * 61);
    fedge_t *e = malloc(sizeof(fedge_t) * (size_t)ncyc_max * 6);
    char *usable = calloc((size_t)ncyc_max, 1);
    int n = 0;
    long ncyc = 0;
    double t = 0.2;
    long k = (long)ceil(phase(t));
    for (;;) {
        for (int it = 0; it < 4; it++) t -= (phase(t) - k) / freq(t);
        if (t > secs) break;
        const int64_t tt = esp_us(t) + 16;
        const int64_t tr = tt + (int64_t)llround(15.0 * grand());
        if (urand() >= 0.003) { e[n++] = (fedge_t){ tr, tt, ncyc }; usable[ncyc] = 1; }   /* the real edge, or missed */
        if (urand() < 0.3) {                                                  /* burst remnants after it */
            int extra = 1 + (int)(urand() * 3);
            for (int j = 0; j < extra; j++) { e[n++] = (fedge_t){ tr + 15 + (int64_t)(urand() * 60), tt, ncyc }; usable[ncyc] = 1; }
        }
        if (urand() < 0.2) e[n++] = (fedge_t){ tr + 12800 + (int64_t)(200 * grand()), tt, ncyc };   /* the spike */
        if (urand() < 0.01) e[n++] = (fedge_t){ tr + 14500 + (int64_t)(urand() * 1500), tt, ncyc };  /* beats the lockout */
        ncyc++;
        k++;
        t += 1.0 / freq(t);
    }
    qsort(e, (size_t)n, sizeof(fedge_t), cmp_fedge);
    long absent = 0;
    for (long c = 0; c < ncyc; c++) if (!usable[c]) absent++;

    gate_res_t lo, gw, gs;
    gate_run(e, n, ncyc, 0, 0, &lo);
    gate_run(e, n, ncyc, 1, 0, &gw);
    gate_run(e, n, ncyc, 1, e[0].t + 3900, &gs);   /* first anchor on a spur */
    printf("gate: %ld crossings, %ld with no usable edge\n", ncyc, absent);
    printf("  lockout only    : good %ld, missed %ld, bad edges used %ld\n", lo.good, lo.missed, lo.bad);
    printf("  window+lockout  : good %ld, missed %ld, bad edges used %ld | hits %ld spurs %ld empty %ld\n",
           gw.good, gw.missed, gw.bad, gw.hits, gw.spurs, gw.empty);
    printf("  anchored on spur: good %ld, missed %ld, bad edges used %ld | empty %ld\n", gs.good, gs.missed, gs.bad, gs.empty);
    /* The window misses only crossings that had no usable edge, and uses no bad ones. */
    assert(gw.missed <= absent + 1);
    /* Bad only where a crossing had no edge and a spur fell in its window:
     * 0.7 to 1.5 ms off, so the fit's outlier pass drops it. */
    assert(gw.bad <= 20);
    assert(labs(gw.empty + gw.bad - absent) <= 3);   /* a spur that filled an empty window is a hit */
    assert(lo.bad > 100 && lo.missed > gw.missed);
    /* Anchored on a spur, it lets go after MP_WIN_MAX_EMPTY windows and recovers. */
    assert(gs.missed <= absent + MP_WIN_MAX_EMPTY + 3);   /* one-time: let go after 4 windows, re-anchor */
    assert(gs.bad <= 20);
    free(usable);
    free(e);
}

/* A run anchored under NTP (edges named 4.3 ms late) when PPS arrives at
 * second 60: without a re-anchor the time error is off by 4.3 ms from then
 * on, with it the error is gone and the frequency runs on without a gap. */
static void reanchor_run(int do_reanchor, int *runs, int *freqs, double *err_after)
{
    static mp_work_t w;
    mp_track_t tr;
    memset(&tr, 0, sizeof(tr));
    double period = 1e6 / 60;
    int ei = 0, pps_n = -1;
    *runs = *freqs = 0;
    *err_after = 0;
    for (int n = 0; n < 600; n++) {
        const int64_t a = esp_us(n), b = esp_us(n + 1);
        int64_t win[MP_WIN_MAX];
        int m = 0;
        while (ei < s_nedges && s_edges[ei].t < a) ei++;
        while (ei < s_nedges && s_edges[ei].t < b) { if (m < MP_WIN_MAX) win[m++] = s_edges[ei].t; ei++; }
        mp_fit_t f;
        if (!mp_fit(win, m, a, period, &w, &f)) continue;
        period = f.period_us;
        const int pps = n >= 60;
        const int64_t utc = (UTC0 + n) * 1000000LL + (pps ? 0 : 4300);
        mp_step_t st;
        assert(mp_track(&tr, a, &f, utc, &st));
        if (st.new_run) (*runs)++;
        if (st.has_freq) (*freqs)++;
        if (pps && pps_n < 0) {
            pps_n = n;
            if (do_reanchor) { mp_track_reanchor(&tr, utc); st.te_us = 0; }
        }
        if (pps_n < 0) continue;
        const int anchor = do_reanchor ? pps_n : 0;
        const double te_true = ((phase(n) - phase((double)anchor)) / 60.0 - (n - anchor)) * 1e6;
        const double e = fabs(st.te_us - te_true);
        if (e > *err_after) *err_after = e;
    }
}

static void test_reanchor(void)
{
    s_distort = 0;
    make_edges(0, 0);
    int r0, f0, r1, f1;
    double e0, e1;
    reanchor_run(0, &r0, &f0, &e0);
    reanchor_run(1, &r1, &f1, &e1);
    printf("reanchor: after PPS arrives, time error off by %.1f us without it, %.1f us with it; runs %d, freqs %d of 599\n",
           e0, e1, r1, f1);
    assert(e0 > 4000);                    /* the NTP anchor's 4.3 ms stays in without it */
    assert(e1 < 30);                      /* and is gone with it */
    assert(r1 == 1 && f1 == 599);         /* one run, no frequency gap at the re-anchor */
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

    /* 6. Acceptance window against the lockout. */
    test_gate();

    /* 7. Re-anchor when the time becomes PPS-grade. */
    test_reanchor();

    printf("mains_phase: all tests passed\n");
    free(s_edges);
    return 0;
}
