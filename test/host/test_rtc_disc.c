/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/* Host tests for main/rtc_disc.c: make -C test/host */

#include "rtc_disc.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int s_fail;
#define CHECK(c, ...) do { if (!(c)) { s_fail++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* Gaussian noise, fixed seed */
static double gauss(double sigma)
{
    double u1 = (rand() + 1.0) / (RAND_MAX + 2.0), u2 = (rand() + 1.0) / (RAND_MAX + 2.0);
    return sigma * sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

/* A simulated RTC: rate ppm0 + k_true * aging (slow positive), hourly SNTP
 * samples with noise, the firmware's 20 ms rewrite rule and the aging loop
 * checked every hour. Returns the final true rate. */
typedef struct { int changes; int rewrites; int8_t aging; double ppm_true; int flips; } sim_t;

static sim_t simulate(double ppm0, double k_true, double noise_us, int hours, int8_t aging0)
{
    sim_t r = { .aging = aging0 };
    rtcd_init(0);
    double off = 0;                  /* true UTC - RTC, us */
    int gross = 0, last_dir = 0;
    for (int h = 1; h <= hours; h++) {
        const double ppm = ppm0 + k_true * r.aging;
        off += ppm * 3600.0;
        const double meas = off + gauss(noise_us);
        rtcd_sample(h * 3600.0, meas);
        if (fabs(meas) > 20000) {
            if (++gross >= 2) {
                const double after = gauss(300);      /* ACK estimate error */
                rtcd_fold(meas - after);   /* the offset before carries that sample's NTP noise */
                off = after;
                gross = 0;
                r.rewrites++;
            }
        } else {
            gross = 0;
        }
        int8_t next;
        if (rtcd_aging_due(r.aging, &next)) {
            const int dir = next > r.aging ? 1 : -1;
            if (last_dir && dir != last_dir) r.flips++;
            last_dir = dir;
            rtcd_aging_applied(r.aging, next);
            r.aging = next;
            r.changes++;
        }
    }
    r.ppm_true = ppm0 + k_true * r.aging;
    return r;
}

static void test_fit_rate(void)
{
    rtcd_init(0);
    for (int h = 0; h < 72; h++) rtcd_sample(h * 3600.0, 0.86 * h * 3600.0 + gauss(1000));
    rtcd_fit_t f;
    rtcd_fit(&f);
    CHECK(f.valid, "fit not valid");
    CHECK(fabs(f.ppm - 0.86) < 0.005, "ppm %.4f", f.ppm);
    CHECK(f.rms_ms > 0.7 && f.rms_ms < 1.3, "rms %.2f", f.rms_ms);
    CHECK(fabs(f.span_h - 71) < 1e-9, "span %.2f", f.span_h);
}

static void test_fold(void)
{
    /* 2 ppm, rewrites every 3 h: the folded fit must still read 2 ppm. */
    rtcd_init(0);
    double off = 0;
    for (int h = 0; h < 48; h++) {
        off += 2.0 * 3600;
        rtcd_sample(h * 3600.0, off + gauss(500));
        if (off > 20000) { rtcd_fold(off - 100); off = 100; }
    }
    rtcd_fit_t f;
    rtcd_fit(&f);
    CHECK(fabs(f.ppm - 2.0) < 0.01, "folded ppm %.4f", f.ppm);
    CHECK(f.rms_ms < 1.0, "folded rms %.2f", f.rms_ms);
}

static void test_not_early(void)
{
    rtcd_init(0);
    for (int h = 0; h < 40; h++) rtcd_sample(h * 3600.0, 1.0 * h * 3600.0);
    int8_t next;
    CHECK(!rtcd_aging_due(0, &next), "aging moved before 48 h");
}

static void test_deadband(void)
{
    rtcd_init(0);
    for (int h = 0; h < 100; h++) rtcd_sample(h * 3600.0, 0.03 * h * 3600.0 + gauss(1000));
    int8_t next;
    CHECK(!rtcd_aging_due(0, &next), "aging moved inside the deadband");
}

static void test_noisy(void)
{
    rtcd_init(0);
    for (int h = 0; h < 100; h++) rtcd_sample(h * 3600.0, 1.0 * h * 3600.0 + gauss(8000));
    int8_t next;
    CHECK(!rtcd_aging_due(0, &next), "aging moved on an rms over 5 ms");
}

static void test_converge(double ppm0, double k_true, const char *name)
{
    sim_t r = simulate(ppm0, k_true, 1000, 30 * 24, 0);
    printf("  %-28s aging %+4d, rate %+.3f ppm, %d changes, %d rewrites, k %.3f\n",
           name, r.aging, r.ppm_true, r.changes, r.rewrites, rtcd_k());
    CHECK(fabs(r.ppm_true) < 0.06, "%s: rate left %+.3f ppm", name, r.ppm_true);
    CHECK(r.changes <= 5, "%s: %d changes", name, r.changes);
    CHECK(r.flips <= 1, "%s: %d direction flips", name, r.flips);
}

int main(void)
{
    srand(12345);
    test_fit_rate();
    test_fold();
    test_not_early();
    test_deadband();
    test_noisy();
    printf("aging loop, 30 days, 1 ms NTP noise:\n");
    test_converge(0.86, 0.049, "slow, 0.049 ppm/step");
    test_converge(0.86, 0.10, "slow, 0.10 ppm/step");
    test_converge(-1.7, 0.07, "fast, 0.07 ppm/step");
    test_converge(1.9, 0.13, "slow, 0.13 ppm/step");
    printf(s_fail ? "%d FAILED\n" : "all passed\n", s_fail);
    return s_fail ? 1 : 0;
}
