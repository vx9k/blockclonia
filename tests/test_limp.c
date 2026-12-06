/* A body gone limp (limp.c): it goes limp only when it should, falls the
 * way it was going, comes to rest on the ground and hands back to its
 * posture lying as it landed; dead, the ragdoll keeps it; moved away, the
 * ragdoll lets go; a hard landing hurts and a soft one doesn't; the drawn
 * figure takes the ragdoll's bones and eases back from them;
 * posture_land refuses what isn't lying; an awake body struck reacts
 * physically and comes back, and the girdle shares a raised arm's lift. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "avatar.h"
#include "gamemode.h"
#include "limp.h"
#include "mem.h"
#include "test_util.h"

#define PI_F 3.14159265358979323846f

/* A body standing on the flat test world at (0.5, 0.5), facing -z and
 * walking that way at speed m/s. */
static void walker(test_world *t, player *p, health **h, double speed)
{
    *p = (player){0};
    player_spawn(p, &t->w, 0.5, 0.5);
    p->vel = dv3(0.0, 0.0, -speed);
    p->on_ground = 1;
    *h = new_body(3);
}

/* Steps as the game does: the ragdoll first, then the physics, told
 * whether to leave the body alone. Returns the ticks until the ragdoll let
 * go, or -1 if it still holds the body after n. */
static int fall(test_world *t, player *p, health *h, limp *l, int n)
{
    for (int i = 0; i < n; i++) {
        player_input in = {0};
        in.down = health_awake(h) ? POSTURE_FREE : POSTURE_OUT;
        int was = l->on;
        in.limp = limp_step(l, p, h, &t->w);
        run_steps(t, p, &in, 1);
        if (was && !l->on) return i;
    }
    return -1;
}

static void test_limp_wanted(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.0);
    CHECK(!limp_wanted(&p, h));
    h->conscious = CONS_UNCONSCIOUS;
    CHECK(limp_wanted(&p, h));
    p.flying = 1;
    CHECK(!limp_wanted(&p, h));
    p.flying = 0;
    p.mode = MODE_CREATIVE;
    CHECK(!limp_wanted(&p, h));
    p.mode = MODE_SURVIVAL;
    h->conscious = CONS_ALERT;
    h->dead = 1;
    CHECK(limp_wanted(&p, h));
    mem_free(h);
    tw_free(&t);
}

/* Knocked out walking on, the body falls where it stood, comes to rest,
 * and its posture takes it back lying the way the ragdoll says, its
 * feet on the ground; it then stays down without the ragdoll starting
 * again. */
static void test_limp_out_cold(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 1.4);
    h->conscious = CONS_UNCONSCIOUS;
    limp l = {0};
    int ticks = fall(&t, &p, h, &l, 60 * 10);
    CHECK(ticks > 30 && l.rd && l.rd->asleep);
    float facing = 0.0f;
    int kind = ragdoll_lying(l.rd, &facing);
    CHECK(posture_lying(p.posture.kind) && posture_settled(&p.posture) && p.posture.fell);
    CHECK(p.posture.kind == kind && p.posture.facing == facing);
    CHECK(p.pos.y == (double)GROUND && fabs(p.pos.z - 0.5) < 1.5 && fabs(p.pos.x - 0.5) < 1.5);
    CHECK(fall(&t, &p, h, &l, 120) == -1 && !l.on && p.on_ground && posture_lying(p.posture.kind));
    limp_free(&l);
    CHECK(!l.rd && !l.on);
    mem_free(h);
    tw_free(&t);
}

/* Coming round while still falling, the body is handed back at once. */
static void test_limp_comes_round(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.0);
    h->conscious = CONS_UNCONSCIOUS;
    limp l = {0};
    CHECK(fall(&t, &p, h, &l, 10) == -1 && l.on);
    h->conscious = CONS_ALERT;
    /* ... and, awake, starts getting up from where it lies. */
    CHECK(fall(&t, &p, h, &l, 1) == 0 && posture_lying(p.posture.from) && !l.on);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
}

/* Dead, the ragdoll keeps the body asleep where it lies; and the figure
 * drawn from its bones is the ragdoll's shape, easing back to the
 * animated one over AVATAR_LIMP_EASE. */
static void test_limp_dead(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.8);
    h->dead = 1;
    limp l = {0};
    CHECK(fall(&t, &p, h, &l, 60 * 8) == -1 && l.on && l.rd->asleep);
    double at[SK_BONES][3] = {{0}};
    float rot[SK_BONES][4] = {{0}};
    ragdoll_bones(l.rd, at, rot);
    CHECK(fabs(p.pos.x - at[SK_PELVIS][0]) < 1e-9 && fabs(p.pos.z - at[SK_PELVIS][2]) < 1e-9);

    avatar_anim a = {0};
    avatar_pose still = {0}, limp_pose = {0}, half = {0};
    avatar_pose_get(&a, 0.0f, 0.0f, 0, &still);
    avatar_anim_limp(&a, l.rot, 0.016f);
    avatar_pose_get(&a, 0.0f, 0.0f, 0, &limp_pose);
    double worst = 0.0;
    for (int b = 0; b < SK_BONES; b++)
        for (int k = 0; k < 3; k++) {
            double want = at[b][k] - at[SK_PELVIS][k];
            double got = (double)(limp_pose.at[b][k] - limp_pose.at[SK_PELVIS][k]);
            worst = fmax(worst, fabs(got - want));
        }
    CHECK(worst < 2e-3);
    avatar_anim_limp(&a, NULL, 0.5f * AVATAR_LIMP_EASE);
    avatar_pose_get(&a, 0.0f, 0.0f, 0, &half);
    CHECK(fabsf(a.limp_w - 0.5f) < 1e-6f);
    /* Halfway, the head is between the two, and the figure still joined:
     * every bone at its parent's end. */
    float hd = half.at[SK_HEAD][1] - half.at[SK_PELVIS][1];
    float sd = still.at[SK_HEAD][1] - still.at[SK_PELVIS][1],
          ld = limp_pose.at[SK_HEAD][1] - limp_pose.at[SK_PELVIS][1];
    CHECK(hd > fminf(sd, ld) + 0.05f && hd < fmaxf(sd, ld) - 0.05f);
    for (int b = 1; b < SK_BONES; b++) {
        int par = avatar_bone_parent(b);
        float off[3] = {0};
        quat_apply(half.q[par], skel_bone(b)->at, off);
        for (int k = 0; k < 3; k++) CHECK(fabsf(half.at[par][k] + off[k] - half.at[b][k]) < 1e-4f);
    }
    avatar_anim_limp(&a, NULL, AVATAR_LIMP_EASE);
    avatar_pose_get(&a, 0.0f, 0.0f, 0, &half);
    CHECK(a.limp_w == 0.0f);
    for (int b = 0; b < SK_BONES; b++)
        for (int k = 0; k < 3; k++) CHECK(half.at[b][k] == still.at[b][k]);
    avatar_anim_limp(&a, NULL, NAN);
    CHECK(a.limp_w == 0.0f);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
}

/* Moved away from where the ragdoll lies (a respawn, a teleport), the body
 * is let go and its posture left as it was. */
static void test_limp_moved(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.0);
    h->dead = 1;
    limp l = {0};
    CHECK(fall(&t, &p, h, &l, 30) == -1 && l.on);
    p.pos.x += LIMP_TELEPORT + 1.0;
    posture was = p.posture;
    h->dead = 0;
    CHECK(limp_step(&l, &p, h, &t.w) == 0 && p.posture.kind == was.kind && p.posture.t == was.t);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
}

/* Dropped out cold from 12 m, the body is hurt where it strikes; let go
 * standing on the ground, it isn't. */
static void test_limp_hurts(void)
{
    test_world t = {0};
    tw_init(&t);
    const double heights[] = {0.0, 12.0};
    for (int k = 0; k < 2; k++) {
        player p = {0};
        health *h = NULL;
        walker(&t, &p, &h, 0.0);
        p.pos.y = p.prev_pos.y = (double)GROUND + heights[k];
        p.on_ground = k == 0;
        h->conscious = CONS_UNCONSCIOUS;
        h->hurt_flash = 0.0f;
        limp l = {0};
        fall(&t, &p, h, &l, 60 * 4);
        CHECK(k ? h->hurt_flash > 0.0f : h->hurt_flash == 0.0f);
        limp_free(&l);
        mem_free(h);
    }
    tw_free(&t);
}

/* Told the body is limp, physics leaves it where the ragdoll put it, even
 * in the air. */
static void test_limp_physics_lets_be(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    p.pos.y = p.prev_pos.y = (double)GROUND + 5.0;
    p.vel = dv3(1.0, -2.0, 0.0);
    p.sprinting = 1;
    player_input in = {.forward = 1.0f, .limp = 1};
    dvec3 at = p.pos;
    run_steps(&t, &p, &in, 30);
    CHECK(p.pos.x == at.x && p.pos.y == at.y && p.pos.z == at.z && p.vel.y == -2.0 && !p.sprinting);
    in.limp = 0;
    run_steps(&t, &p, &in, 1);
    CHECK(p.pos.y < at.y);
    tw_free(&t);
}

/* A landing that knocks the body out is heard and felt once: limp, the
 * body keeps no landing of its own, or the game would play it and jolt
 * the camera every frame until the ragdoll lets go. */
static void test_limp_no_landing(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    p.pos.y = p.prev_pos.y = (double)GROUND + 6.0;
    player_input in = {0};
    for (int i = 0; i < 120 && p.fall_speed == 0.0; i++) run_steps(&t, &p, &in, 1);
    CHECK(p.on_ground && p.fall_speed > 5.0);
    in.limp = 1;
    run_steps(&t, &p, &in, 1);
    CHECK(p.fall_speed == 0.0);
    tw_free(&t);
}

static void test_limp_posture_land(void)
{
    posture p = {.kind = POSTURE_STAND, .t = 0.2f, .dur = 1.0f, .crouch = 0.7f};
    posture_land(&p, POSTURE_LIE_SIDE_L, 1.25f);
    CHECK(p.kind == POSTURE_LIE_SIDE_L && p.from == POSTURE_LIE_SIDE_L && posture_settled(&p) && p.fell);
    CHECK(p.facing == 1.25f && p.crouch == 0.0f);
    posture_land(&p, POSTURE_SIT, NAN);
    CHECK(p.kind == POSTURE_LIE_BACK && p.facing == 0.0f);
}

/* The ragdoll weighs what the body does (75 kg when the model gives no
 * mass), and starts moving as the body was. */
static void test_limp_starts(void)
{
    test_world t = {0};
    tw_init(&t);
    const float kgs[] = {62.0f, 88.0f, 0.0f};
    for (int k = 0; k < 3; k++) {
        player p = {0};
        health *h = NULL;
        walker(&t, &p, &h, 1.4);
        h->base.mass = kgs[k];
        h->conscious = CONS_UNCONSCIOUS;
        limp l = {0};
        CHECK(limp_step(&l, &p, h, &t.w) == 1 && l.on && l.rd);
        if (!l.rd) {
            mem_free(h);
            continue;
        }
        CHECK(l.rd->kg == (kgs[k] > 0.0f ? kgs[k] : 75.0f));
        /* One step in, it still moves on as it walked. */
        CHECK(fabs(l.rd->v[2] + 1.4) < 0.1 && fabs(l.rd->v[0]) < 0.05);
        CHECK(fabs(p.vel.z + 1.4) < 0.1 && p.prev_pos.z != p.pos.z);
        /* The body goes where the pelvis is, its feet at the flesh's lowest
         * point. */
        double at[SK_BONES][3] = {{0}};
        float rot[SK_BONES][4] = {{0}};
        ragdoll_bones(l.rd, at, rot);
        CHECK(p.pos.x == at[SK_PELVIS][0] && p.pos.z == at[SK_PELVIS][2] && p.pos.y == ragdoll_low(l.rd));
        CHECK(fabs(at[SK_PELVIS][1] - ((double)GROUND + (double)SK_HIP_Y)) < 0.05);
        limp_free(&l);
        mem_free(h);
    }
    tw_free(&t);
}

/* Sitting when it passes out, the body starts from the sitting shape, its
 * pelvis lower than standing. */
static void test_limp_from_sitting(void)
{
    test_world t = {0};
    tw_init(&t);
    double pelvis[2] = {0};
    for (int sit = 0; sit < 2; sit++) {
        player p = {0};
        health *h = NULL;
        walker(&t, &p, &h, 0.0);
        if (sit) p.posture = (posture){.kind = POSTURE_SIT, .from = POSTURE_SIT};
        h->conscious = CONS_UNCONSCIOUS;
        limp l = {0};
        CHECK(limp_step(&l, &p, h, &t.w) == 1);
        pelvis[sit] = l.rd->root[1];
        limp_free(&l);
        mem_free(h);
    }
    CHECK(pelvis[1] < pelvis[0] - 0.2);
    tw_free(&t);
}

/* Already lying still, an unconscious body has nowhere to fall: the
 * ragdoll isn't even made. */
static void test_limp_lying_still(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.0);
    posture_land(&p.posture, POSTURE_LIE_FRONT, 0.5f);
    h->conscious = CONS_UNCONSCIOUS;
    limp l = {0};
    CHECK(limp_wanted(&p, h) && limp_step(&l, &p, h, &t.w) == 0 && !l.rd && !l.on);
    /* A lying body that hasn't settled yet still falls. */
    p.posture.t = 0.0f;
    p.posture.dur = 1.0f;
    p.posture.from = POSTURE_STAND;
    CHECK(limp_step(&l, &p, h, &t.w) == 1 && l.rd);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
}

/* Taken flying or out of a mode with a body, the ragdoll lets go at once
 * and leaves the posture as it was. */
static void test_limp_lets_go(void)
{
    test_world t = {0};
    tw_init(&t);
    for (int k = 0; k < 2; k++) {
        player p = {0};
        health *h = NULL;
        walker(&t, &p, &h, 0.0);
        h->dead = 1;
        limp l = {0};
        CHECK(fall(&t, &p, h, &l, 20) == -1 && l.on);
        if (k) p.flying = 1;
        else p.mode = MODE_CREATIVE;
        posture was = p.posture;
        dvec3 at = p.pos;
        CHECK(limp_step(&l, &p, h, &t.w) == 0 && !l.on);
        CHECK(p.posture.kind == was.kind && p.posture.t == was.t && p.pos.x == at.x && p.pos.y == at.y);
        limp_free(&l);
        mem_free(h);
    }
    tw_free(&t);
}

/* Struck hard, the parts that hit are hurt as parts: a limb loses
 * integrity, the trunk and head go through their own injuries. A soft
 * landing leaves every part whole. */
static void test_limp_parts(void)
{
    test_world t = {0};
    tw_init(&t);
    const double heights[] = {0.0, 20.0};
    for (int k = 0; k < 2; k++) {
        player p = {0};
        health *h = NULL;
        walker(&t, &p, &h, 0.0);
        p.pos.y = p.prev_pos.y = (double)GROUND + heights[k];
        p.on_ground = k == 0;
        h->conscious = CONS_UNCONSCIOUS;
        limp l = {0};
        fall(&t, &p, h, &l, 60 * 4);
        float least = 1.0f;
        for (int b = BP_LARM; b < BP_COUNT; b++) least = fminf(least, h->part[b].integrity); /* the limbs */
        CHECK(k ? least < 1.0f : least == 1.0f);
        limp_free(&l);
        mem_free(h);
    }
    tw_free(&t);
}

/* Where the head is against the feet, from the ragdoll. */
static void head_of(const limp *l, double out[3])
{
    double at[SK_BONES][3] = {{0}};
    float rot[SK_BONES][4] = {{0}};
    ragdoll_bones(l->rd, at, rot);
    for (int k = 0; k < 3; k++) out[k] = at[SK_HEAD][k];
}

/* A blow on an awake standing body: its figure goes physical, the head
 * rocks back the way it was struck and comes back, the body stays on its
 * feet and in the player's hands, and the animation has it again after
 * LIMP_REACT_S. A harder blow moves it further. */
static double blow(float ns, int *steps, int *limp_steps)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.0);
    limp l = {0};
    fall(&t, &p, h, &l, 10);
    CHECK(!l.on);
    const float j[3] = {0.0f, 0.0f, ns}; /* from the front, toward +z */
    limp_push(&l, BP_CHEST, j);
    double worst = 0.0, start = 0.0, end = 0.0;
    *steps = *limp_steps = 0;
    for (int i = 0; i < 90; i++) {
        player_input in = {0};
        in.limp = limp_step(&l, &p, h, &t.w);
        *limp_steps += in.limp;
        if (l.on) {
            double hd[3] = {0};
            head_of(&l, hd);
            double back = hd[2] - p.pos.z;
            if (*steps == 0) start = back;
            worst = fmax(worst, back - start);
            end = back - start;
            (*steps)++;
        }
        run_steps(&t, &p, &in, 1);
    }
    CHECK(!l.on && l.react == 0.0f && l.push[2] == 0.0f);
    CHECK(fabs(end) < 0.5 * worst + 0.01);  /* on its way back when the animation took over */
    CHECK(p.posture.kind == POSTURE_STAND && p.on_ground && fabs(p.pos.z - 0.5) < 0.05);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
    return worst;
}

static void test_limp_blow(void)
{
    int steps = 0, limp_steps = 0;
    double small = blow(10.0f, &steps, &limp_steps);
    CHECK(abs(steps - (int)lroundf(LIMP_REACT_S * (float)PHYS_HZ)) <= 1 && limp_steps == 0);
    double big = blow(40.0f, &steps, &limp_steps);
    CHECK(small > 0.01 && big > 2.0 * small && big < 0.4);
}

/* Blows the body can't react to: a dead one keeps lying still, and one
 * out cold that has settled takes none; one knocked out while reacting
 * goes limp from where it is. */
static void test_limp_blow_not(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 1.0);
    h->conscious = CONS_UNCONSCIOUS;
    limp l = {0};
    CHECK(fall(&t, &p, h, &l, 60 * 10) > 0 && !l.on);
    const float j[3] = {10.0f, 0.0f, 0.0f};
    limp_push(&l, BP_HEAD, j);
    player_input in = {0};
    CHECK(limp_step(&l, &p, h, &t.w) == 0 && !l.on && l.react == 0.0f && l.push[0] == 0.0f);
    /* Knocked out by the blow: limp at once, the pins let go. */
    h->conscious = CONS_ALERT;
    p.posture = (posture){0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    CHECK(limp_step(&l, &p, h, &t.w) == 0);
    limp_push(&l, BP_HEAD, j);
    in.limp = limp_step(&l, &p, h, &t.w);
    CHECK(l.on && l.react > 0.0f && in.limp == 0 && l.rd->pin_k > 0.0);
    h->conscious = CONS_UNCONSCIOUS;
    in.limp = limp_step(&l, &p, h, &t.w);
    CHECK(l.on && l.react == 0.0f && in.limp == 1 && l.rd->pin_k == 0.0 && l.rd->kp[0] == 0.0);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
}

/* The girdle takes a third of an arm's lift past 30 degrees and leaves the
 * arm pointing where it did; an arm at the side moves no girdle. */
static void test_limp_rhythm(void)
{
    float rot[SK_BONES][4] = {{0}};
    for (int b = 0; b < SK_BONES; b++) rot[b][3] = 1.0f;
    /* The right arm raised 120 degrees forward, the left hanging. */
    float a = 120.0f * PI_F / 180.0f;
    rot[SK_SHOULDER_R][0] = sinf(0.5f * a);
    rot[SK_SHOULDER_R][3] = cosf(0.5f * a);
    float before[4] = {0};
    memcpy(before, rot[SK_SHOULDER_R], sizeof before);
    limp_rhythm(rot);
    float up = 2.0f * atan2f(rot[SK_SCAPULA_R][2], rot[SK_SCAPULA_R][3]) * 180.0f / PI_F;
    CHECK(fabsf(up - 30.0f) < 0.5f && rot[SK_SCAPULA_R][0] == 0.0f && rot[SK_SCAPULA_R][1] == 0.0f);
    for (int k = 0; k < 4; k++) CHECK(before[k] == rot[SK_SHOULDER_R][k]);
    CHECK(rot[SK_SCAPULA_L][2] == 0.0f && rot[SK_SCAPULA_L][3] == 1.0f);
    /* Raised past what the girdle can take: it stops at the end of its range. */
    a = 179.0f * PI_F / 180.0f;
    rot[SK_SHOULDER_L][0] = sinf(0.5f * a);
    rot[SK_SHOULDER_L][3] = cosf(0.5f * a);
    limp_rhythm(rot);
    float lo[3] = {0}, hi[3] = {0};
    skel_limits(SK_SCAPULA_L, lo, hi);
    float down = 2.0f * atan2f(rot[SK_SCAPULA_L][2], rot[SK_SCAPULA_L][3]) * 180.0f / PI_F;
    CHECK(down < 0.0f && down >= lo[2] - 0.01f && down < -40.0f);
}

/* Where every bone is relative to the pelvis, from the ragdoll. */
static void bones_of(const limp *l, double out[SK_BONES][3])
{
    float rot[SK_BONES][4] = {{0}};
    ragdoll_bones(l->rd, out, rot);
    for (int b = SK_BONES - 1; b >= 0; b--)
        for (int k = 0; k < 3; k++) out[b][k] -= out[SK_PELVIS][k];
}

/* A blow lands on the part it struck: the head, either arm or either leg
 * moves furthest the way it was pushed of all five. */
static void test_limp_blow_parts(void)
{
    static const struct {
        int part, bone;
    } PARTS[] = {{BP_HEAD, SK_HEAD},
                 {BP_RARM, SK_SHOULDER_R + 1},
                 {BP_LARM, SK_SHOULDER_L + 1},
                 {BP_RLEG, SK_HIP_R + 1},
                 {BP_LLEG, SK_HIP_L + 1}};
    test_world t = {0};
    tw_init(&t);
    for (unsigned k = 0; k < sizeof PARTS / sizeof PARTS[0]; k++) {
        player p = {0};
        health *h = NULL;
        walker(&t, &p, &h, 0.0);
        limp l = {0};
        fall(&t, &p, h, &l, 10);
        const float j[3] = {0.0f, 0.0f, 20.0f};
        limp_push(&l, PARTS[k].part, j);
        double first[SK_BONES][3] = {{0}}, now[SK_BONES][3] = {{0}};
        for (int i = 0; i < 8; i++) {
            player_input in = {0};
            in.limp = limp_step(&l, &p, h, &t.w);
            if (i == 0) bones_of(&l, first);
            run_steps(&t, &p, &in, 1);
        }
        CHECK(l.on);
        bones_of(&l, now);
        int most = 0;
        double far = -1.0;
        for (unsigned b = 0; b < sizeof PARTS / sizeof PARTS[0]; b++) {
            double d = now[PARTS[b].bone][2] - first[PARTS[b].bone][2];
            if (d > far) {
                far = d;
                most = (int)b;
            }
        }
        if (most != (int)k) printf("  limp: a blow on part %d moved bone %d most\n", PARTS[k].part, PARTS[most].bone);
        CHECK(most == (int)k && far > 0.005);
        limp_free(&l);
        mem_free(h);
    }
    tw_free(&t);
}

/* A body that isn't simulated (creative) or is flying takes a blow
 * without its figure moving, and the blow isn't kept for later. */
static void test_limp_blow_unsimulated(void)
{
    test_world t = {0};
    tw_init(&t);
    for (int k = 0; k < 2; k++) {
        player p = {0};
        health *h = NULL;
        walker(&t, &p, &h, 0.0);
        if (k == 0) p.mode = MODE_CREATIVE;
        else p.flying = 1;
        limp l = {0};
        const float j[3] = {0.0f, 0.0f, 20.0f};
        limp_push(&l, BP_CHEST, j);
        CHECK(limp_step(&l, &p, h, &t.w) == 0);
        CHECK(!l.on && l.react == 0.0f && l.push[2] == 0.0f && l.rd == NULL);
        limp_free(&l);
        mem_free(h);
    }
    tw_free(&t);
}

/* A second blow while the body still reacts to the first holds the
 * figure physical for LIMP_REACT_S from then; blows add up. */
static void test_limp_blow_again(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.0);
    limp l = {0};
    const float j[3] = {0.0f, 0.0f, 5.0f};
    limp_push(&l, BP_CHEST, j);
    limp_push(&l, BP_CHEST, j);
    CHECK(l.push[2] == 10.0f && l.push_part == BP_CHEST);
    int steps = 0;
    for (int i = 0; i < 120; i++) {
        player_input in = {0};
        if (i == 20) limp_push(&l, BP_HEAD, j);
        in.limp = limp_step(&l, &p, h, &t.w);
        steps += l.on;
        CHECK(in.limp == 0);
        run_steps(&t, &p, &in, 1);
    }
    int once = (int)lroundf(LIMP_REACT_S * (float)PHYS_HZ);
    CHECK(abs(steps - (20 + once)) <= 1 && !l.on);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
}

/* A blow on a body already falling limp shoves the falling body: it lands
 * further the way it was pushed than one left alone. */
static double shoved(float ns)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    health *h = NULL;
    walker(&t, &p, &h, 0.0);
    h->conscious = CONS_UNCONSCIOUS;
    limp l = {0};
    fall(&t, &p, h, &l, 3);
    CHECK(l.on);
    const float j[3] = {ns, 0.0f, 0.0f};
    limp_push(&l, BP_CHEST, j);
    fall(&t, &p, h, &l, 60 * 3);
    double x = p.pos.x;
    CHECK(l.react == 0.0f && l.push[0] == 0.0f && l.rd->kp[0] == 0.0 && l.rd->pin_k == 0.0);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
    return x;
}

static void test_limp_blow_falling(void)
{
    double still = shoved(0.0f), pushed = shoved(60.0f);
    CHECK(pushed > still + 0.1);
}

void test_limp_all(void)
{
    test_limp_wanted();
    test_limp_out_cold();
    test_limp_comes_round();
    test_limp_dead();
    test_limp_moved();
    test_limp_hurts();
    test_limp_physics_lets_be();
    test_limp_no_landing();
    test_limp_posture_land();
    test_limp_starts();
    test_limp_from_sitting();
    test_limp_lying_still();
    test_limp_lets_go();
    test_limp_parts();
    test_limp_blow();
    test_limp_blow_not();
    test_limp_rhythm();
    test_limp_blow_parts();
    test_limp_blow_unsimulated();
    test_limp_blow_again();
    test_limp_blow_falling();
}
