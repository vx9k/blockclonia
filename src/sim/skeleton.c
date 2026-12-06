#include "skeleton.h"

#include <stddef.h>

/* de Leva's segments (CREDITS.md). */
enum {
    SEG_HEAD,
    SEG_UPPER_TRUNK,
    SEG_MIDDLE_TRUNK,
    SEG_LOWER_TRUNK,
    SEG_UPPER_ARM,
    SEG_FOREARM,
    SEG_HAND,
    SEG_THIGH,
    SEG_SHANK,
    SEG_FOOT,
    SEG_COUNT
};

/* How a segment's radii of gyration lie on its bone's axes. De Leva gives
 * them about the sagittal (front to back), transverse (side to side) and
 * longitudinal axes of a body standing palms forward. */
enum {
    ALONG_Y, /* the segment runs along y: x is transverse, z sagittal */
    PALM_IN, /* the hand hangs palm to the thigh, a quarter turn from palms forward: x sagittal, z transverse */
    ALONG_Z  /* the foot runs along z: x transverse, y the other */
};

/* Adult male segment parameters (de Leva 1996): the mass as a
 * fraction of the body's, the centre of mass as a fraction of the way from
 * the proximal landmark p0 to the distal p1, and the radii of gyration as
 * fractions of that length. p0 and p1 are in the segment's main bone's
 * frame, at this skeleton's landmarks: the head runs from the crown to the
 * angles of the jaw, the trunk's parts between the notch, xiphoid, navel
 * and hips, the hand from the wrist to the knuckles, and the foot from the
 * heel to the toe tips at half the ankle's height (de Leva places its
 * centre only along its length). */
static const struct {
    float mass, com, r_sag, r_trans, r_long;
    float p0[3], p1[3];
    int axes;
} SEGMENTS[SEG_COUNT] = {
    [SEG_HEAD] = {0.0694f, 0.5976f, 0.362f, 0.376f, 0.312f, {0.0f, SK_HEAD_H, 0.0f}, {0.0f, 0.035f, 0.0f}, ALONG_Y},
    [SEG_UPPER_TRUNK] = {0.1596f, 0.2999f, 0.716f, 0.454f, 0.659f, {0.0f, SK_TRUNK - SK_XIPHOID, 0.0f}, {0}, ALONG_Y},
    [SEG_MIDDLE_TRUNK] = {0.1633f, 0.4502f, 0.482f, 0.383f, 0.468f, {0.0f, SK_XIPHOID - SK_NAVEL, 0.0f}, {0}, ALONG_Y},
    [SEG_LOWER_TRUNK] = {0.1117f, 0.6115f, 0.615f, 0.551f, 0.587f, {0.0f, SK_NAVEL, 0.0f}, {0}, ALONG_Y},
    [SEG_UPPER_ARM] = {0.0271f, 0.5772f, 0.285f, 0.269f, 0.158f, {0}, {0.0f, -SK_UPPER_ARM, 0.0f}, ALONG_Y},
    [SEG_FOREARM] = {0.0162f, 0.4574f, 0.276f, 0.265f, 0.121f, {0}, {0.0f, -SK_FOREARM, 0.0f}, ALONG_Y},
    [SEG_HAND] = {0.0061f, 0.7900f, 0.628f, 0.513f, 0.401f, {0}, {0.0f, -SK_PALM, 0.0f}, PALM_IN},
    [SEG_THIGH] = {0.1416f, 0.4095f, 0.329f, 0.329f, 0.149f, {0}, {0.0f, -SK_THIGH, 0.0f}, ALONG_Y},
    [SEG_SHANK] = {0.0433f, 0.4395f, 0.251f, 0.246f, 0.102f, {0}, {0.0f, -SK_SHANK, 0.0f}, ALONG_Y},
    [SEG_FOOT] = {0.0137f,
                  0.4415f,
                  0.257f,
                  0.245f,
                  0.124f,
                  {0.0f, -0.5f * SK_ANKLE_Y, SK_HEEL},
                  {0.0f, -0.5f * SK_ANKLE_Y, SK_HEEL - SK_FOOT_LEN},
                  ALONG_Z},
};

/* Normal ranges are the AAOS's (CREDITS.md), right side, in this frame's
 * signs: for a bone hanging down, +x swings it forward, +z out to the
 * side and +y turns its front inward; for one standing up (the spine's
 * parts), -x bends it forward. Where the AAOS gives one range for several
 * joints the split is this skeleton's:
 * - the thoracolumbar spine's 80 degrees of flexion, 25 of extension, 35
 *   of side bending and 45 of rotation go mostly to the lumbar spine,
 *   except the rotation, which is mostly thoracic;
 * - the cervical spine's 45, 45, 45 and 60 go 70:30 between the lower
 *   neck and the head's joints in flexion, half and half in rotation (the
 *   atlanto-axial joint turns about half of it).
 * The sternoclavicular joint's ranges are Neumann's (CREDITS.md). */
#define ANY {0}
/* clang-format off */
#define ARM(s, sx)                                                                                                    \
    [SK_SCAPULA_##s] = {SK_CHEST, {(sx) * 0.02f, SK_CHEST_TOP + 0.02f, -0.06f - SK_SPINE_Z}, SK_SADDLE, SK_Y | SK_Z, \
                        {0.0f, -30.0f, -10.0f}, {0.0f, 20.0f, 45.0f}, SEG_UPPER_TRUNK, 0.06f,                         \
                        {0.14f, 0.06f, 0.12f}, {(sx) * 0.07f, -0.01f, 0.06f}},                                        \
    [SK_SHOULDER_##s] = {SK_SCAPULA_##s, {(sx) * (SK_SHOULDER_W * 0.5f - 0.045f), -0.02f, 0.06f}, SK_BALL,           \
                         SK_X | SK_Y | SK_Z, {-60.0f, -90.0f, -30.0f}, {180.0f, 70.0f, 180.0f}, SEG_UPPER_ARM, 0.0f, \
                         ANY, ANY},                                                                                   \
    /* the elbow, with the forearm's pronation (+y) and supination */                                                \
    [SK_SHOULDER_##s + 1] = {SK_SHOULDER_##s, {0.0f, -SK_UPPER_ARM, 0.0f}, SK_SADDLE, SK_X | SK_Y,                   \
                             {0.0f, -80.0f, 0.0f}, {150.0f, 80.0f, 0.0f}, SEG_FOREARM, 0.0f, ANY, ANY},               \
    /* the wrist: radial (+x) and ulnar deviation, extension (+z) and flexion, the palm to the thigh */               \
    [SK_SHOULDER_##s + 2] = {SK_SHOULDER_##s + 1, {0.0f, -SK_FOREARM, 0.0f}, SK_SADDLE, SK_X | SK_Z,                 \
                             {-30.0f, 0.0f, -80.0f}, {20.0f, 0.0f, 70.0f}, SEG_HAND, 0.0f, ANY, ANY},                 \
    /* the four fingers as one ray at the knuckles (metacarpophalangeal joints) */                                    \
    [SK_SHOULDER_##s + 3] = {SK_SHOULDER_##s + 2, {0.0f, -SK_PALM, 0.004f}, SK_HINGE, SK_Z, {0.0f, 0.0f, -90.0f},    \
                             {0.0f, 0.0f, 45.0f}, SEG_HAND, 0.15f, {0.026f, SK_KNUCKLE, 0.078f},                      \
                             {0.0f, -0.5f * SK_KNUCKLE, 0.0f}},                                                       \
    /* the thumb at its carpometacarpal joint: palmar abduction (+x, from 20 degrees in, where the box thumb rests)  \
     * and flexion (-z) */                                                                                            \
    [SK_SHOULDER_##s + 4] = {SK_SHOULDER_##s + 2, {(sx) * -0.012f, -0.025f, -0.04f}, SK_SADDLE, SK_X | SK_Z,         \
                             {-20.0f, 0.0f, -15.0f}, {50.0f, 0.0f, 20.0f}, SEG_HAND, 0.12f, {0.024f, 0.06f, 0.024f},  \
                             {0.0f, -0.03f, 0.0f}},                                                                   \
    /* the fingers' middle joints (proximal interphalangeal) */                                                       \
    [SK_SHOULDER_##s + 5] = {SK_SHOULDER_##s + 3, {0.0f, -SK_KNUCKLE, 0.0f}, SK_HINGE, SK_Z, {0.0f, 0.0f, -100.0f},  \
                             {0.0f, 0.0f, 0.0f}, SEG_HAND, 0.08f, {0.024f, 0.04f, 0.074f}, {0.0f, -0.02f, 0.0f}}
/* The ankle with the subtalar joint: dorsiflexion (+x) and plantar
 * flexion, eversion (+z) and inversion. The AAOS's 50 degrees of plantar
 * flexion are the ankle's alone; the box foot is one rigid piece, so it
 * also takes the midfoot's, which lays the top of the foot flat on the
 * ground in kneeling. */
#define LEG(s, sx)                                                                                                    \
    [SK_HIP_##s] = {SK_PELVIS, {(sx) * (SK_HIP_W * 0.5f - 0.02f), 0.0f, 0.0f}, SK_BALL, SK_X | SK_Y | SK_Z,           \
                    {-30.0f, -45.0f, -30.0f}, {120.0f, 45.0f, 45.0f}, SEG_THIGH, 0.0f, ANY, ANY},                     \
    [SK_HIP_##s + 1] = {SK_HIP_##s, {0.0f, -SK_THIGH, 0.0f}, SK_HINGE, SK_X, {-135.0f, 0.0f, 0.0f}, {0},             \
                        SEG_SHANK, 0.0f, ANY, ANY},                                                                   \
    [SK_HIP_##s + 2] = {SK_HIP_##s + 1, {0.0f, -SK_SHANK, 0.0f}, SK_SADDLE, SK_X | SK_Z, {-85.0f, 0.0f, -35.0f},     \
                        {20.0f, 0.0f, 15.0f}, SEG_FOOT, 0.0f, ANY, ANY},                                              \
    /* the toes at the balls of the feet (metatarsophalangeal joints): extension (+x) and flexion */                  \
    [SK_HIP_##s + 3] = {SK_HIP_##s + 2, {0.0f, -SK_ANKLE_Y + 0.02f, SK_HEEL - (SK_FOOT_LEN - SK_TOES)}, SK_HINGE,    \
                        SK_X, {-45.0f, 0.0f, 0.0f}, {70.0f, 0.0f, 0.0f}, SEG_FOOT, 0.1f, {0.09f, 0.035f, SK_TOES},   \
                        {0.0f, -0.0025f, -0.5f * SK_TOES}}
static const sk_bone BONES[SK_BONES] = {
    [SK_PELVIS] = {-1, {0.0f, SK_HIP_Y, 0.0f}, SK_FREE, 0, {0}, {0}, SEG_LOWER_TRUNK, 0.0f, ANY, ANY},
    [SK_ABDOMEN] = {SK_PELVIS, {0.0f, SK_NAVEL, SK_SPINE_Z}, SK_BALL, SK_X | SK_Y | SK_Z, {-50.0f, -10.0f, -20.0f},
                    {15.0f, 10.0f, 20.0f}, SEG_MIDDLE_TRUNK, 0.0f, ANY, ANY},
    [SK_CHEST] = {SK_ABDOMEN, {0.0f, SK_XIPHOID - SK_NAVEL, 0.0f}, SK_BALL, SK_X | SK_Y | SK_Z,
                  {-30.0f, -35.0f, -15.0f}, {10.0f, 35.0f, 15.0f}, SEG_UPPER_TRUNK, 0.0f, ANY, ANY},
    /* The carved parts weigh what their boxes would at tissue's density,
     * about 1.05 kg/L: the neck between the shoulders and the chin some
     * 0.6 kg. */
    [SK_NECK] = {SK_CHEST, {0.0f, SK_CHEST_TOP + 0.04f, -SK_SPINE_Z}, SK_BALL, SK_X | SK_Y | SK_Z, {-31.5f, -30.0f, -35.0f},
                 {31.5f, 30.0f, 35.0f}, SEG_HEAD, 0.12f, {0.11f, SK_CHIN_Y - SK_SHOULDER_Y - 0.04f, 0.11f},
                 {0.0f, 0.5f * (SK_CHIN_Y - SK_SHOULDER_Y - 0.04f), 0.0f}},
    [SK_HEAD] = {SK_NECK, {0.0f, SK_CHIN_Y - SK_SHOULDER_Y - 0.04f, 0.0f}, SK_BALL, SK_X | SK_Y | SK_Z,
                 {-13.5f, -30.0f, -10.0f}, {13.5f, 30.0f, 10.0f}, SEG_HEAD, 0.0f, ANY, ANY},
    /* Opening (-x): about 45 mm between the incisors, some 25 degrees at the box jaw's length. */
    [SK_JAW] = {SK_HEAD, {0.0f, 0.07f, 0.01f}, SK_HINGE, SK_X, {-25.0f, 0.0f, 0.0f}, {0}, SEG_HEAD, 0.06f,
                {0.13f, 0.035f, 0.04f}, {0.0f, -0.0425f, -0.095f}},
    ARM(R, 1.0f),
    ARM(L, -1.0f),
    LEG(R, 1.0f),
    LEG(L, -1.0f),
};
/* clang-format on */
#undef ARM
#undef LEG
#undef ANY

/* The flesh boxes. The chest is 0.30 m across at the armpits and the
 * shoulder joints sit outside it, so the upper arms clear the ribs. The
 * jaw sits inside the face until it opens; the foot is cut at the balls of
 * the toes, which are lower than the instep. HEM and RIBS are the shirt's
 * hem and the chest box's lower edge above the hips. */
#define HEM 0.12f
#define RIBS 0.29f
/* Laid out by hand: clang-format versions disagree on the braces inside ARM and LEG. */
/* clang-format off */
static const sk_box FLESH[SK_FLESH] = {
    {SK_PELVIS, 0.31f, 0.2f, -0.06f, 0.13f, 0.0f, 0.0f},
    {SK_ABDOMEN, 0.28f, 0.18f, HEM - SK_NAVEL, RIBS - SK_NAVEL, 0.0f, -SK_SPINE_Z},
    {SK_CHEST, 0.30f, 0.21f, RIBS - SK_XIPHOID, SK_CHEST_TOP + 0.02f, 0.0f, -SK_SPINE_Z},
    {SK_SCAPULA_R, 0.05f, 0.12f, 0.0f, 0.03f, 0.065f, 0.06f}, /* trapezius, beside the neck */
    {SK_NECK, 0.11f, 0.11f, -0.02f, SK_CHIN_Y - SK_SHOULDER_Y - 0.02f, 0.0f, 0.0f},
    {SK_HEAD, 0.16f, 0.2f, 0.0f, SK_HEAD_H - 0.025f, 0.0f, -0.01f}, /* face */
    {SK_HEAD, 0.168f, 0.21f, SK_HEAD_H - 0.05f, SK_HEAD_H, 0.0f, 0.0f}, /* hair */
    {SK_HEAD, 0.168f, 0.06f, 0.07f, SK_HEAD_H - 0.03f, 0.0f, 0.08f},
    {SK_HEAD, 0.03f, 0.03f, 0.06f, 0.1f, 0.0f, -0.12f}, /* nose */
    {SK_SCAPULA_L, 0.05f, 0.12f, 0.0f, 0.03f, -0.065f, 0.06f},
    {SK_JAW, 0.13f, 0.04f, -0.06f, -0.025f, 0.0f, -0.095f}, /* the chin, in front of the neck */
#define ARM(s)                                                                      \
    {SK_SHOULDER_##s, 0.095f, 0.1f, 0.03f, -SK_UPPER_ARM, 0.0f, 0.0f},              \
        {SK_SHOULDER_##s + 1, 0.08f, 0.075f, 0.0f, -0.16f, 0.0f, 0.0f},             \
        {SK_SHOULDER_##s + 1, 0.05f, 0.062f, -0.155f, -SK_FOREARM + 0.01f, 0.0f, 0.0f}, /* tapers to the wrist */ \
        {SK_SHOULDER_##s + 2, 0.032f, 0.085f, 0.0f, -SK_PALM, 0.0f, 0.0f},          \
        {SK_SHOULDER_##s + 3, 0.026f, 0.078f, 0.0f, -SK_KNUCKLE, 0.0f, 0.0f},       \
        {SK_SHOULDER_##s + 5, 0.024f, 0.074f, 0.0f, -0.04f, 0.0f, 0.0f},            \
        {SK_SHOULDER_##s + 4, 0.024f, 0.024f, 0.0f, -0.06f, 0.0f, 0.0f}
    ARM(R),
    ARM(L),
#undef ARM
#define LEG(s)                                                                    \
    {SK_HIP_##s, 0.135f, 0.15f, 0.02f, -0.16f, 0.0f, 0.0f},                       \
        {SK_HIP_##s, 0.13f, 0.14f, -0.16f, -SK_THIGH, 0.0f, 0.0f},                \
        {SK_HIP_##s + 1, 0.1f, 0.11f, 0.0f, -SK_SHANK + 0.01f, 0.0f, 0.0f},       \
        {SK_HIP_##s + 2, 0.09f, SK_FOOT_LEN - SK_TOES, 0.015f, -SK_ANKLE_Y, 0.0f, -((SK_FOOT_LEN - SK_TOES) * 0.5f - SK_HEEL)}, \
        {SK_HIP_##s + 3, 0.09f, SK_TOES, 0.015f, -0.02f, 0.0f, -0.5f * SK_TOES}
    LEG(R),
    LEG(L),
#undef LEG
};
/* clang-format on */

const sk_box *skel_flesh(int i) { return i >= 0 && i < SK_FLESH ? &FLESH[i] : NULL; }

const sk_bone *skel_bone(int b) { return b >= 0 && b < SK_BONES ? &BONES[b] : NULL; }

int skel_side(int b)
{
    if (b >= SK_SCAPULA_R && b < SK_SCAPULA_L) return 1;
    if (b >= SK_SCAPULA_L && b < SK_HIP_R) return -1;
    if (b >= SK_HIP_R && b < SK_HIP_L) return 1;
    if (b >= SK_HIP_L && b < SK_BONES) return -1;
    return 0;
}

void skel_limits(int b, float lo[3], float hi[3])
{
    const sk_bone *k = skel_bone(b);
    for (int i = 0; i < 3; i++) lo[i] = hi[i] = 0.0f;
    if (!k) return;
    for (int i = 0; i < 3; i++) {
        lo[i] = k->lo[i];
        hi[i] = k->hi[i];
    }
    if (skel_side(b) >= 0) return;
    /* A mirror image turns the other way about y and z. */
    for (int i = 1; i < 3; i++) {
        float l = lo[i];
        lo[i] = -hi[i];
        hi[i] = -l;
    }
}

void skel_rest(int b, float out[3])
{
    out[0] = out[1] = out[2] = 0.0f;
    for (int i = b; i >= 0 && i < SK_BONES; i = BONES[i].parent)
        for (int k = 0; k < 3; k++) out[k] += BONES[i].at[k];
}

/* The parallel axis theorem: moments about a point d away from the centre
 * of mass add m d^2 about each axis, from d's other two components. */
static void shift(float m, const float d[3], float inertia[3], float sign)
{
    inertia[0] += sign * m * (d[1] * d[1] + d[2] * d[2]);
    inertia[1] += sign * m * (d[0] * d[0] + d[2] * d[2]);
    inertia[2] += sign * m * (d[0] * d[0] + d[1] * d[1]);
}

/* The parts carved out of segment `seg` on side `side`: those on the same
 * side, or either side for a midline segment (the chest's two shoulder
 * girdles). */
static int carved(int b, int seg, int side)
{
    return BONES[b].share > 0.0f && BONES[b].segment == seg && (side == 0 || skel_side(b) == side);
}

void skel_masses(float kg, sk_mass out[SK_BONES])
{
    float rest[SK_BONES][3] = {{0}};
    for (int b = 0; b < SK_BONES; b++) skel_rest(b, rest[b]);
    /* The carved parts first: their share of the segment, centred in their
     * box, with a solid box's moments. Products of inertia are left out
     * throughout; the bones are near enough symmetric about their axes. */
    for (int b = 0; b < SK_BONES; b++) {
        const sk_bone *k = &BONES[b];
        sk_mass *o = &out[b];
        *o = (sk_mass){0};
        if (k->share <= 0.0f) continue;
        o->mass = k->share * SEGMENTS[k->segment].mass * kg;
        const float *s = k->size;
        o->inertia[0] = o->mass * (s[1] * s[1] + s[2] * s[2]) / 12.0f;
        o->inertia[1] = o->mass * (s[0] * s[0] + s[2] * s[2]) / 12.0f;
        o->inertia[2] = o->mass * (s[0] * s[0] + s[1] * s[1]) / 12.0f;
        for (int i = 0; i < 3; i++) o->com[i] = k->mid[i];
    }
    /* Each segment's main bone carries what is left of de Leva's mass,
     * placed so the segment's centre of mass and moments about it come
     * out as his. All frames are parallel at rest, so the sums are taken
     * in the body's frame. */
    for (int b = 0; b < SK_BONES; b++) {
        const sk_bone *k = &BONES[b];
        if (k->share > 0.0f) continue;
        int seg = k->segment, side = skel_side(b);
        float m = SEGMENTS[seg].mass * kg, c[3] = {0}, len2 = 0.0f;
        for (int i = 0; i < 3; i++) {
            float d = SEGMENTS[seg].p1[i] - SEGMENTS[seg].p0[i];
            c[i] = rest[b][i] + SEGMENTS[seg].p0[i] + SEGMENTS[seg].com * d;
            len2 += d * d;
        }
        /* The abdomen and chest turn at the spine; their segments run up
         * the trunk's middle, in front of it. */
        if (b == SK_ABDOMEN || b == SK_CHEST) c[2] -= SK_SPINE_Z;
        float sag = m * SEGMENTS[seg].r_sag * SEGMENTS[seg].r_sag * len2;
        float trans = m * SEGMENTS[seg].r_trans * SEGMENTS[seg].r_trans * len2;
        float lon = m * SEGMENTS[seg].r_long * SEGMENTS[seg].r_long * len2;
        float inertia[3] = {trans, lon, sag};
        if (SEGMENTS[seg].axes == PALM_IN) {
            inertia[0] = sag;
            inertia[2] = trans;
        } else if (SEGMENTS[seg].axes == ALONG_Z) {
            inertia[1] = sag;
            inertia[2] = lon;
        }
        float rm = m, rc[3] = {m * c[0], m * c[1], m * c[2]};
        for (int p = 0; p < SK_BONES; p++) {
            if (!carved(p, seg, side)) continue;
            rm -= out[p].mass;
            for (int i = 0; i < 3; i++) rc[i] -= out[p].mass * (rest[p][i] + out[p].com[i]);
        }
        for (int i = 0; i < 3; i++) rc[i] /= rm;
        for (int p = 0; p < SK_BONES; p++) {
            if (!carved(p, seg, side)) continue;
            float d[3] = {0};
            for (int i = 0; i < 3; i++) {
                d[i] = rest[p][i] + out[p].com[i] - c[i];
                inertia[i] -= out[p].inertia[i];
            }
            shift(out[p].mass, d, inertia, -1.0f);
        }
        const float d[3] = {rc[0] - c[0], rc[1] - c[1], rc[2] - c[2]};
        shift(rm, d, inertia, -1.0f);
        out[b].mass = rm;
        for (int i = 0; i < 3; i++) {
            out[b].com[i] = rc[i] - rest[b][i];
            out[b].inertia[i] = inertia[i];
        }
    }
}
