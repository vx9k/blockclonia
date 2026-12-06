/* Blood pressure out of range and the arrhythmias it brings (health.c):
 * the strain dose a crisis or hypotension builds and how it wears off,
 * what each new rhythm does to the circulation and the monitor, and the
 * replay guarantee through all of it. */
#include "hud.h"
#include "mem.h"
#include "test_util.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static float wave_span(const float *w)
{
    float lo = w[0], hi = w[0];
    for (int i = 1; i < HEALTH_WAVE_LEN; i++) {
        lo = fminf(lo, w[i]);
        hi = fmaxf(hi, w[i]);
    }
    return hi - lo;
}

static int has_alert(const health *h, const char *text)
{
    hud_state s;
    memset(&s, 0, sizeof s);
    hud_update(&s, h, 0.1f);
    for (int i = 0; i < s.alert_count; i++)
        if (strstr(s.alerts[i].text, text)) return 1;
    return 0;
}

/* A body at rest builds no strain and no arrhythmia, and neither does
 * hard exercise, whose high systolic is normal. */
static void test_calm_and_exercise(void)
{
    health *h = new_body(1);
    health_env e = calm_env();
    live(h, &e, 600.0);
    CHECK(h->strain == 0.0f && h->catechol == 0.0f && h->rhythm == RHYTHM_SINUS && h->ich == 0.0f);
    e.speed = 6.5;
    /* Systolic wanders 145-165 as the rate reaches its ceiling and the
     * shorter filling time costs stroke volume, so take the peak. */
    float sbp_max = 0.0f;
    for (int s = 0; s < 60; s++) {
        live(h, &e, 1.0);
        sbp_max = fmaxf(sbp_max, h->sbp);
    }
    CHECK(sbp_max > 150.0f && h->hr > 150.0f);
    e.speed = 0.0;
    live(h, &e, 60.0);
    CHECK(h->strain < 0.05f && h->rhythm == RHYTHM_SINUS);
    mem_free(h);
}

/* A catecholamine surge: a crisis within seconds, with headache and a HUD
 * warning, a strain dose that grows while it lasts and wears off once the
 * pressure is back to normal. Two identical bodies replay exactly. */
static void test_crisis(void)
{
    health *a = new_body(20), *b = new_body(20);
    health_env e = calm_env();
    health *ab[2] = {a, b};
    for (int k = 0; k < 2; k++) {
        live(ab[k], &e, 5.0);
        health_injure(ab[k], health_debug_find("crisis"), -1);
    }
    float hr_rest = a->hr;
    live(a, &e, 30.0);
    /* The baroreflex brakes the heart against the pressure, so the rate
     * stays only a little up, as in many such crises. */
    CHECK(a->sbp > 180.0f && a->dbp > 110.0f && a->hr > hr_rest);
    CHECK(a->part[BP_HEAD].pain > 0.5f && has_alert(a, "Hypertensive crisis"));
    live(a, &e, 150.0);
    live(b, &e, 180.0);
    CHECK(a->rng == b->rng && a->strain == b->strain && a->rhythm == b->rhythm && a->map == b->map);
    CHECK(a->strain > 2.5f);
    mem_free(a);
    mem_free(b);

    /* Untreated for three minutes, a severe crisis sends about one heart
     * in sixteen into AF or VF; most hold their rhythm. Sixteen bodies
     * are too few to count on seeing one go (and the count differs where
     * the compiler fuses multiply-adds), so only the majority is checked
     * here; test_strain_risk checks that strained hearts do slip. Once the surge ends the strain
     * still climbs a while, and about one strained heart in three slips
     * into VT or VF before it eases. Those that hold recover: the
     * adrenaline clears from a crisis's ~11 ng/mL within twenty minutes,
     * and with the pressure back to normal the strain wears off. */
    int sinus = 0, tried = 0, held = 0, recovered = 1;
    for (uint32_t seed = 21; seed <= 36; seed++) {
        health *h = new_body(seed);
        live(h, &e, 5.0);
        health_injure(h, health_debug_find("crisis"), -1);
        live(h, &e, 180.0);
        if (h->rhythm == RHYTHM_SINUS) {
            sinus++;
            if (tried < 6) {
                float peak = h->strain;
                CHECK(peak > 2.5f);
                h->surge = 0.0f;
                live(h, &e, 1200.0);
                tried++;
                if (h->rhythm == RHYTHM_SINUS) {
                    held++;
                    recovered &= !h->dead && h->catechol < 0.1f && h->sbp < 150.0f && h->strain < peak * 0.5f;
                }
            }
        }
        mem_free(h);
    }
    CHECK(held >= 2 && recovered);
    CHECK(sinus >= 8);
}

/* A strained heart is irritable: among bodies left with ten minutes of
 * crisis behind them, some go into an arrhythmia within four minutes,
 * which a calm body never does. */
static void test_strain_risk(void)
{
    health_env e = calm_env();
    int irregular = 0;
    for (int i = 0; i < 20; i++) {
        health *h = new_body(300 + (uint32_t)i);
        health_injure(h, health_debug_find("strain"), -1);
        for (int s = 0; s < 240 && h->rhythm == RHYTHM_SINUS; s++) live(h, &e, 1.0);
        irregular += h->rhythm != RHYTHM_SINUS;
        mem_free(h);
    }
    CHECK(irregular >= 2 && irregular <= 12);
}

/* Bleeding out drops the diastolic below the coronaries' autoregulation
 * range, and the heart starts to take strain. */
static void test_hypotension_strain(void)
{
    health *h = new_body(5);
    health_env e = calm_env();
    h->blood_seen = 1e4f; /* used to blood: no faint at the sight of it, only the bleeding */
    health_cut(h, BP_LLEG, 0.7f, 1, 0.2f);
    for (int s = 0; s < 900 && h->dbp >= 40.0f && !h->dead; s++) live(h, &e, 1.0);
    CHECK(h->dbp < 40.0f && health_rhythm_perfusing(h->rhythm));
    float before = h->strain;
    live(h, &e, 30.0);
    CHECK(h->strain > before + 0.1f || !health_rhythm_perfusing(h->rhythm));
    CHECK(has_alert(h, "low blood pressure") || !health_awake(h) || h->down > 0.0f);
    mem_free(h);
}

/* Coefficient of variation of the R-R intervals over `seconds`. */
static float rr_variation(health *h, const health_env *e, double seconds)
{
    double sum = 0.0, sum2 = 0.0, last = h->last_r;
    int n = 0;
    for (int i = 0, steps = (int)(seconds * 60.0); i < steps; i++) {
        health_step(h, e, 1.0 / 60.0);
        if (h->last_r != last) {
            double rr = h->last_r - last;
            last = h->last_r;
            sum += rr;
            sum2 += rr * rr;
            n++;
        }
    }
    if (n < 3) return 0.0f;
    double mean = sum / n;
    return (float)(sqrt(fmax(0.0, sum2 / n - mean * mean)) / mean);
}

/* What each rhythm does: AF is irregular and loses the atrial kick, VT
 * runs fast with a weak pulse, complete block runs slow with a wide pulse
 * pressure, PEA and pulseless VT draw complexes without any pulse. */
static void test_rhythm_mechanics(void)
{
    health_env e = calm_env();
    health *s = new_body(40);
    live(s, &e, 20.0);
    CHECK(rr_variation(s, &e, 20.0) < 0.05f);
    float co_sinus = s->co;

    health *af = new_body(40);
    live(af, &e, 20.0);
    health_injure(af, health_debug_find("afib"), -1);
    live(af, &e, 10.0);
    CHECK(af->rhythm == RHYTHM_AF && rr_variation(af, &e, 20.0) > 0.12f);
    CHECK(af->hr > s->hr + 10.0f && health_spo2_reading(af) >= 90);

    health *vt = new_body(41);
    live(vt, &e, 20.0);
    health_injure(vt, health_debug_find("vtach"), -1);
    live(vt, &e, 5.0);
    CHECK(vt->rhythm == RHYTHM_VT);
    CHECK(fabsf(vt->hr - 165.0f) < 5.0f && vt->co < co_sinus && vt->sbp - vt->dbp < 25.0f);
    CHECK(health_spo2_reading(vt) >= 0 && has_alert(vt, "VT"));

    health *block = new_body(42);
    live(block, &e, 20.0);
    health_injure(block, health_debug_find("heart-block"), -1);
    live(block, &e, 20.0); /* the long diastoles fill each beat fuller over ~15 s */
    CHECK(block->rhythm == RHYTHM_AVB3);
    CHECK(fabsf(block->hr - 36.0f) < 4.0f && block->sbp - block->dbp > 45.0f && block->co < co_sinus);
    CHECK(rr_variation(block, &e, 10.0) < 0.05f);

    health *pea = new_body(43), *asys = new_body(43), *pvt = new_body(43);
    health *arr[3] = {pea, asys, pvt};
    const int kinds[3] = {RHYTHM_PEA, RHYTHM_ASYSTOLE, RHYTHM_PVT};
    for (int k = 0; k < 3; k++) {
        live(arr[k], &e, 5.0);
        health_arrest(arr[k], kinds[k]);
        live(arr[k], &e, 8.0);
        CHECK(health_spo2_reading(arr[k]) == -1 && wave_span(arr[k]->pleth) < 1e-3f);
    }
    CHECK(wave_span(pea->ecg) > 0.8f && wave_span(asys->ecg) < 0.4f);
    CHECK(pvt->rhythm == RHYTHM_VF || wave_span(pvt->ecg) > 1.0f);
    CHECK(has_alert(pea, "CARDIAC ARREST (PEA)"));
    char buf[96];
    health_organ_status(pea, ORG_HEART, buf, sizeof buf);
    CHECK(strstr(buf, "PEA") != NULL);
    for (int k = 0; k < 3; k++) mem_free(arr[k]);
    mem_free(s);
    mem_free(af);
    mem_free(vt);
    mem_free(block);
}

/* A long crisis far above 200 systolic can bleed into the brain. Rare, so
 * bodies are tried until one does; and a normal pressure never does. */
static void test_stroke(void)
{
    health_env e = calm_env();
    int stroke = 0;
    for (int i = 0; i < 40 && !stroke; i++) {
        health *h = new_body(500 + (uint32_t)i);
        health_injure(h, health_debug_find("strain"), -1);
        for (int s = 0; s < 300 && !stroke && !h->dead; s++) {
            h->catechol = 20.0f; /* an adrenaline infusion held at a pressor level */
            live(h, &e, 1.0);
            stroke = h->ich_rate > 0.0f;
        }
        mem_free(h);
    }
    CHECK(stroke);
}

/* Commotio cordis follows Link et al.'s swine: most likely at 40 mph,
 * rare at 20, less again at 50, less from a softer object; a fist at a
 * boxer's speed almost never does it. */
static void test_commotio_risk(void)
{
    const double mph = 0.44704;
    double peak = health_commotio_risk(40.0 * mph, 1.0);
    CHECK(fabs(peak - 0.68) < 0.01);
    CHECK(health_commotio_risk(20.0 * mph, 1.0) < 0.02);
    CHECK(fabs(health_commotio_risk(25.0 * mph, 1.0) - 0.07) < 0.02);
    double r30 = health_commotio_risk(30.0 * mph, 1.0), r50 = health_commotio_risk(50.0 * mph, 1.0);
    CHECK(r30 > 0.2 && r30 < peak && r50 > 0.1 && r50 < peak);
    CHECK(fabs(health_commotio_risk(40.0 * mph, 0.5) - 0.5 * peak) < 1e-9);
    CHECK(health_commotio_risk(0.0, 1.0) == 0.0 && health_commotio_risk(17.9, 0.0) == 0.0);
    CHECK(health_commotio_risk(9.14, 0.5) < 0.01);
}

/* A blow lands at `since` s after the last R wave; how many of n healthy
 * bodies it stops. */
static int commotio_stops(double since_from_peak, int n)
{
    health_env e = calm_env();
    int stopped = 0;
    for (int i = 0; i < n; i++) {
        health *h = new_body((uint32_t)(500 + i));
        live(h, &e, 1.0);
        double peak = 0.04 + 0.25 * sqrt(60.0 / fmax((double)h->hr, 1.0));
        h->last_r = h->t - (peak + since_from_peak);
        int hit = health_chest_blow(h, 17.9, 1.0);
        CHECK(hit == (h->rhythm == RHYTHM_VF));
        if (hit) {
            CHECK(!health_rhythm_perfusing(h->rhythm) && h->cause == DEATH_CARDIAC);
            /* An arrested heart has no beat left to catch. */
            CHECK(health_chest_blow(h, 17.9, 1.0) == 0);
        }
        stopped += hit;
        mem_free(h);
    }
    return stopped;
}

/* Only the moment 10 to 30 ms before the T wave's peak is vulnerable:
 * there half the blows land over the heart and 68% of those stop it. */
static void test_commotio_window(void)
{
    int in = commotio_stops(-0.02, 200);
    CHECK(in > 45 && in < 95);
    CHECK(commotio_stops(-0.05, 60) == 0);
    CHECK(commotio_stops(0.0, 60) == 0);
    CHECK(commotio_stops(0.3, 60) == 0);
}

/* The milder grades of heart block, as the debug entries start them: a
 * long PR goes unnoticed, dropped beats are felt and shown, slow the
 * ventricle by about a quarter. With nothing causing it a
 * Wenckebach block eases back a grade at a time. */
static void test_av_block(void)
{
    health_env e = calm_env();
    static const char *const KIND[3] = {"av-block-1", "wenckebach", "mobitz-2"};
    static const int RHYTHM[3] = {RHYTHM_AVB1, RHYTHM_WENCK, RHYTHM_MOBITZ2};
    health *s = new_body(45);
    live(s, &e, 20.0);
    int b0 = s->cond.beats;
    live(s, &e, 90.0); /* long enough that Mobitz's chance drops average out */
    int sinus_beats = s->cond.beats - b0;
    for (int k = 0; k < 3; k++) {
        health *h = new_body(45);
        live(h, &e, 10.0);
        health_injure(h, health_debug_find(KIND[k]), -1);
        live(h, &e, 10.0);
        b0 = h->cond.beats;
        live(h, &e, 90.0);
        int beats = h->cond.beats - b0;
        CHECK(h->rhythm == RHYTHM[k] && health_rhythm_perfusing(h->rhythm) && !health_rhythm_shockable(h->rhythm));
        CHECK(has_alert(h, "Skipped heartbeats") == (k > 0));
        if (k == 0) CHECK(abs(beats - sinus_beats) <= 4);
        else CHECK(beats < 0.85 * sinus_beats && beats > 0.6 * sinus_beats);
        mem_free(h);
    }
    health *w = new_body(46);
    live(w, &e, 10.0);
    health_injure(w, health_debug_find("wenckebach"), -1);
    live(w, &e, 1800.0); /* ten minutes on average */
    CHECK(w->rhythm == RHYTHM_AVB1 || w->rhythm == RHYTHM_SINUS);
    mem_free(w);
    mem_free(s);
}

/* Shocks h with joules just after an R wave, where a shock is safe (what
 * the defibrillator's sync mode does). */
static void shock_on_r(health *h, const health_env *e, float joules)
{
    for (int i = 0; i < 600 && h->t - h->last_r > 0.03; i++) live(h, e, 1.0 / 60.0);
    health_shock(h, joules);
}

/* Atrial flutter, as the debug entry starts it: 2:1 at about 150, felt
 * and shown; and one circuit converts at energies that leave most AF
 * (100 J, on the R wave). */
static void test_flutter(void)
{
    health_env e = calm_env();
    int flutter_back = 0, af_back = 0;
    for (int i = 0; i < 12; i++) {
        health *f = new_body(500 + (uint32_t)i), *a = new_body(500 + (uint32_t)i);
        live(f, &e, 10.0);
        live(a, &e, 10.0);
        health_injure(f, health_debug_find("flutter"), -1);
        health_injure(a, health_debug_find("afib"), -1);
        live(f, &e, 15.0);
        live(a, &e, 15.0);
        if (i == 0)
            CHECK(f->rhythm == RHYTHM_FLUTTER && fabsf(f->hr - 150.0f) < 8.0f && has_alert(f, "atrial flutter"));
        shock_on_r(f, &e, 100.0f);
        shock_on_r(a, &e, 100.0f);
        live(f, &e, 1.0);
        live(a, &e, 1.0);
        flutter_back += f->rhythm == RHYTHM_SINUS;
        af_back += a->rhythm == RHYTHM_SINUS;
        mem_free(f);
        mem_free(a);
    }
    CHECK(flutter_back >= 8 && flutter_back >= af_back + 3);
}

/* Wolff-Parkinson-White, as the debug entry gives it: in sinus every beat
 * comes early through the pathway (a PR of 0.10 s); in AF the ventricles
 * race near 200 where the node alone keeps them under 150, and a run of
 * it can end in VF, which AF through the node alone does not. About one
 * body in 500 is born with a pathway. */
static void test_wpw(void)
{
    health_env e = calm_env();
    health *w = new_body(510), *p = new_body(510);
    live(w, &e, 5.0);
    health_injure(w, health_debug_find("wpw"), -1);
    int beats = w->cond.beats, early = 0, n = 0;
    for (int i = 0; i < 600; i++) {
        live(w, &e, 1.0 / 60.0);
        if (w->cond.beats == beats) continue;
        beats = w->cond.beats;
        n++;
        early += w->cond.preexcited && fabs(w->cond.t_vent - w->cond.t_atria - COND_AP_DELAY) < 1e-6;
    }
    CHECK(n >= 8 && early == n);
    live(p, &e, 15.0);
    health_injure(w, health_debug_find("afib"), -1);
    health_injure(p, health_debug_find("afib"), -1);
    /* AF that ends on its own is started again: this is about the rate
     * it drives, not how long it lasts. */
    for (int i = 0; i < 20 * 60; i++) {
        if (w->rhythm != RHYTHM_AF) health_injure(w, health_debug_find("afib"), -1);
        if (p->rhythm != RHYTHM_AF) health_injure(p, health_debug_find("afib"), -1);
        live(w, &e, 1.0 / 60.0);
        live(p, &e, 1.0 / 60.0);
    }
    CHECK(w->rhythm == RHYTHM_AF && p->rhythm == RHYTHM_AF);
    CHECK(w->hr > 180.0f && p->hr < 150.0f && w->cond.preexcited);
    mem_free(w);
    mem_free(p);

    /* Each run of AF until it ends, by itself or in an arrest. */
    int vf = 0, vf_plain = 0;
    for (int i = 0; i < 10; i++) {
        for (int pathway = 0; pathway < 2; pathway++) {
            health *h = new_body(520 + (uint32_t)i);
            h->base.accessory = pathway;
            live(h, &e, 5.0);
            health_injure(h, health_debug_find("afib"), -1);
            for (int k = 0; k < 60 && h->rhythm == RHYTHM_AF; k++) live(h, &e, 10.0);
            int arrest = !health_rhythm_perfusing(h->rhythm) || h->dead;
            if (pathway) vf += arrest;
            else vf_plain += arrest;
            mem_free(h);
        }
    }
    CHECK(vf >= 2 && vf_plain == 0);

    int born = 0;
    health *v = mem_alloc(sizeof *v);
    for (uint32_t s = 0; s < 5000; s++) {
        health_init_varied(v, s);
        born += v->base.accessory;
    }
    CHECK(born >= 3 && born <= 25);
    mem_free(v);
}

/* SVT, as the debug entry starts it: a regular 180-215, felt and shown,
 * with a hint at what to do. */
static void test_svt(void)
{
    health_env e = calm_env();
    health *h = new_body(600);
    live(h, &e, 10.0);
    health_injure(h, health_debug_find("svt"), -1);
    live(h, &e, 20.0);
    CHECK(h->rhythm == RHYTHM_SVT && h->hr > 180.0f && h->hr < 215.0f && has_alert(h, "hold B to bear down"));
    CHECK(rr_variation(h, &e, 10.0) < 0.05f && health_rhythm_perfusing(RHYTHM_SVT) &&
          !health_rhythm_shockable(RHYTHM_SVT));
    mem_free(h);
    /* About one body in 300 is born with the two ways into the node. */
    int born = 0;
    health *v = mem_alloc(sizeof *v);
    for (uint32_t s = 0; s < 6000; s++) {
        health_init_varied(v, s);
        born += v->base.dual_node;
    }
    CHECK(born >= 8 && born <= 35);
    /* Bearing down raises the chest's pressure, and with it the arterial
     * pressure at once (phase I), only in a waking body: a twin in a coma
     * told to strain stays exactly as one that isn't. */
    health *a = new_body(601), *b = new_body(601), *c = new_body(601);
    health_env strain = calm_env();
    strain.bearing_down = 1.0f;
    live(a, &e, 5.0);
    b->bac = c->bac = 4.5f; /* g/L: alcoholic coma */
    live(b, &e, 20.0);
    live(c, &e, 20.0);
    float sbp_a = a->sbp;
    live(a, &strain, 1.5);
    live(b, &strain, 1.5);
    live(c, &e, 1.5);
    CHECK(a->sbp > sbp_a + 10.0f && !health_awake(b) && health_rhythm_perfusing(b->rhythm));
    CHECK(b->sbp == c->sbp && b->map == c->map);
    mem_free(c);
    mem_free(a);
    mem_free(b);
    mem_free(v);
}

/* Breaking SVT with the vagus: of forty episodes, 15 s of bearing down
 * and letting go stops a few more than waiting does (about one in six,
 * as in trials), the face held under water most of them; and the circuit
 * slows as the dive reflex builds, before it breaks. */
static int svt_breaks(int mode, float *slowest)
{
    int broke = 0;
    *slowest = 300.0f;
    for (int i = 0; i < 40; i++) {
        health_env e = calm_env();
        health *h = new_body(600 + (uint32_t)i);
        live(h, &e, 10.0);
        health_injure(h, health_debug_find("svt"), -1);
        live(h, &e, 20.0);
        for (int k = 0; k < 35 * 60 && h->rhythm == RHYTHM_SVT; k++) {
            int on = k < 15 * 60;
            e.bearing_down = mode == 1 && on ? 1.0f : 0.0f;
            e.airway = mode == 2 && on ? AIRWAY_WATER : AIRWAY_AIR;
            health_step(h, &e, 1.0 / 60.0);
            if (h->rhythm == RHYTHM_SVT)
                *slowest = fminf(*slowest, 60.0f / (float)(h->cond.t_vent - h->cond.prev_vent));
        }
        broke += h->rhythm == RHYTHM_SINUS;
        mem_free(h);
    }
    return broke;
}

static void test_svt_vagal(void)
{
    float slow_none = 0.0f, slow_strain = 0.0f, slow_dive = 0.0f;
    int none = svt_breaks(0, &slow_none), strain = svt_breaks(1, &slow_strain), dive = svt_breaks(2, &slow_dive);
    CHECK(none <= 4 && strain >= none + 2 && strain <= 14 && dive >= 25 && dive > strain + 10);
    CHECK(slow_dive < slow_none - 20.0f);
}

/* The heart draws its chance from a stream of its own: the short-term
 * wander moving differently leaves it where it was, and its moving leaves
 * the wander alone. Neutral bodies share one, so their hearts keep the
 * same time whatever their seed; varied ones each have their own. */
static void test_heart_stream(void)
{
    health_env e = calm_env();
    health *a = mem_alloc(sizeof *a), *b = mem_alloc(sizeof *b), *c = mem_alloc(sizeof *c);
    health_init_varied(a, 77);
    health_init_varied(b, 77);
    health_init_varied(c, 77);
    b->vrng ^= 0x5A5A5A5Au;
    c->cond.rng ^= 0x5A5A5A5Au;
    live(a, &e, 60.0);
    live(b, &e, 60.0);
    live(c, &e, 60.0);
    CHECK(a->rr_noise != b->rr_noise && a->cond.rng == b->cond.rng);
    CHECK(a->cond.rng != c->cond.rng && a->vrng == c->vrng);
    health *n1 = new_body(1), *n2 = new_body(2);
    health_init_varied(a, 1);
    health_init_varied(b, 2);
    CHECK(n1->cond.rng == n2->cond.rng && a->cond.rng != b->cond.rng && a->cond.rng != 0u && b->cond.rng != 0u);
    mem_free(n1);
    mem_free(n2);
    mem_free(a);
    mem_free(b);
    mem_free(c);
}

/* Bytes alike: "changed nothing" includes every float, NaN or not. */
static int same_bytes(const void *a, const void *b, size_t n) { return memcmp(a, b, n) == 0; }

/* A step of no time, of negative time or of time that isn't a number
 * changes nothing at all. */
static void test_step_needs_time(void)
{
    health_env e = calm_env();
    health *h = new_body(5), *was = mem_alloc(sizeof *was);
    live(h, &e, 5.0);
    memcpy(was, h, sizeof *h);
    static const double BAD[4] = {0.0, -1.0 / 60.0, (double)NAN, (double)INFINITY};
    for (int i = 0; i < 4; i++) health_step(h, &e, BAD[i]);
    CHECK(same_bytes(was, h, sizeof *h));
    mem_free(was);
    mem_free(h);
}

/* The readout is the body's own numbers from one step; the sample count
 * says exactly how many samples came, 240 a second, and where the ring
 * stands; the next beat it foresees is where the next beat lands; an
 * ischaemic heart's ST sinks. */
static void test_readout(void)
{
    health_env e = calm_env();
    health *h = new_body(6);
    live(h, &e, 2.0);
    health_readout o = health_read(h);
    CHECK(o.samples == 2 * HEALTH_WAVE_HZ && o.wave_pos == (int)(o.samples % HEALTH_WAVE_LEN));
    CHECK(o.t == h->t && o.last_r == h->last_r && o.prev_r == h->prev_r && o.next_r == h->next_r);
    CHECK(o.rhythm == h->rhythm && o.hr == h->hr && o.last_beat_pvc == h->last_beat_pvc && o.st_mv == 0.0f);
    live(h, &e, 60.0);
    CHECK(health_read(h).samples == 62 * HEALTH_WAVE_HZ);
    double said = -1.0, last = h->last_r;
    int beats = 0, foreseen = 0, wrong = 0;
    for (int i = 0; i < 30 * 60; i++) {
        health_step(h, &e, 1.0 / 60.0);
        if (h->last_r != last) {
            beats++;
            foreseen += said >= 0.0;
            wrong += said >= 0.0 && h->last_r != said;
            last = h->last_r;
        }
        said = health_read(h).next_r;
    }
    CHECK(beats > 20 && foreseen == beats && wrong == 0);
    h->ischemia = 2.0f;
    CHECK(fabsf(health_read(h).st_mv + 0.16f) < 1e-6f);
    mem_free(h);
}

/* s from the last complete beat's R wave to the peak of its T wave, as
 * the ECG trace shows it. */
static double r_to_t(const health *h)
{
    const double a = h->prev_r, b = fmin(h->last_r - 0.02, h->prev_r + 0.6);
    double best = -1e9, at = 0.0;
    for (int k = 0; k < HEALTH_WAVE_LEN - 1; k++) {
        double ts = h->t - (double)k / HEALTH_WAVE_HZ;
        if (ts <= a + 0.12 || ts >= b) continue;
        float v = h->ecg[(h->wave_pos - 1 - k + 2 * HEALTH_WAVE_LEN) % HEALTH_WAVE_LEN];
        if ((double)v > best) {
            best = (double)v;
            at = ts;
        }
    }
    return at - a;
}

/* The T wave comes when each beat's action potential ends: ~0.27 s after
 * the R wave at rest, much sooner with the heart racing after a run. */
static void test_ecg_qt(void)
{
    health_env e = calm_env();
    health *h = new_body(31);
    live(h, &e, 30.0);
    double rest = r_to_t(h);
    e.speed = 6.5;
    live(h, &e, 90.0);
    e.speed = 0.0;
    live(h, &e, 1.0);
    double fast = r_to_t(h);
    CHECK(fabs(rest - 0.27) < 0.03 && h->hr > 160.0f && fast < rest - 0.06);
    mem_free(h);
}

/* The median of the last five per-second rates: what the sinus node
 * keeps up, not one early beat's spike. */
static float held_rate(const float *last)
{
    float v[5] = {0};
    memcpy(v, last, sizeof v);
    for (int i = 1; i < 5; i++)
        for (int j = i; j > 0 && v[j] < v[j - 1]; j--) {
            float x = v[j];
            v[j] = v[j - 1];
            v[j - 1] = x;
        }
    return v[2];
}

/* The sinus node's top rate is the body's own, damaged heart or not (it
 * was cut to three quarters by a heart at 45%): the damaged heart pays
 * in pressure instead. Adrenaline pushes it past only for seconds, at the
 * cost of strain, and the reserve it spends comes back in minutes. */
static void test_hr_ceiling(void)
{
    health_env e = calm_env();
    e.speed = 7.0;
    float held[2] = {0}, sbp[2] = {0};
    for (int sick = 0; sick < 2; sick++) {
        health *h = new_body(41);
        if (sick) {
            h->organ[ORG_HEART] = 0.45f;
            h->stun = 0.5f;
            h->scar = 0.5f;
        }
        float last[5] = {0};
        for (int i = 0; i < 90; i++) {
            live(h, &e, 1.0);
            last[i % 5] = h->hr;
            if (i >= 4) held[sick] = fmaxf(held[sick], held_rate(last));
        }
        sbp[sick] = h->sbp;
        CHECK(held[sick] > 0.95f * h->base.hr_max && held[sick] < h->base.hr_max + 6.0f);
        if (!sick) {
            float strain0 = h->strain, peak = 0.0f;
            h->surge = 30.0f;
            h->surge_ng = 0.1f;
            for (int i = 0; i < 60; i++) {
                live(h, &e, 1.0);
                last[i % 5] = h->hr;
                if (i >= 4) peak = fmaxf(peak, held_rate(last));
            }
            CHECK(peak > h->base.hr_max + 5.0f && peak < 1.1f * h->base.hr_max);
            CHECK(held_rate(last) < h->base.hr_max + 3.0f && h->sa_reserve < 0.2f && h->strain > strain0 + 0.1f);
            e.speed = 0.0;
            live(h, &e, 300.0);
            CHECK(h->sa_reserve > 0.95f);
            e.speed = 7.0;
        }
        mem_free(h);
    }
    CHECK(sbp[1] < sbp[0] - 30.0f);
}

void test_cardio_all(void)
{
    TEST_PART(test_svt);
    TEST_PART(test_svt_vagal);
    TEST_PART(test_flutter);
    TEST_PART(test_wpw);
    TEST_PART(test_av_block);
    TEST_PART(test_calm_and_exercise);
    TEST_PART(test_crisis);
    TEST_PART(test_strain_risk);
    TEST_PART(test_hypotension_strain);
    TEST_PART(test_rhythm_mechanics);
    TEST_PART(test_stroke);
    TEST_PART(test_commotio_risk);
    TEST_PART(test_commotio_window);
    TEST_PART(test_heart_stream);
    TEST_PART(test_step_needs_time);
    TEST_PART(test_readout);
    TEST_PART(test_ecg_qt);
    TEST_PART(test_hr_ceiling);
}
