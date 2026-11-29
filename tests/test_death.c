/* Death: the brain decides it. A stopped heart, cold, heat and hunger kill
 * by starving the brain, cold slows that, only bleeding out has a line of
 * its own, and a dying player may give up. */
#include "circulation.h"
#include "health.h"
#include "mem.h"
#include "test_util.h"

#include <stdio.h>

/* Lives until death or `max` seconds, in steps of one second; returns the
 * seconds lived. `temp`, when above 0, holds the core there (a body kept
 * cold or hot by its surroundings). */
static double live_until_dead(health *h, const health_env *e, double max, float temp)
{
    double t = 0.0;
    while (!h->dead && t < max) {
        if (temp > 0.0f) h->temp = temp;
        live(h, e, 1.0);
        t += 1.0;
    }
    return t;
}

/* Untreated VF at 37 °C: the brain is gone after about five minutes, not
 * the old fixed minute, and the cause is the heart. */
static void test_death_brain_decides(void)
{
    health_env e = calm_env();
    for (uint32_t seed = 1; seed <= 3; seed++) {
        health *h = new_body(seed);
        health_arrest(h, RHYTHM_VF);
        live(h, &e, 90.0);
        CHECK(!h->dead); /* a minute and a half on: still worth a shock */
        CHECK(h->organ[ORG_BRAIN] < 1.0f && h->organ[ORG_BRAIN] > 0.5f);
        double t = 90.0 + live_until_dead(h, &e, 900.0, 0.0f);
        CHECK(h->dead && h->cause == DEATH_CARDIAC);
        CHECK(t > 240.0 && t < 480.0);
        if (!(t > 240.0 && t < 480.0)) fprintf(stderr, "VF death at %.0f s\n", t);
        mem_free(h);
    }
}

/* A cold brain starves slowly: the same arrest at 25 °C lasts well over
 * twice as long (Q10 2.3: 2.7 times). */
static void test_death_cold_protects(void)
{
    health_env e = calm_env();
    health *warm = new_body(7), *cold = new_body(7);
    health_arrest(warm, RHYTHM_ASYSTOLE);
    health_arrest(cold, RHYTHM_ASYSTOLE);
    double tw = live_until_dead(warm, &e, 3600.0, 37.0f);
    double tc = live_until_dead(cold, &e, 3600.0, 25.0f);
    CHECK(warm->dead && cold->dead);
    CHECK(tc > 2.2 * tw && tc < 3.2 * tw);
    if (!(tc > 2.2 * tw && tc < 3.2 * tw)) fprintf(stderr, "warm %.0f s, cold %.0f s\n", tw, tc);
    CHECK(cold->cause == DEATH_CARDIAC); /* what stopped the heart */
    /* Fever speeds it the other way. */
    health *hot = new_body(7);
    health_arrest(hot, RHYTHM_ASYSTOLE);
    double th = live_until_dead(hot, &e, 3600.0, 40.0f);
    CHECK(hot->dead && th < tw);
    mem_free(warm);
    mem_free(cold);
    mem_free(hot);
}

/* No instant lines for heat or cold: a core just past the old limits is
 * dying, not dead, and a cold body only dies once its heart and brain
 * give out. */
static void test_death_no_temperature_lines(void)
{
    health_env e = calm_env();
    health *hot = new_body(3);
    hot->temp = 43.6f;
    live(hot, &e, 1.0);
    CHECK(!hot->dead);
    double t = live_until_dead(hot, &e, 1800.0, 43.6f);
    CHECK(hot->dead && t > 60.0);
    CHECK(hot->cause == DEATH_HYPERTHERMIA);

    health *cold = new_body(3);
    cold->temp = 21.9f;
    live(cold, &e, 1.0);
    CHECK(!cold->dead);
    t = live_until_dead(cold, &e, 3600.0, 21.9f);
    CHECK(cold->dead && t > 300.0);
    CHECK(cold->cause == DEATH_HYPOTHERMIA);
    mem_free(hot);
    mem_free(cold);
}

/* Below half the body's own volume it has bled out, whatever the circuit
 * still reads; just above, it is alive. A step shares a change to `blood`
 * out over the circuit, as a debug shock or a burn's plasma loss does. */
static void test_death_bled_out(void)
{
    health_env e = calm_env();
    health *h = new_body(11);
    float normal = health_blood_normal(h);
    live(h, &e, 5.0);
    h->blood = normal * (HEALTH_BLED_OUT + 0.02f);
    health_step(h, &e, 1.0 / 60.0);
    CHECK(!h->dead);
    h->blood = normal * (HEALTH_BLED_OUT - 0.01f);
    health_step(h, &e, 1.0 / 60.0);
    CHECK(h->dead && h->cause == DEATH_BLOOD_LOSS);
    mem_free(h);
}

/* A circuit nearly bled dry makes no blood of its own: an empty
 * compartment's cut-off outflow used to be credited to its neighbours, a
 * few hundred mL a tick, so no body could bleed below about half. */
static void test_death_no_blood_from_nothing(void)
{
    health_env e = calm_env();
    for (int i = 0; i < 3; i++) {
        static const float SHARE[3] = {0.52f, 0.6f, 0.75f};
        health *h = new_body(12u + (uint32_t)i);
        live(h, &e, 5.0);
        h->blood = health_blood_normal(h) * SHARE[i];
        health_step(h, &e, 1.0 / 60.0);
        float v0 = circ_volume(&h->cv);
        live(h, &e, 2.0);
        /* Only the plasma refill may add, at most 0.25 mL/kg/min. */
        CHECK(circ_volume(&h->cv) <= v0 + 1.0f);
        CHECK(circ_volume(&h->cv) >= v0 - 1.0f);
        mem_free(h);
    }
}

/* Starvation is no longer a line at zero fat: the body lives on, its
 * heart and brain wasting, and dies of starvation in the end. */
static void test_death_starvation(void)
{
    health_env e = calm_env();
    health *h = new_body(5);
    h->fat = 1.0f;
    h->glycogen = 0.0f;
    h->stomach_kcal = 0.0f;
    float heart = h->organ[ORG_HEART];
    live(h, &e, 30.0);
    CHECK(!h->dead && h->fat == 0.0f);
    CHECK(h->organ[ORG_BRAIN] < 1.0f && h->organ[ORG_HEART] < heart);
    for (int i = 0; i < 4 * 3600 && !h->dead; i++) {
        h->glycogen = 0.0f; /* nothing left to eat */
        live(h, &e, 1.0);
    }
    CHECK(h->dead && h->cause == DEATH_STARVATION);
    mem_free(h);
}

/* Giving up works only on a dying body, and keeps what was killing it. */
static void test_death_give_up(void)
{
    health_env e = calm_env();
    health *h = new_body(21);
    CHECK(!health_dying(h));
    health_give_up(h);
    CHECK(!h->dead); /* a healthy body can't give up */

    health_arrest(h, RHYTHM_VF);
    live(h, &e, 2.0);
    CHECK(!health_dying(h) || !health_awake(h)); /* the first seconds are still awake */
    live(h, &e, 20.0);
    CHECK(health_dying(h));
    health_give_up(h);
    CHECK(h->dead && h->cause == DEATH_CARDIAC);
    CHECK(!health_dying(h));
    health_give_up(h); /* once dead, nothing more */
    CHECK(h->dead && h->cause == DEATH_CARDIAC);

    /* A faint is not dying: the brain is intact and the heart beating. */
    health *f = new_body(22);
    f->level = 0.0f;
    f->conscious = CONS_UNCONSCIOUS;
    CHECK(!health_dying(f));
    health_give_up(f);
    CHECK(!f->dead);
    /* Unresponsive with an injured brain is. */
    f->organ[ORG_BRAIN] = 0.5f;
    CHECK(health_dying(f));
    mem_free(h);
    mem_free(f);
}

/* Each run replays exactly: the brain's starvation is deterministic. */
static void test_death_replay(void)
{
    health_env e = calm_env();
    health *a = new_body(31), *b = new_body(31);
    health_arrest(a, RHYTHM_VF);
    health_arrest(b, RHYTHM_VF);
    double ta = live_until_dead(a, &e, 900.0, 0.0f), tb = live_until_dead(b, &e, 900.0, 0.0f);
    CHECK(ta == tb && a->organ[ORG_BRAIN] == b->organ[ORG_BRAIN] && a->cause == b->cause);
    mem_free(a);
    mem_free(b);
}

void test_death_all(void)
{
    TEST_PART(test_death_brain_decides);
    TEST_PART(test_death_cold_protects);
    TEST_PART(test_death_no_temperature_lines);
    TEST_PART(test_death_bled_out);
    TEST_PART(test_death_no_blood_from_nothing);
    TEST_PART(test_death_starvation);
    TEST_PART(test_death_give_up);
    TEST_PART(test_death_replay);
}
