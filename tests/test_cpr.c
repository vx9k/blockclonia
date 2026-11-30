/* The compression device and what a code costs (health.c,
 * circulation.c): flow by depth, ribs, the AED's CPR intervals, the
 * stunned and scarred heart, the brain's after-effects and the unsteady
 * spell after the pulse returns. */
#include "circulation.h"
#include "hud.h"
#include "medbag.h"
#include "mem.h"
#include "test_util.h"

#include <math.h>
#include <string.h>

static float mean_co(health *h, const health_env *e, double seconds)
{
    double sum = 0.0;
    int n = 0;
    for (; n < (int)(seconds * 60.0); n++) {
        health_step(h, e, 1.0 / 60.0);
        sum += (double)h->co;
    }
    return (float)(sum / (double)n);
}

/* Output in VF over the body's own resting output, the device at `depth`
 * running (or not), measured after 10 s of compressions for 20 s. */
static float flow_at(int depth, int run, float *brain)
{
    health_env e = calm_env();
    health *h = new_body(7);
    live(h, &e, 5.0);
    const float rest = h->co;
    health_arrest(h, RHYTHM_VF);
    health_cpr_wear(h);
    health_cpr_depth(h, depth);
    if (run) CHECK(health_cpr_run(h, 1));
    live(h, &e, 10.0);
    const float co = mean_co(h, &e, 20.0);
    if (brain) *brain = h->brain_flow;
    mem_free(h);
    return co / rest;
}

/* Running at guideline depth it moves about a quarter of the heart's
 * normal output, and some of it reaches the brain; strapped on but off,
 * nothing moves. */
static void test_cpr_flow(void)
{
    float brain = 0.0f;
    const float off = flow_at(CPR_GUIDE, 0, NULL), on = flow_at(CPR_GUIDE, 1, &brain);
    CHECK(off < 0.05f);
    CHECK(on > 0.2f && on < 0.32f);
    CHECK(brain > 0.1f);
}

/* Deeper pushes more blood. */
static void test_cpr_depth_flow(void)
{
    const float a = flow_at(CPR_SHALLOW, 1, NULL), b = flow_at(CPR_GUIDE, 1, NULL), c = flow_at(CPR_DEEP, 1, NULL);
    CHECK(a < b && b < c);
    CHECK(a > 0.1f && c < 0.45f);
}

/* The push: a half-sine on half of each stroke, nothing before the first
 * or with the device off. */
static void test_squeeze_wave(void)
{
    circ_input in = {0};
    CHECK(circ_squeeze(&in, 1.0) == 0.0);
    in.cpr_p = 60.0f;
    in.cpr_rate = 1.7f;
    in.cpr_t0 = 10.0;
    CHECK(circ_squeeze(&in, 9.9) == 0.0);
    CHECK(fabs(circ_squeeze(&in, 10.0 + 0.25 / 1.7) - 60.0) < 1e-3);
    CHECK(circ_squeeze(&in, 10.0 + 0.75 / 1.7) == 0.0);
    CHECK(circ_squeeze(&in, 10.0 + 1.1 / 1.7) > 0.0);
}

/* Each compression counts for the shock model's pre-shock pause, and
 * keeps VF coarse. */
static void test_cpr_pause_clock(void)
{
    health_env e = calm_env();
    health *h = new_body(3);
    health_arrest(h, RHYTHM_VF);
    health_cpr_wear(h);
    CHECK(health_cpr_run(h, 1) && health_cpr_pumping(h));
    live(h, &e, 30.0);
    CHECK(h->cpr_since < 1.0f && h->vf_coarse > 0.84f);
    CHECK(health_cpr_run(h, 0) == 1 && !health_cpr_pumping(h));
    live(h, &e, 5.0);
    CHECK(h->cpr_since > 4.0f);
    mem_free(h);
}

/* Strapping it on takes a few seconds from the bag; it can't run until it
 * is on, comes off at once, and death takes it off. */
static void test_cpr_fit(void)
{
    health_env e = calm_env();
    health *h = new_body(4);
    CHECK(health_cpr_run(h, 1) == 0);
    CHECK(health_cpr(h, 1) && h->cpr.fitting > 3.0f && !h->cpr.worn && h->bag.used[MB_COMPRESSOR] == 1);
    CHECK(health_cpr_run(h, 1) == 0);
    live(h, &e, 5.0);
    CHECK(h->cpr.worn && h->cpr.fitting == 0.0f && h->cpr.depth == CPR_GUIDE);
    CHECK(health_cpr(h, 1) && h->bag.used[MB_COMPRESSOR] == 1); /* already on: nothing taken */
    CHECK(health_cpr_run(h, 1));
    CHECK(health_cpr(h, 0) && !h->cpr.worn && !h->cpr.running);
    health_cpr_wear(h);
    health_cpr_run(h, 1);
    h->dead = 1;
    live(h, &e, 0.1);
    CHECK(!h->cpr.worn && !h->cpr.running);
    CHECK(health_cpr(h, 1) == 0);
    mem_free(h);
}

/* Knocked out half-way, the hands drop the device. */
static void test_cpr_fit_interrupted(void)
{
    health_env e = calm_env();
    health *h = new_body(5);
    health_cpr(h, 1);
    live(h, &e, 1.0);
    h->concussion = 30.0f;
    live(h, &e, 5.0);
    CHECK(!h->cpr.worn && h->cpr.fitting == 0.0f);
    mem_free(h);
}

/* The depth steps 4, 5 and 6 cm, and stops at the ends. */
static void test_cpr_depths(void)
{
    CHECK(health_cpr_depth_cm(CPR_SHALLOW) == 4.0f && health_cpr_depth_cm(CPR_GUIDE) == 5.0f);
    CHECK(health_cpr_depth_cm(CPR_DEEP) == 6.0f);
    CHECK(health_cpr_depth_cm(-1) == 4.0f && health_cpr_depth_cm(9) == 6.0f);
    health *h = new_body(6);
    health_cpr_wear(h);
    health_cpr_depth(h, 7);
    CHECK(h->cpr.depth == CPR_DEEP);
    health_cpr_depth(h, -3);
    CHECK(h->cpr.depth == CPR_SHALLOW);
    mem_free(h);
}

/* Through the panel: U straps it on and off, Z starts and stops it, - and
 * = change the depth, each saying what happened. */
static void test_cpr_treat(void)
{
    health_env e = calm_env();
    health *h = new_body(8);
    inventory inv = {0};
    char msg[96] = {0};
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_RUN, 0, msg, sizeof msg) == 0 && strstr(msg, "U"));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_DEEPER, 0, msg, sizeof msg) == 0);
    CHECK(health_treat(h, &inv, 0, TREAT_CPR, 0, msg, sizeof msg) && strstr(msg, "Strapping"));
    live(h, &e, 5.0);
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_RUN, 0, msg, sizeof msg) && strstr(msg, "ompressions started"));
    CHECK(h->cpr.running);
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_DEEPER, 0, msg, sizeof msg) && strstr(msg, "6 cm"));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_DEEPER, 0, msg, sizeof msg) == 0 && strstr(msg, "deepest"));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_SHALLOWER, 0, msg, sizeof msg) && strstr(msg, "5 cm"));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_SHALLOWER, 0, msg, sizeof msg) && strstr(msg, "4 cm"));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_SHALLOWER, 0, msg, sizeof msg) == 0 && strstr(msg, "shallowest"));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_RUN, 0, msg, sizeof msg) && strstr(msg, "stopped"));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR, 0, msg, sizeof msg) && !h->cpr.worn);
    mem_free(h);
}

/* Out cold with the device on, Z still starts it, after the slow hand's
 * delay; nothing else gets through. */
static void test_cpr_out_cold(void)
{
    health_env e = calm_env();
    health *h = new_body(9);
    inventory inv = {0};
    char msg[96] = {0};
    health_cpr_wear(h);
    health_arrest(h, RHYTHM_VF);
    live(h, &e, 25.0);
    CHECK(!health_awake(h) && health_can_operate(h));
    CHECK(health_quick_key(h, TREAT_CPR_RUN) && !health_quick_key(h, TREAT_CPR));
    CHECK(health_quick_key(h, TREAT_CPR_DEEPER) && !health_quick_key(h, TREAT_SHOCK));
    CHECK(health_treat(h, &inv, 0, TREAT_CPR_RUN, 0, msg, sizeof msg) == 1 && !h->cpr.running);
    live(h, &e, 3.0);
    CHECK(h->cpr.running && health_cpr_pumping(h));
    mem_free(h);
}

/* With the heart beating and the body awake, Z does nothing from outside
 * the panel; U does. */
static void test_cpr_quick_keys(void)
{
    health *h = new_body(10);
    CHECK(health_quick_key(h, TREAT_CPR) && !health_quick_key(h, TREAT_CPR_RUN));
    health_cpr_wear(h);
    CHECK(!health_quick_key(h, TREAT_CPR_RUN));
    health_arrest(h, RHYTHM_VF);
    CHECK(health_quick_key(h, TREAT_CPR_RUN));
    mem_free(h);
}

/* The rib rates: deeper cracks more, about a third of chests in ten
 * minutes at guideline depth and nearly two in three at 6 cm (Hellevuo et
 * al. 2013). */
static void test_rib_rates(void)
{
    float p[CPR_DEPTHS] = {0};
    for (int d = 0; d < CPR_DEPTHS; d++) p[d] = 1.0f - expf(-10.0f * health_cpr_rib_rate(d));
    CHECK(p[0] < p[1] && p[1] < p[2]);
    CHECK(p[1] > 0.25f && p[1] < 0.45f);
    CHECK(p[2] > 0.55f && p[2] < 0.75f);
    CHECK(p[0] < 0.2f);
}

/* Two minutes of a deep device crack a rib in about one chest in five,
 * and the break still hurts once it stops; switched off, none crack. */
static void test_ribs_crack(void)
{
    health_env e = calm_env();
    int broke = 0;
    for (uint32_t s = 0; s < 12 && !broke; s++) {
        health *h = new_body(100 + s);
        health_arrest(h, RHYTHM_VF);
        health_cpr_wear(h);
        health_cpr_depth(h, CPR_DEEP);
        health_cpr_run(h, 1);
        live(h, &e, 120.0);
        broke = h->part[BP_CHEST].fracture != FX_NONE;
        health_cpr_run(h, 0);
        live(h, &e, 1.0);
        if (broke) CHECK(h->part[BP_CHEST].pain > 0.0f);
        mem_free(h);
    }
    CHECK(broke);
    health *h = new_body(100);
    health_arrest(h, RHYTHM_VF);
    health_cpr_wear(h);
    health_cpr_depth(h, CPR_DEEP);
    live(h, &e, 120.0);
    CHECK(h->part[BP_CHEST].fracture == FX_NONE);
    mem_free(h);
}

/* Each shock stuns the myocardium, more at higher energy, and leaves a
 * trace of scar; stunning heals over hours, scar never. */
static void test_shock_stuns(void)
{
    health *a = new_body(11), *b = new_body(11);
    health_shock(a, 150.0f);
    health_shock(b, 360.0f);
    CHECK(a->stun > 0.0f && b->stun > a->stun);
    CHECK(a->scar > 0.0f && b->scar > a->scar && b->scar < 0.01f);
    health_env e = calm_env();
    const float stun = b->stun, scar = b->scar;
    live(b, &e, 6.0 * 3600.0 / HEALTH_CLOCK); /* six game hours */
    CHECK(b->stun < 0.6f * stun && b->scar == scar);
    mem_free(a);
    mem_free(b);
}

/* Minutes without flow stun the heart too; compressions halve it. */
static void test_arrest_stuns(void)
{
    health_env e = calm_env();
    health *a = new_body(12), *b = new_body(12);
    health_arrest(a, RHYTHM_VF);
    health_arrest(b, RHYTHM_VF);
    health_cpr_wear(b);
    health_cpr_run(b, 1);
    live(a, &e, 120.0);
    live(b, &e, 120.0);
    CHECK(a->stun > 0.05f && b->stun < 0.75f * a->stun);
    mem_free(a);
    mem_free(b);
}

/* A stunned and scarred heart pumps less and tops out lower. */
static void test_stun_weakens(void)
{
    health_env e = calm_env();
    health *a = new_body(13), *b = new_body(13);
    b->stun = 0.8f;
    b->scar = 0.2f;
    live(a, &e, 30.0);
    live(b, &e, 30.0);
    CHECK(b->sv < 0.9f * a->sv);
    mem_free(a);
    mem_free(b);
}

/* Minutes of poor brain flow leave after-effects: confusion while awake,
 * weaker legs, slow hands and memory gaps; they heal over days. */
static void test_anoxic_effects(void)
{
    health_env e = calm_env();
    health *h = new_body(14);
    const health_limits l0 = health_get_limits(h);
    CHECK(health_reaction_lag(h) == 0.0f && !health_memory_gap(h));
    h->anoxic = 0.6f;
    live(h, &e, 1.0);
    const health_limits l1 = health_get_limits(h);
    CHECK(h->confusion > 0.0f && l1.move_scale < 0.9f * l0.move_scale && !l1.can_sprint);
    CHECK(health_reaction_lag(h) > 0.1f);
    int gaps = 0, clear = 0;
    for (int i = 0; i < 120 * 60; i++) {
        health_step(h, &e, 1.0 / 60.0);
        if (health_memory_gap(h)) gaps++;
        else clear++;
    }
    CHECK(gaps > 60 && clear > gaps);
    live(h, &e, 48.0 * 3600.0 / HEALTH_CLOCK);
    CHECK(h->anoxic < 0.3f);
    mem_free(h);
}

/* An arrest with nothing done builds the load; compressions keep it down. */
static void test_arrest_hurts_brain(void)
{
    health_env e = calm_env();
    health *a = new_body(15), *b = new_body(15);
    health_arrest(a, RHYTHM_VF);
    health_arrest(b, RHYTHM_VF);
    health_cpr_wear(b);
    health_cpr_run(b, 1);
    live(a, &e, 240.0);
    live(b, &e, 240.0);
    CHECK(a->anoxic > 0.1f && b->anoxic < a->anoxic);
    mem_free(a);
    mem_free(b);
}

/* A pulse restored after minutes leaves the unsteady spell, longer arrests
 * more; it drops the pressure, says to rest and fades with rest. */
static void test_rosc_spell(void)
{
    health_env e = calm_env();
    health *a = new_body(16), *b = new_body(16), *c = new_body(16);
    live(c, &e, 20.0);
    for (int i = 0; i < 2; i++) {
        health *h = i ? b : a;
        health_arrest(h, RHYTHM_VF);
        h->arrest_time = i ? 480.0f : 60.0f;
        h->rhythm = RHYTHM_SINUS; /* as a shock that worked leaves it */
        health_rosc(h);
    }
    CHECK(a->rosc > 0.0f && b->rosc > a->rosc && b->rosc <= 1.0f);
    b->cpr_since = 1e6f;
    live(b, &e, 20.0);
    CHECK(b->map < c->map - 5.0f);
    hud_state hs = {0};
    hud_update(&hs, b, 0.1f);
    int said = 0;
    for (int i = 0; i < hs.alert_count; i++) said |= strstr(hs.alerts[i].text, "rest") != NULL;
    CHECK(said);
    const float r = b->rosc;
    live(b, &e, 3.0 * 3600.0 / HEALTH_CLOCK);
    CHECK(b->rosc < 0.5f * r);
    mem_free(a);
    mem_free(b);
    mem_free(c);
}

/* Hard work during the spell makes another arrest likelier. */
static void test_rosc_rearrest(void)
{
    health rest = {0}, work = {0};
    rest.rosc = work.rosc = 1.0f;
    rest.temp = work.temp = 37.0f;
    CHECK(health_rearrest_rate(&rest, 0.0f) > 0.0f);
    CHECK(health_rearrest_rate(&work, 1.0f) > 3.0f * health_rearrest_rate(&rest, 0.0f));
    work.temp = 34.0f;
    CHECK(health_rearrest_rate(&work, 0.0f) > health_rearrest_rate(&rest, 0.0f));
    rest.rosc = 0.0f;
    CHECK(health_rearrest_rate(&rest, 1.0f) == 0.0f);
}

/* A shock that restores a beat starts the spell. */
static void test_shock_rosc(void)
{
    for (uint32_t s = 0; s < 40; s++) {
        health *h = new_body(200 + s);
        health_arrest(h, RHYTHM_VF);
        h->arrest_time = 200.0f;
        health_shock(h, 200.0f);
        if (h->rhythm == RHYTHM_SINUS) {
            CHECK(h->rosc > 0.1f);
            mem_free(h);
            return;
        }
        mem_free(h);
    }
    CHECK(0); /* none of 40 came back */
}

/* After a shock with the device running, the AED lets it compress for two
 * minutes before it analyses again, and holds it while it analyses. */
static void test_aed_cpr_interval(void)
{
    health_env e = calm_env();
    health *h = new_body(17);
    health_vest_wear(h);
    health_cpr_wear(h);
    health_cpr_run(h, 1);
    health_arrest(h, RHYTHM_VF);
    h->vf_coarse = 1.0f;
    int held = 0;
    for (int i = 0; i < 60 * 40 && h->defib.shocks == 0; i++) {
        health_step(h, &e, 1.0 / 60.0);
        if (h->defib.phase == DEFIB_ANALYSE) held |= !health_cpr_pumping(h);
    }
    CHECK(held && h->defib.shocks == 1);
    if (!health_rhythm_perfusing(h->rhythm)) {
        CHECK(h->cpr.interval > 100.0f && health_cpr_pumping(h));
        live(h, &e, 60.0);
        CHECK(h->defib.phase != DEFIB_ANALYSE && h->defib.shocks == 1 && health_cpr_pumping(h));
        live(h, &e, 70.0);
        CHECK(h->defib.shocks == 2 || h->defib.phase != DEFIB_MONITOR || health_rhythm_perfusing(h->rhythm));
    }
    mem_free(h);
}

/* The AED says to keep compressing during the interval. */
static void test_aed_says_cpr(void)
{
    health *h = new_body(18);
    health_vest_wear(h);
    health_cpr_wear(h);
    health_cpr_run(h, 1);
    health_arrest(h, RHYTHM_ASYSTOLE);
    h->defib.phase = DEFIB_MONITOR;
    h->cpr.interval = 90.0f;
    hud_state hs = {0};
    hud_update(&hs, h, 0.1f);
    int said = 0;
    for (int i = 0; i < hs.alert_count; i++) said |= strstr(hs.alerts[i].text, "continue CPR") != NULL;
    CHECK(said);
    mem_free(h);
}

void test_cpr_all(void)
{
    TEST_PART(test_cpr_flow);
    TEST_PART(test_cpr_depth_flow);
    test_squeeze_wave();
    TEST_PART(test_cpr_pause_clock);
    TEST_PART(test_cpr_fit);
    TEST_PART(test_cpr_fit_interrupted);
    test_cpr_depths();
    TEST_PART(test_cpr_treat);
    TEST_PART(test_cpr_out_cold);
    test_cpr_quick_keys();
    test_rib_rates();
    TEST_PART(test_ribs_crack);
    TEST_PART(test_shock_stuns);
    TEST_PART(test_arrest_stuns);
    TEST_PART(test_stun_weakens);
    TEST_PART(test_anoxic_effects);
    TEST_PART(test_arrest_hurts_brain);
    TEST_PART(test_rosc_spell);
    test_rosc_rearrest();
    test_shock_rosc();
    TEST_PART(test_aed_cpr_interval);
    test_aed_says_cpr();
}
