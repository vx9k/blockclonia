/* The skeleton as data: its table holds together, the left side mirrors
 * the right, and the masses add up to de Leva's body. */
#include <math.h>
#include <stddef.h>

#include "health.h"
#include "mem.h"
#include "skeleton.h"
#include "test_util.h"

static int axis_count(int axes) { return (axes & SK_X ? 1 : 0) + (axes & SK_Y ? 1 : 0) + (axes & SK_Z ? 1 : 0); }

/* Parents come first, a joint's type says how many axes it has, and its
 * range holds the rest pose and nothing on an axis it lacks. */
static void test_skeleton_table(void)
{
    CHECK(skel_bone(-1) == NULL && skel_bone(SK_BONES) == NULL);
    CHECK(skel_bone(SK_PELVIS)->parent == -1 && skel_bone(SK_PELVIS)->type == SK_FREE);
    static const int AXES[] = {[SK_FREE] = 0, [SK_BALL] = 3, [SK_SADDLE] = 2, [SK_HINGE] = 1};
    for (int b = 1; b < SK_BONES; b++) {
        const sk_bone *k = skel_bone(b);
        CHECK(k->parent >= 0 && k->parent < b);
        CHECK(k->type != SK_FREE && axis_count(k->axes) == AXES[k->type]);
        for (int i = 0; i < 3; i++) {
            if (k->axes & (1 << i)) CHECK(k->lo[i] <= 0.0f && k->hi[i] >= 0.0f && k->hi[i] > k->lo[i]);
            else CHECK(k->lo[i] == 0.0f && k->hi[i] == 0.0f);
        }
        CHECK(k->share >= 0.0f && k->share < 0.5f);
    }
    /* The new segments of #132 are there, each with its own joint. */
    CHECK(skel_bone(SK_JAW)->parent == SK_HEAD && skel_bone(SK_JAW)->type == SK_HINGE);
    CHECK(skel_bone(SK_SHOULDER_R)->parent == SK_SCAPULA_R && skel_bone(SK_SCAPULA_R)->parent == SK_CHEST);
    CHECK(skel_bone(SK_SHOULDER_R + 1)->axes == (SK_X | SK_Y)); /* elbow flexion and pronation */
    CHECK(skel_bone(SK_SHOULDER_R + 2)->type == SK_SADDLE);      /* the wrist, two ways */
    CHECK(skel_bone(SK_SHOULDER_R + 5)->parent == SK_SHOULDER_R + 3);
    CHECK(skel_bone(SK_HIP_R + 3)->parent == SK_HIP_R + 2 && skel_bone(SK_HIP_R + 2)->axes == (SK_X | SK_Z));
    CHECK(skel_bone(SK_ABDOMEN)->type == SK_BALL && skel_bone(SK_CHEST)->type == SK_BALL);
}

/* The left side is the right one in a mirror: placed at -x, its ranges
 * turned the other way about y and z, its parents the matching bones. */
static void test_skeleton_mirror(void)
{
    const int pairs[][2] = {{SK_SCAPULA_R, SK_SCAPULA_L}, {SK_HIP_R, SK_HIP_L}};
    const int counts[] = {1 + SK_ARM_BONES, SK_LEG_BONES};
    for (int p = 0; p < 2; p++)
        for (int i = 0; i < counts[p]; i++) {
            int r = pairs[p][0] + i, l = pairs[p][1] + i;
            const sk_bone *kr = skel_bone(r), *kl = skel_bone(l);
            CHECK(skel_side(r) == 1 && skel_side(l) == -1);
            CHECK(kr->at[0] == -kl->at[0] && kr->at[1] == kl->at[1] && kr->at[2] == kl->at[2]);
            CHECK(kr->parent - pairs[p][0] == kl->parent - pairs[p][1] || kr->parent == kl->parent);
            float rlo[3] = {0}, rhi[3] = {0}, llo[3] = {0}, lhi[3] = {0};
            skel_limits(r, rlo, rhi);
            skel_limits(l, llo, lhi);
            CHECK(rlo[0] == llo[0] && rhi[0] == lhi[0]);
            for (int a = 1; a < 3; a++) CHECK(llo[a] == -rhi[a] && lhi[a] == -rlo[a]);
        }
    CHECK(skel_side(SK_HEAD) == 0 && skel_side(SK_PELVIS) == 0);
    float lo[3] = {1.0f, 1.0f, 1.0f}, hi[3] = {1.0f, 1.0f, 1.0f};
    skel_limits(SK_BONES, lo, hi);
    CHECK(lo[0] == 0.0f && hi[2] == 0.0f);
    /* An elbow that only bends one way; a knee that bends the other. */
    skel_limits(SK_SHOULDER_L + 1, lo, hi);
    CHECK(lo[0] == 0.0f && hi[0] >= 145.0f);
    skel_limits(SK_HIP_L + 1, lo, hi);
    CHECK(hi[0] == 0.0f && lo[0] <= -130.0f);
}

/* At rest the joints stand where the proportions put them. */
static void test_skeleton_rest(void)
{
    float at[3] = {0};
    skel_rest(SK_PELVIS, at);
    CHECK(fabsf(at[1] - SK_HIP_Y) < 1e-5f && at[0] == 0.0f);
    skel_rest(SK_HEAD, at);
    CHECK(fabsf(at[1] - SK_CHIN_Y) < 1e-5f);
    skel_rest(SK_HIP_L + 2, at);
    CHECK(fabsf(at[1] - SK_ANKLE_Y) < 1e-5f && at[0] < 0.0f);
    skel_rest(SK_HIP_R + 3, at); /* the balls of the feet, ahead of the ankle, just off the ground */
    CHECK(at[1] > 0.0f && at[1] < 0.03f && at[2] < -0.1f);
    skel_rest(SK_SHOULDER_R, at);
    CHECK(fabsf(at[1] - SK_SHOULDER_Y) < 1e-5f && fabsf(at[2]) < 1e-6f);
    float navel[3] = {0}, xiphoid[3] = {0};
    skel_rest(SK_ABDOMEN, navel);
    skel_rest(SK_CHEST, xiphoid);
    CHECK(navel[1] > SK_HIP_Y + 0.1f && xiphoid[1] > navel[1] + 0.15f && xiphoid[1] < SK_SHOULDER_Y);
    skel_rest(-1, at);
    CHECK(at[0] == 0.0f && at[1] == 0.0f && at[2] == 0.0f);
}

/* The abdomen and chest turn at the spine, behind the trunk's middle,
 * while their flesh, the neck and the shoulders stay where the figure
 * had them, on the middle. */
static void test_skeleton_spine(void)
{
    float at[3] = {0};
    for (int b = SK_ABDOMEN; b <= SK_CHEST; b++) {
        skel_rest(b, at);
        CHECK(fabsf(at[0]) < 1e-6f && fabsf(at[2] - SK_SPINE_Z) < 1e-6f);
    }
    skel_rest(SK_NECK, at);
    CHECK(fabsf(at[2]) < 1e-6f);
    skel_rest(SK_SCAPULA_L, at);
    float r[3] = {0};
    skel_rest(SK_SCAPULA_R, r);
    CHECK(fabsf(at[2] - r[2]) < 1e-6f && r[2] < 0.0f);
    int trunk = 0;
    for (int i = 0; skel_flesh(i); i++) {
        const sk_box *k = skel_flesh(i);
        if (k->bone != SK_ABDOMEN && k->bone != SK_CHEST) continue;
        skel_rest(k->bone, at);
        CHECK(fabsf(at[2] + k->z) < 1e-6f && fabsf(k->x) < 1e-6f);
        trunk++;
    }
    CHECK(trunk == 2);
    /* Behind the middle, but inside the back's box. */
    CHECK(SK_SPINE_Z > 0.03f && SK_SPINE_Z < 0.5f * skel_flesh(1)->d);
}

static float body_com(const sk_mass *m, int axis)
{
    float sum = 0.0f, total = 0.0f;
    for (int b = 0; b < SK_BONES; b++) {
        float at[3] = {0};
        skel_rest(b, at);
        sum += m[b].mass * (at[axis] + m[b].com[axis]);
        total += m[b].mass;
    }
    return sum / total;
}

/* The bones weigh the body, the head with its neck and jaw weighs what de
 * Leva's head does with its centre where his is, and the body's centre of
 * mass stands where an adult's does. */
static void test_skeleton_masses(void)
{
    sk_mass m[SK_BONES] = {{0}};
    skel_masses(75.0f, m);
    float total = 0.0f;
    for (int b = 0; b < SK_BONES; b++) {
        total += m[b].mass;
        CHECK(m[b].mass > 0.0f);
        for (int i = 0; i < 3; i++) CHECK(m[b].inertia[i] > 0.0f && isfinite(m[b].com[i]));
    }
    CHECK(fabsf(total - 75.0f) < 1e-3f);
    float head = m[SK_HEAD].mass + m[SK_NECK].mass + m[SK_JAW].mass;
    CHECK(fabsf(head - 0.0694f * 75.0f) < 1e-3f);
    float neck[3] = {0}, skull[3] = {0}, jaw[3] = {0};
    skel_rest(SK_NECK, neck);
    skel_rest(SK_HEAD, skull);
    skel_rest(SK_JAW, jaw);
    float y = (m[SK_HEAD].mass * (skull[1] + m[SK_HEAD].com[1]) + m[SK_NECK].mass * (neck[1] + m[SK_NECK].com[1]) +
               m[SK_JAW].mass * (jaw[1] + m[SK_JAW].com[1])) /
              head;
    float crown = SK_CHIN_Y + SK_HEAD_H, gonion = SK_CHIN_Y + 0.035f;
    CHECK(fabsf(y - (crown + 0.5976f * (gonion - crown))) < 1e-4f);
    /* An adult man's centre of mass is about 56% of his height up, on the
     * midline. */
    CHECK(body_com(m, 1) > 0.54f * SK_HEIGHT && body_com(m, 1) < 0.58f * SK_HEIGHT);
    CHECK(fabsf(body_com(m, 0)) < 1e-4f && fabsf(body_com(m, 2)) < 0.03f);
    /* The arms and legs are mirror images. */
    CHECK(fabsf(m[SK_SHOULDER_R].mass - m[SK_SHOULDER_L].mass) < 1e-6f);
    CHECK(fabsf(m[SK_SCAPULA_R].com[0] + m[SK_SCAPULA_L].com[0]) < 1e-6f);
    /* A thigh outweighs a shank, which outweighs a forearm. */
    CHECK(m[SK_HIP_R].mass > m[SK_HIP_R + 1].mass && m[SK_HIP_R + 1].mass > m[SK_SHOULDER_R + 1].mass);
    /* Mass and inertia scale with the body's mass; the centres do not move. */
    sk_mass big[SK_BONES] = {{0}};
    skel_masses(90.0f, big);
    for (int b = 0; b < SK_BONES; b++) {
        CHECK(fabsf(big[b].mass - 1.2f * m[b].mass) < 1e-4f * big[b].mass);
        CHECK(fabsf(big[b].inertia[1] - 1.2f * m[b].inertia[1]) < 1e-3f * big[b].inertia[1]);
        CHECK(fabsf(big[b].com[1] - m[b].com[1]) < 1e-5f);
    }
}

/* De Leva's adult male segments (CREDITS.md), restated here to check the
 * skeleton against: the main bone, the joints at the segment's proximal
 * and distal ends, the mass fraction, the centre of mass from the
 * proximal end and the radii of gyration (sagittal, transverse,
 * longitudinal), all fractions. Each runs along y. */
static const struct {
    int bone, top, bottom;
    float mass, com, sag, trans, lon;
} DE_LEVA[] = {
    {SK_CHEST, SK_NECK, SK_CHEST, 0.1596f, 0.2999f, 0.716f, 0.454f, 0.659f},
    {SK_ABDOMEN, SK_CHEST, SK_ABDOMEN, 0.1633f, 0.4502f, 0.482f, 0.383f, 0.468f},
    {SK_PELVIS, SK_ABDOMEN, SK_PELVIS, 0.1117f, 0.6115f, 0.615f, 0.551f, 0.587f},
    {SK_SHOULDER_R, SK_SHOULDER_R, SK_SHOULDER_R + 1, 0.0271f, 0.5772f, 0.285f, 0.269f, 0.158f},
    {SK_SHOULDER_L + 1, SK_SHOULDER_L + 1, SK_SHOULDER_L + 2, 0.0162f, 0.4574f, 0.276f, 0.265f, 0.121f},
    {SK_HIP_R, SK_HIP_R, SK_HIP_R + 1, 0.1416f, 0.4095f, 0.329f, 0.329f, 0.149f},
    {SK_HIP_L + 1, SK_HIP_L + 1, SK_HIP_L + 2, 0.0433f, 0.4395f, 0.251f, 0.246f, 0.102f},
};

/* Whether bone b is part of the segment whose main bone is `bone`. */
static int in_segment(int b, int bone)
{
    int side = skel_side(bone);
    return skel_bone(b)->segment == skel_bone(bone)->segment && (side == 0 || skel_side(b) == side);
}

/* Put back together from its bones, each segment weighs what de Leva's
 * does, its centre of mass sits as far along it, and its moments about
 * that centre are his: carving the girdles out of the chest moved none of
 * it. */
static void test_skeleton_segments(void)
{
    const float kg = 68.0f;
    sk_mass m[SK_BONES] = {{0}};
    skel_masses(kg, m);
    for (size_t s = 0; s < sizeof DE_LEVA / sizeof DE_LEVA[0]; s++) {
        float mass = 0.0f, c[3] = {0}, top[3] = {0}, bottom[3] = {0};
        skel_rest(DE_LEVA[s].top, top);
        skel_rest(DE_LEVA[s].bottom, bottom);
        for (int b = 0; b < SK_BONES; b++) {
            if (!in_segment(b, DE_LEVA[s].bone)) continue;
            float at[3] = {0};
            skel_rest(b, at);
            mass += m[b].mass;
            for (int i = 0; i < 3; i++) c[i] += m[b].mass * (at[i] + m[b].com[i]);
        }
        for (int i = 0; i < 3; i++) c[i] /= mass;
        float inertia[3] = {0};
        for (int b = 0; b < SK_BONES; b++) {
            if (!in_segment(b, DE_LEVA[s].bone)) continue;
            float at[3] = {0};
            skel_rest(b, at);
            const float d[3] = {at[0] + m[b].com[0] - c[0], at[1] + m[b].com[1] - c[1], at[2] + m[b].com[2] - c[2]};
            inertia[0] += m[b].inertia[0] + m[b].mass * (d[1] * d[1] + d[2] * d[2]);
            inertia[1] += m[b].inertia[1] + m[b].mass * (d[0] * d[0] + d[2] * d[2]);
            inertia[2] += m[b].inertia[2] + m[b].mass * (d[0] * d[0] + d[1] * d[1]);
        }
        float len = fabsf(top[1] - bottom[1]), want = DE_LEVA[s].mass * kg;
        CHECK(fabsf(mass - want) < 1e-4f * kg);
        CHECK(fabsf(c[1] - (top[1] + DE_LEVA[s].com * (bottom[1] - top[1]))) < 1e-4f);
        /* A limb's centre is on its axis; the trunk's on the body's middle,
         * in front of the spine its joints turn on. */
        float mid = DE_LEVA[s].bone <= SK_CHEST ? 0.0f : top[2];
        CHECK(fabsf(c[0] - top[0]) < 1e-4f && fabsf(c[2] - mid) < 1e-4f);
        const float radius[3] = {DE_LEVA[s].trans, DE_LEVA[s].lon, DE_LEVA[s].sag};
        for (int i = 0; i < 3; i++) {
            float r = radius[i] * len;
            CHECK(fabsf(inertia[i] - want * r * r) < 2e-3f * want * r * r);
        }
    }
}

/* Each body draws its own mass within an adult range; the reference body
 * weighs the mean. */
static void test_skeleton_body_mass(void)
{
    health *h = mem_alloc(sizeof *h);
    health_init(h, 3);
    CHECK(h->base.mass == 75.0f);
    float lo = 1e9f, hi = 0.0f;
    for (uint32_t seed = 1; seed < 40; seed++) {
        health_init_varied(h, seed);
        lo = fminf(lo, h->base.mass);
        hi = fmaxf(hi, h->base.mass);
    }
    CHECK(lo >= 60.0f && hi <= 90.0f && hi - lo > 15.0f);
    mem_free(h);
}

/* A body's mass is part of its constitution: the same seed draws the same
 * mass, and a saved or sent body keeps it. */
static void test_skeleton_mass_kept(void)
{
    health *h = mem_alloc(sizeof *h), *back = mem_alloc(sizeof *back);
    health_init_varied(h, 7);
    health_init_varied(back, 7);
    CHECK(h->base.mass == back->base.mass);
    health_init_varied(back, 8);
    CHECK(h->base.mass != back->base.mass);
    uint8_t *buf = mem_alloc(HEALTH_NET_MAX);
    size_t n = health_encode(h, buf, HEALTH_NET_MAX);
    health_init(back, 1);
    CHECK(n > 0 && health_decode(back, buf, n) == 0 && back->base.mass == h->base.mass);
    mem_free(buf);
    mem_free(back);
    mem_free(h);
}

void test_skeleton_all(void)
{
    test_skeleton_table();
    test_skeleton_mirror();
    test_skeleton_rest();
    test_skeleton_spine();
    test_skeleton_masses();
    test_skeleton_segments();
    test_skeleton_body_mass();
    test_skeleton_mass_kept();
}
