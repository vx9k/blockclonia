/* Postures (posture.c): the crouch's speed, sitting down and getting up,
 * lying down, rolling over and falling when out cold, low ceilings, the
 * player's body in them, and what standing up, standing still and lying
 * unconscious on the back do to the body. */
#include "health.h"
#include "mem.h"
#include "physics.h"
#include "posture.h"
#include "survival.h"
#include "test_util.h"

#include <math.h>
#include <stdio.h>

#define DT (1.0f / 60.0f)

static posture_input open_air(void)
{
    posture_input in = {.can_sit = 1, .vigour = 1.0f, .headroom = 3.0f, .length_room = 3.0f};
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
    in.want = POSTURE_SIT;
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
    in.want = POSTURE_STAND;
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
    in.want = POSTURE_SIT;
    posture_step(&p, &in, DT);
    CHECK(fabsf(posture_get_shape(&p).crouch - 0.6f) < 0.01f);
}

/* No sitting where it can't be done, and a body that leaves the ground
 * stops sitting. A move half done finishes before the next starts. */
static void test_posture_rules(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.want = POSTURE_SIT;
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
    in.want = POSTURE_SIT;
    for (int k = 0; k < 30; k++) posture_step(&p, &in, DT);
    in.want = POSTURE_STAND;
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
    in.pose = POSTURE_SIT;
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
    in.pose = POSTURE_STAND;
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
    in = (player_input){.pose = POSTURE_SIT};
    run_steps(&t, &m, &in, 180);
    CHECK(m.posture.kind == POSTURE_STAND && fabs(player_box(&m).max.y - player_box(&m).min.y - 0.9) < 1e-4);
    tw_free(&t);
}

/* Down on the hands: kneeling holds still, crawling goes at a crawl's
 * pace into a tunnel 1 m high that a standing body can't enter, and the
 * body can't get up off its hands in there; prone it creeps slower still. */
/* Sitting down at a ledge sits on it, the legs over, and only there:
 * sized like sitting on the floor, the legs' veins hanging low, up again
 * the way it came and held there by a body that can't get up. */
static void test_posture_edge(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.want = POSTURE_SIT;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT);
    p = (posture){0};
    in.want = POSTURE_SIT_EDGE;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_STAND); /* no ledge */
    in.want = POSTURE_SIT;
    in.edge = 1;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT_EDGE && fabsf(p.dur - 1.4f) < 1e-4f);
    for (int i = 0; i < 120; i++) posture_step(&p, &in, DT);
    CHECK(posture_settled(&p));
    posture floor = {.kind = POSTURE_SIT, .from = POSTURE_SIT};
    CHECK(posture_height(&p) == posture_height(&floor) && posture_eye(&p) == posture_eye(&floor));
    posture_heights h = posture_get_heights(&p), hf = posture_get_heights(&floor);
    CHECK(fabsf(h.h_legs + 0.55f) < 1e-4f && hf.h_legs > -0.4f && h.h_head == hf.h_head && !h.lying);
    /* Asking to sit again, or the ledge going, changes nothing. */
    in.edge = 0;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT_EDGE && posture_settled(&p));
    /* Held down, or allowed no higher than sitting, it stays on the edge. */
    in.want = POSTURE_STAND;
    in.down = POSTURE_STAY_DOWN;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT_EDGE);
    in.down = POSTURE_UP_TO_SIT;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT_EDGE);
    in.down = POSTURE_FREE;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_STAND && p.from == POSTURE_SIT_EDGE && fabsf(p.dur - 1.6f) < 1e-4f);
    CHECK(posture_next(POSTURE_SIT_EDGE, POSTURE_LIE_BACK) == POSTURE_STAND);
    CHECK(posture_next(POSTURE_LIE_BACK, POSTURE_SIT_EDGE) == POSTURE_SIT);
    /* Out cold on the edge, it slumps back or over, never onto its face. */
    int front = 0;
    for (unsigned k = 0; k < 64; k++) {
        p = (posture){.kind = POSTURE_SIT_EDGE, .from = POSTURE_SIT_EDGE, .falls = k};
        in.down = POSTURE_OUT;
        posture_step(&p, &in, DT);
        CHECK(posture_lying(p.kind) && p.fell);
        front += p.kind == POSTURE_LIE_FRONT;
    }
    CHECK(front == 0);
}

/* The player sits on a ledge facing over it, on the floor facing away. */
static void test_posture_edge_player(void)
{
    test_world t = {0};
    tw_init(&t);
    for (int x = -2; x <= 2; x++)
        for (int z = -3; z <= -1; z++) world_set(&t.w, x, GROUND - 1, z, B_AIR, 0);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    p.pos.z = p.prev_pos.z = 0.2;
    player_input in = {0};
    run_steps(&t, &p, &in, 30);
    dvec3 at = p.pos;
    in.pose = POSTURE_SIT;
    run_steps(&t, &p, &in, 120);
    CHECK(p.posture.kind == POSTURE_SIT_EDGE && posture_settled(&p.posture) && p.on_ground);
    CHECK(fabs(p.pos.x - at.x) + fabs(p.pos.z - at.z) < 1e-6 && fabs(player_eye(&p) - 0.79) < 1e-3);
    in.pose = POSTURE_STAND;
    run_steps(&t, &p, &in, 120);
    CHECK(p.posture.kind == POSTURE_STAND && posture_settled(&p.posture));
    p.yaw = 3.14159265f;
    in.pose = POSTURE_SIT;
    run_steps(&t, &p, &in, 200);
    CHECK(p.posture.kind == POSTURE_SIT);
    tw_free(&t);
}

/* The host sends a player its posture back; a posture posture_step could
 * never leave is refused, and the player it was read into kept. */
static void test_posture_on_the_wire(void)
{
    player p = {0};
    p.posture = (posture){.kind = POSTURE_SIT_EDGE,
                          .from = POSTURE_STAND,
                          .t = 0.5f,
                          .dur = 1.4f,
                          .crouch = 0.25f,
                          .facing = -2.0f,
                          .fell = 1,
                          .still = 3.0f};
    uint8_t buf[PLAYER_NET_BYTES] = {0};
    size_t n = player_encode(&p, buf, sizeof buf);
    player back = {0};
    CHECK(n > 0 && player_decode(&back, buf, n) == 0);
    CHECK(back.posture.kind == POSTURE_SIT_EDGE && back.posture.from == POSTURE_STAND && back.posture.t == 0.5f &&
          back.posture.dur == 1.4f && back.posture.crouch == 0.25f && back.posture.facing == -2.0f &&
          back.posture.fell == 1 && back.posture.still == 3.0f);
    const posture bad[] = {
        {.kind = POSTURE_KINDS},
        {.kind = -1},
        {.from = POSTURE_KINDS},
        {.t = -0.1f},
        {.t = 61.0f},
        {.dur = NAN},
        {.dur = 61.0f},
        {.crouch = 1.5f},
        {.crouch = NAN},
        {.facing = 21.0f},
        {.facing = INFINITY},
        {.fell = 2},
        {.still = -1.0f},
        {.still = NAN},
    };
    for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        player q = {0};
        q.posture = bad[i];
        n = player_encode(&q, buf, sizeof buf);
        back = p;
        CHECK(n > 0 && player_decode(&back, buf, n) != 0);
        CHECK(back.posture.kind == POSTURE_SIT_EDGE && back.posture.facing == -2.0f);
    }
}

static void test_posture_crawl_player(void)
{
    test_world t = {0};
    tw_init(&t);
    for (int z = -8; z <= -4; z++) { /* walls either side hold the roof up */
        world_set(&t.w, -1, GROUND, z, B_STONE, 0);
        world_set(&t.w, 1, GROUND, z, B_STONE, 0);
        for (int x = -1; x <= 1; x++) world_set(&t.w, x, GROUND + 1, z, B_STONE, 0);
    }
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    player_input in = {0};
    run_steps(&t, &p, &in, 30);
    in = (player_input){.pose = POSTURE_KNEEL, .forward = 1.0f, .jump = 1, .sprint = 1};
    dvec3 at = p.pos;
    run_steps(&t, &p, &in, 120);
    CHECK(p.posture.kind == POSTURE_KNEEL && posture_settled(&p.posture));
    CHECK(fabs(p.pos.x - at.x) + fabs(p.pos.z - at.z) < 0.01 && p.on_ground && !p.sprinting);
    CHECK(fabs(player_eye(&p) - 1.2) < 1e-3 && fabs(player_box(&p).max.y - player_box(&p).min.y - 1.31) < 1e-3);
    in.pose = POSTURE_CRAWL;
    run_steps(&t, &p, &in, 60);
    CHECK(p.posture.kind == POSTURE_CRAWL && posture_settled(&p.posture) && player_eye(&p) < 0.75);
    run_steps(&t, &p, &in, 30);
    CHECK(fabs(hypot(p.vel.x, p.vel.z) - 0.6) < 0.05 && p.on_ground);
    /* Into the tunnel, its roof 1 m over the ground, from z = -3 on. */
    run_steps(&t, &p, &in, 60 * 12);
    CHECK(p.pos.z < -5.0 && p.posture.kind == POSTURE_CRAWL);
    in = (player_input){.pose = POSTURE_STAND};
    run_steps(&t, &p, &in, 180);
    CHECK(p.posture.kind == POSTURE_CRAWL && posture_height(&p.posture) < 1.0f);
    /* Crawling, the body turns with the view and can't jump or sprint. */
    in = (player_input){.pose = POSTURE_CRAWL, .forward = 1.0f, .jump = 1, .sprint = 1};
    p.yaw = 0.3f;
    double y0 = p.pos.y;
    run_steps(&t, &p, &in, 30);
    CHECK(fabsf(p.posture.facing - 0.3f) < 1e-5f && !p.sprinting && fabs(p.pos.y - y0) < 1e-6);
    CHECK(fabs(hypot(p.vel.x, p.vel.z) - 0.6) < 0.05 && p.vel.x > 0.0);
    p.yaw = 0.0f;
    run_steps(&t, &p, &in, 30);
    /* Down onto the forearms: slower. */
    in = (player_input){.pose = POSTURE_PRONE};
    run_steps(&t, &p, &in, 90);
    CHECK(p.posture.kind == POSTURE_PRONE && posture_settled(&p.posture) && player_eye(&p) < 0.5);
    in.forward = 1.0f;
    run_steps(&t, &p, &in, 60);
    CHECK(fabs(hypot(p.vel.x, p.vel.z) - 0.3) < 0.05);
    tw_free(&t);
}

/* A long body won't go down where its head or feet would be in a wall,
 * and won't move its head into one: lying down facing a wall half a metre
 * away stays up, and crawling up to a wall stops with the head clear. */
static void test_posture_length_room(void)
{
    test_world t = {0};
    tw_init(&t);
    for (int x = -2; x <= 2; x++)
        for (int y = GROUND; y < GROUND + 3; y++) world_set(&t.w, x, y, -1, B_STONE, 0);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    player_input in = {0};
    run_steps(&t, &p, &in, 30);
    in = (player_input){.pose = POSTURE_CRAWL};
    run_steps(&t, &p, &in, 180);
    CHECK(p.posture.kind == POSTURE_KNEEL); /* the hands would go into the wall */
    p.pos.z = 1.5;
    run_steps(&t, &p, &in, 120);
    CHECK(p.posture.kind == POSTURE_CRAWL);
    in.forward = 1.0f;
    run_steps(&t, &p, &in, 300);
    CHECK(p.pos.z > 0.55 && p.pos.z < 1.0 && p.posture.kind == POSTURE_CRAWL);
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
    e.posture = (health_posture){1,        ph.h_head, ph.h_neck, ph.h_legs, ph.h_splanch, ph.legs_folded,
                                 ph.lying, ph.still_s};
    live(h, &e, 90.0);
    float min_flow = 9.0f, seated_min = 9.0f;
    health *still = mem_alloc(sizeof *h);
    *still = *h;
    for (int i = 0; i < 15 * 60; i++) {
        health_step(still, &e, (double)DT);
        seated_min = fminf(seated_min, still->brain_flow);
    }
    posture_input in = {.can_sit = 1, .vigour = 1.0f, .headroom = 3.0f, .length_room = 3.0f};
    for (int i = 0; i < 15 * 60; i++) {
        posture_step(&p, &in, DT);
        ph = posture_get_heights(&p);
        e.posture = (health_posture){1,        ph.h_head, ph.h_neck, ph.h_legs, ph.h_splanch, ph.legs_folded,
                                     ph.lying, ph.still_s};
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

static int is_settled(const posture *p) { return posture_settled(p); }

/* The graph: the quickest way between any two kinds, up through the
 * knees or the seat, round the lying kinds by rolls, and nowhere it does
 * not go. */
static void test_posture_graph(void)
{
    CHECK(posture_next(POSTURE_STAND, POSTURE_LIE_FRONT) == POSTURE_KNEEL);
    CHECK(posture_next(POSTURE_STAND, POSTURE_LIE_BACK) == POSTURE_SIT);
    CHECK(posture_next(POSTURE_STAND, POSTURE_PRONE) == POSTURE_KNEEL);
    CHECK(posture_next(POSTURE_KNEEL, POSTURE_PRONE) == POSTURE_CRAWL);
    CHECK(posture_next(POSTURE_CRAWL, POSTURE_LIE_FRONT) == POSTURE_PRONE);
    CHECK(posture_next(POSTURE_SIT, POSTURE_LIE_FRONT) == POSTURE_KNEEL); /* quicker than rolling over */
    CHECK(posture_next(POSTURE_SIT, POSTURE_CRAWL) == POSTURE_KNEEL);
    CHECK(posture_next(POSTURE_SIT, POSTURE_STAND) == POSTURE_STAND);
    CHECK(posture_next(POSTURE_LIE_BACK, POSTURE_STAND) == POSTURE_SIT);
    CHECK(posture_next(POSTURE_LIE_BACK, POSTURE_LIE_FRONT) == POSTURE_LIE_SIDE_L);
    CHECK(posture_next(POSTURE_LIE_BACK, POSTURE_LIE_SIDE_R) == POSTURE_LIE_SIDE_R);
    CHECK(posture_next(POSTURE_LIE_SIDE_L, POSTURE_LIE_SIDE_R) == POSTURE_LIE_BACK);
    CHECK(posture_next(POSTURE_LIE_SIDE_R, POSTURE_LIE_FRONT) == POSTURE_LIE_FRONT);
    CHECK(posture_next(POSTURE_LIE_SIDE_L, POSTURE_STAND) == POSTURE_CRAWL);
    CHECK(posture_next(POSTURE_LIE_FRONT, POSTURE_STAND) == POSTURE_PRONE);
    CHECK(posture_next(POSTURE_LIE_FRONT, POSTURE_LIE_SIDE_R) == POSTURE_LIE_SIDE_R);
    CHECK(posture_next(POSTURE_PRONE, POSTURE_STAND) == POSTURE_CRAWL);
    CHECK(posture_next(POSTURE_KNEEL, POSTURE_KNEEL) == POSTURE_KNEEL);
    /* Every kind reaches every other, each step along an edge. */
    int reach = 1;
    for (int a = 0; a < POSTURE_KINDS; a++)
        for (int b = 0; b < POSTURE_KINDS; b++) {
            int at = a, hops = 0;
            while (at != b && hops < POSTURE_KINDS) {
                int n = posture_next(at, b);
                if (posture_move_s(at, n) <= 0.0f) break;
                at = n;
                hops++;
            }
            reach &= at == b;
        }
    CHECK(reach);
    CHECK(posture_move_s(POSTURE_STAND, POSTURE_PRONE) < 0.0f && posture_move_s(POSTURE_SIT, POSTURE_SIT) < 0.0f);
    CHECK(posture_move_s(POSTURE_STAND, POSTURE_KNEEL) < posture_move_s(POSTURE_KNEEL, POSTURE_STAND));
    CHECK(posture_long(POSTURE_CRAWL) && posture_long(POSTURE_PRONE) && posture_long(POSTURE_LIE_BACK));
    CHECK(!posture_long(POSTURE_KNEEL) && !posture_long(POSTURE_SIT) && !posture_long(POSTURE_STAND));
    CHECK(posture_speed(POSTURE_STAND) < 0.0f && posture_speed(POSTURE_KNEEL) == 0.0f);
    CHECK(posture_speed(POSTURE_LIE_BACK) == 0.0f && posture_speed(POSTURE_SIT) == 0.0f);
    CHECK(posture_speed(POSTURE_CRAWL) > posture_speed(POSTURE_PRONE) && posture_speed(POSTURE_PRONE) > 0.0f);
    CHECK(posture_next(POSTURE_SIT, POSTURE_SIT) == POSTURE_SIT);
    CHECK(posture_next(-1, POSTURE_SIT) == -1 && posture_next(POSTURE_SIT, 99) == POSTURE_SIT);
    /* From the front, every way up passes through each kind once. */
    int at = POSTURE_LIE_FRONT, hops = 0;
    while (at != POSTURE_STAND && hops < 10) {
        at = posture_next(at, POSTURE_STAND);
        hops++;
    }
    CHECK(at == POSTURE_STAND && hops == 4);
    /* Rolling left goes round back, left side, front, right side. */
    CHECK(posture_roll(POSTURE_LIE_BACK, -1) == POSTURE_LIE_SIDE_L);
    CHECK(posture_roll(POSTURE_LIE_SIDE_L, -1) == POSTURE_LIE_FRONT);
    CHECK(posture_roll(POSTURE_LIE_FRONT, -1) == POSTURE_LIE_SIDE_R);
    CHECK(posture_roll(POSTURE_LIE_SIDE_R, -1) == POSTURE_LIE_BACK);
    CHECK(posture_roll(POSTURE_LIE_BACK, 1) == POSTURE_LIE_SIDE_R);
    CHECK(posture_roll(POSTURE_SIT, 1) == POSTURE_SIT);
    CHECK(posture_lying(POSTURE_LIE_BACK) && posture_lying(POSTURE_LIE_FRONT));
    CHECK(!posture_lying(POSTURE_SIT) && !posture_lying(POSTURE_STAND) && !posture_lying(POSTURE_KINDS));
}

/* Lying down on purpose: sit, then back, low and level with the heart;
 * then a roll onto the side and over onto the front, and up again the
 * whole way, each step taking its time. */
static void test_posture_lie(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.want = POSTURE_LIE_BACK;
    in.yaw = 1.0f;
    float t = time_until(&p, &in, is_settled, 1.0f); /* already settled standing: no time */
    CHECK(t == 0.0f);
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT);
    t = DT + time_until(&p, &in, is_settled, 5.0f);
    CHECK(fabsf(t - 2.0f) < 0.02f);
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_LIE_BACK && fabsf(p.facing - (1.0f + 3.14159265f)) < 1e-4f);
    t = DT + time_until(&p, &in, is_settled, 5.0f);
    CHECK(fabsf(t - 1.5f) < 0.02f);
    posture_shape sh = posture_get_shape(&p);
    CHECK(sh.lie == 1.0f && sh.sit == 1.0f && fabsf(sh.roll - 3.14159265f) < 1e-4f);
    CHECK(fabsf(posture_height(&p) - 0.35f) < 1e-4f && fabsf(posture_eye(&p) - 0.15f) < 1e-4f);
    posture_heights ph = posture_get_heights(&p);
    CHECK(ph.lying == 1 && ph.h_head == 0.0f && ph.h_legs == 0.0f && ph.h_neck == 0.0f && ph.legs_folded == 0.0f);
    /* The head stays put once down, wherever the body is turned to look. */
    in.yaw = 2.5f;
    posture_step(&p, &in, DT);
    CHECK(fabsf(p.facing - (1.0f + 3.14159265f)) < 1e-4f);
    /* Onto the left side, rolling the short way, then over. */
    in.want = POSTURE_LIE_SIDE_L;
    float prev = posture_get_shape(&p).roll, jump = 0.0f;
    for (int i = 0; i < 120; i++) {
        posture_step(&p, &in, DT);
        float r = posture_get_shape(&p).roll;
        float d = fabsf(r - prev);
        jump = fmaxf(jump, fminf(d, 2.0f * 3.14159265f - d)); /* the same turn either side of pi */
        prev = r;
    }
    CHECK(p.kind == POSTURE_LIE_SIDE_L && posture_settled(&p) && jump < 0.1f);
    CHECK(fabsf(posture_get_shape(&p).roll + 0.5f * 3.14159265f) < 1e-4f && posture_get_heights(&p).lying == 2);
    in.want = POSTURE_LIE_FRONT;
    time_until(&p, &in, is_settled, 0.1f);
    posture_step(&p, &in, DT);
    time_until(&p, &in, is_settled, 5.0f);
    CHECK(p.kind == POSTURE_LIE_FRONT && posture_get_heights(&p).lying == 3);
    /* Up from the front: onto the forearms, the hands, the knees and the
     * feet; about 4.3 s. */
    in.want = POSTURE_STAND;
    t = 0.0f;
    while ((p.kind != POSTURE_STAND || !posture_settled(&p)) && t < 20.0f) {
        posture_step(&p, &in, DT);
        t += DT;
    }
    CHECK(p.kind == POSTURE_STAND && fabsf(t - 4.3f) < 0.1f);
    CHECK(fabsf(posture_height(&p) - 1.8f) < 1e-4f);
}

/* Every edge of the graph, step by step: the shape never jumps (a few
 * per cent of the way, the roll the short way round), the height and the
 * eyes move smoothly from one kind's to the other's, and each move takes
 * the time posture_move_s gives, longer for a weak body. */
static void test_posture_edges(void)
{
    for (int a = 0; a < POSTURE_KINDS; a++)
        for (int b = 0; b < POSTURE_KINDS; b++) {
            float d = posture_move_s(a, b);
            if (d <= 0.0f) continue;
            posture p = {.kind = a, .from = a};
            posture_input in = open_air();
            in.want = b;
            in.edge = b == POSTURE_SIT_EDGE; /* a ledge to sit on; anywhere else sitting sits on the floor */
            posture_shape prev = posture_get_shape(&p);
            float h0 = posture_height(&p), worst = 0.0f, hstep = 0.0f, t = 0.0f;
            posture_step(&p, &in, DT);
            t += DT;
            CHECK(p.kind == b && p.from == a);
            while (!posture_settled(&p) && t < 10.0f) {
                posture_shape sh = posture_get_shape(&p);
                float r = fabsf(sh.roll - prev.roll);
                r = fminf(r, 2.0f * 3.14159265f - r) *
                    fmaxf(sh.lie, prev.lie); /* upright, the roll is a turn of the yaw */
                float m = fmaxf(fmaxf(fabsf(sh.crouch - prev.crouch), fabsf(sh.sit - prev.sit)),
                                fmaxf(fabsf(sh.kneel - prev.kneel), fabsf(sh.crawl - prev.crawl)));
                m = fmaxf(m, fmaxf(fmaxf(fabsf(sh.lie - prev.lie), fabsf(sh.prop - prev.prop)), r));
                m = fmaxf(m, fabsf(sh.hang - prev.hang));
                worst = fmaxf(worst, m);
                float h = posture_height(&p);
                hstep = fmaxf(hstep, fabsf(h - h0));
                h0 = h;
                prev = sh;
                posture_step(&p, &in, DT);
                t += DT;
            }
            if (worst > 0.08f || hstep > 0.05f || fabsf(t - d) > 0.03f)
                printf("  posture: %d -> %d jumps %.3f, height %.3f m a step, %.2f s for %.2f\n", a, b, (double)worst,
                       (double)hstep, (double)t, (double)d);
            CHECK(worst <= 0.08f && hstep <= 0.05f && fabsf(t - d) <= 0.03f);
            posture settled = {.kind = b, .from = b};
            CHECK(fabsf(posture_height(&p) - posture_height(&settled)) < 1e-4f);
            CHECK(fabsf(posture_eye(&p) - posture_eye(&settled)) < 1e-4f);
            /* Half the strength, twice the time. */
            p = (posture){.kind = a, .from = a};
            in.vigour = 0.5f;
            posture_step(&p, &in, DT);
            CHECK(fabsf(p.dur - 2.0f * d) < 1e-3f);
        }
}

/* The low kinds: each lower than the last, its eyes under its top, and the
 * circulation told how the body is held: kneeling the head over an upright
 * trunk and the legs folded under, on the hands the trunk near level,
 * prone level with the heart and counted as lying on the front. */
static void test_posture_low_kinds(void)
{
    static const int DOWN[5] = {POSTURE_STAND, POSTURE_KNEEL, POSTURE_CRAWL, POSTURE_PRONE, POSTURE_LIE_FRONT};
    float last = 9.0f;
    for (int i = 0; i < 5; i++) {
        posture p = {.kind = DOWN[i], .from = DOWN[i]};
        float h = posture_height(&p), e = posture_eye(&p);
        CHECK(h < last && e < h && e > 0.0f);
        CHECK(h < 1.0f || i < 2); /* through a one-block gap from the hands down */
        last = h;
    }
    posture k = {.kind = POSTURE_KNEEL, .from = POSTURE_KNEEL};
    posture c = {.kind = POSTURE_CRAWL, .from = POSTURE_CRAWL};
    posture r = {.kind = POSTURE_PRONE, .from = POSTURE_PRONE};
    posture_heights hk = posture_get_heights(&k), hc = posture_get_heights(&c), hr = posture_get_heights(&r);
    CHECK(fabsf(hk.h_head - 0.3f) < 1e-4f && hk.legs_folded == 1.0f && hk.lying == 0);
    CHECK(hk.h_legs < hc.h_legs && hc.h_head < hk.h_head && hc.lying == 0);
    CHECK(hc.legs_folded > 0.0f && hc.legs_folded < 1.0f);
    CHECK(hr.lying == 3 && hr.h_head == 0.0f && hr.h_legs == 0.0f && hr.legs_folded == 0.0f);
    posture_shape sk = posture_get_shape(&k), sc = posture_get_shape(&c), sr = posture_get_shape(&r);
    CHECK(sk.kneel == 1.0f && sk.crawl == 0.0f && sk.lie == 0.0f);
    CHECK(sc.kneel == 1.0f && sc.crawl == 1.0f && sc.lie == 0.0f && sc.roll == 0.0f);
    CHECK(sr.lie == 1.0f && sr.prop == 1.0f && sr.roll == 0.0f);
    CHECK(!posture_lying(POSTURE_KNEEL) && !posture_lying(POSTURE_CRAWL) && !posture_lying(POSTURE_PRONE));
}

/* Health's limits on the low kinds: allowed only up to sitting, a body
 * can go onto its hands but not its knees or feet; held down it stays
 * prone or flat; out cold on its hands it slumps onto its front (and
 * now and then a side), keeping the way it faced. Room is checked over
 * the feet and, for a long kind, along the body. */
static void test_posture_low_limits(void)
{
    posture p = {.kind = POSTURE_LIE_SIDE_L, .from = POSTURE_LIE_SIDE_L};
    posture_input in = open_air();
    in.down = POSTURE_UP_TO_SIT;
    in.want = POSTURE_CRAWL;
    for (int i = 0; i < 5 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_CRAWL && posture_settled(&p));
    in.want = POSTURE_STAND;
    for (int i = 0; i < 10 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT); /* up only as far as the seat, the long way round */
    in.want = POSTURE_KNEEL;
    for (int i = 0; i < 5 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT);
    p = (posture){.kind = POSTURE_PRONE, .from = POSTURE_PRONE};
    in.down = POSTURE_STAY_DOWN;
    in.want = POSTURE_STAND;
    for (int i = 0; i < 5 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_PRONE);
    p = (posture){.kind = POSTURE_KNEEL, .from = POSTURE_KNEEL};
    for (int i = 0; i < 5 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT || p.kind == POSTURE_LIE_BACK);
    /* Out cold on the hands. */
    int front = 0;
    for (unsigned f = 0; f < 100; f++) {
        posture q = {.kind = POSTURE_CRAWL, .from = POSTURE_CRAWL, .facing = 1.25f, .falls = f};
        in = open_air();
        in.down = POSTURE_OUT;
        in.yaw = -2.0f;
        posture_step(&q, &in, DT);
        CHECK(posture_lying(q.kind) && q.fell && fabsf(q.facing - 1.25f) < 1e-6f && fabsf(q.dur - 0.6f) < 1e-4f);
        front += q.kind == POSTURE_LIE_FRONT;
    }
    CHECK(front > 65 && front < 95);
    posture q = {.kind = POSTURE_PRONE, .from = POSTURE_PRONE};
    posture_step(&q, &in, DT);
    CHECK(q.kind == POSTURE_LIE_FRONT);
    /* Room: no kneeling under 1.2 m, no lying or crawling with a wall at
     * the head, but a body already down may keep moving between long kinds. */
    p = (posture){0};
    in = open_air();
    in.headroom = 1.2f;
    in.want = POSTURE_KNEEL;
    for (int i = 0; i < 3 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_STAND);
    p = (posture){.kind = POSTURE_KNEEL, .from = POSTURE_KNEEL};
    in = open_air();
    in.length_room = 0.0f;
    in.want = POSTURE_CRAWL;
    for (int i = 0; i < 3 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_KNEEL);
    p = (posture){.kind = POSTURE_CRAWL, .from = POSTURE_CRAWL};
    in.want = POSTURE_PRONE;
    for (int i = 0; i < 3 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_PRONE);
    in.length_room = NAN; /* unknown: the room over the feet decides */
    p = (posture){.kind = POSTURE_KNEEL, .from = POSTURE_KNEEL};
    in.want = POSTURE_CRAWL;
    for (int i = 0; i < 3 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_CRAWL);
}

/* Out cold: a standing body drops in under a second, the way it leans,
 * and stays down; health then lets it sit and, later, stand. */
static void test_posture_fall(void)
{
    posture p = {0};
    posture_input in = open_air();
    in.down = POSTURE_OUT;
    in.want = POSTURE_STAND;
    posture_step(&p, &in, DT);
    CHECK(posture_lying(p.kind) && p.fell && p.from == POSTURE_STAND);
    float t = DT + time_until(&p, &in, is_settled, 5.0f);
    CHECK(fabsf(t - 0.9f) < 0.02f && fabsf(posture_height(&p) - 0.35f) < 1e-4f);
    /* Out cold, it neither gets up nor rolls. */
    int k = p.kind;
    in.want = POSTURE_STAND;
    for (int i = 0; i < 600; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == k);
    /* Come round but held down: it stays where it lies. */
    in.down = POSTURE_STAY_DOWN;
    for (int i = 0; i < 600; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == k);
    /* Allowed to sit: it gets as far as sitting, no further. */
    in.down = POSTURE_UP_TO_SIT;
    for (int i = 0; i < 20 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT && posture_settled(&p));
    in.down = POSTURE_FREE;
    for (int i = 0; i < 4 * 60; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_STAND && posture_settled(&p));
    /* Sitting, it slumps over faster, never onto its front. */
    p = (posture){.kind = POSTURE_SIT, .from = POSTURE_SIT};
    in.down = POSTURE_OUT;
    posture_step(&p, &in, DT);
    CHECK(posture_lying(p.kind) && p.kind != POSTURE_LIE_FRONT && fabsf(p.dur - 0.6f) < 1e-4f);
    /* Which way: leaning forward mostly onto the front and never the
     * back, leaning back the other way; the same every run. */
    int front = 0, back = 0, n = 200;
    unsigned falls = 0;
    for (int i = 0; i < n; i++) {
        posture q = {.falls = falls};
        in.lean = 1.0f;
        posture_step(&q, &in, DT);
        front += q.kind == POSTURE_LIE_FRONT;
        back += q.kind == POSTURE_LIE_BACK;
        falls = q.falls;
    }
    CHECK(front > n * 7 / 10 && front < n * 9 / 10 && back == 0 && falls == (unsigned)n);
    front = back = 0;
    for (int i = 0; i < n; i++) {
        posture q = {.falls = (unsigned)i};
        in.lean = -1.0f;
        in.yaw = 0.5f;
        posture_step(&q, &in, DT);
        front += q.kind == POSTURE_LIE_FRONT;
        back += q.kind == POSTURE_LIE_BACK;
        if (q.kind == POSTURE_LIE_BACK) CHECK(fabsf(q.facing - (0.5f + 3.14159265f)) < 1e-4f);
        else CHECK(fabsf(q.facing - 0.5f) < 1e-4f);
    }
    CHECK(back > n * 6 / 10 && front < n * 2 / 10);
    posture a = {.falls = 7}, b = {.falls = 7};
    posture_step(&a, &in, DT);
    posture_step(&b, &in, DT);
    CHECK(a.kind == b.kind);
    /* Every fall shapes smoothly: no step tips or rolls the figure far. */
    for (int kind = 0; kind < 4; kind++) {
        posture q = {.falls = (unsigned)kind * 3u};
        in.lean = kind < 2 ? 1.0f : -1.0f;
        posture_shape last = posture_get_shape(&q);
        float worst = 0.0f;
        for (int i = 0; i < 60; i++) {
            posture_step(&q, &in, DT);
            posture_shape sh = posture_get_shape(&q);
            worst = fmaxf(worst, fmaxf(fabsf(sh.lie - last.lie), fabsf(sh.crouch - last.crouch)));
            last = sh;
        }
        CHECK(worst < 0.1f && last.lie == 1.0f && last.crouch == 0.0f);
    }
    /* In the water a lying body is swimming again. */
    p = (posture){.kind = POSTURE_LIE_BACK, .from = POSTURE_SIT, .falls = 3};
    in = open_air();
    in.can_sit = 0;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_STAND && p.falls == 3);
    /* Under a low ceiling it can't sit up. */
    p = (posture){.kind = POSTURE_LIE_BACK, .from = POSTURE_LIE_BACK};
    in = open_air();
    in.headroom = 0.6f;
    for (int i = 0; i < 300; i++) posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_LIE_BACK);
    in.headroom = 1.0f;
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_SIT);
    /* Garbage in the state starts over standing. */
    p = (posture){.kind = POSTURE_LIE_FRONT, .facing = NAN};
    posture_step(&p, &in, DT);
    CHECK(p.kind == POSTURE_STAND || p.kind == POSTURE_SIT);
    CHECK(isfinite(p.facing));
}

/* Standing still counts up; a step, sitting or a crouch's move starts it
 * over, and the circulation gets it. */
static void test_posture_still(void)
{
    posture p = {0};
    posture_input in = open_air();
    for (int i = 0; i < 600; i++) posture_step(&p, &in, DT);
    CHECK(fabsf(p.still - 10.0f) < 0.05f && fabsf(posture_get_heights(&p).still_s - p.still) < 1e-6f);
    in.moving = 1;
    posture_step(&p, &in, DT);
    CHECK(p.still == 0.0f);
    in.moving = 0;
    in.want = POSTURE_SIT;
    for (int i = 0; i < 300; i++) posture_step(&p, &in, DT);
    CHECK(p.still == 0.0f && posture_get_heights(&p).still_s == 0.0f);
}

/* The player's body: out cold it drops into a low box with its eyes near
 * the ground, without sliding; the health limit holds it there; let go,
 * it sits up facing its feet and stands. */
static void test_posture_player_down(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    player_input in = {0};
    run_steps(&t, &p, &in, 30);
    p.yaw = 0.3f;
    p.pitch = 0.8f; /* looking up, leaning back */
    in.down = POSTURE_OUT;
    dvec3 at = p.pos;
    run_steps(&t, &p, &in, 120);
    CHECK(posture_lying(p.posture.kind) && posture_settled(&p.posture));
    CHECK(player_eye(&p) > 0.1 && player_eye(&p) < 0.4 && player_eye(&p) == (double)posture_eye(&p.posture));
    CHECK(fabs(player_box(&p).max.y - player_box(&p).min.y - (double)posture_height(&p.posture)) < 1e-4);
    CHECK(posture_height(&p.posture) < 0.6f);
    CHECK(fabs(p.pos.x - at.x) + fabs(p.pos.z - at.z) < 0.01 && p.on_ground);
    /* Walking keys do nothing down there. */
    in = (player_input){.forward = 1.0f, .down = POSTURE_STAY_DOWN};
    run_steps(&t, &p, &in, 60);
    CHECK(fabs(p.pos.x - at.x) + fabs(p.pos.z - at.z) < 0.01);
    /* Let up: to its back, sitting up facing its feet, then standing. */
    p.posture = (posture){.kind = POSTURE_LIE_BACK, .from = POSTURE_LIE_BACK, .facing = 2.0f};
    in = (player_input){.pose = POSTURE_STAND};
    run_steps(&t, &p, &in, 30);
    CHECK(p.posture.kind == POSTURE_SIT && fabsf(p.yaw - (2.0f + 3.14159265f)) < 1e-3f);
    run_steps(&t, &p, &in, 300);
    CHECK(p.posture.kind == POSTURE_STAND && posture_settled(&p.posture) && fabs(player_eye(&p) - 1.62) < 1e-4);
    tw_free(&t);
}

/* Health's say in it: out cold, the body drops; come round, it stays
 * down a while, then may sit, then stand; dead, it drops. */
static void test_posture_limit(void)
{
    health *h = new_body(41);
    player p = {0};
    p.mode = 0;
    player_input in = {.pose = POSTURE_STAND};
    survival_limit_input(h, &p, &in);
    CHECK(health_rise(h) == 2 && in.down == POSTURE_FREE);
    h->down = 20.0f;
    in = (player_input){.pose = POSTURE_SIT};
    survival_limit_input(h, &p, &in);
    CHECK(health_rise(h) == 0 && in.down == POSTURE_STAY_DOWN);
    h->down = 3.0f;
    survival_limit_input(h, &p, &in);
    CHECK(health_rise(h) == 1 && in.down == POSTURE_UP_TO_SIT && in.pose == POSTURE_SIT);
    h->down = 0.0f;
    h->conscious = CONS_UNCONSCIOUS;
    in = (player_input){.pose = POSTURE_SIT, .forward = 1.0f};
    survival_limit_input(h, &p, &in);
    CHECK(health_rise(h) == 0 && in.down == POSTURE_OUT && in.pose == POSTURE_SIT && in.forward == 0.0f);
    h->conscious = CONS_ALERT;
    h->dead = 1;
    survival_limit_input(h, &p, &in);
    CHECK(in.down == POSTURE_OUT);
    /* Flying, nothing holds it. */
    h->dead = 0;
    h->conscious = CONS_UNCONSCIOUS;
    p.flying = 1;
    in = (player_input){0};
    survival_limit_input(h, &p, &in);
    CHECK(in.down == POSTURE_FREE);
    mem_free(h);
}

/* What the posture gives health, for a body lying i (HEALTH_LIE_*). */
static health_posture lying_as(int i) { return (health_posture){1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, i, 0.0f}; }

/* Out cold on the back, a tongue that falls back narrows the airway: the
 * CO2 climbs and the oxygen falls; on the side the same body breathes
 * clear. The draw is the same for the same body, and some draw clear. */
static void test_posture_airway(void)
{
    health *back = new_body(51), *side = NULL;
    health_env e = calm_env();
    live(back, &e, 20.0);
    side = mem_alloc(sizeof *side);
    *side = *back;
    back->tongue = side->tongue = 0.8f;
    health_env eb = e, es = e;
    eb.posture = lying_as(HEALTH_LIE_BACK);
    es.posture = lying_as(HEALTH_LIE_SIDE);
    for (int i = 0; i < 120 * 60; i++) {
        back->conscious = side->conscious = CONS_UNCONSCIOUS;
        back->down = side->down = 25.0f;
        health_step(back, &eb, (double)DT);
        health_step(side, &es, (double)DT);
    }
    CHECK(back->paco2 > side->paco2 + 5.0f);
    CHECK(side->sao2 > 0.93f && back->sao2 < side->sao2);
    /* Losing consciousness draws the tongue from the body's own stream,
     * without moving it on. */
    int clear = 0;
    for (uint32_t seed = 1; seed <= 40; seed++) {
        health *a = new_body(seed), *b = new_body(seed);
        a->level = b->level = 0.0f;
        live(a, &e, 1.0 / 60.0);
        live(b, &e, 1.0 / 60.0);
        CHECK(a->tongue == b->tongue && a->tongue >= 0.0f && a->tongue <= 0.95f);
        clear += a->tongue == 0.0f;
        mem_free(a);
        mem_free(b);
    }
    CHECK(clear > 8 && clear < 26);
    mem_free(back);
    mem_free(side);
}

/* A body standing still (from posture.c) for 12 minutes, or walking. */
static health *body_stood(uint32_t seed, double speed)
{
    health *h = new_body(seed);
    health_env e = calm_env();
    posture p = {0};
    posture_input in = open_air();
    in.moving = speed > 0.0;
    for (int i = 0; i < 600; i++) posture_step(&p, &in, DT);
    posture_heights ph = posture_get_heights(&p);
    e.posture = (health_posture){1,        ph.h_head, ph.h_neck, ph.h_legs, ph.h_splanch, ph.legs_folded,
                                 ph.lying, ph.still_s};
    e.speed = speed;
    live(h, &e, 12.0 * 60.0);
    return h;
}

/* Standing still filters plasma into the legs: the blood thickens and
 * the volume drops by a couple of hundred mL in 12 minutes, without the
 * body counting it lost. Lying down brings it back. */
static void test_posture_pooling(void)
{
    health *h = new_body(61);
    float blood0 = h->blood, hct0 = h->rbc / h->blood;
    mem_free(h);
    h = body_stood(61, 0.0);
    CHECK(h->leg_pool > 180.0f && h->leg_pool < 320.0f);
    CHECK(h->blood < blood0 - 0.12f && h->rbc / h->blood > hct0 + 0.01f);
    CHECK(h->plasma_deficit < 50.0f); /* held in the legs, not lost: nothing refills it */
    float pooled = h->leg_pool, low = h->blood;
    health_env e = calm_env();
    e.posture = lying_as(HEALTH_LIE_BACK);
    live(h, &e, 12.0 * 60.0);
    CHECK(h->leg_pool < 0.6f * pooled && h->blood > low + 0.06f);
    mem_free(h);
}

/* Walking, the calves pump most of it back; a body with no posture given
 * (every other health test) never pools at all. */
static void test_posture_pooling_walk(void)
{
    health *walk = body_stood(61, 1.4), *still = body_stood(61, 0.0), *plain = new_body(61);
    CHECK(walk->leg_pool > 0.2f * still->leg_pool && walk->leg_pool < 0.45f * still->leg_pool);
    health_env none = calm_env();
    live(plain, &none, 60.0);
    CHECK(plain->leg_pool == 0.0f);
    mem_free(plain);
    mem_free(still);
    mem_free(walk);
}

/* Vomiting out cold: on the back it goes into the lungs, on a side it
 * runs out of the mouth. */
static void test_posture_vomit(void)
{
    float water[2] = {0};
    for (int k = 0; k < 2; k++) {
        health *h = new_body(71);
        health_env e = calm_env();
        e.posture = lying_as(k ? HEALTH_LIE_SIDE : HEALTH_LIE_BACK);
        h->tongue = 0.0f;
        h->bac = 3.5f;
        h->stomach_kcal = 500.0f;
        for (int i = 0; i < 600 * 60 && h->stomach_kcal > 400.0f; i++) {
            h->conscious = CONS_UNCONSCIOUS;
            health_step(h, &e, (double)DT);
        }
        CHECK(h->stomach_kcal <= 400.0f); /* it came up */
        water[k] = h->lung_water;
        mem_free(h);
    }
    CHECK(water[0] >= water[1] + 0.1f);
}

void test_posture_all(void)
{
    TEST_PART(test_posture_crouch);
    TEST_PART(test_posture_sit);
    TEST_PART(test_posture_rules);
    TEST_PART(test_posture_headroom);
    TEST_PART(test_posture_heights);
    TEST_PART(test_posture_player);
    TEST_PART(test_posture_crawl_player);
    TEST_PART(test_posture_edge);
    TEST_PART(test_posture_edge_player);
    TEST_PART(test_posture_on_the_wire);
    TEST_PART(test_posture_length_room);
    TEST_PART(test_posture_head_rush);
    TEST_PART(test_posture_graph);
    TEST_PART(test_posture_edges);
    TEST_PART(test_posture_low_kinds);
    TEST_PART(test_posture_low_limits);
    TEST_PART(test_posture_lie);
    TEST_PART(test_posture_fall);
    TEST_PART(test_posture_still);
    TEST_PART(test_posture_player_down);
    TEST_PART(test_posture_limit);
    TEST_PART(test_posture_airway);
    TEST_PART(test_posture_pooling);
    TEST_PART(test_posture_pooling_walk);
    TEST_PART(test_posture_vomit);
}
