/* NPCs: placed, stepped as players with no one at the keys, hurt and
 * saved like players. */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "mem.h"
#include "npc.h"
#include "test_util.h"

/* Steps the NPCs alone, as the game steps them beside its players. */
static void npc_steps(test_world *t, npcs *s, int steps)
{
    for (int k = 0; k < steps; k++) {
        player *ps[PHYS_MAX_PLAYERS] = {0};
        player_input ins[PHYS_MAX_PLAYERS] = {0};
        int n = npcs_bodies(s, &t->ph, ps, ins, 0, PHYS_MAX_PLAYERS);
        physics_step_players(&t->ph, ps, ins, n);
        npcs_live(s, &t->ph, &t->w, NULL, NULL, 1.0f);
    }
}

/* Up to NPC_MAX, each a body of its own, placed facing whoever placed it. */
static void test_npc_place(void)
{
    test_world t = {0};
    tw_init(&t);
    npcs s = {0};
    npcs_init(&s, 7);
    player me = {0};
    player_spawn(&me, &t.w, 0.5, 0.5);
    me.yaw = 0.0f; /* facing -z */
    int a = npcs_add_ahead(&s, &t.w, &me, 4.0, 0.0);
    CHECK(a == 0 && fabs(s.n[a].pl.pos.z - (me.pos.z - 4.0)) < 1e-9 && fabs(s.n[a].pl.pos.x - me.pos.x) < 1e-9);
    /* The debug menu reaches one stood where --npcs stands them. */
    CHECK(npcs_nearest(&s, me.pos, NPC_REACH) == a && npcs_nearest(&s, dv3(0.5, GROUND, 9.0), NPC_REACH) == -1);
    CHECK(fabs(s.n[a].pl.pos.y - GROUND) < 1e-9 && fabsf(fabsf(s.n[a].pl.yaw) - 3.14159265f) < 1e-4f);
    for (int i = 1; i < NPC_MAX; i++) CHECK(npcs_add(&s, &t.w, 3.0 * i, 6.0, 0.0f) == i);
    CHECK(npcs_add(&s, &t.w, 0.0, 9.0, 0.0f) == -1 && s.count == NPC_MAX);
    /* Each drawn differently (health_init_varied). */
    const health_baseline *b0 = &s.n[0].hl->base, *b1 = &s.n[1].hl->base;
    CHECK(b0->vary && b1->vary);
    CHECK(b0->hr_max != b1->hr_max || b0->heart_size != b1->heart_size || b0->pain_gain != b1->pain_gain);
    CHECK(npcs_nearest(&s, dv3(6.2, GROUND, 6.0), 1.0) == 2 && npcs_nearest(&s, dv3(50, GROUND, 50), 5.0) == -1);
    npcs_remove(&s, 0);
    CHECK(s.count == NPC_MAX - 1 && s.n[NPC_MAX - 1].hl == NULL && npcs_nearest(&s, me.pos, 5.0) == -1);
    npcs_remove(&s, -1);
    npcs_remove(&s, NPC_MAX - 1);
    CHECK(s.count == NPC_MAX - 1);
    /* Aside is to the right of the way p faces: +x when it faces -z. */
    npcs_remove(&s, 0);
    int r = npcs_add_ahead(&s, &t.w, &me, 4.0, 2.0);
    CHECK(r >= 0 && fabs(s.n[r].pl.pos.x - (me.pos.x + 2.0)) < 1e-9);
    npcs_free(&s);
    CHECK(s.count == 0 && s.seed == 7);
    tw_free(&t);
}

/* They join the players being stepped after them, as many as fit, with
 * no one at the keys and nobody's hands; only those stepped live a step. */
static void test_npc_bodies(void)
{
    test_world t = {0};
    tw_init(&t);
    npcs s = {0};
    npcs_init(&s, 5);
    for (int i = 0; i < 3; i++) npcs_add(&s, &t.w, 3.0 * i + 0.5, -4.5, 0.0f);
    player me = {0};
    player_spawn(&me, &t.w, 0.5, 4.5);
    player *ps[PHYS_MAX_PLAYERS] = {&me};
    player_input ins[PHYS_MAX_PLAYERS] = {{.forward = 1.0f}};
    t.ph.contact[2].magnet = 1;
    int n = npcs_bodies(&s, &t.ph, ps, ins, 1, 3);
    CHECK(n == 3 && s.first == 1 && ps[1] == &s.n[0].pl && ps[2] == &s.n[1].pl && t.ph.contact[2].magnet == 0);
    CHECK(ins[0].forward == 1.0f && ins[1].forward == 0.0f && ins[1].down == POSTURE_FREE);
    double t2 = s.n[2].hl->t, t0 = s.n[0].hl->t;
    physics_step_players(&t.ph, ps, ins, n);
    npcs_live(&s, &t.ph, &t.w, NULL, NULL, 1.0f);
    CHECK(s.n[0].hl->t > t0 && s.n[2].hl->t == t2);
    /* Out cold, health holds it down. */
    health_injure(s.n[0].hl, health_debug_find("vfib"), -1);
    npc_steps(&t, &s, 60 * 30);
    n = npcs_bodies(&s, &t.ph, ps, ins, 1, PHYS_MAX_PLAYERS);
    CHECK(n == 4 && ins[1].down == POSTURE_OUT && ins[2].down == POSTURE_FREE);
    npcs_free(&s);
    tw_free(&t);
}

/* Left alone it stands where it was put, alive; stopped heart, it goes
 * down where it stands and stays down; a fall hurts it as it would a player. */
static void test_npc_lives(void)
{
    test_world t = {0};
    tw_init(&t);
    npcs s = {0};
    npcs_init(&s, 11);
    int a = npcs_add(&s, &t.w, 2.5, 2.5, 0.0f);
    int b = npcs_add(&s, &t.w, -3.5, 2.5, 0.0f);
    dvec3 at = s.n[a].pl.pos;
    npc_steps(&t, &s, 600);
    CHECK(!s.n[a].hl->dead && health_awake(s.n[a].hl) && s.n[a].pl.posture.kind == POSTURE_STAND);
    CHECK(fabs(s.n[a].pl.pos.x - at.x) + fabs(s.n[a].pl.pos.z - at.z) < 1e-6 && s.n[a].pl.on_ground);
    health_injure(s.n[a].hl, health_debug_find("vfib"), -1);
    npc_steps(&t, &s, 60 * 30);
    CHECK(!health_awake(s.n[a].hl) && posture_lying(s.n[a].pl.posture.kind) && posture_settled(&s.n[a].pl.posture));
    CHECK(health_awake(s.n[b].hl) && s.n[b].pl.posture.kind == POSTURE_STAND);
    /* Dropped from 12 m, the other one lands hurt. */
    float pain = s.n[b].hl->pain;
    s.n[b].pl.pos.y = s.n[b].pl.prev_pos.y = GROUND + 12.0;
    s.n[b].pl.on_ground = 0;
    npc_steps(&t, &s, 180);
    CHECK(s.n[b].pl.on_ground && s.n[b].hl->pain > pain + 0.1f);
    npcs_free(&s);
    tw_free(&t);
}

/* Out cold, an NPC falls as a ragdoll: the step tells physics to leave
 * its body alone while the ragdoll has it, and once it lies still its
 * posture takes it back lying as it landed. Dead, the ragdoll keeps it. */
static void test_npc_limp(void)
{
    test_world t = {0};
    tw_init(&t);
    npcs s = {0};
    npcs_init(&s, 13);
    int a = npcs_add(&s, &t.w, 2.5, 2.5, 0.0f);
    int b = npcs_add(&s, &t.w, -3.5, 2.5, 0.0f);
    npc_steps(&t, &s, 60);
    s.n[a].hl->conscious = CONS_UNCONSCIOUS;
    s.n[a].hl->dead = 1;
    player *ps[PHYS_MAX_PLAYERS] = {0};
    player_input ins[PHYS_MAX_PLAYERS] = {0};
    int n = npcs_bodies(&s, &t.ph, ps, ins, 0, PHYS_MAX_PLAYERS);
    CHECK(n == 2 && s.n[a].lp.on && s.n[a].lp.rd && !s.n[b].lp.on);
    int ka = ps[0] == &s.n[a].pl ? 0 : 1;
    CHECK(ins[ka].limp == 1 && ins[1 - ka].limp == 0);
    physics_step_players(&t.ph, ps, ins, n);
    npc_steps(&t, &s, 60 * 6);
    CHECK(s.n[a].lp.on && s.n[a].lp.rd->asleep);
    double at[SK_BONES][3] = {{0}};
    float rot[SK_BONES][4] = {{0}};
    ragdoll_bones(s.n[a].lp.rd, at, rot);
    CHECK(s.n[a].pl.pos.x == at[SK_PELVIS][0] && s.n[a].pl.pos.z == at[SK_PELVIS][2]);
    CHECK(!s.n[b].lp.on && s.n[b].pl.posture.kind == POSTURE_STAND);
    /* Brought back to life (the debug menu can), it is handed back lying
     * the way it fell. */
    float facing = 0.0f;
    int kind = ragdoll_lying(s.n[a].lp.rd, &facing);
    s.n[a].hl->dead = 0;
    npc_steps(&t, &s, 1);
    CHECK(!s.n[a].lp.on && s.n[a].pl.posture.kind == kind && s.n[a].pl.posture.facing == facing);
    npcs_remove(&s, a);
    CHECK(s.count == 1);
    npcs_free(&s);
    tw_free(&t);
}

/* Saved with the world and read back as they were; a removed body stays
 * gone, and a record that doesn't decode is skipped, not trusted. */
static void test_npc_save(void)
{
    char dir[400] = {0};
    CHECK(tmp_dir_make(dir, sizeof dir, "mc_npc_"));
    test_world t = {0};
    tw_init(&t);
    npcs s = {0}, back = {0};
    npcs_init(&s, 3);
    npcs_init(&back, 3);
    for (int i = 0; i < 3; i++) npcs_add(&s, &t.w, 2.0 * i + 0.5, 4.5, 0.25f * (float)i);
    health_injure(s.n[1].hl, health_debug_find("bleed"), -1);
    npc_steps(&t, &s, 30);
    save_db *db = save_db_open(dir);
    CHECK(db != NULL);
    if (!db) return;
    /* A world that never had any reads none. */
    CHECK(npcs_load(&back, db) == 0 && back.count == 0);
    save_batch b = {0};
    save_batch_init(&b);
    CHECK(npcs_save(&s, &b) == 0);
    save_db_submit(db, &b);
    CHECK(save_db_flush(db) == 0);
    CHECK(npcs_load(&back, db) == 3);
    for (int i = 0; i < 3; i++) {
        dvec3 a = back.n[i].pl.pos, w = s.n[i].pl.pos;
        CHECK(a.x == w.x && a.y == w.y && a.z == w.z && back.n[i].pl.yaw == s.n[i].pl.yaw);
        CHECK(back.n[i].hl->wound_count == s.n[i].hl->wound_count && back.n[i].hl->pain == s.n[i].hl->pain);
    }
    CHECK(back.n[1].hl->wound_count > 0);
    /* One removed: the leftover record past the count is not read. */
    npcs_remove(&s, 0);
    CHECK(npcs_save(&s, &b) == 0);
    save_db_submit(db, &b);
    CHECK(save_db_flush(db) == 0 && npcs_load(&back, db) == 2);
    /* A record that is not one is skipped; a header that is not one reads none. */
    CHECK(save_db_put_player(db, "npc:0", "junk", 4) == 0 && npcs_load(&back, db) == 1);
    CHECK(save_db_put_blob(db, "npcs", "NPC1\x09", 5) == 0 && npcs_load(&back, db) == 0);
    CHECK(save_db_put_blob(db, "npcs", "NPC2\x02", 5) == 0 && npcs_load(&back, db) == 0 && back.count == 0);
    CHECK(save_db_put_blob(db, "npcs", "NPC1", 4) == 0 && npcs_load(&back, db) == 0);
    save_batch_free(&b);
    save_db_close(db);
    npcs_free(&s);
    npcs_free(&back);
    tw_free(&t);
    char file[512] = {0};
    snprintf(file, sizeof file, "%s/world.db", dir);
    tmp_remove(file);
    tmp_remove(dir);
}

void test_npc_all(void)
{
    TEST_PART(test_npc_place);
    TEST_PART(test_npc_lives);
    TEST_PART(test_npc_limp);
    TEST_PART(test_npc_bodies);
    TEST_PART(test_npc_save);
}
