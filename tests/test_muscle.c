/* The muscles (muscle.c): the table is whole and mirrored, every path
 * pulls its joints the way anatomy says, its moment arms are its length's
 * slope, the fitted fibres work near their optimum, the joints are about
 * as strong as measured, the curves, activation and fatigue keep their
 * published shapes, and the drive holds a pose, sags when weak, lets go
 * at no drive and replays exactly. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"
#include "muscle.h"
#include "physics.h"
#include "test_util.h"

#define PI_D 3.14159265358979323846
#define DEG (PI_D / 180.0)

/* The link turning bone about its axis; a check fails if it has none. */
static int link_of(const ragdoll *r, int bone, int axis)
{
    for (int i = 0; i < r->links; i++)
        if (r->bone[i] == bone && r->axis[i] == axis) return i;
    CHECK(0); /* no such link */
    return 0;
}

static int muscle_named(const char *name)
{
    for (int m = 0; m < MU_SIDE; m++)
        if (!strcmp(MUSCLE_DEFS[m].name, name)) return m;
    return -1;
}

/* Muscle m's moment arm about link j for the pose r is in, 0 if it
 * doesn't cross it. */
static double arm_about(const ragdoll *r, int m, int j)
{
    double *len = mem_alloc(sizeof(double[MU_COUNT]));
    double (*arm)[MU_LINKS] = mem_alloc(sizeof(double[MU_COUNT][MU_LINKS]));
    muscle_paths(r, len, arm);
    const mu_fit *f = muscle_fit(m);
    double a = 0.0;
    for (int k = 0; k < f->links; k++)
        if (f->link[k] == j) a = arm[m][k];
    mem_free(arm);
    mem_free(len);
    return a;
}

/* Every muscle has a path of two or more points on real bones, a force,
 * a fibre mix and a fatigue class; every wrap belongs to a muscle and has
 * a size; the left side mirrors the right. */
static void test_muscle_table(void)
{
    int bad = 0, total = 0;
    for (int m = 0; m < MU_SIDE; m++) {
        const mu_def *d = &MUSCLE_DEFS[m];
        bad += d->n < 2 || d->first < 0 || d->first + d->n > MU_POINTS || d->fmax <= 0.0f || d->fmax > 6000.0f;
        bad += d->slow <= 0.0f || d->slow >= 1.0f || d->cls < 0 || d->cls >= MU_CLASSES;
        bad += d->n > MU_PATH - 6;
        if (m > 0) bad += d->first != MUSCLE_DEFS[m - 1].first + MUSCLE_DEFS[m - 1].n;
        total += d->n;
        for (int i = 0; i < d->n; i++) {
            int at = d->first + i;
            if (at < 0 || at >= MU_POINTS) break;
            const mu_point *p = &MUSCLE_POINTS[at];
            bad += p->bone < 0 || p->bone >= SK_BONES || skel_side(p->bone) < 0;
            bad += fabsf(p->x) > 0.6f || fabsf(p->y) > 0.6f || fabsf(p->z) > 0.6f;
        }
    }
    CHECK(bad == 0 && total == MU_POINTS);
    for (int k = 0; k < MU_WRAPS; k++) {
        const mu_wrap *w = &MUSCLE_WRAPS[k];
        CHECK(w->m >= 0 && w->m < MU_SIDE && w->bone >= 0 && w->bone < SK_BONES);
        CHECK(w->r[0] > 0.002f && w->r[1] > 0.002f && w->r[2] > 0.002f && abs(w->side) <= 3 && w->from <= w->to);
        /* Its axes are unit and square to each other. */
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) {
                float dot = w->rot[a] * w->rot[b] + w->rot[3 + a] * w->rot[3 + b] + w->rot[6 + a] * w->rot[6 + b];
                CHECK(fabsf(dot - (a == b ? 1.0f : 0.0f)) < 0.01f);
            }
    }
    /* Mirrored: the same muscle on the other side, its points across x. */
    double r[3] = {0}, l[3] = {0};
    int rb = muscle_point(muscle_named("BIClong"), 0, r), lb = muscle_point(muscle_named("BIClong") + MU_SIDE, 0, l);
    CHECK(rb == SK_SCAPULA_R && lb == SK_SCAPULA_L && l[0] == -r[0] && l[1] == r[1] && l[2] == r[2]);
    rb = muscle_point(muscle_named("soleus_r"), 0, r);
    lb = muscle_point(muscle_named("soleus_r") + MU_SIDE, 0, l);
    CHECK(rb == SK_HIP_R + 1 && lb == SK_HIP_L + 1);
    CHECK(muscle_named("jaw_sm") >= 0 && muscle_named("rect_abd_r") >= 0 && muscle_named("nothing") < 0);
}

/* What the fit chose: fibres within reach of their optimum at rest,
 * lengths and tendons that make sense, and masses that add up to an
 * adult's muscle. */
static void test_muscle_fit(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    double *len = mem_alloc(sizeof(double[MU_COUNT]));
    double (*arm)[MU_LINKS] = mem_alloc(sizeof(double[MU_COUNT][MU_LINKS]));
    muscle_paths(r, len, arm);
    double kg = 0.0;
    int off = 0, crossing = 0;
    for (int m = 0; m < MU_COUNT; m++) {
        const mu_fit *f = muscle_fit(m);
        double fibre = (len[m] - (double)f->lslack) / (double)f->lopt;
        off += fibre < 0.5 || fibre > 1.3;
        CHECK(f->lopt > 0.004f && f->lopt < 0.7f && f->lslack >= 0.0f && len[m] > (double)f->lslack);
        CHECK(f->links >= 1 && f->links <= MU_LINKS && f->kg > 0.0f);
        crossing += f->links;
        kg += (double)f->kg;
    }
    CHECK(off <= MU_COUNT / 20); /* a few short ones sit away from optimum standing */
    CHECK(fabs(kg - 0.38 * 75.0) < 0.5);
    CHECK(crossing > 2 * MU_COUNT);
    CHECK(muscle_fit(-1) == NULL && muscle_fit(MU_COUNT) == NULL);
    mem_free(arm);
    mem_free(len);
    mem_free(r);
}

/* Each muscle pulls its joint the way anatomy says, standing at rest: a
 * positive moment arm turns the joint toward + about its axis (hip,
 * shoulder and elbow flexion, knee extension, dorsiflexion, abduction of
 * the right limbs, trunk and head extension, the jaw closing; the wrist
 * and fingers flex toward -z). */
static void test_muscle_actions(void)
{
    static const struct {
        const char *name;
        int bone, axis, sign;
    } ACTIONS[] = {
        {"psoas_r", SK_HIP_R, 0, 1},
        {"iliacus_r", SK_HIP_R, 0, 1},
        {"recfem_r", SK_HIP_R, 0, 1},
        {"glmax2_r", SK_HIP_R, 0, -1},
        {"bflh_r", SK_HIP_R, 0, -1},
        {"semimem_r", SK_HIP_R, 0, -1},
        {"glmed2_r", SK_HIP_R, 2, 1},
        {"addlong_r", SK_HIP_R, 2, -1},
        {"addmagMid_r", SK_HIP_R, 2, -1},
        {"vaslat_r", SK_HIP_R + 1, 0, 1},
        {"vasmed_r", SK_HIP_R + 1, 0, 1},
        {"recfem_r", SK_HIP_R + 1, 0, 1},
        {"bflh_r", SK_HIP_R + 1, 0, -1},
        {"bfsh_r", SK_HIP_R + 1, 0, -1},
        {"gasmed_r", SK_HIP_R + 1, 0, -1},
        {"tibant_r", SK_HIP_R + 2, 0, 1},
        {"edl_r", SK_HIP_R + 2, 0, 1},
        {"soleus_r", SK_HIP_R + 2, 0, -1},
        {"gaslat_r", SK_HIP_R + 2, 0, -1},
        {"DELT1", SK_SHOULDER_R, 0, 1},
        {"DELT3", SK_SHOULDER_R, 0, -1},
        {"LAT2", SK_SHOULDER_R, 0, -1},
        {"DELT2", SK_SHOULDER_R, 2, 1},
        {"SUPSP", SK_SHOULDER_R, 2, 1},
        {"LAT1", SK_SHOULDER_R, 2, -1},
        {"BIClong", SK_SHOULDER_R + 1, 0, 1},
        {"BRA", SK_SHOULDER_R + 1, 0, 1},
        {"BRD", SK_SHOULDER_R + 1, 0, 1},
        {"TRIlat", SK_SHOULDER_R + 1, 0, -1},
        {"TRImed", SK_SHOULDER_R + 1, 0, -1},
        {"FCR", SK_SHOULDER_R + 2, 2, -1},
        {"ECRL", SK_SHOULDER_R + 2, 2, 1},
        {"FDS_fore_hand_fing_tips", SK_SHOULDER_R + 3, 2, -1},
        {"FDP_fore_hand_fing_tips", SK_SHOULDER_R + 3, 2, -1},
        {"EDC_arm_fore_hand_fing_tips", SK_SHOULDER_R + 3, 2, 1},
        {"rect_abd_r", SK_ABDOMEN, 0, -1},
        {"IL_L_pel_abd", SK_ABDOMEN, 0, 1},
        {"MF_L3_pel_abd", SK_ABDOMEN, 0, 1},
        {"stern_mast", SK_HEAD, 0, -1},
        {"semi_cap_sklthx", SK_HEAD, 0, 1},
        {"splen_cap_sklc6", SK_HEAD, 0, 1},
        {"jaw_sm", SK_JAW, 0, 1},
        {"jaw_at", SK_JAW, 0, 1},
        {"jaw_mp", SK_JAW, 0, 1},
        {"jaw_ad", SK_JAW, 0, -1},
    };
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    for (unsigned k = 0; k < sizeof ACTIONS / sizeof ACTIONS[0]; k++) {
        int m = muscle_named(ACTIONS[k].name), j = link_of(r, ACTIONS[k].bone, ACTIONS[k].axis);
        double a = arm_about(r, m, j);
        if (a * ACTIONS[k].sign < 0.002) printf("  muscle: %s pulls link %d by %+.4f m\n", ACTIONS[k].name, j, a);
        CHECK(m >= 0 && a * ACTIONS[k].sign > 0.002);
        /* The left one mirrored: the same about x, the opposite about y and z. */
        int lb = ACTIONS[k].bone;
        if (lb >= SK_SCAPULA_R && lb < SK_SCAPULA_L) lb += SK_SCAPULA_L - SK_SCAPULA_R;
        else if (skel_side(lb) > 0) lb += SK_HIP_L - SK_HIP_R;
        int left_link = link_of(r, lb, ACTIONS[k].axis);
        double al = arm_about(r, m + MU_SIDE, left_link);
        CHECK(fabs(al - (ACTIONS[k].axis == 0 ? a : -a)) < 1e-6);
    }
    mem_free(r);
}

/* The back's muscles from MyoTorso (tools/muscle_trunk.py), each side's
 * mirrored: every erector and multifidus lump extends the spine where it
 * crosses it, and the quadratus bends it toward its own side. */
static void test_muscle_back(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    const int lumbar = link_of(r, SK_ABDOMEN, 0), chest = link_of(r, SK_CHEST, 0);
    const int bend = link_of(r, SK_ABDOMEN, 2), chest_bend = link_of(r, SK_CHEST, 2);
    int erectors = 0, quadratus = 0;
    for (int m = 0; m < MU_SIDE; m++) {
        const char *n = MUSCLE_DEFS[m].name;
        int ql = strncmp(n, "QL_", 3) == 0;
        int back = strncmp(n, "IL_", 3) == 0 || strncmp(n, "LTp", 3) == 0 || strncmp(n, "MF_", 3) == 0;
        if (!ql && !back) continue;
        CHECK(MUSCLE_DEFS[m].cls == MU_TRUNK && MUSCLE_DEFS[m].fmax > 10.0f);
        double lo = arm_about(r, m, lumbar), up = arm_about(r, m, chest);
        if (ql) {
            /* The right one: to the right, the chest's top toward -x,
             * at the lumbar spine or, from the abdomen up, at the chest. */
            int j = lo != 0.0 ? bend : chest_bend;
            double side = arm_about(r, m, j);
            CHECK(side < -0.02 && fabs(arm_about(r, m + MU_SIDE, j) + side) < 1e-6);
            quadratus++;
        } else {
            CHECK(lo > 0.01 || (lo == 0.0 && up > 0.01));
            CHECK(fabs(arm_about(r, m + MU_SIDE, lumbar) - lo) < 1e-6);
            erectors++;
        }
    }
    CHECK(erectors >= 10 && quadratus == 3);
    mem_free(r);
}

/* The drive holds each joint's weight outright: what it adds to the
 * torque is the moment of every bone the joint carries, at its centre of
 * mass, as summed here by hand, scaled by what the muscles deliver. */
static void test_muscle_weight(void)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    for (int k = 0; k < 3; k++) r->root[k] = k == 1 ? GROUND + 1.0 : 0.5;
    r->q[link_of(r, SK_SHOULDER_R, 2)] = 80.0 * DEG; /* an arm out, the far side leaned */
    r->q[link_of(r, SK_ABDOMEN, 0)] = -20.0 * DEG;
    muscles *ms = mem_alloc(sizeof *ms);
    muscle_init(ms);
    muscle_cmd *c = mem_alloc(sizeof *c);
    muscle_cmd_init(c);
    double aim[RAG_LINKS] = {0}, passive[RAG_LINKS] = {0};
    memcpy(aim, r->q, sizeof aim);
    c->aim = aim;
    c->drive = 0.0f;
    muscle_step(ms, r, c, PHYS_DT);
    memcpy(passive, r->tau, sizeof passive);
    c->drive = 1.0f;
    muscle_step(ms, r, c, PHYS_DT);
    double (*pivot)[3] = mem_alloc(sizeof(double[RAG_LINKS][3])), (*axis)[3] = mem_alloc(sizeof(double[RAG_LINKS][3]));
    double (*rot)[3][3] = mem_alloc(sizeof(double[SK_BONES][3][3])), (*at)[3] = mem_alloc(sizeof(double[SK_BONES][3]));
    ragdoll_frames(r, pivot, axis, rot, at);
    int heavy = 0;
    for (int j = 0; j < r->links; j++) {
        double t3[3] = {0};
        for (int b = 0; b < SK_BONES; b++) {
            int under = 0;
            for (int p = b; p >= 0 && !under; p = skel_bone(p)->parent) under = p == r->bone[j];
            if (!under) continue;
            double cm[3] = {0}, w = (double)r->mass[b].mass * r->g;
            for (int k = 0; k < 3; k++)
                cm[k] = at[b][k] + rot[b][k][0] * (double)r->mass[b].com[0] + rot[b][k][1] * (double)r->mass[b].com[1] +
                        rot[b][k][2] * (double)r->mass[b].com[2] - pivot[j][k];
            t3[0] += cm[2] * w; /* cm x (0, -w, 0) */
            t3[2] -= cm[0] * w;
        }
        double weigh = t3[0] * axis[j][0] + t3[1] * axis[j][1] + t3[2] * axis[j][2];
        CHECK(fabs(r->tau[j] - passive[j] + ms->gain[j] * weigh) < 1e-6 * fmax(1.0, fabs(weigh)));
        if (fabs(weigh) > 5.0 && ms->gain[j] > 0.9) heavy++;
    }
    /* The arm held out, the trunk leaned and what they rest on all bear
     * real weight, and the muscles take it. */
    CHECK(heavy >= 3);
    mem_free(pivot);
    mem_free(axis);
    mem_free(rot);
    mem_free(at);
    mem_free(c);
    mem_free(ms);
    mem_free(r);
    tw_free(&t);
}

/* A muscle's moment arm is minus the slope of its length with the joint,
 * wrapping surfaces and all, in poses across the joints' ranges. */
static void test_muscle_arms(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    double *len = mem_alloc(sizeof(double[MU_COUNT])), *lp = mem_alloc(sizeof(double[MU_COUNT]));
    double *lm = mem_alloc(sizeof(double[MU_COUNT]));
    double (*arm)[MU_LINKS] = mem_alloc(sizeof(double[MU_COUNT][MU_LINKS]));
    double (*na)[MU_LINKS] = mem_alloc(sizeof(double[MU_COUNT][MU_LINKS]));
    uint32_t s = 99;
    int checked = 0, bad = 0;
    for (int pose = 0; pose < 3; pose++) {
        for (int i = 0; i < r->links; i++) {
            s = s * 1664525u + 1013904223u;
            r->q[i] = r->lo[i] + (r->hi[i] - r->lo[i]) * (0.2 + 0.6 * (double)(s >> 8) / 16777216.0);
        }
        muscle_paths(r, len, arm);
        const double h = 1e-5;
        for (int j = 0; j < r->links; j++) {
            double q = r->q[j];
            r->q[j] = q + h;
            muscle_paths(r, lp, na);
            r->q[j] = q - h;
            muscle_paths(r, lm, na);
            r->q[j] = q;
            for (int m = 0; m < MU_COUNT; m++) {
                const mu_fit *f = muscle_fit(m);
                double want = 0.0;
                for (int k = 0; k < f->links; k++)
                    if (f->link[k] == j) want = arm[m][k];
                double slope = -(lp[m] - lm[m]) / (2.0 * h);
                /* A bend appearing or leaving between the two samples kinks
                 * the length; those are rare. */
                if (fabs(slope - want) > 1e-3 + 0.02 * fabs(want)) bad++;
                checked++;
            }
        }
    }
    CHECK(bad * 200 < checked);
    mem_free(na);
    mem_free(arm);
    mem_free(lm);
    mem_free(lp);
    mem_free(len);
    mem_free(r);
}

/* The strongest moment each joint's muscles hold, fresh and isometric,
 * near what dynamometers measure in young men: knee (Anderson et al.
 * 2007), hip, ankle, elbow, shoulder, neck and trunk (CREDITS.md). */
static void test_muscle_strength(void)
{
    static const struct {
        int bone, axis;
        double deg, pos_lo, pos_hi, neg_lo, neg_hi; /* N m toward + and toward - */
    } JOINTS[] = {
        {SK_HIP_R + 1, 0, -60.0, 200.0, 400.0, 100.0, 250.0}, /* knee at 60: extension, flexion */
        {SK_HIP_R, 0, 0.0, 90.0, 250.0, 150.0, 350.0},        /* hip: flexion, extension */
        {SK_HIP_R + 2, 0, 0.0, 25.0, 80.0, 150.0, 350.0},     /* ankle: dorsi-, plantarflexion */
        {SK_SHOULDER_R + 1, 0, 90.0, 50.0, 110.0, 30.0, 80.0}, /* elbow at 90: flexion, extension */
        {SK_SHOULDER_R, 2, 0.0, 50.0, 120.0, 60.0, 150.0},    /* shoulder: abduction, adduction */
        {SK_NECK, 0, 0.0, 20.0, 70.0, 15.0, 60.0},            /* neck: extension, flexion */
        {SK_SHOULDER_R + 2, 2, 0.0, 5.0, 20.0, 5.0, 20.0},    /* wrist: extension, flexion */
        /* The lumbar spine: extension, flexion (de Zee et al. 2007 reach
         * 240 N m extending; the source's fascicles, short of optimal
         * standing, give about half to two thirds), and bending aside. */
        {SK_ABDOMEN, 0, 0.0, 100.0, 300.0, 80.0, 250.0},
        {SK_ABDOMEN, 2, 0.0, 80.0, 200.0, 80.0, 200.0},
    };
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    for (unsigned k = 0; k < sizeof JOINTS / sizeof JOINTS[0]; k++) {
        memset(r->q, 0, sizeof r->q);
        int l = link_of(r, JOINTS[k].bone, JOINTS[k].axis);
        r->q[l] = JOINTS[k].deg * DEG;
        double pos = 0.0, neg = 0.0;
        muscle_capacity(r, l, &pos, &neg);
        if (pos < JOINTS[k].pos_lo || pos > JOINTS[k].pos_hi || neg < JOINTS[k].neg_lo || neg > JOINTS[k].neg_hi)
            printf("  muscle: link %d at %.0f deg holds +%.0f / -%.0f N m\n", l, JOINTS[k].deg, pos, neg);
        CHECK(pos > JOINTS[k].pos_lo && pos < JOINTS[k].pos_hi && neg > JOINTS[k].neg_lo && neg < JOINTS[k].neg_hi);
    }
    /* The arm raised forward 90 degrees, a third of it at the girdle as the
     * scapula takes it: still strong enough to hold it there several times. */
    memset(r->q, 0, sizeof r->q);
    int sh = link_of(r, SK_SHOULDER_R, 0);
    r->q[sh] = 60.0 * DEG;
    r->q[link_of(r, SK_SCAPULA_R, 2)] = 30.0 * DEG;
    double pos = 0.0, neg = 0.0;
    muscle_capacity(r, sh, &pos, &neg);
    CHECK(pos > 2.0 * r->hold[sh] && pos < 80.0);
    mem_free(r);
}

/* De Groote's curves: the force-length curve peaks at optimal length and
 * falls off either side, shortening fast leaves no force and lengthening
 * gives more, and the passive fibre takes up only past optimal length,
 * capped at the muscle's force. */
static void test_muscle_curves(void)
{
    double peak = 0.0, at = 0.0;
    for (int i = 40; i < 180; i++) {
        double l = 0.01 * i;
        if (muscle_fl(l) > peak) {
            peak = muscle_fl(l);
            at = l;
        }
    }
    CHECK(fabs(peak - 1.0) < 0.03 && fabs(at - 1.0) < 0.06);
    CHECK(muscle_fl(0.5) < 0.4 && muscle_fl(1.6) < 0.3 && muscle_fl(0.75) > 0.7 && muscle_fl(1.05) > 0.95);
    CHECK(fabs(muscle_fv(0.0) - 1.0) < 1e-3 && muscle_fv(-1.0) < 0.05 && muscle_fv(-0.25) < 0.5);
    CHECK(muscle_fv(0.5) > 1.3 && muscle_fv(1.0) < 1.9 && muscle_fv(5.0) == muscle_fv(1.0));
    for (int i = -20; i < 20; i++) CHECK(muscle_fv(0.05 * (i + 1)) > muscle_fv(0.05 * i));
    CHECK(muscle_fpe(0.9) == 0.0 && muscle_fpe(1.0) == 0.0 && muscle_fpe(1.2) > 0.02 && muscle_fpe(1.2) < 0.2);
    CHECK(fabs(muscle_fpe(1.6) - 1.0) < 1e-9 && muscle_fpe(3.0) == muscle_fpe(1.6));
}

/* Activation rises in about 10 ms and falls in about 40, never past its
 * excitation. */
static void test_muscle_activation(void)
{
    double a = 0.0;
    int up = 0;
    while (a < 0.9 && up < 1000) {
        a = muscle_activate(a, 1.0, 0.001);
        up++;
    }
    CHECK(up > 5 && up < 40);
    int down = 0;
    while (a > 0.1 && down < 1000) {
        a = muscle_activate(a, 0.0, 0.001);
        down++;
    }
    CHECK(down > 2 * up && down < 200);
    CHECK(muscle_activate(0.3, 0.3, 0.1) == 0.3 && muscle_activate(0.2, 0.6, 10.0) <= 0.6);
}

/* Xia & Frey-Law's fatigue: held at half its strength an elbow flexor
 * gives out in a minute or two, as measured, a shoulder's sooner and an
 * ankle's later; resting, it recovers slowly; holding nothing tires
 * nothing. */
static double endurance(mu_class c, double load)
{
    float ma = 0.0f, mf = 0.0f;
    for (int t = 0; t < 60 * 600; t++) {
        muscle_fatigue(c, load, PHYS_DT, &ma, &mf);
        if (1.0 - (double)mf < load) return t * PHYS_DT;
    }
    return 600.0;
}

static void test_muscle_fatigue(void)
{
    double elbow = endurance(MU_ELBOW, 0.5);
    CHECK(elbow > 50.0 && elbow < 200.0);
    CHECK(endurance(MU_SHOULDER, 0.5) < elbow && endurance(MU_ANKLE, 0.5) > elbow);
    CHECK(endurance(MU_ELBOW, 0.8) < elbow && endurance(MU_ELBOW, 0.2) > 3.0 * elbow);
    float ma = 0.0f, mf = 0.0f;
    for (int t = 0; t < 60 * 120; t++) muscle_fatigue(MU_ELBOW, 0.5, PHYS_DT, &ma, &mf);
    float tired = mf;
    CHECK(tired > 0.3f && ma + mf <= 1.0f);
    for (int t = 0; t < 60 * 120; t++) muscle_fatigue(MU_ELBOW, 0.0, PHYS_DT, &ma, &mf);
    CHECK(mf < tired && mf > 0.5f * tired && ma < 0.01f);
    ma = mf = 0.0f;
    for (int t = 0; t < 600; t++) muscle_fatigue(MU_KNEE, 0.0, PHYS_DT, &ma, &mf);
    CHECK(ma == 0.0f && mf == 0.0f);
}

/* How far the upper arm of bone b is raised from hanging in the world,
 * degrees. */
static double raised(const ragdoll *r, int b)
{
    double at[SK_BONES][3] = {{0}};
    float rot[SK_BONES][4] = {{0}};
    ragdoll_bones(r, at, rot);
    const float *q = rot[b];
    /* The bone's -y in the world: its y column of the rotation, negated. */
    double down_y = -(1.0 - 2.0 * (double)(q[0] * q[0] + q[2] * q[2]));
    return acos(fmax(-1.0, fmin(1.0, -down_y))) / DEG;
}

/* A body standing pinned at the pelvis holds its right arm raised forward
 * (60 degrees at the shoulder, 30 up at the girdle) for s seconds with
 * this drive, each muscle's strength (NULL: all whole) and fatigued share
 * at the start (NULL: fresh); returns how far the arm sank below that
 * (degrees), how high the left one is in *left, and fills the muscles'
 * state. */
static double hold_with(float drive, const float *strength, const float *tired, double s, muscles *ms, double *left)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    for (int k = 0; k < 3; k++) r->root[k] = k == 1 ? GROUND + (double)SK_HIP_Y + 0.005 : 0.5;
    memcpy(r->pin, r->root, sizeof r->pin);
    r->pin_k = 75.0 * 25.0 * 25.0;
    r->pin_rot[3] = 1.0;
    r->pin_kr = 2000.0;
    muscle_init(ms);
    if (tired) memcpy(ms->mf, tired, sizeof ms->mf);
    muscle_cmd *c = mem_alloc(sizeof *c);
    muscle_cmd_init(c);
    c->drive = drive;
    double aim[RAG_LINKS] = {0};
    int sh = link_of(r, SK_SHOULDER_R, 0);
    aim[sh] = 60.0 * DEG;
    aim[link_of(r, SK_SCAPULA_R, 2)] = 30.0 * DEG;
    c->aim = aim;
    if (strength) memcpy(c->strength, strength, sizeof c->strength);
    memcpy(r->q, aim, sizeof aim);
    double want = raised(r, SK_SHOULDER_R);
    memset(r->q, 0, sizeof r->q);
    for (int i = 0; i < (int)lround(s * PHYS_HZ); i++) {
        muscle_step(ms, r, c, PHYS_DT);
        ragdoll_step(r, &t.w, PHYS_DT);
    }
    double up = want - raised(r, SK_SHOULDER_R);
    if (left) *left = raised(r, SK_SHOULDER_L);
    mem_free(c);
    mem_free(r);
    tw_free(&t);
    return up;
}

static double hold_arm(float drive, float strength, double s, muscles *ms, double *left)
{
    float *each = mem_alloc(sizeof(float[MU_COUNT]));
    for (int m = 0; m < MU_COUNT; m++) each[m] = strength;
    double up = hold_with(drive, each, NULL, s, ms, left);
    mem_free(each);
    return up;
}

static void test_muscle_holds(void)
{
    muscles *ms = mem_alloc(sizeof *ms);
    double left = 0.0;
    double sag = hold_arm(1.0f, 1.0f, 2.0, ms, &left);
    /* Each joint on the way gives about 5 degrees under the arm's weight:
     * the chest on the spine, the girdle and the shoulder. */
    CHECK(fabs(sag) < 16.0 && left < 8.0);
    CHECK(ms->watts > 0.0f && ms->gain[0] > 0.5);
    float strong = ms->watts;
    /* Weak, the arm sinks; with no drive the muscles let it hang (from a
     * trunk folding forward over the pinned pelvis, which carries it a
     * little forward). */
    double weak = hold_arm(1.0f, 0.01f, 2.0, ms, NULL);
    CHECK(weak > 20.0);
    double none = hold_arm(0.0f, 1.0f, 2.0, ms, NULL);
    CHECK(none > 30.0 && ms->watts == 0.0f);
    for (int m = 0; m < MU_COUNT; m++) CHECK(ms->a[m] == 0.0f && ms->gain[0] == 0.0);
    /* Fresh muscles held the arm at little cost; a minute of it tires the
     * shoulder's. */
    CHECK(strong < 2000.0f);
    mem_free(ms);
}

/* The same start and drive give the same body, bit for bit. */
static void test_muscle_replay(void)
{
    muscles *a = mem_alloc(sizeof *a), *b = mem_alloc(sizeof *b);
    double la = 0.0, lb = 0.0;
    double oa = hold_arm(0.7f, 0.8f, 1.0, a, &la), ob = hold_arm(0.7f, 0.8f, 1.0, b, &lb);
    CHECK(oa == ob && la == lb && a->watts == b->watts);
    for (int m = 0; m < MU_COUNT; m++) CHECK(a->a[m] == b->a[m] && a->force[m] == b->force[m]);
    mem_free(b);
    mem_free(a);
}

/* The same muscle on the other side of the body: the right side's are
 * first. */
static int other_side(int m) { return m < MU_SIDE ? m + MU_SIDE : m - MU_SIDE; }

/* Every joint with a sideways turn, flexed the same way on both sides
 * a part of the way through its range: a pose that is still its own
 * mirror image. */
static void flex_both(ragdoll *r, double share)
{
    for (int i = 0; i < r->links; i++)
        if (r->axis[i] == 0) r->q[i] = r->lo[i] + share * (r->hi[i] - r->lo[i]);
}

/* A muscle's path in the world runs from its origin to its insertion on
 * their bones, its pieces add up to the length muscle_paths gives, a bend
 * over a wrapping surface only ever lengthens it, and the left one is
 * the right one's mirror image across the body's middle. */
static void test_muscle_path(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    double *len = mem_alloc(sizeof(double[MU_COUNT]));
    double (*arm)[MU_LINKS] = mem_alloc(sizeof(double[MU_COUNT][MU_LINKS]));
    double (*pivot)[3] = mem_alloc(sizeof(double[RAG_LINKS][3]));
    double (*axis)[3] = mem_alloc(sizeof(double[RAG_LINKS][3]));
    double (*rot)[3][3] = mem_alloc(sizeof(double[SK_BONES][3][3]));
    double (*at)[3] = mem_alloc(sizeof(double[SK_BONES][3]));
    double p[MU_PATH][3] = {{0}}, pl[MU_PATH][3] = {{0}};
    int bone[MU_PATH] = {0}, bl[MU_PATH] = {0};
    int bends = 0, bad = 0;
    for (int pose = 0; pose < 3; pose++) {
        flex_both(r, 0.25 * (double)pose + 0.2);
        muscle_paths(r, len, arm);
        ragdoll_frames(r, pivot, axis, rot, at);
        double mid = at[SK_PELVIS][0];
        for (int m = 0; m < MU_COUNT; m++) {
            const mu_def *d = &MUSCLE_DEFS[m % MU_SIDE];
            int n = muscle_path(r, m, p, bone);
            CHECK(n >= d->n && n <= MU_PATH);
            if (n < d->n || n > MU_PATH) continue;
            bends += n - d->n;
            /* The ends are the table's first and last points, on their bones. */
            double straight = 0.0, prev[3] = {0};
            for (int i = 0; i < d->n; i++) {
                double l[3] = {0}, w[3] = {0};
                int b = muscle_point(m, i, l);
                for (int k = 0; k < 3; k++)
                    w[k] = at[b][k] + rot[b][k][0] * l[0] + rot[b][k][1] * l[1] + rot[b][k][2] * l[2];
                if (i == 0)
                    bad += bone[0] != b || fabs(w[0] - p[0][0]) + fabs(w[1] - p[0][1]) + fabs(w[2] - p[0][2]) > 1e-9;
                if (i == d->n - 1)
                    bad += bone[n - 1] != b ||
                           fabs(w[0] - p[n - 1][0]) + fabs(w[1] - p[n - 1][1]) + fabs(w[2] - p[n - 1][2]) > 1e-9;
                if (i > 0)
                    straight += sqrt((w[0] - prev[0]) * (w[0] - prev[0]) + (w[1] - prev[1]) * (w[1] - prev[1]) +
                                     (w[2] - prev[2]) * (w[2] - prev[2]));
                memcpy(prev, w, sizeof w);
            }
            double sum = 0.0;
            for (int i = 1; i < n; i++)
                sum += sqrt((p[i][0] - p[i - 1][0]) * (p[i][0] - p[i - 1][0]) +
                            (p[i][1] - p[i - 1][1]) * (p[i][1] - p[i - 1][1]) +
                            (p[i][2] - p[i - 1][2]) * (p[i][2] - p[i - 1][2]));
            bad += fabs(sum - len[m]) > 1e-9 || len[m] < straight - 1e-12;
            /* Mirrored across the middle, bend for bend. */
            int nl = muscle_path(r, other_side(m), pl, bl);
            bad += nl != n;
            for (int i = 0; i < n && i < nl; i++)
                bad += fabs((pl[i][0] - mid) + (p[i][0] - mid)) > 1e-6 || fabs(pl[i][1] - p[i][1]) > 1e-6 ||
                       fabs(pl[i][2] - p[i][2]) > 1e-6 || skel_side(bl[i]) != -skel_side(bone[i]);
        }
    }
    if (bad) printf("  muscle: %d path faults\n", bad);
    CHECK(bad == 0);
    /* Some paths do bend: the wrapping surfaces are in use. */
    CHECK(bends > MU_COUNT / 4);
    mem_free(at);
    mem_free(rot);
    mem_free(axis);
    mem_free(pivot);
    mem_free(arm);
    mem_free(len);
    mem_free(r);
}

/* A muscle stretched past its optimal length pulls on its own, with no
 * drive at all: the hip flexed far is pulled back by the hamstrings, the
 * further the harder, while a body standing at rest feels next to none of
 * it. The fit keeps every joint, at either end of its range, from stretching any fibre past 1.3 of its optimal length, where
 * the passive pull would hold the joint by itself. */
static void test_muscle_passive(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    muscles *ms = mem_alloc(sizeof *ms);
    muscle_init(ms);
    muscle_cmd *c = mem_alloc(sizeof *c);
    muscle_cmd_init(c);
    int knee = link_of(r, SK_HIP_R + 1, 0), hip = link_of(r, SK_HIP_R, 0);
    muscle_step(ms, r, c, PHYS_DT);
    CHECK(fabs(r->tau[knee]) < 0.1 * r->hold[knee] && fabs(r->tau[hip]) < 0.1 * r->hold[hip]);
    r->q[hip] = 0.5 * r->hi[hip];
    muscle_step(ms, r, c, PHYS_DT);
    double half = r->tau[hip];
    r->q[hip] = r->hi[hip];
    muscle_step(ms, r, c, PHYS_DT);
    int bf = muscle_named("bflh_r");
    CHECK(r->tau[hip] < -1.0 && half < 0.0 && ms->fibre[bf] > 1.0f && ms->force[bf] > 0.0f && ms->a[bf] == 0.0f);
    /* No drive: no stiffness, nothing aimed, nothing spent. */
    for (int j = 0; j < r->links; j++) CHECK(r->kp[j] == 0.0 && r->kd[j] == 0.0 && ms->gain[j] == 0.0);
    CHECK(ms->watts == 0.0f);
    double worst = 0.0;
    int at = 0;
    for (int j = 0; j < r->links; j++)
        for (int end = 0; end < 2; end++) {
            memset(r->q, 0, sizeof r->q);
            r->q[j] = end ? r->hi[j] : r->lo[j];
            muscle_step(ms, r, c, PHYS_DT);
            for (int m = 0; m < MU_COUNT; m++)
                if ((double)ms->fibre[m] > worst) {
                    worst = (double)ms->fibre[m];
                    at = m;
                }
        }
    if (worst > 1.301) printf("  muscle: %s stretched to %.3f\n", MUSCLE_DEFS[at % MU_SIDE].name, worst);
    CHECK(worst <= 1.301);
    mem_free(c);
    mem_free(ms);
    mem_free(r);
}

/* Resting tone, awake with nothing aimed: every muscle settles at the
 * tone its strength allows, its energy goes as Umberger's model says,
 * and it stiffens no joint. Out cold there is no tone at all. */
static void test_muscle_tone(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    muscles *ms = mem_alloc(sizeof *ms);
    muscle_init(ms);
    muscle_cmd *c = mem_alloc(sizeof *c);
    muscle_cmd_init(c);
    c->drive = 1.0f;
    c->tone = 0.05f;
    int weak = muscle_named("BIClong");
    c->strength[weak] = 0.5f;
    for (int i = 0; i < 30; i++) muscle_step(ms, r, c, PHYS_DT);
    int off = 0;
    for (int m = 0; m < MU_COUNT; m++) {
        float want = m == weak ? 0.025f : 0.05f;
        off += ms->u[m] != want || fabsf(ms->a[m] - want) > 0.002f;
    }
    CHECK(off == 0);
    /* Umberger's maintenance heat goes as activation to the 0.6. */
    float at5 = ms->watts;
    c->tone = 0.02f;
    for (int i = 0; i < 60; i++) muscle_step(ms, r, c, PHYS_DT);
    double ratio = (double)at5 / (double)ms->watts;
    CHECK(ms->watts > 0.0f && fabs(ratio - pow(2.5, 0.6)) < 0.05);
    for (int j = 0; j < r->links; j++) CHECK(r->kp[j] == 0.0 && r->kd[j] == 0.0);
    /* Its pull is the torque the ragdoll gets. */
    int el = link_of(r, SK_SHOULDER_R + 1, 0);
    CHECK(r->tau[el] != 0.0);
    c->drive = 0.0f;
    for (int i = 0; i < 60; i++) muscle_step(ms, r, c, PHYS_DT);
    for (int m = 0; m < MU_COUNT; m++) CHECK(ms->u[m] == 0.0f && ms->a[m] < 0.001f);
    mem_free(c);
    mem_free(ms);
    mem_free(r);
}

/* Paralysing the muscles that raise the arm forward drops it, while the
 * left arm hangs about as it did; losing only an elbow flexor doesn't. */
static void test_muscle_palsy(void)
{
    static const char *raisers[] = {"DELT1", "PECM1", "CORB", "BIClong", "BICshort", "DELT2", "SUPSP"};
    float *s = mem_alloc(sizeof(float[MU_COUNT]));
    muscles *ms = mem_alloc(sizeof *ms);
    for (int m = 0; m < MU_COUNT; m++) s[m] = 1.0f;
    double left_whole = 0.0, left = 0.0;
    double whole = hold_with(1.0f, s, NULL, 2.0, ms, &left_whole);
    for (unsigned k = 0; k < sizeof raisers / sizeof raisers[0]; k++) s[muscle_named(raisers[k])] = 0.0f;
    double palsied = hold_with(1.0f, s, NULL, 2.0, ms, &left);
    CHECK(palsied > whole + 15.0);
    for (unsigned k = 0; k < sizeof raisers / sizeof raisers[0]; k++) CHECK(ms->a[muscle_named(raisers[k])] == 0.0f);
    /* The left arm hangs as it did, but for the trunk leaning a little. */
    CHECK(fabs(left - left_whole) < 5.0);
    for (int m = 0; m < MU_COUNT; m++) s[m] = 1.0f;
    s[muscle_named("BRA")] = 0.0f;
    double elbow = hold_with(1.0f, s, NULL, 2.0, ms, NULL);
    CHECK(fabs(elbow) < 16.0 && ms->a[muscle_named("BRA")] == 0.0f);
    mem_free(ms);
    mem_free(s);
}

/* Muscles nearly worn out can't hold the arm up; with only the other
 * side's limbs worn out, they can. */
static void test_muscle_tired(void)
{
    float *tired = mem_alloc(sizeof(float[MU_COUNT]));
    muscles *ms = mem_alloc(sizeof *ms);
    for (int m = 0; m < MU_COUNT; m++) tired[m] = 0.97f;
    double sag = hold_with(1.0f, NULL, tired, 2.0, ms, NULL);
    CHECK(sag > 20.0);
    /* Each gives what its rested units can: a little more as they recover. */
    for (int m = 0; m < MU_COUNT; m++) CHECK(ms->a[m] <= 1.0f - ms->mf[m] + 0.002f && ms->mf[m] > 0.9f);
    /* With the whole left side spent, the trunk leans over its fresh side
     * but the fresh erectors still hold it: asking a joint for no more than
     * it can give keeps one spent joint from idling the muscles it shares. */
    for (int m = 0; m < MU_COUNT; m++) tired[m] = m >= MU_SIDE ? 0.97f : 0.0f;
    sag = hold_with(1.0f, NULL, tired, 2.0, ms, NULL);
    CHECK(fabs(sag) < 40.0);
    /* The trunk's muscles hold the arm's base: tire only the left limbs'. */
    for (int m = 0; m < MU_COUNT; m++) {
        mu_class k = MUSCLE_DEFS[m % MU_SIDE].cls;
        tired[m] = m >= MU_SIDE && k != MU_TRUNK && k != MU_GENERAL ? 0.97f : 0.0f;
    }
    sag = hold_with(1.0f, NULL, tired, 2.0, ms, NULL);
    CHECK(fabs(sag) < 16.0);
    mem_free(ms);
    mem_free(tired);
}

/* Energy: raising the arm does positive work at no better than muscle's
 * efficiency, about a quarter of what it burns; holding it still does
 * next to none, though it still burns energy. */
static void test_muscle_energy(void)
{
    muscles *ms = mem_alloc(sizeof *ms);
    hold_arm(1.0f, 1.0f, 0.1, ms, NULL);
    CHECK(ms->work > 0.5f && ms->work < 0.4f * ms->watts);
    hold_arm(1.0f, 1.0f, 3.0, ms, NULL);
    CHECK(fabsf(ms->work) < 0.1f * ms->watts && ms->watts > 1.0f);
    mem_free(ms);
}

void test_muscle_all(void)
{
    TEST_PART(test_muscle_table);
    TEST_PART(test_muscle_fit);
    TEST_PART(test_muscle_actions);
    TEST_PART(test_muscle_arms);
    TEST_PART(test_muscle_back);
    TEST_PART(test_muscle_weight);
    TEST_PART(test_muscle_strength);
    TEST_PART(test_muscle_curves);
    TEST_PART(test_muscle_activation);
    TEST_PART(test_muscle_fatigue);
    TEST_PART(test_muscle_holds);
    TEST_PART(test_muscle_replay);
    TEST_PART(test_muscle_path);
    TEST_PART(test_muscle_passive);
    TEST_PART(test_muscle_tone);
    TEST_PART(test_muscle_palsy);
    TEST_PART(test_muscle_tired);
    TEST_PART(test_muscle_energy);
}
