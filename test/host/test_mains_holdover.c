/* SPDX-License-Identifier: MIT */
/* Copyright (c) 2026 Vlad Patoka (VE3VPT) <https://www.patoka.ca> */
/* Host test for the reference holdover in mains_pcnt_diag.c: the real file,
 * its interrupt entry points and its task passes, driven by a synthetic grid
 * and a GPS PPS that stops, flaps and comes back. The timebase is a stand-in
 * that keeps the real one's rules: pps quality for 30 s after the last edge
 * and from the 10th edge after a return, NTP a few ms off otherwise. */

#include <stdarg.h>
#include <stdio.h>

#include "../../main/mains_pcnt_diag.c"

#define UTC0 1797900000LL        /* UTC of true second 0 */

static int s_fail;
#define CHECK(c, ...) do { if (!(c)) { s_fail++; printf("  FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double gauss(double sigma)
{
    const double u1 = (rand() + 1.0) / (RAND_MAX + 2.0), u2 = (rand() + 1.0) / (RAND_MAX + 2.0);
    return sigma * sqrt(-2 * log(u1)) * cos(2 * M_PI * u2);
}

/* The grid: frequency and phase (cycles) at true time t. */
static double phase(double t)
{
    return 60.0 * t - 0.015 * 290 / (2 * M_PI) * cos(2 * M_PI * t / 290)
                    - 0.008 * 37 / (2 * M_PI) * cos(2 * M_PI * t / 37);
}
static double freq(double t)
{
    return 60.0 + 0.015 * sin(2 * M_PI * t / 290) + 0.008 * sin(2 * M_PI * t / 37);
}

/* The ESP crystal: ppm0, changing by drift_ppm at drift_t. */
static double s_ppm0, s_drift_ppm, s_drift_t;
static int64_t esp_us(double t)
{
    const double late = t > s_drift_t ? t - s_drift_t : 0;
    return 50000000 + llround(t * 1e6 + t * s_ppm0 + late * s_drift_ppm);
}

static double s_now_t;           /* true time */
int64_t esp_timer_get_time(void) { return esp_us(s_now_t); }

static int s_log_enter, s_log_exit, s_log_again;
void test_log(char level, const char *fmt, ...)
{
    if (strstr(fmt, "reference stopped")) s_log_enter++;
    if (strstr(fmt, "reference back")) s_log_exit++;
    if (strstr(fmt, "laid out again")) s_log_again++;
    if (level == 'I' && strstr(fmt, "PCNT: raw")) return;
    va_list ap;
    va_start(ap, fmt);
    printf("  %9.2f %c ", s_now_t, level);
    vprintf(fmt, ap);
    printf("\n");
    va_end(ap);
}

void fault_raise(fault_id_t id) { (void)id; }
void fault_clear(fault_id_t id) { (void)id; }

/* Timebase stand-in */
static double s_edge_true;       /* true time of the last PPS edge, < 0 = none yet */
static int s_edges_in_row;
static bool s_time_valid;
static double s_ntp_err_us, s_ntp_drift;    /* station clock error without pps: offset, us per s */
static double s_fit_ppm;

static bool pps_good(void) { return s_edges_in_row >= 10 && s_now_t - s_edge_true < 30; }

int64_t timebase_esp_to_utc_us(int64_t t)
{
    if (!s_time_valid) return 0;
    const double tt = s_now_t - (double)(esp_us(s_now_t) - t) / 1e6;
    const double err = pps_good() ? gauss(15) : s_ntp_err_us + s_ntp_drift * tt;
    return UTC0 * 1000000 + llround(tt * 1e6 + err);
}

void timebase_get_status(tb_status_t *out)
{
    *out = (tb_status_t){ .ref = TB_REF_GPS, .time_valid = s_time_valid };
    out->quality = !s_time_valid ? TB_TQ_NONE : pps_good() ? TB_TQ_PPS : TB_TQ_NTP;
    out->rate_valid = s_edges_in_row >= 10 && s_now_t - s_edge_true < 3;
    out->esp_ppm = s_fit_ppm;
}

static void pps_edge(double t)
{
    if (s_edge_true < 0 || t - s_edge_true > 30.5) s_edges_in_row = 0;
    s_edges_in_row++;
    s_edge_true = t;
    if (s_edges_in_row >= 10) s_fit_ppm = s_ppm0 + (t > s_drift_t ? s_drift_ppm : 0);
    mains_diag_ref_edge(esp_us(t));
}

/* One scenario from a freshly booted module. pps(n): is there an edge at
 * true second n. Records are checked against the grid as they come. */
typedef struct {
    int recs, holes, longest_hole, dup, bad_tq, held_recs;
    double f_max_mhz;            /* worst frequency error */
    double te_max_held_us;       /* worst time error against truth, pps-anchored, in the outage */
    double te_max_pps_us;        /* the same for records of pps quality */
    uint32_t runs;
    int absent;                  /* once-a-second status polls without a frequency */
} res_t;

static void scenario(const char *name, int secs, int from, int to, bool (*pps)(int), res_t *r)
{
    printf("%s\n", name);
    memset(r, 0, sizeof(*r));
    s_ref_head = s_ref_tail = s_edge_head = s_edge_tail = 0;
    s_accepted = s_rejected = 0;
    s_accept_t = s_bucket_t = 0;
    s_bucket_n = 0;
    s_storm_off = false;
    memset(&s_gate, 0, sizeof(s_gate));
    memset(&s_last, 0, sizeof(s_last));
    memset(&s_prev, 0, sizeof(s_prev));
    memset(&s_avg, 0, sizeof(s_avg));
    memset(&s_track, 0, sizeof(s_track));
    memset(&s_hold, 0, sizeof(s_hold));
    memset(&s_hist, 0, sizeof(s_hist));
    memset(&s_fit1, 0, sizeof(s_fit1));
    memset(&s_phase, 0, sizeof(s_phase));
    s_pend.valid = false;
    s_rate_known = false;
    s_good_us = s_done_us = 0;
    s_period_us = 1e6 / 60;
    s_phase_runs = 0;
    s_log_enter = s_log_exit = s_log_again = 0;
    s_edge_true = -1;
    s_edges_in_row = 0;
    s_fit_ppm = 0;
    s_now_t = 0;
    free(s_recs);
    s_ready = false;
    CHECK(mains_init() == ESP_OK, "init");

    uint32_t cursor = 0;
    s_rec_seq = 0;
    int64_t prev_utc = 0;
    double te_off = NAN;
    double tz = 0.3;             /* next crossing */
    long k = (long)ceil(phase(tz));
    double tsk = 1.37;           /* the task's own phase against the second */
    int n = 1;
    while (s_now_t < secs) {
        double tc = tz;
        for (int it = 0; it < 4; it++) tc -= (phase(tc) - (double)k) / freq(tc);
        if (n <= tc && n <= tsk) {
            s_now_t = n;
            if (pps(n)) pps_edge(n);
            n++;
        } else if (tc <= tsk) {
            s_now_t = tc + (16.0 + fabs(gauss(5))) / 1e6;
            (void)on_filtered_edge(s_filtered.unit, NULL, NULL);
            tz = tc + 1 / 60.0;
            k++;
        } else {
            s_now_t = tsk;
            tsk += 1.0013;       /* the delay plus its own run time: drifts through the second */
            freq_pass(esp_timer_get_time());
            mains_status_t st;
            mains_get_status(&st);
            if (s_now_t > 70 && !(st.present && !isnan(st.freq_hz) && st.time_error_valid)) r->absent++;
            mains_rec_t rec[8];
            uint32_t first, next;
            const int got = mains_records(cursor, rec, 8, &first, &next);
            for (int i = 0; i < got; i++) {
                const int64_t s = (int64_t)rec[i].utc_s - UTC0;
                const bool held = from >= 0 && s >= from && s < to;
                const int tq = rec[i].flags >> MAINS_REC_TQ_SHIFT & 3;
                if (prev_utc && s <= prev_utc) r->dup++;
                if (prev_utc && s > prev_utc + 1) {
                    r->holes++;
                    if (s - prev_utc - 1 > r->longest_hole) r->longest_hole = (int)(s - prev_utc - 1);
                }
                prev_utc = s;
                r->recs++;
                const double fe = fabs(60.0 + rec[i].f_uhz * 1e-6 - (phase(s + 1) - phase(s))) * 1e3;
                if (fe > r->f_max_mhz) r->f_max_mhz = fe;
                /* time error against truth, both from the first pps record */
                const double te_true = (phase(s) / 60.0 - (double)s) * 1e6;
                if (isnan(te_off) && tq == TB_TQ_PPS) te_off = rec[i].te_us - te_true;
                const double te = fabs(rec[i].te_us - te_true - te_off);
                if (held) {
                    r->held_recs++;
                    if (tq == TB_TQ_PPS) r->bad_tq++;
                    if (te > r->te_max_held_us) r->te_max_held_us = te;
                } else if (tq == TB_TQ_PPS && te > r->te_max_pps_us) {
                    r->te_max_pps_us = te;
                }
            }
            cursor = next;
        }
    }
    r->runs = s_phase_runs;
    printf("  records %d (held %d), holes %d (longest %d s), f err max %.3f mHz, te err max %.1f us held, %.1f us pps, "
           "runs %u, no status %d\n", r->recs, r->held_recs, r->holes, r->longest_hole, r->f_max_mhz,
           r->te_max_held_us, r->te_max_pps_us, (unsigned)r->runs, r->absent);
}

#define OUT_FROM 600
#define OUT_LEN  11354           /* 2026-12-22, 07:21:51 to 10:31:05 UTC */
static bool pps_always(int n) { (void)n; return true; }
static bool pps_never(int n) { (void)n; return false; }
static bool pps_outage(int n) { return n <= OUT_FROM || n >= OUT_FROM + OUT_LEN; }
static bool pps_one_missing(int n) { return n != 300 && n != 500; }
static bool pps_flap(int n)      /* as the log: gone, back for a few seconds, gone, back */
{
    return n <= 300 || (n >= 309 && n <= 315) || n == 330 || n == 345 || n >= 700;
}

int main(void)
{
    res_t r;
    setvbuf(stdout, NULL, _IONBF, 0);
    s_time_valid = true;
    s_ppm0 = 5.525;
    s_drift_ppm = 0;
    s_drift_t = 1e9;
    s_ntp_err_us = 4000;
    s_ntp_drift = 0;

    scenario("PPS throughout: no holdover, nothing changes", 1200, -1, -1, pps_always, &r);
    CHECK(s_log_enter == 0 && r.holes == 0 && r.dup == 0 && r.runs == 2, "clean run disturbed");
    CHECK(r.f_max_mhz < 1.0 && r.te_max_pps_us < 40, "accuracy");
    const double f_clean = r.f_max_mhz;

    /* The outage of 2026-12-22, with the crystal 0.32 ppm off its last rate:
     * what the PPS spacing across it (11352.059025 s) says it was. */
    s_drift_ppm = -0.32;
    s_drift_t = OUT_FROM;
    scenario("3 h 9 min without PPS", OUT_FROM + OUT_LEN + 300, OUT_FROM, OUT_FROM + OUT_LEN, pps_outage, &r);
    CHECK(s_log_enter == 1 && s_log_exit == 1 && s_log_again == 0, "enter %d exit %d again %d", s_log_enter, s_log_exit, s_log_again);
    CHECK(r.held_recs >= OUT_LEN - 1, "only %d held records", r.held_recs);
    CHECK(r.holes <= 1 && r.longest_hole <= 3 && r.dup == 0, "holes");
    CHECK(r.bad_tq == 0, "%d held records claim pps", r.bad_tq);
    CHECK(r.f_max_mhz < f_clean + 0.1, "frequency error");
    CHECK(r.te_max_held_us > 3000 && r.te_max_held_us < 4500, "held time error is the crystal's drift");
    CHECK(r.te_max_pps_us < 40 && r.runs == 2, "time error doesn't carry on after the outage");
    CHECK(r.absent <= 5, "status gone for %d s", r.absent);

    /* A cold night: the crystal moves 10 ppm, the grids end 113 ms apart. */
    s_drift_ppm = 10;
    scenario("the same with 10 ppm of crystal drift", OUT_FROM + OUT_LEN + 300, OUT_FROM, OUT_FROM + OUT_LEN, pps_outage, &r);
    CHECK(s_log_enter == 1 && s_log_exit == 1 && s_log_again == 0, "log");
    CHECK(r.holes <= 1 && r.longest_hole <= 3 && r.dup == 0, "holes");
    CHECK(r.f_max_mhz < f_clean + 0.8, "frequency error");
    CHECK(r.te_max_pps_us < 40 && r.runs == 2, "time error doesn't carry on after the outage");

    s_drift_ppm = 0;
    s_drift_t = 1e9;
    scenario("single missing edges", 900, 300, 301, pps_one_missing, &r);
    CHECK(r.longest_hole <= 3 && r.dup == 0 && r.runs == 2, "missing edge");
    CHECK(r.f_max_mhz < f_clean + 0.1 && r.te_max_pps_us < 40, "accuracy");

    scenario("PPS flaps before it goes", 1000, 346, 700, pps_flap, &r);
    CHECK(r.longest_hole <= 3 && r.dup == 0 && r.runs == 2 && r.bad_tq == 0, "flapping");
    CHECK(r.f_max_mhz < f_clean + 0.1 && r.te_max_pps_us < 40, "accuracy");
    CHECK(!s_hold.on, "holdover stuck");

    /* Station clock leaving the count behind: laid out again, not mislabelled. */
    s_ntp_drift = 50;
    scenario("station clock drifts 50 us/s from the count", OUT_FROM + OUT_LEN + 300, OUT_FROM, OUT_FROM + OUT_LEN, pps_outage, &r);
    CHECK(s_log_again >= 1 && s_log_again <= 3, "laid out again %d times", s_log_again);
    CHECK(r.longest_hole <= 3 && r.dup == 0 && !s_hold.on, "holes");
    s_ntp_drift = 0;

    scenario("no PPS since boot: no rate, no records, as before", 600, -1, -1, pps_never, &r);
    CHECK(r.recs == 0 && s_log_enter == 0, "%d records", r.recs);

    s_time_valid = false;
    scenario("no wall clock: no records", 900, -1, -1, pps_flap, &r);
    CHECK(r.recs == 0 && s_log_enter == 0, "%d records", r.recs);

    printf(s_fail ? "mains_holdover: %d FAILED\n" : "mains_holdover: all tests passed\n", s_fail);
    return s_fail != 0;
}
