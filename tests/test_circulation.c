/* The simulated circulation (circulation.c, and its use in health.c): the
 * four-chamber heart and its vessels driven open loop at a fixed rate, then
 * the whole body under its own control. Every value checked is a real
 * adult's normal range or a textbook response. */
#include "circulation.h"
#include "health.h"
#include "mem.h"
#include "test_util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TICK (1.0 / 60.0)

/* A resting, lying body's inputs: every scale at 1, quiet breathing. */
static circ_input rest_input(void)
{
    circ_input in = {0};
    in.t_atria = in.t_vent = in.t_atria_prev = in.t_vent_prev = -1.0;
    in.atria_on = in.vent_on = 1.0f;
    in.emax_l = in.emax_r = 1.0f;
    for (int b = 0; b < CB_COUNT; b++) in.r_bed[b] = 1.0f;
    in.v0_scale = 1.0f;
    in.p_thorax = -4.0f;
    return in;
}

/* Fires the atria every 60/hr s and the ventricles 0.16 s after. */
static void pace(circ_input *in, double t_end, float hr)
{
    double rr = 60.0 / (double)hr;
    double ka = floor(t_end / rr), kv = floor((t_end - 0.16) / rr);
    in->t_atria = ka * rr;
    in->t_atria_prev = ka >= 1.0 ? (ka - 1.0) * rr : -1.0;
    in->t_vent = kv >= 0.0 ? kv * rr + 0.16 : -1.0;
    in->t_vent_prev = kv >= 1.0 ? (kv - 1.0) * rr + 0.16 : -1.0;
    in->rr = (float)rr;
}

typedef struct {
    double co, cvp, pa_max, pa_min;
    int n;
} circ_stats;

/* Runs seconds of paced beats; the stats cover the last 10 s. */
static circ_stats drive(circ *c, double *t, double seconds, float hr, circ_input *in)
{
    circ_stats s = {0};
    s.pa_min = 1e9;
    int ticks = (int)lround(seconds / TICK);
    for (int i = 0; i < ticks; i++) {
        pace(in, *t + TICK, hr);
        circ_step(c, in, *t, TICK);
        *t += TICK;
        if (i >= ticks - 600) {
            s.co += (double)c->q_ao;
            s.cvp += (double)c->p[CC_RA];
            s.pa_max = fmax(s.pa_max, (double)c->p[CC_PA]);
            s.pa_min = fmin(s.pa_min, (double)c->p[CC_PA]);
            s.n++;
        }
    }
    s.co = s.co / s.n * 0.06; /* mL/s to L/min */
    s.cvp /= s.n;
    return s;
}

static circ *new_circ(void)
{
    circ *c = mem_calloc(1, sizeof *c);
    circ_init(c, 5250.0f, 1.0f, 1.0f);
    return c;
}

/* A beat that comes while the last is still squeezing never leaves the
 * ventricle slack between them: the pressure holds until the new beat
 * takes over (it fell to the filling pressure within a step). And a cycle
 * under 0.2 s is taken as it is (it was taken as a resting one's). */
static void test_circ_overlap(void)
{
    circ *c = new_circ();
    circ_input in = rest_input();
    double t = 0.0;
    drive(c, &t, 20.0, 70.0f, &in);
    in.t_vent_prev = in.t_vent;
    in.t_vent = t + 0.05;
    in.t_atria_prev = in.t_atria;
    in.apd = in.apd_prev = 0.30f;
    const double h = 1.0 / 960.0;
    for (int i = 0; i < 240; i++) { /* to 0.2 s into the beat */
        circ_step(c, &in, t, h);
        t += h;
    }
    float before = c->p[CC_LV];
    in.t_vent_prev = in.t_vent;
    in.t_vent = t;
    circ_step(c, &in, t, h);
    t += h;
    circ_step(c, &in, t, h);
    CHECK(before > 60.0f && c->p[CC_LV] > 0.8f * before);
    mem_free(c);

    float ra[2] = {0};
    for (int k = 0; k < 2; k++) {
        c = new_circ();
        in = rest_input();
        t = 0.0;
        drive(c, &t, 10.0, 70.0f, &in);
        in.t_atria_prev = in.t_atria;
        in.t_atria = t;
        in.rr = k ? 0.15f : 0.857f;
        for (int i = 0; i < 24; i++, t += 1.0 / 240.0) circ_step(c, &in, t, 1.0 / 240.0);
        ra[k] = c->p[CC_RA];
        mem_free(c);
    }
    CHECK(fabsf(ra[0] - ra[1]) > 0.3f);
}

/* Bytes alike: "changed nothing" includes every float, NaN or not. */
static int same_bytes(const void *a, const void *b, size_t n) { return memcmp(a, b, n) == 0; }

/* A step of no time, or of time that isn't a number, changes nothing. */
static void test_circ_needs_time(void)
{
    circ *c = new_circ(), *was = mem_alloc(sizeof *was);
    circ_input in = rest_input();
    memcpy(was, c, sizeof *c);
    circ_step(c, &in, 0.0, 0.0);
    circ_step(c, &in, 0.0, -0.01);
    circ_step(c, &in, 0.0, (double)NAN);
    CHECK(same_bytes(was, c, sizeof *c));
    mem_free(was);
    mem_free(c);
}

static void test_circ_rest(void)
{
    circ *c = new_circ();
    circ_input in = rest_input();
    double t = 0.0;
    circ_stats s = drive(c, &t, 60.0, 70.0f, &in);
    CHECK(c->p_ao_max > 110.0f && c->p_ao_max < 130.0f);
    CHECK(c->p_ao_min > 70.0f && c->p_ao_min < 85.0f);
    CHECK(s.co > 4.5 && s.co < 6.0);
    CHECK(c->edv > 110.0f && c->edv < 150.0f);
    float ef = (c->edv - c->esv) / c->edv;
    CHECK(ef > 0.55f && ef < 0.70f);
    CHECK(s.cvp > 2.0 && s.cvp < 8.0);
    CHECK(s.pa_max > 18.0 && s.pa_max < 30.0);
    CHECK(s.pa_min > 6.0 && s.pa_min < 14.0);
    CHECK(c->cor_dia_frac > 0.6f);
    mem_free(c);
}

static void test_circ_conserves(void)
{
    circ *c = new_circ();
    circ_input in = rest_input();
    double t = 0.0;
    float v0 = circ_volume(c);
    drive(c, &t, 600.0, 70.0f, &in);
    CHECK(fabsf(circ_volume(c) - v0) < 0.01f);
    mem_free(c);
}

/* Frank-Starling: more filling, a bigger stroke. */
static void test_circ_starling(void)
{
    circ *a = new_circ(), *b = new_circ();
    circ_input in = rest_input();
    double ta = 0.0, tb = 0.0;
    circ_add(b, CC_IVC, 500.0f);
    drive(a, &ta, 60.0, 70.0f, &in);
    drive(b, &tb, 60.0, 70.0f, &in);
    float sva = a->edv - a->esv, svb = b->edv - b->esv;
    CHECK(svb > 1.10f * sva && svb < 1.40f * sva);
    mem_free(a);
    mem_free(b);
}

/* The circuit steps in fixed sub-steps whatever the caller's dt, so one
 * long step and two short ones land on the same state. */
static void test_circ_dt_split(void)
{
    circ *a = new_circ(), *b = new_circ();
    circ_input in = rest_input();
    double t = 0.0;
    for (int i = 0; i < 300; i++) {
        pace(&in, t + 2.0 * TICK, 70.0f);
        circ_step(a, &in, t, 2.0 * TICK);
        circ_step(b, &in, t, TICK);
        circ_step(b, &in, t + TICK, TICK);
        t += 2.0 * TICK;
    }
    int same = 1;
    for (int i = 0; i < CC_COUNT; i++) same &= fabsf(a->p[i] - b->p[i]) < 1e-3f;
    CHECK(same);
    mem_free(a);
    mem_free(b);
}

/* Wounds in every vessel drain the circuit down to what it holds at zero
 * pressure, without a negative volume or a NaN anywhere. */
static void test_circ_empty(void)
{
    circ *c = new_circ();
    circ_input in = rest_input();
    for (int i = 0; i < CC_COUNT; i++) in.drain[i] = 50.0f;
    for (int b = 0; b < CB_COUNT; b++) in.drain_art[b] = 50.0f;
    double t = 0.0;
    drive(c, &t, 120.0, 70.0f, &in);
    int ok = 1;
    for (int i = 0; i < CC_COUNT; i++) ok &= c->v[i] >= 0.0 && isfinite(c->v[i]) && isfinite((double)c->p[i]);
    CHECK(ok);
    CHECK(circ_volume(c) < 4500.0f);
    mem_free(c);
}

/* Standing up, with no reflex to answer it: blood sinks into the legs and
 * the gut, and the heart has less to pump. */
static void test_circ_standing(void)
{
    circ *a = new_circ(), *b = new_circ();
    circ_input lie = rest_input(), stand = rest_input();
    stand.h_head = 0.3f;
    stand.h_legs = -0.6f;
    stand.h_splanch = -0.2f;
    double ta = 0.0, tb = 0.0;
    drive(a, &ta, 60.0, 70.0f, &lie);
    drive(b, &tb, 60.0, 70.0f, &stand);
    double pooled = (b->v[CC_LEGS] + b->v[CC_SPLANCH]) - (a->v[CC_LEGS] + a->v[CC_SPLANCH]);
    CHECK(pooled >= 300.0);
    CHECK(b->edv - b->esv <= 0.85f * (a->edv - a->esv));
    mem_free(a);
    mem_free(b);
}

/* Each beat's means: the mean aortic pressure sits between diastolic and
 * systolic, nearer diastolic, and the beat's mean outflow times its length
 * is its stroke volume. */
static void test_circ_beat_means(void)
{
    circ *c = new_circ();
    circ_input in = rest_input();
    double t = 0.0;
    drive(c, &t, 30.0, 70.0f, &in);
    CHECK(c->p_ao_mean > c->p_ao_min + 0.2f * (c->p_ao_max - c->p_ao_min));
    CHECK(c->p_ao_mean < c->p_ao_min + 0.5f * (c->p_ao_max - c->p_ao_min));
    float sv = c->edv - c->esv, from_flow = c->beat_q_ao * c->beat_len;
    CHECK(fabsf(from_flow - sv) < 0.05f * sv);
    CHECK(c->p_ra_mean > 1.0f && c->p_ra_mean < 8.0f);
    float beds = 0.0f;
    for (int b = 0; b < CB_COUNT; b++) beds += c->beat_q_bed[b];
    CHECK(beds > 0.85f * c->beat_q_ao && beds < 1.05f * c->beat_q_ao);
    CHECK(c->beat_q_cor > 0.02f * c->beat_q_ao && c->beat_q_cor < 0.08f * c->beat_q_ao);
    mem_free(c);
}

/* Atrial fibrillation at the same mean rate: irregular beats and no
 * atrial kick pump less than sinus rhythm. */
static void test_circ_af_kick(void)
{
    circ *a = new_circ(), *b = new_circ();
    circ_input sinus = rest_input(), af = rest_input();
    af.atria_on = 0.0f;
    const float hr = 100.0f;
    double t = 0.0, q_sinus = 0.0, q_af = 0.0, next = 0.5;
    uint32_t s = 99u;
    for (int i = 0; i < 90 * 60; i++) {
        pace(&sinus, t + TICK, hr);
        while (next <= t + TICK) {
            af.t_vent_prev = af.t_vent;
            af.t_vent = next;
            s ^= s << 13;
            s ^= s >> 17;
            s ^= s << 5;
            double u = (double)(s >> 8) / 16777216.0;
            next += 60.0 / (double)hr * (0.6 + 0.8 * u);
        }
        af.rr = 60.0f / hr;
        circ_step(a, &sinus, t, TICK);
        circ_step(b, &af, t, TICK);
        t += TICK;
        if (i >= 30 * 60) {
            q_sinus += (double)a->q_ao;
            q_af += (double)b->q_ao;
        }
    }
    CHECK(q_af < 0.92 * q_sinus);
    mem_free(a);
    mem_free(b);
}

/* ------------------------------------------------- the whole body */

typedef struct {
    double sbp, dbp, map, co, hr, brain;
    int n;
} body_avg;

/* Keeps a body lying down, the way a clinician measures it: the time it
 * would spend down after coming round, held above the sitting-up part. */
static void lie(health *h) { h->down = 30.0f; }

/* Lives seconds, averaging the vitals over the last `tail` of them. */
static body_avg body_live(health *h, const health_env *e, double seconds, double tail, int lying)
{
    body_avg a = {0};
    int ticks = (int)lround(seconds / TICK), from = ticks - (int)lround(tail / TICK);
    for (int i = 0; i < ticks; i++) {
        if (lying) lie(h);
        health_step(h, e, TICK);
        if (i < from) continue;
        a.sbp += (double)h->sbp;
        a.dbp += (double)h->dbp;
        a.map += (double)h->map;
        a.co += (double)h->co;
        a.hr += (double)h->hr;
        a.brain += (double)h->brain_flow;
        a.n++;
    }
    if (a.n) {
        a.sbp /= a.n;
        a.dbp /= a.n;
        a.map /= a.n;
        a.co /= a.n;
        a.hr /= a.n;
        a.brain /= a.n;
    }
    return a;
}

static int rest_ranges(const health *h, body_avg a)
{
    float ef = h->cv.edv > 1.0f ? (h->cv.edv - h->cv.esv) / h->cv.edv : 0.0f;
    return a.sbp > 105.0 && a.sbp < 135.0 && a.dbp > 65.0 && a.dbp < 88.0 && a.co > 4.0 && a.co < 6.5 && a.hr > 55.0 &&
           a.hr < 80.0 && ef > 0.5f && ef < 0.7f && a.brain > 0.9 && a.brain < 1.1;
}

/* Standing at rest, under the body's own control. */
static void test_body_rest(void)
{
    health *h = new_body(1);
    health_env e = calm_env();
    body_avg a = body_live(h, &e, 120.0, 20.0, 0);
    CHECK(rest_ranges(h, a));
    CHECK(fabsf(h->blood - BLOOD_NORMAL) < 0.02f);
    CHECK(fabsf(h->svr - h->map / h->co) < 0.05f * h->svr);
    mem_free(h);
}

/* Breaking into a run: pressure doesn't jump, the heart rate climbs fast
 * then slowly; stopping leaves pressure up and the rate slow to fall. */
static void test_body_run_no_jump(void)
{
    health *h = new_body(2);
    health_env e = calm_env();
    body_avg a0 = body_live(h, &e, 90.0, 10.0, 0);
    e.speed = 6.5;
    float sbp_1 = 0.0f, hr_10 = 0.0f, hr_90 = 0.0f;
    for (int i = 1; i <= 120 * 60; i++) {
        health_step(h, &e, TICK);
        if (i == 60) sbp_1 = h->sbp;
        if (i == 600) hr_10 = h->hr;
        if (i == 5400) hr_90 = h->hr;
    }
    float sbp_run = h->sbp, hr_run = h->hr;
    CHECK(sbp_1 - (float)a0.sbp < 10.0f);
    CHECK(hr_10 > (float)a0.hr + 15.0f);
    CHECK(hr_90 > hr_10 + 15.0f);
    CHECK(sbp_run > 160.0f && sbp_run < 190.0f);
    e.speed = 0.0;
    float sbp_after = 0.0f;
    int half_i = -1;
    for (int i = 1; i <= 120 * 60; i++) {
        health_step(h, &e, TICK);
        if (i == 600) sbp_after = h->sbp;
        if (half_i < 0 && h->hr < 0.5f * (hr_run + (float)a0.hr)) half_i = i;
    }
    CHECK(sbp_after > (float)a0.sbp + 20.0f);
    CHECK(half_i < 0 || half_i > 30 * 60);
    mem_free(h);
}

/* A steady arterial bleed in a body lying down, as the classes of
 * haemorrhage are taken: little at first, then a narrowing pulse pressure
 * and a quickening pulse, then falling pressure. The pulse climbs more
 * slowly than the teaching tables say, as trauma patients' records show
 * (Guly et al. 2011, see CREDITS.md). The classes count blood shed, which
 * plasma refilling from the tissues keeps ahead of the volume deficit. */
static void test_body_blood_loss_classes(void)
{
    health *h = new_body(3);
    health_env e = calm_env();
    body_avg a0 = body_live(h, &e, 90.0, 10.0, 1);
    float b0 = h->blood, pp0 = (float)(a0.sbp - a0.dbp), hr0 = (float)a0.hr;
    health_cut(h, BP_LLEG, 0.3f, 1, 0.0f);
    int seen = 0, ok10 = 0, ok22 = 0, ok35 = 0, ok45 = 0;
    double shed = 0.0; /* L */
    /* Each beat's pressure rides the ~0.1 Hz Mayer waves, a few mmHg either
     * way, so the classes read a 3 s average, as a clinician would. */
    float hr = h->hr, sbp = h->sbp, dbp = h->dbp;
    const float k = 1.0f - expf(-(float)TICK / 3.0f);
    for (int i = 0; i < 40 * 60 * 60 && seen < 4; i++) {
        lie(h);
        health_step(h, &e, TICK);
        hr += (h->hr - hr) * k;
        sbp += (h->sbp - sbp) * k;
        dbp += (h->dbp - dbp) * k;
        shed += (double)h->bleed_ext / 60.0 * TICK / 1000.0;
        float lost = (float)shed / b0;
        int arrested = !health_rhythm_perfusing(h->rhythm) || h->dead;
        if (seen == 0 && lost >= 0.10f) {
            ok10 = hr < 100.0f && sbp > (float)a0.sbp - 10.0f;
            seen = 1;
        } else if (seen == 1 && lost >= 0.22f) {
            ok22 = hr >= hr0 + 5.0f && hr < 110.0f && sbp - dbp < 0.85f * pp0;
            seen = 2;
        } else if (seen == 2 && lost >= 0.35f) {
            ok35 = (hr > hr0 + 20.0f && sbp < 100.0f) || arrested;
            seen = 3;
        } else if (seen == 3 && lost >= 0.45f) {
            ok45 = (hr > 110.0f && sbp < 80.0f) || arrested;
            seen = 4;
        }
        if (h->dead) break;
    }
    CHECK(seen == 4);
    CHECK(ok10);
    CHECK(ok22);
    CHECK(ok35);
    CHECK(ok45);
    mem_free(h);
}

/* A cut artery bleeds by pressure: as pressure falls, so does the flow.
 * Lying down, so the legs' column of blood doesn't add to it. */
static void test_body_bleed_slows(void)
{
    health *h = new_body(4);
    health_env e = calm_env();
    body_live(h, &e, 60.0, 1.0, 1);
    health_cut(h, BP_LLEG, 0.8f, 1, 0.0f);
    body_live(h, &e, 10.0, 1.0, 1); /* the wound opens to its full flow */
    float first = h->bleed_ext;
    int reached = 0;
    for (int i = 0; i < 20 * 60 * 60 && !h->dead; i++) {
        lie(h);
        health_step(h, &e, TICK);
        if (h->map < 60.0f) {
            reached = 1;
            break;
        }
    }
    CHECK(first > 300.0f);
    CHECK(reached);
    CHECK(h->bleed_ext < 0.7f * first);
    mem_free(h);
}

/* Bled out to an arrest, the monitor reads low and then zero, never a
 * negative pressure. */
static void test_body_bleed_out_readout(void)
{
    health *h = new_body(4);
    health_env e = calm_env();
    live(h, &e, 60.0);
    health_cut(h, BP_LLEG, 1.0f, 1, 0.0f);
    health_cut(h, BP_RLEG, 1.0f, 1, 0.0f);
    float lo = 1e9f;
    for (int i = 0; i < 15 * 60 * 60 && !h->dead; i++) {
        health_step(h, &e, TICK);
        lo = fminf(lo, fminf(h->sbp, fminf(h->dbp, h->map)));
    }
    CHECK(h->dead);
    CHECK(lo >= 0.0f);
    mem_free(h);
}

/* Standing while bleeding, a body faints; it comes round lying where it
 * fell and stays down a while instead of getting up into the next faint. */
static void test_body_faint_stays_down(void)
{
    health *h = new_body(4);
    health_env e = calm_env();
    live(h, &e, 60.0);
    health_cut(h, BP_LLEG, 0.8f, 1, 0.0f);
    int i = 0;
    for (; i < 10 * 60 * 60 && health_awake(h); i++) health_step(h, &e, TICK);
    CHECK(!health_awake(h));
    for (; i < 20 * 60 * 60 && !health_awake(h); i++) health_step(h, &e, TICK);
    CHECK(health_awake(h));
    int stayed = 1;
    for (int j = 0; j < 15 * 60; j++) {
        health_step(h, &e, TICK);
        stayed &= h->down > 0.0f && health_awake(h);
    }
    CHECK(stayed);
    mem_free(h);
}

/* Standing up from a crouch: the brain's flow dips for a few seconds, then
 * the reflexes and the brain's own vessels win it back; a bled body dips
 * deeper and recovers later. */
static void head_rush(health *h, float *min_flow, int *back_i)
{
    health_env e = calm_env();
    e.posture = settled_posture(1.0f, 0);
    live(h, &e, 60.0);
    e.posture = settled_posture(0.0f, 0);
    *min_flow = 9.0f;
    *back_i = -1;
    for (int i = 1; i <= 40 * 60; i++) {
        health_step(h, &e, TICK);
        if (i <= 10 * 60) *min_flow = fminf(*min_flow, h->brain_flow);
        if (*back_i < 0 && i > 2 * 60 && h->brain_flow > 0.96f && *min_flow < 0.96f) *back_i = i;
    }
}

static void test_body_head_rush(void)
{
    health *a = new_body(5), *b = new_body(5);
    health_env e = calm_env();
    live(a, &e, 60.0);
    live(b, &e, 60.0);
    b->blood *= 0.8f;
    b->rbc *= 0.8f;
    float min_a = 0.0f, min_b = 0.0f;
    int back_a = 0, back_b = 0;
    head_rush(a, &min_a, &back_a);
    head_rush(b, &min_b, &back_b);
    CHECK(min_a < 0.92f);
    CHECK(back_a > 0 && back_a <= 30 * 60);
    CHECK(min_b <= min_a - 0.03f);
    CHECK(back_b < 0 || back_b > back_a);
    mem_free(a);
    mem_free(b);
}

/* Bearing down against a closed throat: the four phases of the Valsalva
 * manoeuvre fall out of chest pressure and the reflex. */
static void test_body_valsalva(void)
{
    health *h = new_body(6);
    health_env e = calm_env();
    body_avg a0 = body_live(h, &e, 90.0, 10.0, 0);
    float sbp0 = (float)a0.sbp, hr0 = (float)a0.hr;
    e.bearing_down = 1.0f;
    int ph1 = 0, ph2 = 0;
    float hr_max = 0.0f;
    for (int i = 1; i <= 15 * 60; i++) {
        health_step(h, &e, TICK);
        if (i <= 2 * 60 && h->sbp > sbp0 + 10.0f) ph1 = 1;
        if (i >= 6 * 60 && h->sbp < sbp0) ph2 = 1;
        hr_max = fmaxf(hr_max, h->hr);
    }
    float sbp_strain = h->sbp;
    e.bearing_down = 0.0f;
    int ph3 = 0, ph4 = 0;
    for (int i = 1; i <= 15 * 60; i++) {
        health_step(h, &e, TICK);
        if (i <= 2 * 60 && h->sbp < sbp_strain - 10.0f) ph3 = 1;
        if (i > 2 * 60 && h->sbp > sbp0 + 5.0f && h->hr < hr0) ph4 = 1;
    }
    CHECK(ph1);
    CHECK(ph2 && hr_max >= hr0 + 10.0f);
    CHECK(ph3);
    CHECK(ph4);
    mem_free(h);
}

/* Power of an unevenly sampled series at f Hz (a direct Fourier sum). */
static double power_at(const double *t, const double *x, int n, double f)
{
    double mean = 0.0, re = 0.0, im = 0.0;
    for (int i = 0; i < n; i++) mean += x[i];
    mean /= n;
    for (int i = 0; i < n; i++) {
        re += (x[i] - mean) * cos(6.283185307 * f * t[i]);
        im += (x[i] - mean) * sin(6.283185307 * f * t[i]);
    }
    return (re * re + im * im) / n;
}

/* Power in x around f, averaged over nine bins 0.005 Hz apart: one bin
 * catches a wave only when its frequency happens to fall on it. */
static double band_power(const double *t, const double *x, int n, double f)
{
    double p = 0.0;
    for (int q = -4; q <= 4; q++) p += power_at(t, x, n, f + 0.005 * q) / 9.0;
    return p;
}

/* A resting body's beat-to-beat variation: the heart quickens on each
 * breath in, every body, by 1.5 bpm or more on average between the halves
 * of the breath, and pressure rolls in ~10 s Mayer waves, more than it does at
 * the ~5 s between them and the breaths (over four bodies, as one body's
 * five minutes leave the bands noisy). */
static void test_body_rsa_mayer(void)
{
    health *h = mem_alloc(sizeof *h);
    double mayer = 0.0, between = 0.0, rsa = 0.0;
    for (uint32_t seed = 11; seed < 15; seed++) {
        health_init_varied(h, seed);
        health_env e = calm_env();
        live(h, &e, 60.0);
        static double bt[1000], bmap[1000];
        int n = 0, ni = 0, ne = 0;
        double ins = 0.0, exs = 0.0, last = h->last_r;
        for (int i = 0; i < 300 * 60 && n < 1000; i++) {
            health_step(h, &e, TICK);
            if (h->last_r == last) continue;
            double rr = h->last_r - h->prev_r;
            last = h->last_r;
            if (rr <= 0.2 || rr > 3.0) continue;
            bt[n] = h->last_r;
            bmap[n++] = (double)h->map;
            /* The heart answers the breath about a second late. */
            double ph = fmod((double)h->breath_phase - (double)h->rr / 60.0 + 1.0, 1.0);
            if (ph < 0.4) {
                ins += 60.0 / rr;
                ni++;
            } else {
                exs += 60.0 / rr;
                ne++;
            }
        }
        CHECK(ni > 20 && ne > 20);
        CHECK(ins / ni - exs / ne > 0.5);
        rsa += (ins / ni - exs / ne) / 4.0;
        mayer += band_power(bt, bmap, n, 0.1);
        between += band_power(bt, bmap, n, 0.18);
    }
    CHECK(rsa >= 1.5 && mayer > 2.0 * between);
    mem_free(h);
}

/* Rhythms in a whole body: AF beats fast and irregularly, complete heart
 * block leaves the slow escape rhythm, and VF stops the output. */
static void test_body_rhythms(void)
{
    health *h = new_body(8);
    health_env e = calm_env();
    live(h, &e, 30.0);
    h->rhythm = RHYTHM_AF;
    double last = h->last_r, s = 0.0, s2 = 0.0;
    int n = 0;
    for (int i = 0; i < 60 * 60; i++) {
        health_step(h, &e, TICK);
        if (h->last_r == last) continue;
        double rr = h->last_r - last;
        last = h->last_r;
        if (i < 10 * 60) continue;
        s += rr;
        s2 += rr * rr;
        n++;
    }
    double mean = s / n, sd = sqrt(fmax(0.0, s2 / n - mean * mean));
    CHECK(60.0 / mean > 80.0 && 60.0 / mean < 160.0);
    CHECK(sd / mean > 0.1);
    mem_free(h);

    h = new_body(8);
    live(h, &e, 30.0);
    h->rhythm = RHYTHM_AVB3;
    live(h, &e, 15.0);
    CHECK(h->hr >= 30.0f && h->hr <= 40.0f);
    mem_free(h);

    h = new_body(8);
    live(h, &e, 30.0);
    health_arrest(h, RHYTHM_VF);
    live(h, &e, 5.0);
    CHECK(h->co < 0.2f);
    mem_free(h);
}

/* Bodies differ: resting rate and pressure spread like a population's,
 * all inside healthy limits. */
static void test_body_variation(void)
{
    double s_hr = 0.0, s2_hr = 0.0, s_sbp = 0.0, s2_sbp = 0.0;
    int inside = 1;
    health *h = mem_alloc(sizeof *h);
    for (uint32_t seed = 1; seed <= 50; seed++) {
        health_init_varied(h, seed);
        health_env e = calm_env();
        body_avg a = body_live(h, &e, 90.0, 20.0, 0);
        s_hr += a.hr;
        s2_hr += a.hr * a.hr;
        s_sbp += a.sbp;
        s2_sbp += a.sbp * a.sbp;
        inside &= a.sbp > 90.0 && a.sbp < 145.0;
    }
    mem_free(h);
    double sd_hr = sqrt(s2_hr / 50.0 - (s_hr / 50.0) * (s_hr / 50.0));
    double sd_sbp = sqrt(s2_sbp / 50.0 - (s_sbp / 50.0) * (s_sbp / 50.0));
    CHECK(sd_hr >= 4.0);
    CHECK(sd_sbp >= 5.0);
    CHECK(inside);
}

/* How fast a sinus node can go differs between people, about 200 +- 15 a
 * minute; the reference body sits at the mean. */
static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return (x > y) - (x < y);
}

static void test_body_hr_max(void)
{
    health *h = mem_alloc(sizeof *h);
    health_init(h, 1);
    CHECK(h->base.hr_max == 200.0f);
    float lo = 1e9f, hi = 0.0f;
    for (uint32_t seed = 1; seed <= 50; seed++) {
        health_init_varied(h, seed);
        lo = fminf(lo, h->base.hr_max);
        hi = fmaxf(hi, h->base.hr_max);
    }
    CHECK(lo >= 185.0f && hi <= 215.0f && hi - lo > 15.0f);
    /* Sprinting to exhaustion, the rate stops at the body's own limit and
     * never past it. The monitor's rate is read from the beats, and the
     * premature beats of a maximal effort spike it for a second, so the
     * sustained rate is the median of the last minute. Not every body gets
     * there yet: some tire with their rate tens of beats short (#189). */
    health_env e = calm_env();
    int reached = 0;
    for (uint32_t seed = 1; seed <= 6; seed++) {
        health_init_varied(h, seed);
        health_settle(h);
        e.speed = 6.5;
        float last[60] = {0};
        for (int s = 0; s < 120; s++) {
            live(h, &e, 1.0);
            if (s >= 60) last[s - 60] = h->hr;
        }
        qsort(last, 60, sizeof last[0], cmp_float);
        float sustained = 0.5f * (last[29] + last[30]);
        CHECK(sustained < h->base.hr_max + 3.0f);
        reached += sustained > h->base.hr_max - 15.0f;
    }
    CHECK(reached >= 3);
    mem_free(h);
}

/* Standing still in the heat: the skin's open vessels pool blood and the
 * pressure falls. The brain's arterioles hold its flow, so it gets no more
 * than in the cool; it takes a warming core to faint from heat. */
static void test_body_heat_pooling(void)
{
    health *a = new_body(9), *b = new_body(9);
    health_env cool = calm_env(), hot = calm_env();
    hot.air_temp = 38.0;
    body_avg ca = body_live(a, &cool, 1200.0, 60.0, 0);
    body_avg hb = body_live(b, &hot, 1200.0, 60.0, 0);
    CHECK(hb.map < ca.map - 3.0);
    CHECK(hb.brain < ca.brain);
    mem_free(a);
    mem_free(b);
}

/* Bleeding to death and starting again: nothing goes NaN while dead, and a
 * fresh body is a resting one. */
static void test_circ_dead_reset(void)
{
    health *h = new_body(10);
    health_env e = calm_env();
    health_cut(h, BP_LLEG, 1.0f, 1, 0.0f);
    health_cut(h, BP_RLEG, 1.0f, 1, 0.0f);
    int finite = 1;
    for (int i = 0; i < 30 * 60 * 60 && !h->dead; i++) {
        health_step(h, &e, TICK);
        finite &= isfinite(h->map) && isfinite(h->co) && isfinite(h->hr) && isfinite(h->blood);
    }
    CHECK(h->dead);
    live(h, &e, 10.0);
    finite &= isfinite(h->map) && isfinite(h->blood);
    CHECK(finite);
    health_init(h, 10);
    body_avg a = body_live(h, &e, 60.0, 15.0, 0);
    CHECK(rest_ranges(h, a));
    mem_free(h);
}

/* The same body and the same injuries replay exactly. */
static void test_body_replay(void)
{
    health *a = mem_alloc(sizeof *a), *b = mem_alloc(sizeof *b);
    health_init_varied(a, 7);
    health_init_varied(b, 7);
    health_env e = calm_env();
    for (int k = 0; k < 2; k++) {
        health *h = k ? b : a;
        live(h, &e, 20.0);
        health_cut(h, BP_RARM, 0.6f, 1, 0.1f);
        e.speed = 3.0;
        live(h, &e, 100.0);
        e.speed = 0.0;
        live(h, &e, 180.0);
    }
    static uint8_t ea[HEALTH_NET_MAX], eb[HEALTH_NET_MAX];
    size_t na = health_encode(a, ea, sizeof ea), nb = health_encode(b, eb, sizeof eb);
    int same = na == nb && na > 0 && memcmp(ea, eb, na) == 0 && a->rng == b->rng && a->t == b->t;
    for (int i = 0; i < CC_COUNT; i++) same &= a->cv.v[i] == b->cv.v[i];
    CHECK(same);
    mem_free(a);
    mem_free(b);
}

/* A plain body has a live variability stream: a zero xorshift state stays
 * zero, which fired an ectopic beat on every beat and pinned the
 * sympathetic noise at a constant. Different seeds wander differently. */
static void test_body_vrng_seeded(void)
{
    health *a = new_body(1), *b = new_body(2);
    CHECK(a->vrng != 0 && b->vrng != 0 && a->vrng != b->vrng);
    health_env e = calm_env();
    live(a, &e, 60.0);
    CHECK(a->vrng != 0 && a->rhythm == RHYTHM_SINUS && a->hr > 50.0f && a->hr < 90.0f);
    mem_free(a);
    mem_free(b);
}

/* A body is born settled: standing still from the first frame, its heart
 * beats at once and the reflex does not chase a start-up pressure drop
 * (the playtest saw 150+ bpm at spawn). */
static void test_body_spawn_settled(void)
{
    health *h = mem_alloc(sizeof *h);
    for (uint32_t seed = 1; seed <= 4; seed++) {
        health_init_varied(h, seed);
        health_settle(h);
        health_env e = calm_env();
        float hr0 = h->hr, sbp0 = h->sbp, sv0 = h->sv, hr_max = 0.0f, sbp_min = 1e9f, sv_min = 1e9f;
        for (int i = 0; i < 20 * 60; i++) {
            health_step(h, &e, TICK);
            if (i < 60) continue; /* the first beat's numbers */
            hr_max = fmaxf(hr_max, h->hr);
            sbp_min = fminf(sbp_min, h->sbp);
            sv_min = fminf(sv_min, h->sv);
        }
        /* Breathing and the Mayer waves swing a standing body's rate by
         * 5-15 bpm and its pressure by up to ~20 mmHg; a start-up race went
         * past 150. */
        CHECK(hr_max < hr0 + 15.0f);
        CHECK(sbp_min > sbp0 - 20.0f && sbp_min > 85.0f); /* low-normal bodies stand near 90-100 */
        CHECK(sv_min > 0.8f * sv0 && sv0 > 30.0f);
    }
    mem_free(h);
}

/* A body with less blood also has smaller veins: it holds the difference
 * unstressed, so the volume that makes its pressure, and with it its
 * resting pressure, is the same. */
static void test_circ_unstressed_scales(void)
{
    circ *a = mem_alloc(sizeof *a), *b = mem_alloc(sizeof *b);
    circ_init(a, 5250.0f, 1.0f, 1.0f);
    circ_init(b, 4550.0f, 1.0f, 1.0f);
    double ua = 0.0, ub = 0.0;
    for (int i = CC_PA; i < CC_COUNT; i++) {
        ua += a->v0[i];
        ub += b->v0[i];
    }
    CHECK(fabs((4550.0 - ub) - (5250.0 - ua)) < 1.0);
    CHECK(ua / 5250.0 > 0.6 && ua / 5250.0 < 0.85);
    mem_free(a);
    mem_free(b);
}

/* A settled spawn's monitor already holds real waves: every quarter of
 * the history pulses, rather than the flat fill a new body starts with
 * (the step in the ART and pleth traces in #125). */
static void test_settle_traces(void)
{
    health *h = mem_alloc(sizeof *h);
    health_init_varied(h, 1337);
    health_settle(h);
    int pulsing = 1;
    for (int q = 0; q < 4; q++) {
        float lo = 1e9f, hi = -1e9f, plo = 1e9f, phi = -1e9f;
        for (int i = q * HEALTH_WAVE_LEN / 4; i < (q + 1) * HEALTH_WAVE_LEN / 4; i++) {
            lo = fminf(lo, h->art[i]);
            hi = fmaxf(hi, h->art[i]);
            plo = fminf(plo, h->pleth[i]);
            phi = fmaxf(phi, h->pleth[i]);
        }
        pulsing &= hi - lo > 10.0f && phi - plo > 0.05f; /* a flat fill moves neither */
    }
    CHECK(pulsing);
    mem_free(h);
}

/* A fright on a jog: the playtest saw 239/183 and 164 bpm. Jogging raises
 * the systolic over the run (160-200 is a healthy response to effort)
 * while the working muscles' opened vessels keep the diastolic down, and
 * a fright's adrenaline adds ~10 bpm to what the jog does, not 60
 * (Clutter et al. 1980), in every body: each jogs once calm and once
 * frightened. */
static float jog(health *h, uint32_t seed, int fright, float *sbp_max, float *dbp_max, float *map_rise)
{
    health_init_varied(h, seed);
    health_settle(h);
    health_env e = calm_env();
    float map0 = h->map, hr_max = 0.0f;
    *sbp_max = *dbp_max = 0.0f;
    if (fright) h->surge = 30.0f;
    /* Adrenaline also throws early beats, whose short interval jolts the
     * monitor's rate for a moment: the node's own rate is read away from
     * them. */
    double last = h->last_r, early = -10.0;
    for (int i = 0; i < 60 * 60; i++) {
        e.speed = i < 20 * 60 ? 4.0 : 0.0;
        health_step(h, &e, TICK);
        if (i == 3 * 60) *map_rise = h->map - map0;
        if (h->last_r != last && h->last_beat_pvc) early = h->t;
        last = h->last_r;
        if (h->t - early > 3.0) hr_max = fmaxf(hr_max, h->hr);
        *sbp_max = fmaxf(*sbp_max, h->sbp);
        *dbp_max = fmaxf(*dbp_max, h->dbp);
    }
    return hr_max;
}

static void test_body_fright_jog(void)
{
    health *h = mem_alloc(sizeof *h);
    float added = 0.0f;
    for (uint32_t seed = 1; seed <= 6; seed++) {
        float sbp = 0.0f, dbp = 0.0f, rise = 0.0f, sbp_f = 0.0f, dbp_f = 0.0f, rise_f = 0.0f;
        float calm = jog(h, seed, 0, &sbp, &dbp, &rise), scared = jog(h, seed, 1, &sbp_f, &dbp_f, &rise_f);
        /* The two runs part ways at the first roll the fright changes, so
         * one body's frightened run can come out a few beats under its
         * calm one: the mean over six tells the fright's own push. */
        CHECK(scared < calm + 15.0f && rise_f < rise + 5.0f);
        CHECK(sbp_f < 190.0f && dbp_f < 105.0f);
        added += (scared - calm) / 6.0f;
    }
    CHECK(added > 3.0f);
    /* A fright standing still. */
    health_init_varied(h, 1337);
    health_settle(h);
    health_env e = calm_env();
    float hr0 = h->hr, hr_max = 0.0f;
    h->surge = 30.0f;
    /* Adrenaline also throws early beats, whose short interval jolts the
     * monitor's rate for a moment: the node's own rise is read away from
     * them. */
    double last = h->last_r, early = -10.0;
    for (int i = 0; i < 60 * 60; i++) {
        health_step(h, &e, TICK);
        if (h->last_r != last && h->last_beat_pvc) early = h->t;
        last = h->last_r;
        if (h->t - early > 3.0) hr_max = fmaxf(hr_max, h->hr);
    }
    CHECK(hr_max > hr0 + 3.0f && hr_max < hr0 + 20.0f);
    mem_free(h);
}

/* Seconds from a VF arrest to losing consciousness, after `run_s` of
 * jogging at 3 m/s; `keep` keeps jogging through the window. */
static double collapse_time(uint32_t seed, double run_s, int keep)
{
    health *h = new_body(seed);
    health_env e = calm_env();
    live(h, &e, 30.0);
    e.speed = 3.0;
    live(h, &e, run_s);
    if (!keep) e.speed = 0.0;
    health_arrest(h, RHYTHM_VF);
    double t = 0.0;
    while (health_awake(h) && t < 60.0) {
        health_step(h, &e, TICK);
        t += TICK;
    }
    mem_free(h);
    return t;
}

/* Witnessed VF takes consciousness in about 10-15 s at rest: the window
 * self-rescue is played in (resuscitation.md). */
static void test_window_rest(void)
{
    for (uint32_t seed = 1; seed <= 6; seed++) {
        double t = collapse_time(seed, 0.0, 0);
        if (t < 10.0 || t > 15.0) printf("  window_rest seed %u: %.2f s\n", seed, t);
        CHECK(t >= 10.0 && t <= 15.0);
    }
}

/* A body that was working arrives with less oxygen stored, so the window
 * after three minutes of jogging is 6-9 s, and running on through it
 * spends it no slower. */
static void test_window_run(void)
{
    for (uint32_t seed = 1; seed <= 6; seed++) {
        double t = collapse_time(seed, 180.0, 0), tk = collapse_time(seed, 180.0, 1);
        if (t < 6.0 || t > 9.0) printf("  window_run seed %u: %.2f s (kept running %.2f s)\n", seed, t, tk);
        CHECK(t >= 6.0 && t <= 9.0);
        CHECK(tk <= t + 1e-9);
    }
}

/* The reserve the arrest view reads: full on a beating heart, falling
 * through the window, gone as consciousness goes. */
static void test_brain_reserve(void)
{
    health *h = new_body(1);
    health_env e = calm_env();
    live(h, &e, 30.0);
    CHECK(health_brain_reserve(h) > 0.9f);
    health_arrest(h, RHYTHM_VF);
    live(h, &e, 5.0);
    const float mid = health_brain_reserve(h);
    CHECK(mid > 0.1f && mid < 0.8f);
    while (health_awake(h)) health_step(h, &e, TICK);
    CHECK(health_brain_reserve(h) < 0.1f);
    mem_free(h);
}

void test_circulation_all(void)
{
    TEST_PART(test_brain_reserve);
    TEST_PART(test_window_rest);
    TEST_PART(test_window_run);
    TEST_PART(test_circ_unstressed_scales);
    TEST_PART(test_body_fright_jog);
    TEST_PART(test_circ_needs_time);
    TEST_PART(test_circ_overlap);
    TEST_PART(test_circ_rest);
    TEST_PART(test_circ_conserves);
    TEST_PART(test_circ_starling);
    TEST_PART(test_circ_dt_split);
    TEST_PART(test_circ_empty);
    TEST_PART(test_circ_standing);
    TEST_PART(test_circ_beat_means);
    TEST_PART(test_circ_af_kick);
    TEST_PART(test_body_rest);
    TEST_PART(test_body_spawn_settled);
    TEST_PART(test_body_run_no_jump);
    TEST_PART(test_body_blood_loss_classes);
    TEST_PART(test_body_bleed_slows);
    TEST_PART(test_body_faint_stays_down);
    TEST_PART(test_body_bleed_out_readout);
    TEST_PART(test_body_hr_max);
    TEST_PART(test_body_head_rush);
    TEST_PART(test_body_valsalva);
    TEST_PART(test_body_rsa_mayer);
    TEST_PART(test_body_rhythms);
    TEST_PART(test_body_variation);
    TEST_PART(test_body_heat_pooling);
    TEST_PART(test_circ_dead_reset);
    TEST_PART(test_body_replay);
    TEST_PART(test_settle_traces);
    TEST_PART(test_body_vrng_seeded);
}
