/* The defibrillator (health.c): what a shock does to fibrillating, stopped
 * and beating hearts, the automatic device's analysis, charge and
 * countdown, and the item that carries it (item.c, interact.c,
 * inventory.c). */
#include "hud.h"
#include "interact.h"
#include "medbag.h"
#include "mem.h"
#include "test_util.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* Fraction of n bodies (seeds base..) in VF for `arrest_s` whose single
 * shock brings a heartbeat back. */
static float rosc_rate(uint32_t base, int n, float arrest_s, float temp)
{
    int back = 0;
    for (int i = 0; i < n; i++) {
        health *h = new_body(base + (uint32_t)i);
        health_arrest(h, RHYTHM_VF);
        h->arrest_time = arrest_s;
        h->vf_coarse = expf(-arrest_s / 240.0f);
        h->temp = temp;
        health_shock(h, 150.0f);
        back += h->rhythm == RHYTHM_SINUS;
        mem_free(h);
    }
    return (float)back / (float)n;
}

/* Only VF responds, less the longer it has lasted, and a cold heart less. */
static void test_shock_outcomes(void)
{
    float early = rosc_rate(1000, 400, 20.0f, 37.0f), late = rosc_rate(2000, 400, 240.0f, 37.0f);
    CHECK(early > 0.78f && early < 0.95f);
    CHECK(late > 0.35f && late < 0.65f && early > late + 0.2f);
    CHECK(rosc_rate(3000, 200, 20.0f, 27.0f) < 0.5f);
    /* Asystole is never shocked back. */
    int back = 0;
    for (int i = 0; i < 100; i++) {
        health *h = new_body(4000 + (uint32_t)i);
        health_arrest(h, RHYTHM_ASYSTOLE);
        health_shock(h, 150.0f);
        back += h->rhythm != RHYTHM_ASYSTOLE;
        mem_free(h);
    }
    CHECK(back == 0);
    /* The same seed gives the same outcome. */
    health *a = new_body(77), *b = new_body(77);
    health_arrest(a, RHYTHM_VF);
    health_arrest(b, RHYTHM_VF);
    health_shock(a, 150.0f);
    health_shock(b, 150.0f);
    CHECK(a->rhythm == b->rhythm && a->rng == b->rng && a->part[BP_CHEST].burn_omega == b->part[BP_CHEST].burn_omega);
    mem_free(a);
    mem_free(b);
}

/* A beating heart gains nothing: the chest hurts, the skin under the pads
 * heats, and only a shock on the T wave's upstroke starts VF. */
static void test_shock_beating_heart(void)
{
    health_env e = calm_env();
    int vf_off = 0, vf_on = 0, on_tries = 0;
    for (int i = 0; i < 60; i++) {
        health *h = new_body(500 + (uint32_t)i);
        live(h, &e, 10.0);
        /* Wait for a moment well away from the T wave: just after an R. */
        while (h->t - h->last_r > 0.02) health_step(h, &e, 1.0 / 60.0);
        float omega = h->part[BP_CHEST].burn_omega;
        health_shock(h, 150.0f);
        vf_off += h->rhythm != RHYTHM_SINUS;
        CHECK(h->part[BP_CHEST].burn_omega > omega && h->part[BP_CHEST].pain_spike > 9.0f);
        mem_free(h);

        /* And on the T wave's upstroke. */
        h = new_body(900 + (uint32_t)i);
        live(h, &e, 10.0);
        for (int k = 0; k < 600; k++) {
            float qt = sqrtf(60.0f / h->hr), since = (float)(h->t - h->last_r);
            if (since > 0.2f * qt && since < 0.25f * qt) break;
            health_step(h, &e, 1.0 / 240.0);
        }
        float qt = sqrtf(60.0f / h->hr), since = (float)(h->t - h->last_r);
        if (since > 0.2f * qt && since < 0.25f * qt) {
            on_tries++;
            health_shock(h, 150.0f);
            vf_on += h->rhythm == RHYTHM_VF;
        }
        mem_free(h);
    }
    CHECK(vf_off == 0);
    CHECK(on_tries > 30 && vf_on > on_tries / 5 && vf_on < on_tries);
}

/* With the pads on a healthy body the device finds nothing to shock and
 * changes nothing: the body runs exactly as its twin without pads. */
static void test_device_normal_rhythm(void)
{
    health *a = new_body(31), *b = new_body(31);
    health_env e = calm_env();
    health_vest_wear(a);
    CHECK(a->defib.phase == DEFIB_ANALYSE);
    live(a, &e, 120.0);
    live(b, &e, 120.0);
    CHECK(a->defib.phase == DEFIB_MONITOR && a->defib.advice == 0 && a->defib.shocks == 0);
    CHECK(a->rng == b->rng && a->hr == b->hr && a->map == b->map && a->rhythm == RHYTHM_SINUS);
    CHECK(a->part[BP_CHEST].burn_omega == 0.0f);
    /* Pads let go under water. */
    health_env wet = calm_env();
    wet.submerged = 1.0;
    live(a, &wet, 1.0);
    CHECK(a->defib.phase == DEFIB_OFF);
    mem_free(a);
    mem_free(b);
}

/* VF under the pads: analysis, a charge, a countdown, then the shock; the
 * arrest is not called while the device can still shock. Without pads it
 * is called after a minute, and asystole is never shocked. */
static void test_device_vf(void)
{
    health_env e = calm_env();
    health *h = new_body(41);
    health_vest_wear(h);
    live(h, &e, 7.0);
    CHECK(h->defib.phase == DEFIB_MONITOR);
    health_arrest(h, RHYTHM_VF);
    live(h, &e, 1.0);
    CHECK(h->defib.phase == DEFIB_ANALYSE);
    live(h, &e, 5.5);
    CHECK(h->defib.phase == DEFIB_CHARGE && h->defib.advice == 1);
    live(h, &e, 3.0);
    CHECK(h->defib.joules > 50.0f && h->defib.joules < 110.0f && h->defib.shocks == 0);
    live(h, &e, 4.0);
    CHECK(h->defib.phase == DEFIB_CLEAR && h->defib.shocks == 0);
    live(h, &e, 2.5);
    CHECK(h->defib.shocks == 1);
    live(h, &e, 60.0);
    CHECK(!h->dead);

    /* Many bodies: nearly all get a heartbeat back within a minute. */
    int back = 0;
    for (int i = 0; i < 40; i++) {
        health *v = new_body(6000 + (uint32_t)i);
        health_vest_wear(v);
        live(v, &e, 7.0);
        health_arrest(v, RHYTHM_VF);
        live(v, &e, 70.0);
        back += !v->dead && v->rhythm == RHYTHM_SINUS;
        mem_free(v);
    }
    CHECK(back >= 34);

    /* Replay is exact. */
    health *r1 = new_body(43), *r2 = new_body(43);
    health *rs[2] = {r1, r2};
    for (int k = 0; k < 2; k++) {
        health_vest_wear(rs[k]);
        live(rs[k], &e, 7.0);
        health_arrest(rs[k], RHYTHM_VF);
        live(rs[k], &e, 40.0);
    }
    CHECK(r1->rhythm == r2->rhythm && r1->defib.shocks == r2->defib.shocks && r1->rng == r2->rng && r1->hr == r2->hr &&
          r1->organ[ORG_BRAIN] == r2->organ[ORG_BRAIN]);

    /* No pads: a minute on the body is still alive, and dies when its
     * brain does. */
    health *n = new_body(44);
    health_arrest(n, RHYTHM_VF);
    live(n, &e, 61.0);
    CHECK(!n->dead);
    live(n, &e, 540.0);
    CHECK(n->dead && n->cause == DEATH_CARDIAC);
    /* Asystole under the pads: no shock advised, and dead all the same. */
    health *s = new_body(45);
    health_vest_wear(s);
    health_arrest(s, RHYTHM_ASYSTOLE);
    live(s, &e, 30.0);
    CHECK(s->defib.advice == 0 && s->defib.shocks == 0);
    live(s, &e, 570.0);
    CHECK(s->dead && s->defib.shocks == 0);

    /* The HUD says what the device is doing. */
    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    health *c = new_body(46);
    health_vest_wear(c);
    health_arrest(c, RHYTHM_VF);
    live(c, &e, 9.0);
    hud_state hs = {0};
    memset(&hs, 0, sizeof hs);
    hud_update(&hs, c, 0.1f);
    int found = 0;
    for (int i = 0; i < hs.alert_count; i++) found |= strstr(hs.alerts[i].text, "charging") != NULL;
    CHECK(found);
    ui u = {0};
    ui_begin(&u, mem, MAXQ, 1280, 720);
    hs.panel = 1;
    hud_draw(&u, c, &hs);
    CHECK(u.overflow == 0);
    mem_free(mem);
    mem_free(c);
    mem_free(s);
    mem_free(n);
    mem_free(r1);
    mem_free(r2);
    mem_free(h);
}

/* Puts a body into rhythm r the way the game can: an arrest for the
 * pulseless ones, the debug entries for the ones that keep a pulse. */
static void enter_rhythm(health *h, int r)
{
    if (!health_rhythm_perfusing(r)) health_arrest(h, r);
    else if (r == RHYTHM_AF) health_injure(h, health_debug_find("afib"), -1);
    else if (r == RHYTHM_VT) health_injure(h, health_debug_find("vtach"), -1);
    else if (r == RHYTHM_AVB3) health_injure(h, health_debug_find("heart-block"), -1);
    else if (r == RHYTHM_AVB1) health_injure(h, health_debug_find("av-block-1"), -1);
    else if (r == RHYTHM_WENCK) health_injure(h, health_debug_find("wenckebach"), -1);
    else if (r == RHYTHM_MOBITZ2) health_injure(h, health_debug_find("mobitz-2"), -1);
    else if (r == RHYTHM_FLUTTER) health_injure(h, health_debug_find("flutter"), -1);
    else if (r == RHYTHM_SVT) health_injure(h, health_debug_find("svt"), -1);
}

/* What counts as shockable: VF and pulseless VT, nothing else; and which
 * rhythms pump. Every rhythm has a monitor label that fits under the
 * bedside monitor's heart rate (84 px). */
static void test_rhythm_table(void)
{
    for (int r = 0; r < RHYTHM_COUNT; r++) {
        CHECK(health_rhythm_shockable(r) == (r == RHYTHM_VF || r == RHYTHM_PVT));
        CHECK(health_rhythm_perfusing(r) == (r == RHYTHM_SINUS || r == RHYTHM_AF || r == RHYTHM_VT ||
                                             r == RHYTHM_AVB3 || r == RHYTHM_AVB1 || r == RHYTHM_WENCK ||
                                             r == RHYTHM_MOBITZ2 || r == RHYTHM_FLUTTER || r == RHYTHM_SVT));
        CHECK(strcmp(health_rhythm_name(r), "?") != 0 && ui_text_width(health_rhythm_short(r), 1) <= 83.0f);
    }
    CHECK(!health_rhythm_shockable(RHYTHM_COUNT) && !health_rhythm_perfusing(-1));
    CHECK(!strcmp(health_rhythm_short(RHYTHM_COUNT), "?"));
    /* health_arrest takes only the pulseless rhythms. */
    health *h = new_body(60);
    health_arrest(h, RHYTHM_AF);
    health_arrest(h, RHYTHM_COUNT);
    CHECK(h->rhythm == RHYTHM_SINUS);
    health_arrest(h, RHYTHM_PEA);
    health_env e = calm_env();
    live(h, &e, 1.0);
    CHECK(h->rhythm == RHYTHM_PEA && h->hr == 0.0f && health_spo2_reading(h) == -1);
    mem_free(h);
}

/* The AED's analysis advises a shock for VF and pulseless VT only, and
 * over a minute with a non-shockable rhythm it never delivers one. */
static void test_device_classifies(void)
{
    health_env e = calm_env();
    for (int r = 1; r < RHYTHM_COUNT; r++) {
        health *h = new_body(700 + (uint32_t)r);
        health_vest_wear(h);
        live(h, &e, 7.0);
        CHECK(h->defib.phase == DEFIB_MONITOR && h->defib.seen == RHYTHM_SINUS && h->defib.advice == 0);
        enter_rhythm(h, r);
        CHECK(h->rhythm == r);
        live(h, &e, 6.5);
        /* VT can stop, and pulseless VT turn into VF, while it analyses:
         * the advice follows what it saw. */
        CHECK(h->defib.seen == r || r == RHYTHM_VT || r == RHYTHM_PVT);
        CHECK(h->defib.advice == health_rhythm_shockable(h->defib.seen));
        if (h->defib.seen == r) CHECK(h->defib.advice == health_rhythm_shockable(r));
        CHECK((h->defib.phase == DEFIB_CHARGE) == health_rhythm_shockable(h->defib.seen));
        if (r == RHYTHM_AF || r == RHYTHM_AVB3 || r == RHYTHM_PEA || r == RHYTHM_ASYSTOLE || r == RHYTHM_WENCK ||
            r == RHYTHM_MOBITZ2 || r == RHYTHM_FLUTTER || r == RHYTHM_SVT) {
            live(h, &e, 60.0);
            CHECK(h->defib.shocks == 0 && h->part[BP_CHEST].burn_omega == 0.0f);
        }
        mem_free(h);
    }
    /* Pulseless VT under the pads is shocked, and like VF usually comes back. */
    int back = 0;
    for (int i = 0; i < 40; i++) {
        health *v = new_body(7100 + (uint32_t)i);
        health_vest_wear(v);
        live(v, &e, 7.0);
        health_arrest(v, RHYTHM_PVT);
        live(v, &e, 70.0);
        CHECK(v->defib.shocks >= 1);
        back += !v->dead && v->rhythm == RHYTHM_SINUS;
        mem_free(v);
    }
    CHECK(back >= 30);
}

/* A shock through a rhythm with a pulse: AF converts about half the time,
 * VT most of the time, heart block never; any of them can land on a T
 * wave. Asystole and PEA stay. */
static void test_shock_other_rhythms(void)
{
    health_env e = calm_env();
    int af_sinus = 0, vt_sinus = 0, vt_vf = 0, block_kept = 0, pea_kept = 0;
    const int n = 200;
    for (int i = 0; i < n; i++) {
        health *h = new_body(8000 + (uint32_t)i);
        live(h, &e, 2.0);
        enter_rhythm(h, RHYTHM_AF);
        live(h, &e, 1.0);
        health_shock(h, 150.0f);
        af_sinus += h->rhythm == RHYTHM_SINUS;
        mem_free(h);

        h = new_body(9000 + (uint32_t)i);
        live(h, &e, 2.0);
        enter_rhythm(h, RHYTHM_VT);
        live(h, &e, 0.5);
        if (h->rhythm == RHYTHM_VT) {
            health_shock(h, 150.0f);
            vt_sinus += h->rhythm == RHYTHM_SINUS;
            vt_vf += h->rhythm == RHYTHM_VF;
        }
        mem_free(h);

        h = new_body(10000 + (uint32_t)i);
        live(h, &e, 2.0);
        enter_rhythm(h, RHYTHM_AVB3);
        live(h, &e, 0.5);
        /* A block can ease on its own before the shock; that isn't the
         * shock's doing. */
        if (h->rhythm != RHYTHM_AVB3) enter_rhythm(h, RHYTHM_AVB3);
        health_shock(h, 150.0f);
        block_kept += h->rhythm == RHYTHM_AVB3 || h->rhythm == RHYTHM_VF;
        mem_free(h);

        h = new_body(11000 + (uint32_t)i);
        health_arrest(h, RHYTHM_PEA);
        health_shock(h, 150.0f);
        pea_kept += h->rhythm == RHYTHM_PEA;
        mem_free(h);
    }
    CHECK(af_sinus > n * 35 / 100 && af_sinus < n * 65 / 100);
    CHECK(vt_sinus > n * 55 / 100 && vt_vf > n * 8 / 100 && vt_vf < n * 25 / 100);
    CHECK(block_kept == n && pea_kept == n);
}

/* The warning: nothing while the heart pumps; the moment it stops, an
 * alarm that beats, gone again once a shock brings the rhythm back. */
static void test_arrest_alarm(void)
{
    health_env e = calm_env();
    health *h = new_body(41);
    health_vest_wear(h);
    live(h, &e, 7.0);
    CHECK(health_arrest_alarm(h) == 0.0f && !health_heart_stopped(h));
    health_arrest(h, RHYTHM_VF);
    health_step(h, &e, PHYS_DT);
    CHECK(health_heart_stopped(h) && health_arrest_alarm(h) > 0.0f);
    float hi = 0.0f, lo = 1.0f;
    for (int i = 0; i < 2 * 60; i++) {
        health_step(h, &e, PHYS_DT);
        const float a = health_arrest_alarm(h);
        hi = a > hi ? a : hi;
        lo = a < lo ? a : lo;
    }
    CHECK(hi >= 0.9f && lo <= 0.3f);
    live(h, &e, 30.0); /* the vest shocks at about 15 s */
    CHECK(h->defib.shocks >= 1 && !health_heart_stopped(h) && health_arrest_alarm(h) == 0.0f);
    mem_free(h);
}

/* Steps an arrested body until it passes out (or `limit` seconds). */
static void until_out(health *h, const health_env *e, double limit)
{
    for (int i = 0; health_awake(h) && i < (int)(limit / PHYS_DT); i++) health_step(h, e, PHYS_DT);
}

/* Out cold, the vest's own controls still work, and only those: nothing
 * without a vest, and nothing once dead. */
static void test_operate_gate(void)
{
    health_env e = calm_env();
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    health *h = new_body(71);
    CHECK(health_can_operate(h));
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    CHECK(!health_awake(h) && !health_can_operate(h));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 0);
    mem_free(h);

    h = new_body(71);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    CHECK(!health_awake(h) && health_can_operate(h));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 1 && h->vest.queued);
    live(h, &e, 3.0);
    CHECK(h->defib.shocks == 1);
    CHECK(health_treat(h, &inv, BP_LARM, TREAT_BANDAGE, 0, msg, sizeof msg) == 0);
    live(h, &e, 1200.0);
    CHECK(h->dead && !health_can_operate(h));
    mem_free(h);
}

/* An action out cold waits longer the more starved the brain: never less
 * as asystole goes on, about 0.4 s as the lights go out, never past 2.5. */
static void test_action_delay(void)
{
    health_env e = calm_env();
    health *h = new_body(72);
    health_vest_wear(h);
    CHECK(health_action_delay(h) == 0.0f);
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    const float first = health_action_delay(h);
    CHECK(first > 0.3f && first < 0.5f);
    float last = first;
    int rising = 1, capped = 1;
    for (int s = 0; s < 90; s++) {
        live(h, &e, 1.0);
        const float d = health_action_delay(h);
        rising &= d >= last - 1e-6f;
        capped &= d <= 2.5f;
        last = d;
    }
    CHECK(rising && capped && last > 2.0f);
    mem_free(h);
}

/* The controls drift further from the hand as the minutes pass. */
static void test_drift_scales(void)
{
    health_env e = calm_env();
    health *h = new_body(73);
    health_vest_wear(h);
    CHECK(health_panel_drift(h) == 0.0f);
    health_arrest(h, RHYTHM_ASYSTOLE);
    live(h, &e, 15.0);
    const float early = health_panel_drift(h);
    live(h, &e, 45.0);
    const float late = health_panel_drift(h);
    CHECK(late > early && late <= 1.0f && early >= 0.0f);
    mem_free(h);
}

/* Steps a body until its vest is on or `limit` seconds pass, and
 * returns the seconds it took (limit if it never went on). */
static double fit_time(health *h, const health_env *e, double limit)
{
    double t = 0.0;
    while (!h->vest.worn && t < limit) {
        health_step(h, e, PHYS_DT);
        t += PHYS_DT;
    }
    return t;
}

/* The vest goes on in about 3 s at rest, slower out of breath, and comes
 * from the medical bag, which counts it. */
static void test_vest_fit(void)
{
    health_env e = calm_env();
    health *h = new_body(61);
    live(h, &e, 10.0);
    CHECK(health_vest(h, 1) == 1 && !h->vest.worn && h->vest.fitting > 0.0f);
    live(h, &e, 2.9);
    CHECK(!h->vest.worn);
    live(h, &e, 0.2);
    CHECK(h->vest.worn && h->vest.fitting == 0.0f && h->defib.phase != DEFIB_OFF);
    CHECK(h->bag.used[MB_VEST] == 1);
    CHECK(health_vest(h, 0) == 1 && !h->vest.worn && h->defib.phase == DEFIB_OFF);
    mem_free(h);

    h = new_body(61);
    e.speed = 3.0;
    live(h, &e, 180.0);
    e.speed = 0.0;
    CHECK(health_vest(h, 1) == 1);
    const double t = fit_time(h, &e, 10.0);
    CHECK(t > 3.1 && t <= 4.6);
    mem_free(h);
}

/* The AED lives in the vest: it shocks VF while worn, and with no vest
 * there is no device and no override. */
static void test_vest_aed(void)
{
    health_env e = calm_env();
    health *h = new_body(62);
    health_vest_wear(h);
    live(h, &e, 7.0);
    health_arrest(h, RHYTHM_VF);
    live(h, &e, 20.0); /* analysis, charge and countdown take 15 s */
    CHECK(h->defib.shocks >= 1);
    mem_free(h);

    h = new_body(62);
    health_arrest(h, RHYTHM_VF);
    int off = 1;
    for (int i = 0; i < 20 * 60; i++) {
        health_step(h, &e, PHYS_DT);
        off &= h->defib.phase == DEFIB_OFF;
    }
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    CHECK(off && health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 0 && h->defib.shocks == 0);
    mem_free(h);
}

/* Water: the vest can't go on, a worn one comes off, and nothing shocks. */
static void test_vest_water(void)
{
    health_env wet = calm_env();
    wet.submerged = 1.0;
    health *h = new_body(63);
    live(h, &wet, 1.0);
    CHECK(health_vest(h, 1) == 0 && !h->vest.worn && h->vest.fitting == 0.0f);
    mem_free(h);

    h = new_body(63);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_VF);
    live(h, &wet, 30.0);
    CHECK(!h->vest.worn && h->defib.phase == DEFIB_OFF && h->defib.shocks == 0);
    mem_free(h);
}

/* A fit cut short leaves no half-worn vest: passing out mid-fit, or a new
 * body on respawn. */
/* Out cold, G no longer takes the vest off: once off it could never go
 * back on, so only the shock answers. */
static void test_vest_stays_out_cold(void)
{
    health_env e = calm_env();
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    health *h = new_body(76);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    CHECK(!health_quick_key(h, TREAT_VEST) && health_quick_key(h, TREAT_SHOCK));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_VEST, 0, msg, sizeof msg) == 0);
    live(h, &e, 5.0);
    CHECK(h->vest.worn && h->defib.phase != DEFIB_OFF);
    mem_free(h);
}

/* Death takes the vest off: no half-fitted or armed vest waits on a dead
 * body for the respawn. */
static void test_vest_off_at_death(void)
{
    health_env e = calm_env();
    health *h = new_body(77);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    live(h, &e, 1200.0);
    CHECK(h->dead && !h->vest.worn && h->vest.fitting == 0.0f && !h->vest.queued && h->defib.phase == DEFIB_OFF);
    mem_free(h);
}

static void test_vest_interrupt(void)
{
    health_env e = calm_env();
    health *h = new_body(64);
    CHECK(health_vest(h, 1) == 1);
    for (int i = 0; i < 60; i++) {
        h->brain_o2 = 0.05f;
        health_step(h, &e, PHYS_DT);
    }
    while (health_awake(h)) {
        h->brain_o2 = 0.05f;
        health_step(h, &e, PHYS_DT);
    }
    live(h, &e, 3.0);
    CHECK(!h->vest.worn && h->vest.fitting == 0.0f);
    CHECK(health_vest(h, 1) == 1);
    health_init(h, 64);
    CHECK(!h->vest.worn && h->vest.fitting == 0.0f && h->defib.phase == DEFIB_OFF);
    mem_free(h);
}

/* Its weight slows the body a little. */
static void test_vest_weight(void)
{
    health *h = new_body(65);
    const float bare = health_get_limits(h).move_scale;
    health_vest_wear(h);
    CHECK(fabsf(health_get_limits(h).move_scale - 0.97f * bare) < 1e-4f);
    mem_free(h);
}

/* From the panel: the vest goes on and off without anything in the
 * inventory, since it comes from the bag. */
static void test_vest_treat(void)
{
    health *h = new_body(66);
    char msg[128] = {0};
    inventory none = {0};
    inv_init(&none);
    CHECK(health_treat(h, &none, BP_CHEST, TREAT_VEST, 0, msg, sizeof msg) == 1 && h->vest.fitting > 0.0f);
    health_env e = calm_env();
    live(h, &e, 3.5);
    CHECK(h->vest.worn);
    CHECK(health_treat(h, &none, BP_CHEST, TREAT_VEST, 0, msg, sizeof msg) == 1 && !h->vest.worn);
    CHECK(medbag_take(&h->bag, MB_VEST) == 1 && h->bag.used[MB_VEST] == 2);
    CHECK(medbag_take(&h->bag, MB_COUNT) == 0 && medbag_take(&h->bag, -1) == 0);
    mem_free(h);
}

/* Out cold, the vest's keys wait out the delay in the body itself, so the
 * panel and a multiplayer host hold to it too: one action at a time, and
 * none left over after a respawn. */
static void test_vest_queue(void)
{
    health_env e = calm_env();
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    health *h = new_body(73);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    const double delay = (double)health_action_delay(h);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 1 && h->defib.shocks == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_VEST, 0, msg, sizeof msg) == 0); /* one at a time */
    live(h, &e, 0.5 * delay);
    CHECK(h->defib.shocks == 0 && h->vest.queued && h->vest.wait > 0.0f);
    live(h, &e, 0.5 * delay + 0.1);
    CHECK(h->defib.shocks == 1 && !h->vest.queued && h->vest.worn);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 1 && h->vest.queued);
    health_respawn(h, 5);
    CHECK(!h->vest.queued && !h->vest.worn && h->defib.shocks == 0);
    mem_free(h);
}

/* G and J with the panel closed: G whenever the vest's controls answer, J
 * only when a shock is what the moment calls for (the heart stopped, or
 * out cold), so a stray J can't shock a beating heart. */
static void test_quick_keys(void)
{
    health_env e = calm_env();
    health *h = new_body(74);
    CHECK(health_quick_key(h, TREAT_VEST) && !health_quick_key(h, TREAT_SHOCK));
    health_vest_wear(h);
    CHECK(!health_quick_key(h, TREAT_SHOCK) && !health_quick_key(h, TREAT_BANDAGE));
    health_arrest(h, RHYTHM_VF);
    CHECK(health_quick_key(h, TREAT_SHOCK) && health_quick_key(h, TREAT_VEST));
    mem_free(h);
    h = new_body(74);
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    CHECK(!health_quick_key(h, TREAT_VEST) && !health_quick_key(h, TREAT_SHOCK));
    mem_free(h);
}

/* What the bag has given out stays given out across a respawn; the vest
 * itself does not come back with the body. */
/* Fraction of n bodies (seeds base..) in VF whose shock of `joules`
 * stops it, after `prior` shocks, with the VF this coarse and this long
 * since the last compression. `setup` tunes each body (NULL: none). */
static float stop_rate(uint32_t base, int n, float joules, int prior, float coarse, float cpr_since,
                       void (*setup)(health *))
{
    int stopped = 0;
    for (int i = 0; i < n; i++) {
        health *h = new_body(base + (uint32_t)i);
        health_arrest(h, RHYTHM_VF);
        h->arrest_time = 20.0f;
        h->vf_coarse = coarse;
        h->cpr_since = cpr_since;
        h->defib.shocks = prior;
        if (setup) setup(h);
        health_shock(h, joules);
        stopped += h->rhythm != RHYTHM_VF && h->rhythm != RHYTHM_PVT;
        mem_free(h);
    }
    return (float)stopped / (float)n;
}

/* Energy against termination, fitted to the BIPHASIC trial (Stiell et
 * al. 2007, CREDITS.md): the first shock stops VF 86.8% of the time at
 * 150 J and 88.8% at 200 J; once VF has needed more than one shock, 150 J
 * stops it 71.2% of the time and the 200-300-360 J ladder 82.5%. Too
 * little energy fails. */
static void test_shock_energy(void)
{
    const float first150 = stop_rate(10000, 600, 150.0f, 0, 1.0f, 1e9f, NULL);
    const float first200 = stop_rate(11000, 600, 200.0f, 0, 1.0f, 1e9f, NULL);
    const float first50 = stop_rate(12000, 600, 50.0f, 0, 1.0f, 1e9f, NULL);
    const float later150 = stop_rate(13000, 600, 150.0f, 2, 1.0f, 1e9f, NULL);
    const float later360 = stop_rate(14000, 600, 360.0f, 2, 1.0f, 1e9f, NULL);
    printf("  VF stopped: first 50/150/200 J %.2f %.2f %.2f, later 150/360 J %.2f %.2f\n", (double)first50,
           (double)first150, (double)first200, (double)later150, (double)later360);
    CHECK(first150 > 0.82f && first150 < 0.92f && first200 > 0.84f && first200 < 0.94f);
    CHECK(first50 < first150 - 0.1f);
    CHECK(later150 > 0.64f && later150 < 0.78f && later360 > later150 + 0.08f);
}

/* Fine VF shocks poorly: the same shock on VF faded to a third of its
 * first amplitude stops it far less often. */
static void test_shock_fine_vf(void)
{
    const float coarse = stop_rate(15000, 600, 200.0f, 0, 1.0f, 1e9f, NULL);
    const float fine = stop_rate(16000, 600, 200.0f, 0, 0.3f, 1e9f, NULL);
    CHECK(fine < coarse - 0.25f && fine > 0.2f);
}

/* The pause before the shock: during CPR every 5 s less hands-off time
 * multiplies the odds by 1.86 (Edelson et al. 2006, CREDITS.md). Past
 * 20 s CPR's gain is gone: as good as no compressions at all. */
static void test_shock_pause(void)
{
    const float quick = stop_rate(17000, 600, 200.0f, 0, 0.6f, 2.0f, NULL);
    const float slow = stop_rate(18000, 600, 200.0f, 0, 0.6f, 20.0f, NULL);
    const float none = stop_rate(17000, 600, 200.0f, 0, 0.6f, 1e9f, NULL);
    printf("  VF stopped after a 2 s / 20 s pause / no CPR: %.2f %.2f %.2f\n", (double)quick, (double)slow,
           (double)none);
    CHECK(quick > slow + 0.2f && quick > none && fabsf(slow - none) < 0.08f);
}

static void high_potassium(health *h) { h->potassium = 8.0f; }
static void acidotic(health *h) { h->lactate = 15.0f; }

/* Chemistry: high potassium and acidosis keep VF from stopping. */
static void test_shock_chemistry(void)
{
    const float normal = stop_rate(19000, 600, 200.0f, 0, 1.0f, 1e9f, NULL);
    CHECK(stop_rate(19000, 600, 200.0f, 0, 1.0f, 1e9f, high_potassium) < normal - 0.15f);
    CHECK(stop_rate(19000, 600, 200.0f, 0, 1.0f, 1e9f, acidotic) < normal - 0.1f);
}

/* The pads burn more with more energy. */
static void test_shock_burns_scale(void)
{
    health *a = new_body(21), *b = new_body(21);
    health_shock(a, 50.0f);
    health_shock(b, 360.0f);
    CHECK(b->part[BP_CHEST].burn_omega > 5.0f * a->part[BP_CHEST].burn_omega);
    mem_free(a);
    mem_free(b);
}

/* VF fades without flow (amplitude e-fold ~4 min) and becomes asystole
 * at about 5 min; compressions coarsen it again. */
static void test_vf_fades(void)
{
    health_env e = calm_env();
    health *h = new_body(22);
    health_arrest(h, RHYTHM_VF);
    CHECK(h->vf_coarse == 1.0f);
    live(h, &e, 120.0);
    CHECK(h->rhythm == RHYTHM_VF && fabsf(h->vf_coarse - expf(-0.5f)) < 0.05f);
    live(h, &e, 60.0);
    const float faded = h->vf_coarse;
    for (int i = 0; i < 600; i++) { /* 60 s of compressions, still within the brain's minutes */
        h->cpr_since = 0.0f;
        live(h, &e, 0.1);
    }
    CHECK(h->rhythm == RHYTHM_VF && h->vf_coarse > faded + 0.2f);
    health *n = new_body(23);
    health_arrest(n, RHYTHM_VF);
    live(n, &e, 290.0);
    CHECK(n->rhythm == RHYTHM_VF);
    live(n, &e, 20.0);
    CHECK(n->rhythm == RHYTHM_ASYSTOLE);
    mem_free(h);
    mem_free(n);
}

/* The dial's steps and the knob's positions, as the mockup's dial reads:
 * OFF, MON, AED, then 50-360 J. */
static void test_dial_steps(void)
{
    CHECK(health_defib_step(150.0f, 1) == 200.0f && health_defib_step(150.0f, -1) == 100.0f);
    CHECK(health_defib_step(360.0f, 1) == 360.0f && health_defib_step(50.0f, -1) == 50.0f);
    CHECK(health_defib_step(155.0f, 0) == 150.0f && health_defib_step(1000.0f, 0) == 360.0f &&
          health_defib_step(-5.0f, 0) == 50.0f);
    health *h = new_body(24);
    health_vest_wear(h);
    health_defib_knob(h, DEFIB_KNOB_MANUAL, 260.0f);
    CHECK(h->defib.knob == DEFIB_KNOB_MANUAL && h->defib.dial == 300.0f && health_defib_position(h) == 8);
    for (int p = 0; p < DEFIB_POSITIONS; p++) {
        health_defib_turn(h, p);
        CHECK(health_defib_position(h) == p && health_defib_position_name(p)[0]);
    }
    CHECK(h->defib.dial == 360.0f && !strcmp(health_defib_position_name(9), "360"));
    health_defib_turn(h, 0);
    CHECK(h->defib.knob == DEFIB_KNOB_OFF && !strcmp(health_defib_position_name(0), "OFF"));
    health_defib_turn(h, 2);
    CHECK(h->defib.knob == DEFIB_KNOB_AED && h->defib.phase == DEFIB_ANALYSE);
    health_defib_turn(h, 99);
    CHECK(health_defib_position(h) == DEFIB_POSITIONS - 1 && health_defib_position_name(-1)[0] == 0);
    mem_free(h);
}

/* The knob at its edges: an energy between two steps snaps to the
 * nearer, a turn past either stop holds there, turning drops a charge,
 * and Disarm also cancels a synchronised shock still waiting. */
static void test_knob_edges(void)
{
    health_env e = calm_env();
    health *h = new_body(29);
    health_vest_wear(h);
    health_defib_knob(h, DEFIB_KNOB_MANUAL, 120.0f);
    CHECK(h->defib.dial == 100.0f && health_defib_position(h) == 5);
    health_defib_knob(h, DEFIB_KNOB_MANUAL, 130.0f);
    CHECK(h->defib.dial == 150.0f && health_defib_position(h) == 6);
    health_defib_turn(h, -3);
    CHECK(h->defib.knob == DEFIB_KNOB_OFF && health_defib_position(h) == 0);
    health_defib_knob(h, 42, 200.0f); /* no such knob: the AED */
    CHECK(h->defib.knob == DEFIB_KNOB_AED);
    CHECK(health_defib_disarm(h) == 0); /* the AED's charge is its own */

    health_defib_turn(h, 7);
    CHECK(health_defib_charge(h));
    live(h, &e, 1.0);
    CHECK(h->defib.phase == DEFIB_CHARGE && h->defib.joules > 0.0f);
    health_defib_turn(h, 8); /* a turn dumps it */
    CHECK(h->defib.phase == DEFIB_MONITOR && h->defib.joules == 0.0f && h->defib.dial == 300.0f);

    health_defib_charge(h);
    live(h, &e, 9.0);
    CHECK(h->defib.phase == DEFIB_READY);
    health_defib_sync(h, 1);
    h->last_r = h->t + 10.0; /* no R wave for a while */
    CHECK(health_defib_shock(h) && h->defib.phase == DEFIB_SYNC);
    CHECK(health_defib_disarm(h) && h->defib.phase == DEFIB_MONITOR && h->defib.joules == 0.0f);
    CHECK(health_defib_shock(h) == 0 && h->defib.shocks == 0);
    mem_free(h);
}

/* Manual: nothing happens until charged; the charge takes about 5 s,
 * waits for the button, drops after 30 s unused or when the knob turns. */
static void test_manual_charge(void)
{
    health_env e = calm_env();
    health *h = new_body(25);
    health_vest_wear(h);
    health_defib_knob(h, DEFIB_KNOB_MANUAL, 200.0f);
    health_arrest(h, RHYTHM_VF);
    live(h, &e, 20.0);
    CHECK(h->defib.phase == DEFIB_MONITOR && h->defib.shocks == 0); /* no analysis, no shock by itself */
    CHECK(health_defib_shock(h) == 0 && h->defib.shocks == 0);
    CHECK(health_defib_charge(h) == 1 && h->defib.phase == DEFIB_CHARGE);
    live(h, &e, 2.5);
    CHECK(h->defib.joules > 60.0f && h->defib.joules < 140.0f);
    live(h, &e, 3.0);
    CHECK(h->defib.phase == DEFIB_READY && h->defib.joules == 200.0f);
    CHECK(health_defib_shock(h) == 1 && h->defib.shocks == 1 && h->defib.phase == DEFIB_MONITOR &&
          h->defib.joules == 0.0f);
    CHECK(health_defib_charge(h) == 1);
    live(h, &e, 6.0);
    CHECK(h->defib.phase == DEFIB_READY);
    live(h, &e, 31.0);
    CHECK(h->defib.phase == DEFIB_MONITOR && h->defib.joules == 0.0f && h->defib.shocks == 1);
    CHECK(health_defib_charge(h) == 1);
    health_defib_knob(h, DEFIB_KNOB_MANUAL, 300.0f);
    CHECK(h->defib.phase == DEFIB_MONITOR && h->defib.joules == 0.0f);
    health_defib_knob(h, DEFIB_KNOB_AED, 300.0f);
    CHECK(health_defib_charge(h) == 0);
    health_vest(h, 0);
    CHECK(health_defib_charge(h) == 0 && health_defib_shock(h) == 0);
    mem_free(h);
}

/* Synchronised: the shock lands on the R wave, so it never starts VF on a
 * beating heart; on VF there is no R wave and it is never delivered. */
static void test_sync_shock(void)
{
    health_env e = calm_env();
    int vf = 0, shocked = 0;
    for (int i = 0; i < 60; i++) {
        health *h = new_body(7000 + (uint32_t)i);
        health_injure(h, health_debug_find("afib"), -1);
        live(h, &e, 5.0);
        health_vest_wear(h);
        health_defib_knob(h, DEFIB_KNOB_MANUAL, 150.0f);
        health_defib_sync(h, 1);
        health_defib_charge(h);
        live(h, &e, 6.0);
        CHECK(health_defib_shock(h) == 1 && h->defib.phase == DEFIB_SYNC);
        live(h, &e, 3.0);
        shocked += h->defib.shocks == 1;
        vf += h->rhythm == RHYTHM_VF;
        mem_free(h);
    }
    CHECK(shocked == 60 && vf == 0);
    health *f = new_body(26);
    health_vest_wear(f);
    health_defib_knob(f, DEFIB_KNOB_MANUAL, 200.0f);
    health_defib_sync(f, 1);
    health_arrest(f, RHYTHM_VF);
    health_defib_charge(f);
    live(f, &e, 6.0);
    CHECK(health_defib_shock(f) == 1);
    live(f, &e, 3.5);
    CHECK(f->defib.shocks == 0 && f->defib.phase == DEFIB_READY);
    mem_free(f);
}

/* AF converts more often with more energy. */
static void test_cardioversion_energy(void)
{
    health_env e = calm_env();
    int low = 0, high = 0;
    for (int i = 0; i < 200; i++) {
        health *a = new_body(8000 + (uint32_t)i), *b = new_body(8000 + (uint32_t)i);
        health_injure(a, health_debug_find("afib"), -1);
        health_injure(b, health_debug_find("afib"), -1);
        live(a, &e, 2.0);
        live(b, &e, 2.0);
        a->last_r = b->last_r = a->t; /* on the R wave, as a synchronised shock */
        health_shock(a, 70.0f);
        health_shock(b, 200.0f);
        low += a->rhythm == RHYTHM_SINUS;
        high += b->rhythm == RHYTHM_SINUS;
        mem_free(a);
        mem_free(b);
    }
    CHECK(high > low + 30);
}

/* The AED's energy ladder: 150 J, then 200 J for every later shock. */
static void test_aed_ladder(void)
{
    health_env e = calm_env();
    health *h = new_body(27);
    health_vest_wear(h);
    h->temp = 27.0f; /* a cold heart seldom answers, so VF stays for three shocks */
    health_arrest(h, RHYTHM_VF);
    float dose[3] = {0};
    int seen = 0;
    for (int i = 0; i < 600 && seen < 3; i++) {
        if (h->rhythm != RHYTHM_VF) {
            h->rhythm = RHYTHM_VF;
            h->vf_coarse = 1.0f;
        }
        h->temp = 27.0f;
        const int before = h->defib.shocks;
        const float j = h->defib.joules;
        live(h, &e, 0.1);
        if (h->defib.shocks > before) dose[seen++] = j;
    }
    CHECK(seen == 3 && dose[0] == 150.0f && dose[1] == 200.0f && dose[2] == 200.0f);
    mem_free(h);
}

/* An alert whose text holds `what`, after a HUD update. */
static int alert_says(const health *h, const char *what)
{
    hud_state hs = {0};
    memset(&hs, 0, sizeof hs);
    hud_update(&hs, h, 0.1f);
    int found = 0;
    for (int i = 0; i < hs.alert_count; i++) found |= strstr(hs.alerts[i].text, what) != NULL;
    return found;
}

/* The panel's device keys, as on the mockup: [ and ] turn the knob
 * through OFF, MON, AED and the energies; K charges; Y toggles sync; J
 * shocks a charged manual device, or overrides the AED; Disarm dumps a
 * charge. Off and on monitor nothing shocks. The HUD says each state. */
static void test_device_controls(void)
{
    health_env e = calm_env();
    health *h = new_body(28);
    inventory inv = {0};
    char msg[128] = {0};
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_UP, 0, msg, sizeof msg) == 0);
    health_vest_wear(h);
    CHECK(health_defib_position(h) == 2); /* the pads go on with the knob on AED */
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_CHARGE, 0, msg, sizeof msg) == 0); /* the AED sets its own */
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_DOWN, 0, msg, sizeof msg) == 1 &&
          h->defib.knob == DEFIB_KNOB_MONITOR);
    live(h, &e, 1.0);
    CHECK(alert_says(h, "monitor"));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 0 && h->defib.shocks == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_DOWN, 0, msg, sizeof msg) == 1 &&
          h->defib.knob == DEFIB_KNOB_OFF && alert_says(h, "off"));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_DOWN, 0, msg, sizeof msg) == 0); /* at its stop */
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 0 && h->defib.shocks == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_SET + 6, 0, msg, sizeof msg) == 1 &&
          h->defib.knob == DEFIB_KNOB_MANUAL && h->defib.dial == 150.0f);
    CHECK(alert_says(h, "manual"));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_UP, 0, msg, sizeof msg) == 1 && h->defib.dial == 200.0f);
    health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_DOWN, 0, msg, sizeof msg);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_DOWN, 0, msg, sizeof msg) == 1 && h->defib.dial == 100.0f);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 0 && h->defib.shocks == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_DISARM, 0, msg, sizeof msg) == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_CHARGE, 0, msg, sizeof msg) == 1);
    CHECK(alert_says(h, "charging"));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_DISARM, 0, msg, sizeof msg) == 1 &&
          h->defib.phase == DEFIB_MONITOR && h->defib.joules == 0.0f);
    health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_CHARGE, 0, msg, sizeof msg);
    live(h, &e, 4.0);
    CHECK(h->defib.phase == DEFIB_READY && alert_says(h, "charged"));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_SYNC, 0, msg, sizeof msg) == 1 && h->defib.sync == 1);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 1 && h->defib.phase == DEFIB_SYNC);
    CHECK(alert_says(h, "R wave"));
    live(h, &e, 2.0);
    CHECK(h->defib.shocks == 1);
    health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_SYNC, 0, msg, sizeof msg);
    CHECK(h->defib.sync == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_SET + 2, 0, msg, sizeof msg) == 1 &&
          h->defib.knob == DEFIB_KNOB_AED && h->defib.phase == DEFIB_ANALYSE);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_SET + 9, 0, msg, sizeof msg) == 1);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_UP, 0, msg, sizeof msg) == 0); /* the other stop */

    /* The panel draws the device at every knob position and in every
     * phase, and the empty slot without the vest, without running out of
     * quads. */
    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    for (int k = -1; k < DEFIB_POSITIONS; k++) {
        if (k < 0) health_vest(h, 0);
        else {
            if (k == 0) health_vest_wear(h);
            health_defib_turn(h, k);
            if (k == 5) health_defib_charge(h);
        }
        hud_state hs = {0};
        memset(&hs, 0, sizeof hs);
        hud_update(&hs, h, 0.1f);
        ui u = {0};
        ui_begin(&u, mem, MAXQ, 1280, 720);
        hs.panel = 1;
        hud_draw(&u, h, &hs);
        CHECK(u.overflow == 0);
    }
    mem_free(mem);
    mem_free(h);
}

/* The AED says each step of its cycle on fibrillation, in order:
 * analysing, shock advised and charging, stand clear, delivered (before
 * it analyses again); on a flat line it advises no shock. */
static void test_aed_prompts(void)
{
    health_env e = calm_env();
    health *h = new_body(30);
    health_vest_wear(h);
    live(h, &e, 1.0);
    h->rhythm = RHYTHM_VF;
    h->vf_coarse = 1.0f;
    static const char *const STEPS[4] = {"analysing", "shock advised", "stand clear", "delivered"};
    int seen = 0;
    for (int i = 0; i < 400 && seen < 4; i++) {
        live(h, &e, 0.1);
        if (alert_says(h, STEPS[seen])) seen++;
    }
    CHECK(seen == 4 && h->defib.shocks == 1);

    health *flat = new_body(31);
    health_vest_wear(flat);
    flat->rhythm = RHYTHM_ASYSTOLE;
    int advised = 0;
    for (int i = 0; i < 200 && !advised; i++) {
        live(flat, &e, 0.1);
        advised = alert_says(flat, "no shock advised");
    }
    CHECK(advised && flat->defib.shocks == 0);
    mem_free(flat);
    mem_free(h);
}

static void test_respawn_keeps_bag(void)
{
    health *h = new_body(75);
    CHECK(health_vest(h, 1) && h->bag.used[MB_VEST] == 1);
    health_respawn(h, 9);
    CHECK(h->bag.used[MB_VEST] == 1 && !h->vest.worn && h->vest.fitting == 0.0f);
    mem_free(h);
}

/* While the heart is stopped, awake, only the resuscitation controls and
 * putting the devices on answer; a bandage or a meal waits for a pulse. */
static void test_arrest_controls_only(void)
{
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    health *h = new_body(81);
    health_vest_wear(h);
    CHECK(health_arrest_control(TREAT_SHOCK) && health_arrest_control(TREAT_DEFIB_SET + 3));
    CHECK(health_arrest_control(TREAT_CPR_DEEPER) && !health_arrest_control(TREAT_BANDAGE));
    CHECK(!health_arrest_control(TREAT_VEST) && !health_arrest_control(TREAT_ADRENALINE));
    health_arrest(h, RHYTHM_VF);
    CHECK(health_awake(h));
    CHECK(health_treat(h, &inv, BP_LARM, TREAT_BANDAGE, 0, msg, sizeof msg) == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_EAT, 0, msg, sizeof msg) == 0);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_UP, 0, msg, sizeof msg) == 1);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_CPR, 0, msg, sizeof msg) == 1);
    CHECK(health_quick_key(h, TREAT_DEFIB_UP) && health_quick_key(h, TREAT_DEFIB_CHARGE));
    CHECK(!health_quick_key(h, TREAT_BANDAGE));
    mem_free(h);
}

/* Out cold in arrest, every one of the vest's controls queues and lands
 * after the fog's wait, not just the shock. */
static void test_out_cold_full_vest(void)
{
    health_env e = calm_env();
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    health *h = new_body(82);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    CHECK(!health_awake(h) && health_can_operate(h));
    CHECK(health_quick_key(h, TREAT_DEFIB_UP) && health_quick_key(h, TREAT_DEFIB_SYNC));
    CHECK(!health_quick_key(h, TREAT_CPR_RUN)); /* no compressor on */
    const int at = health_defib_position(h);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DEFIB_UP, 0, msg, sizeof msg) == 1 && h->vest.queued);
    CHECK(health_defib_position(h) == at);
    live(h, &e, 3.0);
    CHECK(!h->vest.queued && health_defib_position(h) == at + 1);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_CPR_RUN, 0, msg, sizeof msg) == 0);
    mem_free(h);
}

/* Out cold with a beating heart (a blow to the head): watch only. The
 * vest is on, but nothing answers, not even its shock. */
static void test_watch_only(void)
{
    health_env e = calm_env();
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    health *h = new_body(83);
    health_vest_wear(h);
    health_cpr_wear(h);
    h->concussion = 120.0f;
    live(h, &e, 2.0);
    CHECK(!health_awake(h) && !health_heart_stopped(h));
    CHECK(!health_can_operate(h));
    CHECK(!health_quick_key(h, TREAT_SHOCK) && !health_quick_key(h, TREAT_CPR_RUN));
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 0 && !h->vest.queued);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_CPR_RUN, 0, msg, sizeof msg) == 0);
    live(h, &e, 3.0);
    CHECK(h->defib.shocks == 0 && !h->cpr.running);
    mem_free(h);
}

/* A shock queued out cold is dropped if a pulse comes back before the
 * hand gets there: it would land on a beating heart. */
static void test_queued_shock_dropped(void)
{
    health_env e = calm_env();
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    health *h = new_body(84);
    health_vest_wear(h);
    health_arrest(h, RHYTHM_ASYSTOLE);
    until_out(h, &e, 30.0);
    h->brain_o2 = 0.05f; /* the longest wait */
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_SHOCK, 0, msg, sizeof msg) == 1 && h->vest.queued);
    const int before = h->defib.shocks;
    h->rhythm = RHYTHM_SINUS; /* as a shock that worked leaves it */
    h->hr = 70.0f;
    health_rosc(h);
    live(h, &e, 3.0);
    CHECK(!h->vest.queued && h->defib.shocks == before);
    mem_free(h);
}

void test_defib_all(void)
{
    TEST_PART(test_vest_queue);
    TEST_PART(test_quick_keys);
    TEST_PART(test_respawn_keeps_bag);
    TEST_PART(test_shock_energy);
    TEST_PART(test_shock_fine_vf);
    TEST_PART(test_shock_pause);
    TEST_PART(test_shock_chemistry);
    TEST_PART(test_shock_burns_scale);
    TEST_PART(test_vf_fades);
    TEST_PART(test_dial_steps);
    TEST_PART(test_knob_edges);
    TEST_PART(test_aed_prompts);
    TEST_PART(test_manual_charge);
    TEST_PART(test_sync_shock);
    TEST_PART(test_cardioversion_energy);
    TEST_PART(test_aed_ladder);
    TEST_PART(test_device_controls);
    TEST_PART(test_rhythm_table);
    TEST_PART(test_device_classifies);
    TEST_PART(test_shock_other_rhythms);
    TEST_PART(test_shock_outcomes);
    TEST_PART(test_shock_beating_heart);
    TEST_PART(test_device_normal_rhythm);
    TEST_PART(test_device_vf);
    TEST_PART(test_arrest_alarm);
    TEST_PART(test_operate_gate);
    TEST_PART(test_action_delay);
    TEST_PART(test_drift_scales);
    TEST_PART(test_vest_fit);
    TEST_PART(test_vest_aed);
    TEST_PART(test_vest_water);
    TEST_PART(test_vest_interrupt);
    TEST_PART(test_vest_stays_out_cold);
    TEST_PART(test_vest_off_at_death);
    TEST_PART(test_vest_weight);
    TEST_PART(test_vest_treat);
    TEST_PART(test_arrest_controls_only);
    TEST_PART(test_out_cold_full_vest);
    TEST_PART(test_watch_only);
    TEST_PART(test_queued_shock_dropped);
}
