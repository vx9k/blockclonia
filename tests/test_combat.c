/* Creatures and fighting: mobs that stand, wander and hunt, blows and
 * bullets, what they do to mobs and players, and eating what a boar leaves. */
#include "combat.h"
#include "fx.h"
#include "interact.h"
#include "mem.h"
#include "mob.h"
#include "test_util.h"

#include <math.h>
#include <string.h>

/* A step of the creatures with spawning held off, so only the mobs a test
 * placed are there. */
static int step(test_world *t, mobs *ms, combat *c, player *pl, health *h, float daylight)
{
    ms->spawn_t = 1e9f;
    player *tp[1] = {pl};
    health *th[1] = {h};
    combat_targets tg = {tp, th, 1, NULL, NULL};
    return combat_creatures(c, ms, &t->ph, &tg, daylight);
}

static void test_mobs(void)
{
    test_world t = {0};
    tw_init(&t);
    mobs ms = {0};
    mobs_init(&ms, 7);
    combat c = {0};
    combat_init(&c, 7);
    health *h = new_body(3);
    player pl = {0};
    player_spawn(&pl, &t.w, 8.5, 8.5);

    /* A boar dropped in the air lands, stands on the grass and wanders. */
    int b = mobs_add(&ms, MOB_BOAR, dv3(20.5, GROUND + 3.0, 8.5));
    CHECK(b == 0 && ms.count == 1 && ms.m[0].body.height < 1.0f);
    dvec3 start = dv3(20.5, GROUND, 8.5);
    double moved = 0.0;
    for (int i = 0; i < 60 * 20; i++) {
        step(&t, &ms, &c, &pl, h, 1.0f);
        dvec3 p = ms.m[0].body.pos;
        moved = fmax(moved, sqrt((p.x - start.x) * (p.x - start.x) + (p.z - start.z) * (p.z - start.z)));
    }
    CHECK(ms.count == 1 && fabs(ms.m[0].body.pos.y - GROUND) < 0.01 && ms.m[0].body.on_ground);
    CHECK(moved > 1.0);
    CHECK(h->wound_count == 0); /* boars do not bite */

    /* A wolf by day leaves the player alone; at night it comes and bites. */
    ms.count = 0;
    mobs_add(&ms, MOB_WOLF, dv3(16.5, GROUND, 8.5));
    int bites = 0;
    for (int i = 0; i < 60 * 5; i++) bites += step(&t, &ms, &c, &pl, h, 1.0f);
    CHECK(bites == 0 && h->wound_count == 0);
    for (int i = 0; i < 60 * 10 && !h->wound_count; i++) step(&t, &ms, &c, &pl, h, 0.2f);
    CHECK(h->wound_count > 0);
    if (h->wound_count) {
        int part = h->wounds[0].part;
        CHECK(part == BP_LLEG || part == BP_RLEG || part == BP_LARM || part == BP_RARM);
        CHECK(h->wounds[0].contamination > 0.5f); /* a dirty bite */
    }

    /* The ray finds the wolf's box, not the empty air beside it. */
    const mob *w = &ms.m[0];
    dvec3 o = dv3(w->body.pos.x - 3.0, w->body.pos.y + 0.5, w->body.pos.z);
    double d = 0.0;
    CHECK(mobs_raycast(&ms, o, v3(1.0f, 0.0f, 0.0f), 10.0, &d) == 0 && d > 2.0 && d < 3.0);
    CHECK(mobs_raycast(&ms, o, v3(0.0f, 0.0f, 1.0f), 10.0, &d) == -1);

    /* Far from every player, mobs go. */
    pl.pos = dv3(500.0, GROUND, 500.0);
    step(&t, &ms, &c, &pl, h, 1.0f);
    CHECK(ms.count == 0);
    mem_free(h);
    tw_free(&t);
}

static void test_blows(void)
{
    test_world t = {0};
    tw_init(&t);
    mobs ms = {0};
    mobs_init(&ms, 9);
    combat c = {0};
    combat_init(&c, 9);
    health *h = new_body(4);
    player pl = {0};
    player_spawn(&pl, &t.w, 8.5, 8.5);
    player *tp[1] = {&pl};
    health *th[1] = {h};
    combat_targets tg = {tp, th, 1, NULL, NULL};
    inventory inv = {0};
    inv_init(&inv);
    dvec3 eye = dv3(8.5, GROUND + PLAYER_EYE, 8.5);
    vec3 east = v3(1.0f, -0.35f, 0.0f);
    float l = sqrtf(east.x * east.x + east.y * east.y);
    east = v3(east.x / l, east.y / l, 0.0f);

    /* A boar 2 m away: in reach and nearer than the ground behind it. */
    mobs_add(&ms, MOB_BOAR, dv3(10.5, GROUND, 8.5));
    CHECK(combat_aim(&ms, &tg, 0, eye, east, 5.0));
    CHECK(!combat_aim(&ms, &tg, 0, eye, east, 1.0)); /* a block in front shields it */
    combat_out o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 0.0f, 1.0f / 60.0f);
    CHECK(o.struck && ms.count == 1 && ms.m[0].hp < 20.0f && ms.m[0].flee_t > 0.0f); /* a fist hurts a little */
    o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 0.0f, 1.0f / 60.0f);
    CHECK(!o.struck); /* too soon after the last blow */

    /* An iron sword kills it in a few blows and wears; it leaves meat. */
    inv_add(&inv, item_tool_id(TOOL_SWORD, TIER_IRON), 1);
    CHECK(combat_blow(inv.slot[0].id) > 8.0f && combat_blow(0) == 1.0f);
    int blows = 0;
    for (int i = 0; i < 600 && ms.count; i++) {
        ms.m[0].body.pos = dv3(10.5, GROUND, 8.5); /* held still: knockback and fleeing are not the test */
        o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 0.0f, 1.0f / 60.0f);
        blows += o.struck;
    }
    CHECK(ms.count == 0 && blows >= 2 && blows <= 3 && o.killed);
    CHECK(inv.slot[0].wear == blows);
    int meat = 0;
    for (int i = 0; i < t.ph.item_count; i++) meat += t.ph.items[i].id == I_RAW_MEAT ? t.ph.items[i].count : 0;
    CHECK(meat >= 2);

    /* Meat is food; cooked, more so. */
    inv_add(&inv, I_COOKED_MEAT, 1);
    float before = h->stomach_kcal;
    char msg[64] = {0};
    CHECK(health_treat(h, &inv, BP_ABDOMEN, TREAT_EAT, 0, msg, sizeof msg) && h->stomach_kcal - before > 340.0f);
    CHECK(!inv_count(&inv, I_COOKED_MEAT));
    mem_free(h);
    tw_free(&t);
}

static void test_rifle(void)
{
    test_world t = {0};
    tw_init(&t);
    mobs ms = {0};
    mobs_init(&ms, 11);
    combat c = {0};
    combat_init(&c, 11);
    health *h = new_body(5), *other = new_body(6);
    player pl = {0}, them = {0};
    player_spawn(&pl, &t.w, 8.5, 8.5);
    player_spawn(&them, &t.w, 30.5, 8.5);
    player *tp[2] = {&pl, &them};
    health *th[2] = {h, other};
    limp lp = {0};
    limp *lps[2] = {NULL, &lp};
    combat_targets tg = {tp, th, 2, NULL, lps};
    inventory inv = {0};
    inv_init(&inv);
    inv_add(&inv, I_RIFLE, 1);
    dvec3 eye = dv3(8.5, GROUND + 1.2, 8.5);
    vec3 east = v3(1.0f, 0.0f, 0.0f);

    combat_out o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 1.0f, 1.0f / 60.0f);
    CHECK(!o.fired && o.msg && c.count == 0); /* no cartridges */
    inv_add(&inv, I_CARTRIDGE, 2);
    o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 1.0f, 1.0f / 60.0f);
    CHECK(o.fired && c.count == 1 && inv_count(&inv, I_CARTRIDGE) == 1 && inv.slot[0].wear == 1);

    /* The bullet crosses 22 m in a few steps and wounds the player there,
     * not the one who fired. */
    int hits = 0;
    for (int i = 0; i < 30 && c.count; i++) hits += combat_step(&c, &ms, &t.ph, &tg);
    CHECK(hits == 1 && c.count == 0 && other->wound_count == 1 && h->wound_count == 0);
    /* It leaves half its momentum in the body it hit, eastward: a few N s. */
    CHECK(lp.push[0] > 1.0f && lp.push[0] < 8.0f && fabsf(lp.push[2]) < 0.1f * lp.push[0]);
    CHECK(lp.push_part >= 0 && lp.push_part < BP_COUNT && !lp.on);

    /* A wall stops the next one; glass would have shattered. */
    world_set(&t.w, 14, GROUND + 1, 8, B_STONE, 0);
    c.cooldown[0] = 0.0f;
    o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 1.0f, 1.0f / 60.0f);
    CHECK(o.fired);
    for (int i = 0; i < 30 && c.count; i++) combat_step(&c, &ms, &t.ph, &tg);
    CHECK(c.count == 0 && other->wound_count == 1 && world_get(&t.w, 14, GROUND + 1, 8) == B_STONE);
    world_set(&t.w, 14, GROUND + 1, 8, B_GLASS, 0);
    inv_add(&inv, I_CARTRIDGE, 1);
    c.cooldown[0] = 0.0f;
    combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 1.0f, 1.0f / 60.0f);
    for (int i = 0; i < 30 && c.count; i++) combat_step(&c, &ms, &t.ph, &tg);
    CHECK(world_get(&t.w, 14, GROUND + 1, 8) == B_AIR);
    mem_free(h);
    mem_free(other);
    tw_free(&t);
}

/* The rifle fires on the attack button, its shots spread wider from the
 * hip than down the sights, and it neither digs nor swings at a block. */
static void test_rifle_aim(void)
{
    test_world t = {0};
    tw_init(&t);
    mobs ms = {0};
    mobs_init(&ms, 12);
    combat c = {0};
    combat_init(&c, 12);
    player pl = {0};
    player_spawn(&pl, &t.w, 8.5, 8.5);
    health *h = new_body(7);
    player *tp[1] = {&pl};
    health *th[1] = {h};
    combat_targets tg = {tp, th, 1, NULL, NULL};
    inventory inv = {0};
    inv_init(&inv);
    inv_add(&inv, I_RIFLE, 1);
    inv_add(&inv, I_CARTRIDGE, 64);
    dvec3 eye = dv3(8.5, GROUND + 1.2, 8.5);
    vec3 east = v3(1.0f, 0.0f, 0.0f);
    float worst[2] = {0.0f, 0.0f}, mean[2] = {0.0f, 0.0f};
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < 30; i++) {
            c.cooldown[0] = 0.0f;
            c.count = 0;
            combat_out o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, k ? 0.0f : 1.0f, 1.0f / 60.0f);
            CHECK(o.fired && c.count == 1);
            /* Scatter is about the bore, which at the hip isn't the crosshair. */
            dvec3 at = {0};
            vec3 bore = {0};
            combat_muzzle(NULL, eye, east, k ? 0.0f : 1.0f, &at, &bore);
            dvec3 u = dv3_scale(c.b[0].vel, 1.0 / dv3_len(c.b[0].vel));
            float off = (float)dv3_len(dv3(u.x - (double)bore.x, u.y - (double)bore.y, u.z - (double)bore.z));
            worst[k] = fmaxf(worst[k], off);
            mean[k] += off / 30.0f;
        }
    /* Aimed, within 4 mrad; from the hip several times wider. */
    CHECK(worst[0] < 0.004f && mean[1] > 4.0f * mean[0] && worst[1] < 0.05f);
    /* Garbage aim fires from the hip. */
    c.cooldown[0] = 0.0f;
    c.count = 0;
    CHECK(combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, NAN, 1.0f / 60.0f).fired);
    /* The use button no longer fires it. */
    c.cooldown[0] = 0.0f;
    CHECK(!combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 0, 1.0f, 1.0f / 60.0f).fired);

    /* Held on a block, the rifle doesn't dig it or swing; a stick does. */
    fx_state *fx = mem_alloc(sizeof *fx);
    fx_init(fx, 5);
    t.ph.pls[0] = &pl;
    t.ph.pl_count = 1;
    world_set(&t.w, 10, GROUND, 8, B_DIRT, 0);
    pl.pos = dv3(8.5, GROUND, 8.5);
    dvec3 at = dv3(8.5, GROUND + PLAYER_EYE, 8.5);
    vec3 dir = v3(0.8f, -0.6f, 0.0f);
    ray_hit hit = physics_raycast(&t.w, at, dir, 5.0);
    CHECK(hit.hit && hit.id == B_DIRT);
    interact s = {0};
    interact_init(&s, 4);
    interact_input dig = {.attack = 1, .attack_click = 1, .use_click = 1, .can_act = 1, .speed = 1.0f, .dt = 0.1f};
    for (int i = 0; i < 5; i++) interact_frame(&s, &t.w, &t.ph, NULL, &pl, &inv, fx, at, dir, hit, &dig);
    CHECK(s.progress == 0.0f && s.swing == 0.0f && world_get(&t.w, 10, GROUND, 8) == B_DIRT);
    inv_init(&inv);
    inv_add(&inv, I_STICK, 1);
    interact_frame(&s, &t.w, &t.ph, NULL, &pl, &inv, fx, at, dir, hit, &dig);
    CHECK(s.progress > 0.0f);
    mem_free(fx);
    mem_free(h);
    tw_free(&t);
}

/* A fist on another player pushes their figure the way it was thrown, by
 * a punch's impulse; a sword's harder; a body with no figure to push
 * takes the wound alone. */
static void test_blow_push(void)
{
    test_world t = {0};
    tw_init(&t);
    mobs ms = {0};
    mobs_init(&ms, 13);
    combat c = {0};
    combat_init(&c, 13);
    health *h = new_body(8), *other = new_body(9);
    player pl = {0}, them = {0};
    player_spawn(&pl, &t.w, 8.5, 8.5);
    player_spawn(&them, &t.w, 9.5, 8.5);
    player *tp[2] = {&pl, &them};
    health *th[2] = {h, other};
    limp lp = {0};
    limp *lps[2] = {NULL, &lp};
    combat_targets tg = {tp, th, 2, NULL, lps};
    inventory inv = {0};
    inv_init(&inv);
    dvec3 eye = dv3(8.5, GROUND + PLAYER_EYE, 8.5);
    vec3 east = v3(0.96f, -0.28f, 0.0f);
    combat_out o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 0.0f, 1.0f / 60.0f);
    CHECK(o.struck && lp.push_part >= 0 && lp.push_part < BP_COUNT);
    float ns = sqrtf(lp.push[0] * lp.push[0] + lp.push[1] * lp.push[1] + lp.push[2] * lp.push[2]);
    CHECK(fabsf(ns - combat_push(combat_blow(0))) < 0.01f && lp.push[0] > 0.9f * ns && lp.push[1] < 0.0f);
    CHECK(combat_push(1.0f) > 10.0f && combat_push(1.0f) < 20.0f && combat_push(10.0f) > 2.0f * combat_push(1.0f));
    /* No figure given: nothing to push, no harm. */
    tg.lp = NULL;
    c.cooldown[0] = 0.0f;
    o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, east, 5.0, 1, 0.0f, 1.0f / 60.0f);
    CHECK(o.struck);
    mem_free(h);
    mem_free(other);
    tw_free(&t);
}

/* A blow thrown through combat_frame, then the target's limp_step: the
 * figure goes physical and its chest gives the way the blow came, and an
 * iron sword's gives more than a fist's. Returns how far the chest moved
 * east of where it started, in the reaction's first quarter second. */
static double struck_chest(item_id held)
{
    test_world t = {0};
    tw_init(&t);
    mobs ms = {0};
    mobs_init(&ms, 17);
    combat c = {0};
    combat_init(&c, 17);
    health *h = new_body(10), *other = new_body(11);
    player pl = {0}, them = {0};
    player_spawn(&pl, &t.w, 8.5, 8.5);
    player_spawn(&them, &t.w, 9.5, 8.5);
    player *tp[2] = {&pl, &them};
    health *th[2] = {h, other};
    limp lp = {0};
    limp *lps[2] = {NULL, &lp};
    combat_targets tg = {tp, th, 2, NULL, lps};
    inventory inv = {0};
    inv_init(&inv);
    if (held) inv_add(&inv, held, 1);
    dvec3 eye = dv3(8.5, GROUND + PLAYER_EYE, 8.5);
    combat_out o = combat_frame(&c, &ms, &t.ph, &tg, 0, &inv, eye, v3(0.96f, -0.28f, 0.0f), 5.0, 1, 0.0f, 1.0f / 60.0f);
    CHECK(o.struck);
    double from = 0.0, to = 0.0;
    for (int i = 0; i < 15; i++) {
        player_input in = {0};
        in.limp = limp_step(&lp, &them, other, &t.w);
        CHECK(in.limp == 0 && lp.on && lp.react > 0.0f);
        double at[SK_BONES][3] = {{0}};
        float rot[SK_BONES][4] = {{0}};
        ragdoll_bones(lp.rd, at, rot);
        if (i == 0) from = at[SK_CHEST][0] - at[SK_PELVIS][0];
        to = at[SK_CHEST][0] - at[SK_PELVIS][0];
        run_steps(&t, &them, &in, 1);
    }
    limp_free(&lp);
    mem_free(h);
    mem_free(other);
    tw_free(&t);
    return to - from;
}

static void test_blow_reacts(void)
{
    double fist = struck_chest(0), sword = struck_chest(item_tool_id(TOOL_SWORD, TIER_IRON));
    CHECK(fist > 0.002 && sword > 1.5 * fist);
}

void test_combat_all(void)
{
    test_mobs();
    test_blows();
    test_rifle();
    test_rifle_aim();
    test_blow_push();
    test_blow_reacts();
}
