/* Postures (posture.c): the crouch's speed, sitting down and getting up,
 * low ceilings, the player's body in them, and what standing up does to
 * the circulation. */
#include "health.h"
#include "mem.h"
#include "physics.h"
#include "posture.h"
#include "test_util.h"

#include <math.h>
#include <stdio.h>

#define DT (1.0f / 60.0f)

static posture_input open_air(void)
{
    posture_input in = {.can_sit = 1, .vigour = 1.0f, .headroom = 3.0f};
    return in;
}

/* Steps until done says so, at most limit s; returns the time taken. */
static float time_until(posture *p, const posture_input *in, int (*done)(const posture *), float limit)
{
    float t = 0.0f;
    while (!done(p) && t < limit) {
        posture_step(p, in, DT);
        t += DT;
    }
    return t;
}

static int full_crouch(const posture *p) { return p->crouch >= 1.0f; }
static int upright(const posture *p) { return p->crouch <= 0.0f; }
static int seated(const posture *p) { return p->kind == POSTURE_SIT && posture_settled(p); }
static int stood(const posture *p) { return p->kind == POSTURE_STAND && posture_settled(p); }

/* The crouch goes down in about half a second and up in a little more,
 * twice as long for a body at half strength, and never instantly. */
static void test_posture_crouch(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.crouch = 1;
    float down = time_until(&p, &in, full_crouch, 5.0f);
    CHECK(fabsf(down - 0.5f) < 0.03f);
    in.crouch = 0;
    float up = time_until(&p, &in, upright, 5.0f);
    CHECK(fabsf(up - 0.6f) < 0.03f);
    p = (posture){0};
    in = open_air();
    in.crouch = 1;
    in.vigour = 0.5f;
    CHECK(fabsf(time_until(&p, &in, full_crouch, 5.0f) - 1.0f) < 0.03f);
    /* Weaker than a quarter is a quarter: the body still gets there. */
    p = (posture){0};
    in.vigour = 0.0f;
    CHECK(fabsf(time_until(&p, &in, full_crouch, 5.0f) - 2.0f) < 0.03f);
    /* One step moves it a sixtieth of the way at most per 1/60 s. */
    p = (posture){0};
    in = open_air();
    in.crouch = 1;
    posture_step(&p, &in, DT);
    CHECK(p.crouch > 0.0f && p.crouch < 0.04f);
    CHECK(posture_eye(&p) < 1.62f && posture_height(&p) < 1.8f);
}

/* Sitting down takes about 2 s and getting up 2.6, the shape moving
 * smoothly the whole way: down through a deep crouch, onto the seat, and
 * back. */
static void test_posture_sit(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.sit = 1;
    float last_h = posture_height(&p), deepest = 0.0f, t = 0.0f;
    int smooth = 1;
    while (!seated(&p) && t < 10.0f) {
        posture_step(&p, &in, DT);
        t += DT;
        float h = posture_height(&p);
        smooth &= fabsf(h - last_h) < 0.03f; /* under 1.8 m/s: no jumps */
        last_h = h;
        deepest = fmaxf(deepest, posture_get_shape(&p).crouch);
    }
    CHECK(fabsf(t - 2.0f) < 0.03f);
    CHECK(smooth && deepest > 0.95f);
    posture_shape sh = posture_get_shape(&p);
    CHECK(sh.sit == 1.0f && sh.crouch == 0.0f);
    CHECK(fabsf(posture_height(&p) - 0.9f) < 1e-5f && fabsf(posture_eye(&p) - 0.79f) < 1e-5f);
    /* Sitting stays sitting. */
    for (int k = 0; k < 600; k++) posture_step(&p, &in, DT);
    CHECK(seated(&p));
    /* Up again. */
    in.sit = 0;
    t = 0.0f;
    while (!stood(&p) && t < 10.0f) {
        posture_step(&p, &in, DT);
        t += DT;
        float h = posture_height(&p);
        smooth &= fabsf(h - last_h) < 0.03f;
        last_h = h;
    }
    CHECK(fabsf(t - 2.6f) < 0.03f);
    CHECK(smooth && p.crouch == 0.0f && fabsf(posture_height(&p) - 1.8f) < 1e-5f);
    /* Sitting down from a crouch starts where the crouch is. */
    p = (posture){.crouch = 0.6f};
    in.sit = 1;
    posture_step(&p, &in, DT);
    CHECK(fabsf(posture_get_shape(&p).crouch - 0.6f) < 0.01f);
}

/* No sitting where it can't be done, and a body that leaves the ground
 * stops sitting. A move half done finishes before the next starts. */
static void test_posture_rules(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.sit = 1;
    in.can_sit = 0;
    for (int k = 0; k < 60; k++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_STAND);
    in.can_sit = 1;
    time_until(&p, &in, seated, 10.0f);
    CHECK(seated(&p));
    in.can_sit = 0;
    posture_step(&p, &in, DT);
    CHECK(stood(&p) && p.crouch == 0.0f);
    /* Changing one's mind half way down: the sit finishes first. */
    p = (posture){0};
    in = open_air();
    in.sit = 1;
    for (int k = 0; k < 30; k++) posture_step(&p, &in, DT);
    in.sit = 0;
    for (int k = 0; k < 40; k++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT || p.from == POSTURE_SIT);
    time_until(&p, &in, stood, 10.0f);
    CHECK(stood(&p));
    /* Garbage in: a sane standing body out. */
    p = (posture){.kind = 7, .t = NAN, .crouch = INFINITY};
    posture_step(&p, &in, NAN);
    CHECK(stood(&p) && p.crouch == 0.0f);
    in.vigour = NAN;
    in.headroom = NAN;
    posture_step(&p, &in, DT);
    CHECK(stood(&p) && isfinite(p.crouch));
}

/* A low ceiling bends the legs: never taller than the space. And a body
 * sitting under one can only get up when there is room for a crouch. */
static void test_posture_headroom(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.headroom = 1.5f;
    for (int k = 0; k < 120; k++) posture_step(&p, &in, DT);
    CHECK(posture_height(&p) <= 1.5f + 1e-4f && p.crouch < 1.0f);
    p = (posture){.kind = POSTURE_SIT, .from = POSTURE_SIT};
    in.headroom = 1.2f;
    for (int k = 0; k < 600; k++) posture_step(&p, &in, DT);
    CHECK(seated(&p));
    in.headroom = 1.5f;
    time_until(&p, &in, stood, 10.0f);
    for (int k = 0; k < 120; k++) posture_step(&p, &in, DT);
    CHECK(stood(&p) && posture_height(&p) <= 1.5f + 1e-4f);
}

/* What the circulation gets: standing as health.c always assumed, the
 * legs nearer the heart crouched and sitting, folded only crouched. */
static void test_posture_heights(void)
{
    posture stand = {0}, crouch = {.crouch = 1.0f}, sit = {.kind = POSTURE_SIT, .from = POSTURE_SIT};
    posture_heights s = posture_get_heights(&stand), c = posture_get_heights(&crouch), t = posture_get_heights(&sit);
    CHECK(fabsf(s.h_head - 0.3f) < 1e-6f && fabsf(s.h_legs + 0.6f) < 1e-6f && fabsf(s.h_neck - 0.12f) < 1e-6f);
    CHECK(fabsf(s.h_splanch + 0.2f) < 1e-6f && s.legs_folded == 0.0f);
    CHECK(c.h_legs > s.h_legs && c.h_head < s.h_head && c.legs_folded == 1.0f);
    CHECK(t.h_legs > s.h_legs && t.h_head == s.h_head && t.legs_folded == 0.0f);
}

/* The player's body in the world: it can't walk while sitting or getting
 * up, ducks under a 1.5 m gap, and its eyes follow. */
static void test_posture_player(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    player_input in = {0};
    run_steps(&t, &p, &in, 30);
    in.sit = 1;
    in.forward = 1.0f;
    in.jump = 1;
    dvec3 at = p.pos;
    run_steps(&t, &p, &in, 180);
    CHECK(p.posture.kind == POSTURE_SIT && posture_settled(&p.posture));
    CHECK(fabs(p.pos.x - at.x) + fabs(p.pos.z - at.z) < 0.01 && p.on_ground);
    CHECK(fabs(player_eye(&p) - 0.79) < 1e-4);
    aabb box = player_box(&p);
    CHECK(fabs(box.max.y - box.min.y - 0.9) < 1e-4);
    /* Getting up, the body stays put until it is up. */
    in.sit = 0;
    run_steps(&t, &p, &in, 60);
    CHECK(fabs(p.pos.x - at.x) + fabs(p.pos.z - at.z) < 0.01);
    run_steps(&t, &p, &in, 120);
    CHECK(p.posture.kind == POSTURE_STAND && posture_settled(&p.posture));
    /* Standing, the full height again. */
    box = player_box(&p);
    CHECK(fabs(box.max.y - box.min.y - 1.8) < 1e-4 && fabs(player_eye(&p) - 1.62) < 1e-4);
    /* A crouch: sneaking pace, lower eyes. */
    in = (player_input){.sneak = 1, .forward = 1.0f};
    run_steps(&t, &p, &in, 60);
    CHECK(p.sneaking && p.posture.crouch == 1.0f && fabs(player_eye(&p) - 1.32) < 1e-4);
    CHECK(fabs(hypot(p.vel.x, p.vel.z) - SNEAK_SPEED) < 0.05);
    /* An animal's body (a height of its own) keeps it and never sits. */
    player m = {0};
    player_spawn(&m, &t.w, 3.5, 3.5);
    m.height = 0.9f;
    in = (player_input){.sit = 1};
    run_steps(&t, &m, &in, 180);
    CHECK(m.posture.kind == POSTURE_STAND && fabs(player_box(&m).max.y - player_box(&m).min.y - 0.9) < 1e-4);
    tw_free(&t);
}

/* Standing up off the floor: the brain's flow dips for a few seconds as
 * the legs drop 25 cm below where they lay, then recovers. Sitting still
 * it holds steady. */
static void test_posture_head_rush(void)
{
    health *h = new_body(31);
    health_env e = calm_env();
    posture p = {.kind = POSTURE_SIT, .from = POSTURE_SIT};
    posture_heights ph = posture_get_heights(&p);
    e.posture = (health_posture){1, ph.h_head, ph.h_neck, ph.h_legs, ph.h_splanch, ph.legs_folded};
    live(h, &e, 90.0);
    float min_flow = 9.0f, seated_min = 9.0f;
    health *still = mem_alloc(sizeof *h);
    *still = *h;
    for (int i = 0; i < 15 * 60; i++) {
        health_step(still, &e, (double)DT);
        seated_min = fminf(seated_min, still->brain_flow);
    }
    posture_input in = {.can_sit = 1, .vigour = 1.0f, .headroom = 3.0f};
    for (int i = 0; i < 15 * 60; i++) {
        posture_step(&p, &in, DT);
        ph = posture_get_heights(&p);
        e.posture = (health_posture){1, ph.h_head, ph.h_neck, ph.h_legs, ph.h_splanch, ph.legs_folded};
        health_step(h, &e, (double)DT);
        min_flow = fminf(min_flow, h->brain_flow);
    }
    /* Seated, the flow only pulses; getting up it dips a few per cent
     * more for a healthy body, and is coming back by the end. */
    CHECK(seated_min > 0.95f);
    CHECK(min_flow < seated_min - 0.03f);
    CHECK(h->brain_flow > min_flow + 0.03f && health_awake(h));
    mem_free(still);
    mem_free(h);
}

void test_posture_all(void)
{
    test_posture_crouch();
    test_posture_sit();
    test_posture_rules();
    test_posture_headroom();
    test_posture_heights();
    test_posture_player();
    test_posture_head_rush();
}
