/* The heart's electrical timing (conduction.c): when the atria and the
 * ventricles fire in each rhythm, how the AV node passes or blocks an
 * impulse, and the ectopic beats an irritable ventricle adds. */
#include "conduction.h"
#include "test_util.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define TICK (1.0 / 60.0)

typedef struct {
    int beats, ectopic, pr_bad;
    double rr[2048];
    int n_rr;
    double t_beat[2048];
    int ect[2048];
} cond_log;

/* Runs seconds of conduction, logging every ventricular beat. */
static void run(conduction *k, const conduction_input *in, double seconds, uint32_t seed, cond_log *log)
{
    memset(log, 0, sizeof *log);
    k->rng = seed;
    double t = 0.0, last = -1.0;
    int ticks = (int)lround(seconds / TICK);
    for (int i = 0; i < ticks; i++) {
        int n = cond_step(k, in, t, TICK);
        t += TICK;
        if (n <= 0) continue;
        log->beats += n;
        if (k->last_ectopic) log->ectopic++;
        if (!k->last_ectopic && (k->t_vent - k->t_atria < 0.12 || k->t_vent - k->t_atria > 0.20)) log->pr_bad++;
        if (log->n_rr < 2048) {
            log->t_beat[log->n_rr] = k->t_vent;
            log->ect[log->n_rr] = k->last_ectopic;
            log->rr[log->n_rr] = last >= 0.0 ? k->t_vent - last : 0.0;
            log->n_rr++;
        }
        last = k->t_vent;
    }
}

static conduction_input sinus_input(float rate)
{
    conduction_input in = {0};
    in.sa_rate = rate;
    in.av_delay = 0.16f;
    in.rhythm = RHYTHM_SINUS;
    return in;
}

static cond_log g_log, g_log2;

static void test_cond_sinus(void)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(70.0f);
    run(&k, &in, 60.0, 1u, &g_log);
    CHECK(g_log.beats >= 69 && g_log.beats <= 71);
    CHECK(g_log.pr_bad == 0);
    CHECK(g_log.ectopic == 0);
}

/* The PR interval follows the delay the nerves set. */
static void test_cond_autonomic_av(void)
{
    const float delays[2] = {0.12f, 0.20f};
    for (int d = 0; d < 2; d++) {
        conduction k;
        cond_init(&k);
        conduction_input in = sinus_input(70.0f);
        in.av_delay = delays[d];
        k.rng = 7u;
        double t = 0.0, worst = 0.0;
        for (int i = 0; i < 1800; i++) {
            if (cond_step(&k, &in, t, TICK) > 0) worst = fmax(worst, fabs(k.t_vent - k.t_atria - (double)delays[d]));
            t += TICK;
        }
        CHECK(worst < 0.005);
    }
}

/* Complete heart block: the atria keep the sinus rate, the ventricles
 * fall back on their own slow escape rhythm. */
static void test_cond_avb3(void)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(80.0f);
    in.rhythm = RHYTHM_AVB3;
    k.rng = 3u;
    double t = 0.0, last_a = -1.0;
    int atrial = 0, vent = 0;
    for (int i = 0; i < 3600; i++) {
        vent += cond_step(&k, &in, t, TICK);
        if (k.t_atria != last_a) atrial++;
        last_a = k.t_atria;
        t += TICK;
    }
    CHECK(vent >= 30 && vent <= 40);
    CHECK(atrial >= 78 && atrial <= 82);
}

/* Atrial fibrillation: an irregularly irregular ventricle at 90-150. */
static void test_cond_af(void)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(70.0f);
    in.rhythm = RHYTHM_AF;
    run(&k, &in, 120.0, 11u, &g_log);
    double mean = 0.0, var = 0.0;
    int n = 0;
    for (int i = 1; i < g_log.n_rr; i++) {
        mean += g_log.rr[i];
        n++;
    }
    mean /= n;
    for (int i = 1; i < g_log.n_rr; i++) var += (g_log.rr[i] - mean) * (g_log.rr[i] - mean);
    double cv = sqrt(var / n) / mean;
    CHECK(cv > 0.12);
    CHECK(60.0 / mean > 90.0 && 60.0 / mean < 150.0);
}

/* Fast AF under full sympathetic drive: the ventricles' refractory time
 * shortens with the rate, so the response runs well past 240 a minute,
 * but never faster than a beat every 0.19 s (~315 a minute). */
static void test_cond_af_fast(void)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(220.0f);
    in.rhythm = RHYTHM_AF;
    run(&k, &in, 60.0, 13u, &g_log);
    int over = 0;
    double rr_min = 1.0;
    for (int i = 1; i < g_log.n_rr; i++) {
        over += g_log.rr[i] < 60.0 / 240.0;
        rr_min = fmin(rr_min, g_log.rr[i]);
    }
    CHECK(over > 10);
    CHECK(rr_min >= 0.19 - 1e-9);
}

static void test_cond_fast_slow(void)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(70.0f);
    in.rhythm = RHYTHM_VT;
    run(&k, &in, 60.0, 5u, &g_log);
    CHECK(fabs(g_log.beats - COND_VT_RATE) <= 5.0);
    cond_init(&k);
    in.rhythm = RHYTHM_PVT;
    run(&k, &in, 60.0, 5u, &g_log);
    CHECK(fabs(g_log.beats - COND_PVT_RATE) <= 5.0);
    cond_init(&k);
    in.rhythm = RHYTHM_ASYSTOLE;
    run(&k, &in, 60.0, 5u, &g_log);
    CHECK(g_log.beats == 0);
    /* A rhythm switched mid-run takes over at once. */
    cond_init(&k);
    in.rhythm = RHYTHM_SINUS;
    run(&k, &in, 10.0, 5u, &g_log);
    in.rhythm = RHYTHM_VT;
    run(&k, &in, 10.0, 5u, &g_log);
    CHECK(fabs(g_log.beats - COND_VT_RATE / 6.0) <= 2.0);
}

/* Ectopic beats come at the rate asked, each early and followed by a
 * compensatory pause: the sinus beat after it is blocked, so the beat
 * after that lands two sinus cycles after the one before the ectopic. */
static void test_cond_ectopic_rate(void)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(70.0f);
    in.irritability = 0.05f;
    run(&k, &in, 600.0, 21u, &g_log);
    CHECK(g_log.ectopic <= 2);
    cond_init(&k);
    in.irritability = 6.0f;
    run(&k, &in, 600.0, 21u, &g_log);
    CHECK(g_log.ectopic >= 40 && g_log.ectopic <= 80);
    double rr = 60.0 / 70.0;
    int early = 1, pause = 1, checked = 0;
    for (int i = 1; i + 1 < g_log.n_rr; i++) {
        if (!g_log.ect[i] || g_log.ect[i - 1] || g_log.ect[i + 1]) continue;
        early &= g_log.t_beat[i] - g_log.t_beat[i - 1] < rr - 0.05;
        pause &= fabs(g_log.t_beat[i + 1] - g_log.t_beat[i - 1] - 2.0 * rr) < 0.03;
        checked++;
    }
    CHECK(checked > 20);
    CHECK(early);
    CHECK(pause);
}

/* Beats are timed exactly inside a step, not snapped to it: the same
 * sinus rhythm stepped at 60 Hz and at 144 Hz fires its ventricles at the
 * same moments, to well under a millisecond, and keeps the PR interval. */
static void test_cond_beat_timing(void)
{
    conduction a, b;
    cond_init(&a);
    cond_init(&b);
    const conduction_input in = sinus_input(73.0f);
    double t_a[128] = {0}, t_b[128] = {0};
    int n_a = 0, n_b = 0;
    a.rng = b.rng = 5u;
    for (int i = 0; i < 60 * 60; i++)
        if (cond_step(&a, &in, i / 60.0, 1.0 / 60.0) > 0 && n_a < 128) t_a[n_a++] = a.t_vent;
    for (int i = 0; i < 60 * 144; i++)
        if (cond_step(&b, &in, i / 144.0, 1.0 / 144.0) > 0 && n_b < 128) t_b[n_b++] = b.t_vent;
    double worst = 0.0;
    for (int i = 0; i < n_a && i < n_b; i++) worst = fmax(worst, fabs(t_a[i] - t_b[i]));
    CHECK(n_a == n_b && n_a > 60);
    CHECK(worst < 1e-4);
    CHECK(fabs(a.t_vent - a.t_atria - 0.16) < 1e-3);
}

static void test_cond_replay(void)
{
    conduction a, b;
    cond_init(&a);
    cond_init(&b);
    conduction_input in = sinus_input(70.0f);
    in.rhythm = RHYTHM_AF;
    in.irritability = 3.0f;
    run(&a, &in, 120.0, 99u, &g_log);
    run(&b, &in, 120.0, 99u, &g_log2);
    int same = g_log.n_rr == g_log2.n_rr;
    for (size_t i = 0; i < sizeof g_log.t_beat / sizeof g_log.t_beat[0]; i++)
        same &= g_log.t_beat[i] == g_log2.t_beat[i];
    CHECK(same);
}

/* Every atrial impulse over seconds at 70 a minute in rhythm r: the PR of
 * each that reached the ventricles, -1 for each blocked; and how many
 * ventricular beats came from elsewhere (the escape pacemaker). */
typedef struct {
    double pr[256];
    int n, other;
} av_trace;

static void trace_av(int rhythm, double seconds, uint32_t seed, av_trace *tr)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(70.0f);
    in.rhythm = rhythm;
    k.rng = seed;
    memset(tr, 0, sizeof *tr);
    double t = 0.0, last_a = -1.0, last_v = -1.0;
    for (int i = 0; i < (int)lround(seconds / TICK); i++) {
        cond_step(&k, &in, t, TICK);
        t += TICK;
        if (k.t_atria != last_a && tr->n < 256) tr->pr[tr->n++] = -1.0;
        last_a = k.t_atria;
        if (k.t_vent == last_v) continue;
        /* An escape beat comes one escape interval after the last beat. */
        int escape = last_v >= 0.0 && fabs(k.t_vent - last_v - 60.0 / COND_ESCAPE_RATE) < 1e-6;
        last_v = k.t_vent;
        if (!escape && tr->n > 0 && tr->pr[tr->n - 1] < 0.0 && k.t_vent - k.t_atria < 0.6)
            tr->pr[tr->n - 1] = k.t_vent - k.t_atria;
        else tr->other++;
    }
}

/* First degree: every impulse through, each held the same, past 0.2 s. */
static void test_cond_avb1(void)
{
    av_trace tr;
    trace_av(RHYTHM_AVB1, 60.0, 5u, &tr);
    int bad = 0;
    for (int i = 0; i < tr.n - 1; i++) bad += fabs(tr.pr[i] - (0.16 + COND_AVB1_EXTRA)) > 1e-6;
    CHECK(tr.n >= 69 && tr.n <= 71 && bad == 0 && tr.other == 0);
    CHECK(0.16 + COND_AVB1_EXTRA > 0.2);
}

/* Wenckebach: groups of two to four conducted beats, each group starting
 * from the same PR, every PR longer than the last by less each time (so
 * the R-R intervals shorten through the group), then one dropped. */
static void test_cond_wenckebach(void)
{
    av_trace tr;
    trace_av(RHYTHM_WENCK, 120.0, 6u, &tr);
    int seen[5] = {0}, bad = 0, i = 0;
    while (i < tr.n && tr.pr[i] >= 0.0) i++; /* from the first dropped beat */
    for (;;) {
        int j = i + 1;
        while (j < tr.n && tr.pr[j] >= 0.0) j++;
        if (j >= tr.n) break;
        const double *g = tr.pr + i + 1;
        int len = j - i - 1;
        if (len < 2 || len > 4 || fabs(g[0] - (0.16 + 0.06)) > 1e-6) bad++;
        for (int m = 1; m < len; m++) {
            if (g[m] <= g[m - 1]) bad++;
            if (m >= 2 && g[m] - g[m - 1] >= g[m - 1] - g[m - 2]) bad++;
        }
        if (len >= 2 && len <= 4) seen[len]++;
        i = j;
    }
    CHECK(bad == 0 && tr.other == 0);
    CHECK(seen[2] > 0 && seen[3] > 0 && seen[4] > 0 && seen[2] + seen[3] + seen[4] > 20);
}

/* Mobitz II: the PR never changes, and about three impulses in ten are
 * lost without warning. The escape pacemaker fills only the gaps a lost
 * beat leaves (at 70 a minute one lost beat already leaves a gap past its
 * interval, so it can beat the next conducted impulse to the ventricle). */
static void test_cond_mobitz(void)
{
    av_trace tr;
    trace_av(RHYTHM_MOBITZ2, 120.0, 7u, &tr);
    int through = 0, lost = 0, bad = 0;
    for (int i = 0; i < tr.n - 1; i++) {
        if (tr.pr[i] < 0.0) {
            lost++;
        } else {
            through++;
            bad += fabs(tr.pr[i] - (double)0.16f) > 1e-9;
        }
    }
    CHECK(bad == 0 && tr.other > 0 && tr.other < lost);
    CHECK(lost > 0.2 * (through + lost) && lost < 0.4 * (through + lost));
}

/* Ventricular beats a minute over seconds, how many came through the
 * accessory pathway, the atrial impulses a minute, and the shortest and
 * longest R-R. */
typedef struct {
    double vent, atria, rr_min, rr_max;
    int beats, pre;
} rate_log;

static void rates(const conduction_input *in, double seconds, uint32_t seed, rate_log *out)
{
    conduction k;
    cond_init(&k);
    k.rng = seed;
    memset(out, 0, sizeof *out);
    out->rr_min = 1e9;
    double t = 0.0, last = -1.0, last_a = -1.0;
    int atria = 0;
    for (int i = 0; i < (int)lround(seconds / TICK); i++) {
        int n = cond_step(&k, in, t, TICK);
        t += TICK;
        atria += k.t_atria != last_a;
        last_a = k.t_atria;
        if (n <= 0) continue;
        out->beats += n;
        out->pre += k.preexcited;
        /* From the second beat, past the start-up. */
        if (last >= 0.0 && out->beats > 2) {
            out->rr_min = fmin(out->rr_min, k.t_vent - last);
            out->rr_max = fmax(out->rr_max, k.t_vent - last);
        }
        last = k.t_vent;
    }
    out->vent = out->beats * 60.0 / seconds;
    out->atria = atria * 60.0 / seconds;
}

/* Flutter: the atria at 300 a minute, the ventricles at exactly half
 * (2:1), or a quarter (4:1) once vagal tone slows the node; and in step,
 * not irregular as in AF. */
static void test_cond_flutter(void)
{
    conduction_input in = sinus_input(70.0f);
    in.rhythm = RHYTHM_FLUTTER;
    rate_log r;
    rates(&in, 60.0, 11u, &r);
    CHECK(fabs(r.atria - 300.0) <= 2.0 && fabs(r.vent - 150.0) <= 2.0);
    CHECK(fabs(r.rr_min - 0.4) < 1e-6 && fabs(r.rr_max - 0.4) < 1e-6 && r.pre == 0);
    in.sa_rate = 50.0f;
    rates(&in, 60.0, 11u, &r);
    CHECK(fabs(r.atria - 300.0) <= 2.0 && fabs(r.vent - 75.0) <= 2.0 && fabs(r.rr_max - 0.8) < 1e-6);
}

/* An accessory pathway: in sinus every beat comes through it 0.10 s after
 * the P wave (the short PR); in AF it lets the ventricles race at 200 a
 * minute with R-R intervals under 0.25 s (the mark of a dangerous one)
 * where the node alone held them near 135; in flutter it carries every
 * beat, still 2:1. */
static void test_cond_pathway(void)
{
    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(70.0f);
    in.accessory = 1;
    k.rng = 12u;
    double t = 0.0;
    int beats = 0, short_pr = 0;
    for (int i = 0; i < 3600; i++) {
        int n = cond_step(&k, &in, t, TICK);
        t += TICK;
        beats += n;
        if (n > 0) short_pr += k.preexcited && fabs(k.t_vent - k.t_atria - COND_AP_DELAY) < 1e-9;
    }
    CHECK(beats >= 69 && short_pr == beats);

    rate_log plain, fast;
    in.rhythm = RHYTHM_AF;
    in.accessory = 0;
    rates(&in, 120.0, 13u, &plain);
    in.accessory = 1;
    rates(&in, 120.0, 13u, &fast);
    CHECK(plain.vent < 150.0 && plain.pre == 0 && fast.vent > 180.0 && fast.vent > 1.3 * plain.vent);
    /* Now and then the node gets a beat in while the pathway recovers: a
     * narrow beat among the wide ones, as pre-excited AF shows. */
    CHECK(fast.pre >= 0.95 * fast.beats && fast.rr_min < 0.25 && fast.rr_min >= 0.19);

    in.rhythm = RHYTHM_FLUTTER;
    rates(&in, 60.0, 14u, &fast);
    CHECK(fabs(fast.vent - 150.0) <= 2.0 && fast.pre == fast.beats);
}

/* SVT: the circuit through the node drives the ventricles regularly near
 * 200, slower as the node's conduction lengthens (vagal tone) and faster
 * as it shortens, never past 222; the beats are not ectopic (narrow), and
 * no impulse from the atria gets in. */
static void test_cond_svt(void)
{
    conduction_input in = sinus_input(70.0f);
    in.rhythm = RHYTHM_SVT;
    rate_log r;
    rates(&in, 60.0, 15u, &r);
    CHECK(fabs(r.vent - 200.0) <= 2.0 && r.rr_max - r.rr_min < 1e-6 && r.atria == 0.0);
    in.av_delay = 0.20f;
    rates(&in, 60.0, 15u, &r);
    CHECK(r.vent < 182.0 && r.vent > 175.0);
    in.av_delay = 0.10f;
    rates(&in, 60.0, 15u, &r);
    CHECK(r.vent <= 223.0 && r.vent > 215.0);
    conduction k;
    cond_init(&k);
    k.rng = 16u;
    int ectopic = 0;
    double t = 0.0;
    in.av_delay = 0.16f;
    for (int i = 0; i < 600; i++) {
        if (cond_step(&k, &in, t, TICK) > 0) ectopic += k.last_ectopic || k.preexcited;
        t += TICK;
    }
    CHECK(ectopic == 0);
}

/* What cond_next_vent foresees is where the next beat lands: in sinus
 * once the impulse is in the node, in VT a beat ahead, in complete block
 * the escape. Nothing foreseen is in the past, asystole foresees nothing,
 * and an impulse that would find the ventricles refractory isn't a beat. */
static void test_cond_next_vent(void)
{
    static const int RHYTHMS[4] = {RHYTHM_SINUS, RHYTHM_VT, RHYTHM_AVB3, RHYTHM_ASYSTOLE};
    for (int r = 0; r < 4; r++) {
        conduction k;
        cond_init(&k);
        conduction_input in = sinus_input(70.0f);
        in.rhythm = RHYTHMS[r];
        double t = 0.0, said = -1.0;
        int beats = 0, foreseen = 0, wrong = 0;
        for (int i = 0; i < 3600; i++) {
            if (cond_step(&k, &in, t, TICK) > 0) {
                beats++;
                if (said >= 0.0) foreseen++;
                if (said >= 0.0 && fabs(k.t_vent - said) > 1e-9) wrong++;
            }
            t += TICK;
            said = cond_next_vent(&k);
            if (said >= 0.0 && said < t - TICK) wrong++;
        }
        if (RHYTHMS[r] == RHYTHM_ASYSTOLE) CHECK(beats == 0 && said < 0.0);
        else CHECK(wrong == 0 && beats > 20 && foreseen >= beats - 1);
    }
    conduction k;
    cond_init(&k);
    k.rhythm = RHYTHM_SINUS;
    k.prev_vent = 0.2;
    k.t_vent = 1.0;
    k.pending_av = 1.1;
    CHECK(cond_next_vent(&k) < 0.0);
    k.pending_av = 1.5;
    CHECK(cond_next_vent(&k) == 1.5);
}

/* The ventricles' action potential (Franz et al. 1988): at a steady rate
 * 0.30 s at 70 bpm and shorter the faster, about as QT follows Bazett;
 * most of a change in rate shows at once, the rest as the muscle adapts;
 * an early beat is shorter still; sympathetic shortening scales it; and
 * the ventricles take nothing new until it is over. */
static void test_cond_apd(void)
{
    static const float RATE[3] = {70.0f, 120.0f, 190.0f};
    float apd[3] = {0}, early = 0.0f;
    for (int r = 0; r < 3; r++) {
        conduction k;
        cond_init(&k);
        conduction_input in = sinus_input(RATE[r]);
        double t = 0.0;
        for (int i = 0; i < 120 * 60; i++, t += TICK) {
            if (r == 2 && i == 60 * 60) in.sa_rate = 190.0f;
            if (r == 2 && i < 60 * 60) in.sa_rate = 70.0f;
            cond_step(&k, &in, t, TICK);
            /* An instant jump sets the first beats alternating, as sudden
             * pacing does: read two beats together, 5 s on. */
            if (r == 2 && i == 65 * 60) early = 0.5f * (k.apd + k.apd_prev);
        }
        apd[r] = k.apd;
    }
    CHECK(fabsf(apd[0] - 0.30f) < 0.01f && apd[1] < apd[0] - 0.04f && apd[2] < apd[1] - 0.03f);
    double bazett = 0.30 * sqrt(60.0 / 190.0 / 0.857);
    CHECK(fabs((double)apd[2] - bazett) < 0.15 * bazett);
    CHECK(early > apd[2] && early - apd[2] < 0.5f * (apd[0] - apd[2]));
    CHECK(cond_apd(0.05, 0.857) < cond_apd(0.5, 0.857) - 0.1 && cond_apd(0.0, 0.3) > 0.0);

    conduction k;
    cond_init(&k);
    conduction_input in = sinus_input(70.0f);
    in.apd_scale = 0.84f;
    double t = 0.0;
    for (int i = 0; i < 60 * 60; i++, t += TICK) cond_step(&k, &in, t, TICK);
    CHECK(fabsf(k.apd - 0.84f * apd[0]) < 0.01f);

    cond_init(&k);
    k.rhythm = RHYTHM_SINUS;
    k.t_vent = 1.0;
    k.apd = 0.30f;
    k.pending_av = 1.28;
    CHECK(cond_next_vent(&k) < 0.0);
    k.pending_av = 1.31;
    CHECK(cond_next_vent(&k) == 1.31);
}

void test_conduction_all(void)
{
    test_cond_apd();
    test_cond_next_vent();
    test_cond_svt();
    test_cond_flutter();
    test_cond_pathway();
    test_cond_avb1();
    test_cond_wenckebach();
    test_cond_mobitz();
    test_cond_sinus();
    test_cond_autonomic_av();
    test_cond_avb3();
    test_cond_af();
    test_cond_af_fast();
    test_cond_fast_slow();
    test_cond_ectopic_rate();
    test_cond_beat_timing();
    test_cond_replay();
}
