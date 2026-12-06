/* The passive ragdoll (ragdoll.c): its links follow the skeleton, it takes
 * over a pose exactly, falls as a body falls, keeps its energy when nothing
 * takes it away, lands and comes to rest the way it leaned, holds its
 * joints near their ranges and replays exactly; its drive, pins and
 * pushes do what the muscles and blows ask of them. */
#include <math.h>
#include <string.h>

#include "mem.h"
#include "physics.h"
#include "posture.h"
#include "ragdoll.h"
#include "test_util.h"
#include "world.h"

#define PI_D 3.14159265358979323846
#define G_TEST GRAVITY

static void quat_of(double x, double y, double z, double w, float out[4])
{
    double l = sqrt(x * x + y * y + z * z + w * w);
    out[0] = (float)(x / l);
    out[1] = (float)(y / l);
    out[2] = (float)(z / l);
    out[3] = (float)(w / l);
}

/* a then b, as quaternions (x, y, z, w). */
static void qmul(const float a[4], const float b[4], float out[4])
{
    float o[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                  a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
                  a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    memcpy(out, o, sizeof o);
}

static void axis_quat(int axis, double angle, float out[4])
{
    double v[3] = {0};
    v[axis] = sin(0.5 * angle);
    quat_of(v[0], v[1], v[2], cos(0.5 * angle), out);
}

/* The world turn of every bone for joint angles (radians, x then y then
 * z about each bone's own axes) under a pelvis turned by root. */
static void pose_of(const float root[4], const double ang[SK_BONES][3], float rot[SK_BONES][4])
{
    memcpy(rot[SK_PELVIS], root, sizeof(float[4]));
    for (int b = 1; b < SK_BONES; b++) {
        float q[4] = {0}, t[4] = {0};
        memcpy(q, rot[skel_bone(b)->parent], sizeof q);
        for (int a = 0; a < 3; a++) {
            axis_quat(a, ang[b][a], t);
            qmul(q, t, q);
        }
        memcpy(rot[b], q, sizeof q);
    }
}

/* A body standing at x = z = 0.5 on the flat test world, its pelvis tipped
 * by lean radians about its x (forward is negative) and, about y, turned
 * by yaw; moving at speed m/s the way it faces. */
static void stand(ragdoll *r, double lean, double yaw, double speed)
{
    ragdoll_init(r, 75.0f);
    float root[4] = {0}, tip[4] = {0}, rot[SK_BONES][4] = {{0}};
    axis_quat(1, -yaw, root); /* the game's yaw turns -z toward +x */
    axis_quat(0, lean, tip);
    qmul(root, tip, root);
    double ang[SK_BONES][3] = {{0}};
    pose_of(root, ang, rot);
    const double at[3] = {0.5, GROUND + (double)SK_HIP_Y + 0.005, 0.5};
    const float vel[3] = {(float)(speed * sin(yaw)), 0.0f, (float)(-speed * cos(yaw))};
    ragdoll_start(r, at, rot, vel);
}

static void run(ragdoll *r, const world *w, double seconds)
{
    for (int i = 0; i < (int)lround(seconds * PHYS_HZ); i++) ragdoll_step(r, w, PHYS_DT);
}

/* One link per joint axis, each after its parent, with the bone carried
 * on its last; and contact points on every flesh box. */
static void test_ragdoll_layout(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    int axes = 0;
    for (int b = 1; b < SK_BONES; b++) {
        int a = skel_bone(b)->axes;
        axes += (a & SK_X ? 1 : 0) + (a & SK_Y ? 1 : 0) + (a & SK_Z ? 1 : 0);
        CHECK(r->bone[r->last[b]] == b);
    }
    CHECK(r->links == axes && axes == 53);
    for (int i = 0; i < r->links; i++) {
        CHECK(r->parent[i] < i);
        CHECK(r->lo[i] < r->hi[i] && r->edge[i] > 0.0 && r->drag[i] > 0.0 && r->rotor[i] > 0.0);
    }
    CHECK(r->points > 8 * SK_FLESH && r->points <= RAG_POINTS);
    /* The hip holds more than the finger tips. */
    CHECK(r->edge[r->last[SK_HIP_R]] > 100.0 * r->edge[r->last[SK_SHOULDER_R + 5]]);
    mem_free(r);
}

/* Started from a pose, it hands the same pose back: every bone turned as
 * it was and every joint where its parent's turn puts it. */
static void test_ragdoll_takes_pose(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 70.0f);
    double ang[SK_BONES][3] = {{0}};
    uint32_t s = 7;
    for (int b = 1; b < SK_BONES; b++) {
        float lo[3] = {0}, hi[3] = {0};
        skel_limits(b, lo, hi);
        for (int a = 0; a < 3; a++) {
            s = s * 1664525u + 1013904223u;
            float t = (float)(s >> 8) / 16777216.0f;
            ang[b][a] = (double)(lo[a] + (hi[a] - lo[a]) * t) * PI_D / 180.0;
        }
    }
    float root[4] = {0}, rot[SK_BONES][4] = {{0}};
    quat_of(0.2, 0.9, -0.1, 0.4, root);
    pose_of(root, ang, rot);
    const double at[3] = {3.0, 40.0, -2.0};
    const float vel[3] = {1.0f, 0.0f, 0.0f};
    ragdoll_start(r, at, rot, vel);
    double back_at[SK_BONES][3] = {{0}};
    float back[SK_BONES][4] = {{0}};
    ragdoll_bones(r, back_at, back);
    float worst = 0.0f;
    for (int b = 0; b < SK_BONES; b++) {
        float d = fabsf(back[b][0] * rot[b][0] + back[b][1] * rot[b][1] + back[b][2] * rot[b][2] +
                        back[b][3] * rot[b][3]);
        worst = fmaxf(worst, 1.0f - d);
    }
    CHECK(worst < 1e-5f);
    CHECK(back_at[SK_PELVIS][0] == 3.0 && back_at[SK_PELVIS][1] == 40.0);
    /* The head sits a neck and a chest above the pelvis, wherever that
     * is turned: the trunk's length is kept. */
    double d = 0.0;
    for (int k = 0; k < 3; k++)
        d += (back_at[SK_NECK][k] - back_at[SK_PELVIS][k]) * (back_at[SK_NECK][k] - back_at[SK_PELVIS][k]);
    float neck[3] = {0}, pelvis[3] = {0};
    skel_rest(SK_NECK, neck);
    skel_rest(SK_PELVIS, pelvis);
    CHECK(sqrt(d) < (double)(neck[1] - pelvis[1]) + 1e-4);
    double p[3] = {0};
    ragdoll_momentum(r, p);
    CHECK(fabs(p[0] - 70.0) < 1e-3 && fabs(p[1]) < 1e-6);
    mem_free(r);
}

/* In the air it falls at g, whatever its limbs do, and keeps its
 * sideways momentum. */
static void test_ragdoll_free_fall(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 80.0f);
    for (int i = 0; i < r->links; i++) r->qd[i] = 0.5 * sin((double)i);
    r->root[1] = GROUND + 60.0;
    r->v[0] = 2.0;
    double c0[3] = {0}, c1[3] = {0}, p0[3] = {0}, p1[3] = {0};
    ragdoll_com(r, c0);
    ragdoll_momentum(r, p0);
    run(r, &t.w, 1.0);
    ragdoll_com(r, c1);
    ragdoll_momentum(r, p1);
    CHECK(fabs((c0[1] - c1[1]) - 0.5 * G_TEST * 1.0) < 0.01);
    CHECK(fabs(p1[0] - p0[0]) < 1e-4 * fabs(p0[0]) && fabs(p1[2] - p0[2]) < 0.01);
    CHECK(fabs(p1[1] - (p0[1] - 80.0 * G_TEST)) < 0.05);
    CHECK(r->touching == 0);
    mem_free(r);
    tw_free(&t);
}

/* With nothing to take energy away (no damping, no tissue at the ends of
 * the ranges, nothing to hit), a leg swinging from the hip keeps its
 * energy; a body tumbling with every joint turning loses a little to the
 * integrator, never gains any, and loses ten times less at a tenth of the
 * step. */
static double tumble(ragdoll *r, const world *w, int swing, int div)
{
    ragdoll_init(r, 75.0f);
    r->damp = 0.0;
    r->no_limits = 1;
    r->root[1] = GROUND + 80.0;
    if (swing) {
        r->g = 0.0;
        r->qd[r->last[SK_HIP_R] - 2] = 2.0; /* the hip's x: a kick */
    } else {
        for (int i = 0; i < r->links; i++) r->qd[i] = 2.0 * sin(3.0 * (double)i);
        r->w[1] = 1.0;
    }
    double e0 = ragdoll_energy(r), most = e0;
    for (int i = 0; i < 30 * div; i++) {
        ragdoll_step(r, w, PHYS_DT / div);
        most = fmax(most, ragdoll_energy(r));
    }
    CHECK(most < e0 + 0.01);
    return e0 - ragdoll_energy(r);
}

static void test_ragdoll_energy(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    double swing = tumble(r, &t.w, 1, 1), kick = ragdoll_energy(r);
    CHECK(kick > 1.0 && fabs(swing) < 0.005 * kick);
    double coarse = tumble(r, &t.w, 0, 1), fine = tumble(r, &t.w, 0, 10);
    CHECK(coarse > 0.0 && fine > 0.0 && fine < 0.15 * coarse);
    mem_free(r);
    tw_free(&t);
}

/* Gone limp walking on, leaning into it, a body falls the way it was
 * going; stepping back, it goes down backward. Either way it comes to rest
 * lying on the ground, not in it, falls asleep, and its joints stay within
 * some 10 degrees of their ranges. */
static void test_ragdoll_falls(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    const double leans[] = {-0.2, 0.2}, speeds[] = {1.4, -0.8}, yaw = 0.3;
    for (int k = 0; k < 2; k++) {
        stand(r, leans[k], yaw, speeds[k]);
        run(r, &t.w, 6.0);
        float facing = 0.0f;
        int kind = ragdoll_lying(r, &facing);
        double low = ragdoll_low(r), at[SK_BONES][3] = {{0}};
        float rot[SK_BONES][4] = {{0}};
        ragdoll_bones(r, at, rot);
        double ahead = (at[SK_HEAD][0] - 0.5) * sin(yaw) - (at[SK_HEAD][2] - 0.5) * cos(yaw);
        CHECK(posture_lying(kind) && r->asleep);
        CHECK(speeds[k] > 0.0 ? ahead > 0.8 : ahead < 0.0);
        CHECK(low > GROUND - 0.015 && low < GROUND + 0.03);
        CHECK(at[SK_HEAD][1] < GROUND + 0.4 && at[SK_PELVIS][1] < GROUND + 0.4);
        double worst = 0.0;
        int who = 0;
        for (int i = 0; i < r->links; i++) {
            double past = fmax(r->lo[i] - r->q[i], r->q[i] - r->hi[i]);
            if (past > worst) {
                worst = past;
                who = i;
            }
        }
        if (worst > 10.0 * PI_D / 180.0)
            printf("  ragdoll: bone %d axis %d %.1f degrees past its range\n", r->bone[who], r->axis[who],
                   worst * 180.0 / PI_D);
        CHECK(worst < 10.0 * PI_D / 180.0);
    }
    mem_free(r);
    tw_free(&t);
}

/* Laid flat face down, face up or on a side, it says so, and which way
 * its head points. */
static void test_ragdoll_lying(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    const struct {
        double tip, roll;
        int kind;
    } cases[] = {{-PI_D / 2.0, 0.0, POSTURE_LIE_FRONT},
                 {PI_D / 2.0, 0.0, POSTURE_LIE_BACK},
                 {-PI_D / 2.0, PI_D / 2.0, POSTURE_LIE_SIDE_R}, /* rolled onto its right */
                 {-PI_D / 2.0, -PI_D / 2.0, POSTURE_LIE_SIDE_L}};
    for (int c = 0; c < 4; c++)
        for (int y = 0; y < 4; y++) {
            double yaw = 1.5 * (double)y;
            ragdoll_init(r, 75.0f);
            float root[4] = {0}, tip[4] = {0}, roll[4] = {0}, rot[SK_BONES][4] = {{0}};
            axis_quat(1, -yaw, root);
            axis_quat(0, cases[c].tip, tip);
            axis_quat(1, cases[c].roll, roll);
            qmul(root, tip, root);
            qmul(root, roll, root);
            double ang[SK_BONES][3] = {{0}};
            pose_of(root, ang, rot);
            const double at[3] = {0.0, 20.0, 0.0};
            const float still[3] = {0};
            ragdoll_start(r, at, rot, still);
            float facing = 0.0f;
            CHECK(ragdoll_lying(r, &facing) == cases[c].kind);
            /* Face down, the head points the way the body faced; on its
             * back, the other way. */
            double want = cases[c].tip < 0.0 ? yaw : yaw + PI_D;
            CHECK(fabs(remainder((double)facing - want, 2.0 * PI_D)) < 1e-3);
        }
    mem_free(r);
}

/* The same start gives the same fall to the bit. */
static void test_ragdoll_replay(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *a = mem_alloc(sizeof *a), *b = mem_alloc(sizeof *b);
    stand(a, -0.1, 1.0, 0.5);
    stand(b, -0.1, 1.0, 0.5);
    run(a, &t.w, 2.0);
    run(b, &t.w, 2.0);
    int same = 1;
    for (int i = 0; i < a->links; i++) same &= a->q[i] == b->q[i] && a->qd[i] == b->qd[i];
    for (int k = 0; k < 3; k++) same &= a->root[k] == b->root[k] && a->v[k] == b->v[k];
    CHECK(same);
    mem_free(a);
    mem_free(b);
    tw_free(&t);
}

/* Dropped flat from a metre, the landing's impulse is about the body's
 * momentum at impact, and it is the bones underneath that take it. */
static void test_ragdoll_impact(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, -PI_D / 2.0, 0.0, 0.0); /* face down, level */
    r->root[1] = GROUND + 1.15;
    double total = 0.0;
    float hardest[SK_BONES] = {0}, struck[SK_BONES] = {0};
    for (int i = 0; i < 90; i++) {
        ragdoll_step(r, &t.w, PHYS_DT);
        for (int b = 0; b < SK_BONES; b++) {
            total += (double)r->impulse[b];
            hardest[b] = fmaxf(hardest[b], r->hit[b]);
            struck[b] = fmaxf(struck[b], r->strike[b]);
        }
    }
    double hit_v = sqrt(2.0 * G_TEST * 1.0), weight = 75.0 * G_TEST * 0.75;
    CHECK(total > 0.8 * 75.0 * hit_v && total < 2.0 * 75.0 * hit_v + weight);
    CHECK(hardest[SK_CHEST] > 500.0f && hardest[SK_CHEST] > hardest[SK_SHOULDER_R + 5]);
    /* It strikes at the speed it fell to; lying there after, the weight
     * it rests on strikes nothing. */
    CHECK(fabs((double)struck[SK_CHEST] - hit_v) < 0.15 * hit_v);
    for (int b = 0; b < SK_BONES; b++) CHECK(r->strike[b] == 0.0f);
    /* Standing (5 mm up), the feet carry the body without striking the
     * ground harder than that drop. */
    stand(r, 0.0, 0.0, 0.0);
    float foot = 0.0f;
    for (int i = 0; i < 6; i++) {
        ragdoll_step(r, &t.w, PHYS_DT);
        foot = fmaxf(foot, r->strike[SK_HIP_R + 2]);
    }
    CHECK(r->impulse[SK_HIP_R + 2] > 0.0f && foot < 1.0f);
    mem_free(r);
    tw_free(&t);
}

/* Asleep on the ground, it wakes and falls again when the ground under it
 * is dug away. */
static void test_ragdoll_wakes(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, -PI_D / 2.0, 0.0, 0.0);
    run(r, &t.w, 4.0);
    CHECK(r->asleep);
    double before = ragdoll_low(r);
    for (int x = -2; x <= 3; x++)
        for (int z = -2; z <= 3; z++)
            for (int y = GROUND - 3; y < GROUND; y++) world_set(&t.w, x, y, z, B_AIR, 0);
    run(r, &t.w, 2.0);
    CHECK(!r->asleep || ragdoll_low(r) < before - 2.0);
    CHECK(ragdoll_low(r) < before - 2.5);
    mem_free(r);
    tw_free(&t);
}

/* v turned by the quaternion q (x, y, z, w). */
static void qrot(const float q[4], const double v[3], double out[3])
{
    double x = (double)q[0], y = (double)q[1], z = (double)q[2], w = (double)q[3];
    const double t[3] = {2.0 * (y * v[2] - z * v[1]), 2.0 * (z * v[0] - x * v[2]), 2.0 * (x * v[1] - y * v[0])};
    out[0] = v[0] + w * t[0] + (y * t[2] - z * t[1]);
    out[1] = v[1] + w * t[1] + (z * t[0] - x * t[2]);
    out[2] = v[2] + w * t[2] + (x * t[1] - y * t[0]);
}

/* How far the deepest contact point is inside a solid block (0 if none
 * is): the distance to the nearest face of the block it is in. */
static double deepest(const ragdoll *r, const world *w)
{
    double at[SK_BONES][3] = {{0}};
    float rot[SK_BONES][4] = {{0}};
    ragdoll_bones(r, at, rot);
    double worst = 0.0;
    for (int i = 0; i < r->points; i++) {
        double p[3] = {0};
        qrot(rot[r->pt_bone[i]], r->pt[i], p);
        for (int k = 0; k < 3; k++) p[k] += at[r->pt_bone[i]][k];
        int bx = (int)floor(p[0]), by = (int)floor(p[1]), bz = (int)floor(p[2]);
        if (!block_solid(world_get(w, bx, by, bz))) continue;
        double d = 1.0;
        for (int k = 0; k < 3; k++) {
            double f = p[k] - floor(p[k]);
            d = fmin(d, fmin(f, 1.0 - f));
        }
        worst = fmax(worst, d);
    }
    return worst;
}

/* Every body's mass is shared out whole: over its bones, and over each
 * bone's contact points, each a 50 Hz spring critically damped. */
static void test_ragdoll_mass(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    const float kgs[] = {60.0f, 75.0f, 90.0f};
    for (int k = 0; k < 3; k++) {
        ragdoll_init(r, kgs[k]);
        double total = 0.0, on[SK_BONES] = {0};
        for (int b = 0; b < SK_BONES; b++) total += (double)r->mass[b].mass;
        CHECK(fabs(total - (double)kgs[k]) < 1e-3 * (double)kgs[k] && r->kg == kgs[k]);
        for (int i = 0; i < r->points; i++) {
            on[r->pt_bone[i]] += r->pt_m[i];
            double om = 2.0 * PI_D * 50.0;
            CHECK(fabs(r->pt_k[i] - r->pt_m[i] * om * om) < 1e-9 * r->pt_k[i]);
            CHECK(fabs(r->pt_c[i] - 2.0 * r->pt_m[i] * om) < 1e-9 * r->pt_c[i]);
        }
        for (int b = 0; b < SK_BONES; b++) CHECK(on[b] == 0.0 || fabs(on[b] - (double)r->mass[b].mass) < 1e-6 * on[b]);
        /* Every bone with flesh has points to land on. */
        for (int i = 0; i < SK_FLESH; i++) CHECK(on[skel_flesh(i)->bone] > 0.0);
    }
    /* A heavier body is held harder at its joints. */
    ragdoll_init(r, 60.0f);
    double light = r->edge[r->last[SK_HIP_R]];
    ragdoll_init(r, 90.0f);
    CHECK(r->edge[r->last[SK_HIP_R]] > 1.3 * light);
    mem_free(r);
}

/* However it tumbles and lands, the bones stay joined: each joint where
 * its parent's turn carries it. */
static void test_ragdoll_joined(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, -0.4, 0.7, 2.0);
    for (int i = 0; i < r->links; i++) r->qd[i] = 3.0 * sin(5.0 * (double)i);
    double worst = 0.0;
    for (int step = 0; step < 90; step++) {
        ragdoll_step(r, &t.w, PHYS_DT);
        double at[SK_BONES][3] = {{0}};
        float rot[SK_BONES][4] = {{0}};
        ragdoll_bones(r, at, rot);
        for (int b = 1; b < SK_BONES; b++) {
            int par = skel_bone(b)->parent;
            const double off[3] = {(double)skel_bone(b)->at[0], (double)skel_bone(b)->at[1],
                                   (double)skel_bone(b)->at[2]};
            double o[3] = {0};
            qrot(rot[par], off, o);
            for (int k = 0; k < 3; k++) worst = fmax(worst, fabs(at[par][k] + o[k] - at[b][k]));
        }
        for (int b = 0; b < SK_BONES; b++) {
            double n = 0.0;
            for (int k = 0; k < 4; k++) n += (double)rot[b][k] * (double)rot[b][k];
            CHECK(fabs(n - 1.0) < 1e-5);
        }
    }
    CHECK(worst < 1e-5);
    mem_free(r);
    tw_free(&t);
}

/* Weightless and touching nothing, its momentum carries its centre of
 * mass in a straight line, whatever the limbs do. */
static void test_ragdoll_momentum(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, 0.3, 0.0, 1.2);
    r->g = 0.0;
    r->root[1] = GROUND + 60.0;
    double p0[3] = {0}, c0[3] = {0}, c1[3] = {0}, p1[3] = {0};
    ragdoll_momentum(r, p0);
    CHECK(fabs(p0[2] + 75.0 * 1.2) < 0.1 && fabs(p0[0]) < 0.1 && fabs(p0[1]) < 0.1); /* as it was given, -z */
    for (int i = 0; i < r->links; i++) r->qd[i] = 2.0 * cos(7.0 * (double)i);
    ragdoll_momentum(r, p0);
    ragdoll_com(r, c0);
    run(r, &t.w, 1.0);
    ragdoll_momentum(r, p1);
    ragdoll_com(r, c1);
    for (int k = 0; k < 3; k++) {
        CHECK(fabs(p1[k] - p0[k]) < 0.01 * (1.0 + fabs(p0[k])));
        CHECK(fabs(c1[k] - c0[k] - p0[k] / 75.0) < 0.01);
    }
    mem_free(r);
    tw_free(&t);
}

/* A joint forced past the end of its range is pushed back by its tissue to
 * within a few degrees; with no tissue it stays where it was put. */
static void test_ragdoll_ranges(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    for (int k = 0; k < 3; k++)
        for (int side = 0; side < 2; side++)
            for (int free = 0; free < 2; free++) {
                ragdoll_init(r, 75.0f);
                r->g = 0.0;
                r->root[1] = GROUND + 60.0;
                r->no_limits = free;
                int i = k == 0 ? r->last[SK_HIP_R + 1] : (k == 1 ? r->last[SK_SHOULDER_R + 1] : r->last[SK_ABDOMEN]);
                double past = 30.0 * PI_D / 180.0;
                r->q[i] = side ? r->hi[i] + past : r->lo[i] - past;
                run(r, &t.w, 1.0);
                double out = side ? r->q[i] - r->hi[i] : r->lo[i] - r->q[i];
                if (free) CHECK(fabs(out - past) < 1e-9);
                else CHECK(out < 6.0 * PI_D / 180.0);
            }
    mem_free(r);
    tw_free(&t);
}

/* A swinging limb slows with the joint's damping; without it, it keeps
 * swinging. */
static void test_ragdoll_damping(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    double left[2] = {0};
    for (int k = 0; k < 2; k++) {
        ragdoll_init(r, 75.0f);
        r->g = 0.0;
        r->no_limits = 1;
        r->damp = k ? 1.0 : 0.0;
        r->root[1] = GROUND + 60.0;
        int i = r->last[SK_SHOULDER_R + 1]; /* the elbow */
        r->qd[i] = 3.0;
        double e0 = ragdoll_energy(r);
        run(r, &t.w, 1.0);
        left[k] = ragdoll_energy(r) / e0;
    }
    CHECK(left[0] > 0.999 && left[1] < 0.9 * left[0]);
    mem_free(r);
    tw_free(&t);
}

/* Lying on its front and shoved along the ground, it slides to a stop:
 * a short way on grass, much further on ice, where friction is a
 * twentieth as much. */
static void test_ragdoll_friction(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    double slid[2] = {0};
    for (int ice = 0; ice < 2; ice++) {
        for (int x = -3; x < 10; x++)
            for (int z = -3; z < 4; z++) world_set(&t.w, x, GROUND - 1, z, ice ? B_ICE : B_GRASS, 0);
        stand(r, -PI_D / 2.0, 0.0, 0.0);
        r->root[1] = GROUND + 0.2;
        run(r, &t.w, 1.0);
        r->asleep = 0;
        r->still = 0.0f;
        r->v[0] = 2.0;
        double x0 = r->root[0];
        run(r, &t.w, 5.0);
        slid[ice] = r->root[0] - x0;
    }
    double mu = (double)block_get(B_ICE)->friction, ideal = 2.0 * 2.0 / (2.0 * mu * G_TEST);
    CHECK(slid[0] > 0.0 && slid[0] < 0.5);
    CHECK(slid[1] > 0.6 * ideal && slid[1] < 1.4 * ideal);
    mem_free(r);
    tw_free(&t);
}

/* Falling against a wall, the body ends up beside it, not in it: no
 * point sinks into a block further than a hard landing does. */
static void test_ragdoll_wall(void)
{
    test_world t = {0};
    tw_init(&t);
    for (int y = 0; y < 3; y++)
        for (int z = -3; z < 4; z++) world_set(&t.w, 1, GROUND + y, z, B_STONE, 0);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, -0.3, PI_D / 2.0, 1.5); /* facing +x, at the wall */
    double worst = 0.0;
    for (int i = 0; i < 4 * 60; i++) {
        ragdoll_step(r, &t.w, PHYS_DT);
        worst = fmax(worst, deepest(r, &t.w));
    }
    double at[SK_BONES][3] = {{0}};
    float rot[SK_BONES][4] = {{0}};
    ragdoll_bones(r, at, rot);
    /* No deeper than any hard landing sinks into the ground. */
    CHECK(worst < 0.08 && at[SK_HEAD][0] < 1.0 && at[SK_PELVIS][0] < 1.0);
    mem_free(r);
    tw_free(&t);
}

/* Asleep, a step changes nothing and strikes nothing. */
static void test_ragdoll_sleeps(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, -PI_D / 2.0, 0.0, 0.0);
    r->root[1] = GROUND + 0.2;
    run(r, &t.w, 3.0);
    CHECK(r->asleep && r->support > 0);
    const double root[3] = {r->root[0], r->root[1], r->root[2]}, q5 = r->q[5];
    run(r, &t.w, 1.0);
    CHECK(r->asleep && root[0] == r->root[0] && root[1] == r->root[1] && root[2] == r->root[2] && q5 == r->q[5]);
    for (int b = 0; b < SK_BONES; b++) CHECK(r->impulse[b] == 0.0f && r->strike[b] == 0.0f && r->hit[b] == 0.0f);
    CHECK(ragdoll_low(r) > GROUND - 0.02 && deepest(r, &t.w) < 0.02);
    mem_free(r);
    tw_free(&t);
}

/* The angles of a pose are the ones ragdoll_start takes, and the frames
 * put every link's pivot at its bone's joint with its axis the bone's
 * own x, y or z in the world. */
static void test_ragdoll_frames(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 70.0f);
    double ang[SK_BONES][3] = {{0}};
    for (int b = 1; b < SK_BONES; b++)
        for (int a = 0; a < 3; a++) ang[b][a] = (skel_bone(b)->axes & (1 << a)) ? 0.1 * (double)((b + a) % 5 - 2) : 0.0;
    float root[4] = {0}, rot[SK_BONES][4] = {{0}};
    quat_of(0.1, 0.3, 0.0, 0.9, root);
    pose_of(root, ang, rot);
    double q[RAG_LINKS] = {0};
    ragdoll_angles(r, rot, q);
    const double at[3] = {1.0, 20.0, 2.0};
    const float vel[3] = {0};
    ragdoll_start(r, at, rot, vel);
    for (int i = 0; i < r->links; i++) CHECK(q[i] == r->q[i] && fabs(q[i] - ang[r->bone[i]][r->axis[i]]) < 1e-4);
    static double pivot[RAG_LINKS][3], axis[RAG_LINKS][3], frot[SK_BONES][3][3], fat[SK_BONES][3];
    ragdoll_frames(r, pivot, axis, frot, fat);
    double bat[SK_BONES][3] = {{0}};
    float brot[SK_BONES][4] = {{0}};
    ragdoll_bones(r, bat, brot);
    for (int i = 0; i < r->links; i++) {
        int b = r->bone[i];
        double len = sqrt(axis[i][0] * axis[i][0] + axis[i][1] * axis[i][1] + axis[i][2] * axis[i][2]);
        CHECK(fabs(len - 1.0) < 1e-9);
        for (int k = 0; k < 3; k++) CHECK(fabs(pivot[i][k] - bat[b][k]) < 1e-9);
        /* A bone's last link turns about the bone's own axis. */
        if (r->last[b] == i)
            for (int k = 0; k < 3; k++) CHECK(fabs(axis[i][k] - frot[b][k][r->axis[i]]) < 1e-9);
    }
    for (int k = 0; k < 3; k++) CHECK(fat[SK_PELVIS][k] == r->root[k]);
    mem_free(r);
}

/* The drive's spring takes a free joint to its aim and holds it there
 * against gravity, about as far off as its stiffness says, without
 * ringing; a torque alone turns it; with no drive it hangs. */
static void test_ragdoll_drive(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, 0.0, 0.0, 0.0);
    r->root[1] = GROUND + 30.0;
    r->g = 0.0;
    int el = r->last[SK_SHOULDER_R + 1] - 1; /* the elbow's flexion, before its pronation */
    CHECK(r->bone[el] == SK_SHOULDER_R + 1 && r->axis[el] == 0);
    r->aim[el] = 1.2;
    r->kp[el] = 200.0;
    r->kd[el] = 10.0;
    double peak = 0.0;
    for (int i = 0; i < 60; i++) {
        ragdoll_step(r, &t.w, PHYS_DT);
        peak = fmax(peak, r->q[el]);
    }
    CHECK(fabs(r->q[el] - 1.2) < 0.02 && peak < 1.2 + 0.1 && !r->asleep);
    /* A torque with no spring: it turns the forearm up. */
    r->kp[el] = r->kd[el] = 0.0;
    r->tau[el] = 2.0;
    double from = r->q[el];
    ragdoll_step(r, &t.w, PHYS_DT);
    ragdoll_step(r, &t.w, PHYS_DT);
    CHECK(r->q[el] > from + 0.01);
    mem_free(r);
    tw_free(&t);
}

/* The pin holds the pelvis where it's put and turned as it's put, and
 * follows it when it moves; a push for one step gives a bone its
 * impulse and is gone. */
static void test_ragdoll_pin_push(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    stand(r, 0.0, 0.0, 0.0);
    r->root[1] = GROUND + 30.0;
    memcpy(r->pin, r->root, sizeof r->pin);
    r->pin_k = 75.0 * 25.0 * 25.0;
    r->pin_rot[3] = 1.0;
    r->pin_kr = 5000.0;
    run(r, &t.w, 1.0);
    CHECK(fabs(r->root[1] - r->pin[1]) < 0.05 && fabs(r->root[0] - r->pin[0]) < 0.01 && !r->asleep);
    CHECK(fabs(r->rot[3]) > 0.99);
    r->pin[0] += 0.3;
    run(r, &t.w, 1.0);
    CHECK(fabs(r->root[0] - r->pin[0]) < 0.02);
    /* Unpinned in the air, 15 N s on the chest moves the body at 0.2 m/s. */
    r->pin_k = r->pin_kr = 0.0;
    r->g = 0.0;
    memset(r->v, 0, sizeof r->v);
    memset(r->w, 0, sizeof r->w);
    memset(r->qd, 0, sizeof r->qd);
    r->push[SK_CHEST][2] = 15.0 / PHYS_DT;
    ragdoll_step(r, &t.w, PHYS_DT);
    double mom[3] = {0};
    ragdoll_momentum(r, mom);
    CHECK(fabs(mom[2] - 15.0) < 0.1 && fabs(mom[0]) < 0.1 && r->push[SK_CHEST][2] == 0.0);
    ragdoll_step(r, &t.w, PHYS_DT);
    double again[3] = {0};
    ragdoll_momentum(r, again);
    CHECK(fabs(again[2] - mom[2]) < 0.01 * mom[2]); /* nothing more: the push lasted one step */
    mem_free(r);
    tw_free(&t);
}

/* What each joint's drive is scaled to: the moment of what hangs from it,
 * held out level. It falls along a limb from the trunk to the tips, and
 * the hip and shoulder hold about a leg's and an arm's weight at their
 * centres. */
static void test_ragdoll_hold(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    for (int i = 0; i < r->links; i++) CHECK(r->hold[i] > 0.0 && r->edge[i] < r->hold[i]);
    const int chains[4][3] = {{SK_HIP_R, SK_HIP_R + 1, SK_HIP_R + 2},
                              {SK_HIP_L, SK_HIP_L + 1, SK_HIP_L + 2},
                              {SK_SHOULDER_R, SK_SHOULDER_R + 1, SK_SHOULDER_R + 2},
                              {SK_SHOULDER_L, SK_SHOULDER_L + 1, SK_SHOULDER_L + 2}};
    for (int c = 0; c < 4; c++)
        for (int k = 0; k + 1 < 3; k++) CHECK(r->hold[r->last[chains[c][k]]] > r->hold[r->last[chains[c][k + 1]]]);
    /* Every axis of one joint is held alike, and both sides the same. */
    int hip = r->last[SK_HIP_R], sh = r->last[SK_SHOULDER_R];
    CHECK(r->hold[hip] == r->hold[hip - 1] && r->hold[hip] == r->hold[r->last[SK_HIP_L]]);
    CHECK(r->hold[hip] > 20.0 && r->hold[hip] < 80.0 && r->hold[sh] > 5.0 && r->hold[sh] < 30.0);
    /* A heavier body's joints hold more. */
    ragdoll *big = mem_alloc(sizeof *big);
    ragdoll_init(big, 100.0f);
    CHECK(big->hold[hip] > r->hold[hip] && big->hold[sh] > r->hold[sh]);
    mem_free(big);
    mem_free(r);
}

/* A body its muscles drive or a pin holds never falls asleep, though it
 * lies still; a drive, a pin or a push wakes a sleeping one. */
static void test_ragdoll_driven_awake(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    for (int how = 0; how < 3; how++) {
        stand(r, -PI_D / 2.0, 0.0, 0.0);
        r->root[1] = GROUND + 0.2;
        run(r, &t.w, 3.0);
        CHECK(r->asleep);
        int el = r->last[SK_SHOULDER_R + 1] - 1;
        if (how == 0) {
            r->aim[el] = r->q[el];
            r->kp[el] = 50.0;
        } else if (how == 1) {
            memcpy(r->pin, r->root, sizeof r->pin);
            r->pin_k = 1000.0;
        } else {
            r->push[SK_HEAD][1] = 1.0 / PHYS_DT;
        }
        ragdoll_step(r, &t.w, PHYS_DT);
        CHECK(!r->asleep);
        run(r, &t.w, 3.0);
        /* The push lasted one step: that body may sleep again. */
        CHECK(how == 2 ? r->asleep : !r->asleep);
    }
    mem_free(r);
    tw_free(&t);
}

/* The pin turns the pelvis to the way it's turned, about any axis, and
 * holds it there. */
static void test_ragdoll_pin_turn(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    const double turns[3][4] = {{0.0, sin(PI_D / 4.0), 0.0, cos(PI_D / 4.0)},  /* a quarter turn about y */
                                {sin(PI_D / 12.0), 0.0, 0.0, cos(PI_D / 12.0)}, /* 30 degrees about x */
                                {0.0, 0.0, -sin(PI_D / 18.0), cos(PI_D / 18.0)}}; /* -20 degrees about z */
    for (int k = 0; k < 3; k++) {
        stand(r, 0.0, 0.0, 0.0);
        r->root[1] = GROUND + 30.0;
        r->g = 0.0;
        memcpy(r->pin, r->root, sizeof r->pin);
        r->pin_k = 75.0 * 25.0 * 25.0;
        memcpy(r->pin_rot, turns[k], sizeof r->pin_rot);
        r->pin_kr = 5000.0;
        run(r, &t.w, 2.0);
        double dot = 0.0;
        for (int i = 0; i < 4; i++) dot += r->rot[i] * turns[k][i];
        CHECK(fabs(dot) > 0.999);
        CHECK(fabs(r->root[0] - r->pin[0]) < 0.01 && fabs(r->root[2] - r->pin[2]) < 0.01);
    }
    mem_free(r);
    tw_free(&t);
}

void test_ragdoll_all(void)
{
    test_ragdoll_layout();
    test_ragdoll_takes_pose();
    test_ragdoll_free_fall();
    test_ragdoll_energy();
    test_ragdoll_falls();
    test_ragdoll_lying();
    test_ragdoll_replay();
    test_ragdoll_impact();
    test_ragdoll_wakes();
    test_ragdoll_mass();
    test_ragdoll_joined();
    test_ragdoll_momentum();
    test_ragdoll_ranges();
    test_ragdoll_damping();
    test_ragdoll_friction();
    test_ragdoll_wall();
    test_ragdoll_sleeps();
    test_ragdoll_frames();
    test_ragdoll_drive();
    test_ragdoll_pin_push();
    test_ragdoll_hold();
    test_ragdoll_driven_awake();
    test_ragdoll_pin_turn();
}
