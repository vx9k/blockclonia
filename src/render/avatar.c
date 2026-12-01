#include "avatar.h"
#include "anim.h"
#include "block.h"

#include <math.h>
#include <string.h>

/* Frame: x is the figure's right, y up, -z forward, metres, origin under
 * the feet. A bone turns about its joint by XYZ Euler angles (the matrix
 * is Rx Ry Rz) in skeleton.h's signs: positive x turns a hanging limb
 * forward, so hip, shoulder and elbow flexion are positive and knee
 * flexion negative. */

#define PI_F 3.14159265f
#define DEG (PI_F / 180.0f)

#define HIP_Y SK_HIP_Y
#define ANKLE_Y SK_ANKLE_Y
#define SHOULDER_Y SK_SHOULDER_Y
#define CHIN_Y SK_CHIN_Y
#define UPPER_ARM SK_UPPER_ARM
#define FOREARM SK_FOREARM
#define FOOT_LEN SK_FOOT_LEN
#define HEAD_H SK_HEAD_H
#define THIGH SK_THIGH
#define SHANK SK_SHANK
#define CHEST_TOP SK_CHEST_TOP
#define HEEL SK_HEEL
#define TOES SK_TOES
/* The shirt's hem and the chest box's lower edge, above the hips. */
#define HEM 0.12f
#define RIBS 0.29f

/* The boxes: a bone, width (x) and depth (z), the span y0..y1 along the
 * bone, the centre's x and z, and the layers. The chest is 0.30 m across
 * at the armpits and the shoulder joints sit outside it, so the upper arms
 * clear the ribs. The jaw sits inside the face until it opens. */
/* Laid out by hand: clang-format versions disagree on the braces inside ARM and LEG. */
/* clang-format off */
#define SKIN ((uint32_t)T_SKIN * 0x010101u)
#define LINEN ((uint32_t)T_LINEN * 0x010101u)
#define SHORTS ((uint32_t)T_LINEN_DARK * 0x010101u)
#define HAIR ((uint32_t)T_HAIR * 0x010101u)
static const struct {
    int bone;
    float w, d, y0, y1, x, z;
    uint32_t tex;
} BOXES[AVATAR_BOXES] = {
    {SK_PELVIS, 0.31f, 0.2f, -0.06f, 0.13f, 0.0f, 0.0f, SHORTS},
    {SK_ABDOMEN, 0.28f, 0.18f, HEM - SK_NAVEL, RIBS - SK_NAVEL, 0.0f, 0.0f, LINEN},
    {SK_CHEST, 0.30f, 0.21f, RIBS - SK_XIPHOID, CHEST_TOP + 0.02f, 0.0f, 0.0f, LINEN},
    {SK_SCAPULA_R, 0.05f, 0.12f, 0.0f, 0.03f, 0.065f, 0.06f, SKIN}, /* trapezius, beside the neck */
    {SK_NECK, 0.11f, 0.11f, -0.02f, CHIN_Y - SHOULDER_Y - 0.02f, 0.0f, 0.0f, SKIN},
    {SK_HEAD, 0.16f, 0.2f, 0.0f, HEAD_H - 0.025f, 0.0f, -0.01f, 0},                   /* face: tex set below */
    {SK_HEAD, 0.168f, 0.21f, HEAD_H - 0.05f, HEAD_H, 0.0f, 0.0f, HAIR},
    {SK_HEAD, 0.168f, 0.06f, 0.07f, HEAD_H - 0.03f, 0.0f, 0.08f, HAIR},
    {SK_HEAD, 0.03f, 0.03f, 0.06f, 0.1f, 0.0f, -0.12f, SKIN}, /* nose */
    {SK_SCAPULA_L, 0.05f, 0.12f, 0.0f, 0.03f, -0.065f, 0.06f, SKIN},
    {SK_JAW, 0.13f, 0.04f, -0.06f, -0.025f, 0.0f, -0.095f, SKIN}, /* the chin, in front of the neck */
#define ARM(s)                                                                          \
    {SK_SHOULDER_##s, 0.095f, 0.1f, 0.03f, -UPPER_ARM, 0.0f, 0.0f, SKIN},               \
        {SK_SHOULDER_##s + 1, 0.08f, 0.075f, 0.0f, -0.16f, 0.0f, 0.0f, SKIN},           \
        {SK_SHOULDER_##s + 1, 0.05f, 0.062f, -0.155f, -FOREARM + 0.01f, 0.0f, 0.0f, SKIN}, /* tapers to the wrist */ \
        {SK_SHOULDER_##s + 2, 0.032f, 0.085f, 0.0f, -SK_PALM, 0.0f, 0.0f, SKIN},        \
        {SK_SHOULDER_##s + 3, 0.026f, 0.078f, 0.0f, -SK_KNUCKLE, 0.0f, 0.0f, SKIN},     \
        {SK_SHOULDER_##s + 5, 0.024f, 0.074f, 0.0f, -0.04f, 0.0f, 0.0f, SKIN},          \
        {SK_SHOULDER_##s + 4, 0.024f, 0.024f, 0.0f, -0.06f, 0.0f, 0.0f, SKIN}
    ARM(R),
    ARM(L),
#undef ARM
/* The foot is cut at the balls of the toes; the toes are lower than the
 * instep. */
#define LEG(s)                                                                 \
    {SK_HIP_##s, 0.135f, 0.15f, 0.02f, -0.16f, 0.0f, 0.0f, SHORTS},            \
        {SK_HIP_##s, 0.13f, 0.14f, -0.16f, -THIGH, 0.0f, 0.0f, SKIN},          \
        {SK_HIP_##s + 1, 0.1f, 0.11f, 0.0f, -SHANK + 0.01f, 0.0f, 0.0f, SKIN}, \
        {SK_HIP_##s + 2, 0.09f, FOOT_LEN - TOES, 0.015f, -ANKLE_Y, 0.0f, -((FOOT_LEN - TOES) * 0.5f - HEEL), SKIN}, \
        {SK_HIP_##s + 3, 0.09f, TOES, 0.015f, -0.02f, 0.0f, -0.5f * TOES, SKIN}
    LEG(R),
    LEG(L),
#undef LEG
    /* clang-format on */
};
#define FACE_BOX 5
#define CHEST_BOX 2

int avatar_box_bone(int box) { return box >= 0 && box < AVATAR_BOXES ? BOXES[box].bone : -1; }

int avatar_bone_parent(int bone)
{
    const sk_bone *k = skel_bone(bone);
    return k ? k->parent : -1;
}

/* ---- gaits */

/* A joint's angle through the stride: degrees at percentages of it. */
typedef struct {
    float at, deg;
} key;

/* Leg angles from gait-lab recordings of adults (Perry's phases: heel
 * strike at 0%, toe off near 60% walking and 40% running), smoothed. The
 * arm swings against the opposite leg, its shoulder angle scaled from that
 * leg's hip between hip_lo and hip_hi; the elbow bends more as it comes
 * forward. lean is the trunk's forward tilt, twist the pelvis's turn and
 * drop its sideways dip on the swing side, all in degrees. */
typedef struct {
    key hip[10], knee[10], ankle[10];
    int nhip, nknee, nankle;
    float hip_lo, hip_hi, shoulder, elbow_back, elbow_fwd, lean, twist, drop, abduct;
} gait;

static const gait WALK = {
    {{0, 30}, {12, 26}, {30, 10}, {50, -8}, {57, -10}, {65, -2}, {78, 22}, {88, 32}, {100, 30}},
    {{0, 3}, {15, 18}, {32, 8}, {42, 5}, {52, 12}, {62, 38}, {72, 62}, {84, 36}, {95, 4}, {100, 3}},
    {{0, 0}, {8, -6}, {28, 4}, {48, 10}, {62, -18}, {72, -8}, {86, 0}, {100, 0}},
    9,
    10,
    8,
    -10.0f,
    32.0f,
    15.0f,
    12.0f,
    30.0f,
    3.0f,
    4.0f,
    3.0f,
    8.0f,
};
static const gait RUN = {
    {{0, 48}, {14, 26}, {30, 0}, {44, -18}, {52, -14}, {66, 30}, {78, 66}, {90, 58}, {100, 48}},
    {{0, 22}, {12, 42}, {30, 26}, {44, 18}, {56, 60}, {68, 108}, {80, 96}, {92, 40}, {100, 22}},
    {{0, 4}, {12, 16}, {30, 8}, {44, -26}, {58, -18}, {76, 4}, {100, 4}},
    9,
    9,
    7,
    -18.0f,
    66.0f,
    42.0f,
    85.0f,
    100.0f,
    13.0f,
    8.0f,
    2.0f,
    12.0f,
};
static const gait SNEAK = {
    {{0, 52}, {20, 44}, {45, 26}, {55, 24}, {70, 44}, {85, 60}, {100, 52}},
    {{0, 48}, {20, 54}, {45, 42}, {60, 60}, {75, 82}, {90, 58}, {100, 48}},
    {{0, 8}, {25, 18}, {48, 20}, {62, -4}, {80, 4}, {100, 8}},
    7,
    7,
    6,
    24.0f,
    60.0f,
    8.0f,
    40.0f,
    55.0f,
    24.0f,
    3.0f,
    2.0f,
    8.0f,
};

/* A monotone cubic through periodic keyframes (Fritsch-Carlson with the
 * harmonic mean of the neighbouring slopes), so a joint never overshoots
 * past a recorded angle the way a plain spline would. x is in percent. */
static float sample(const key *k, int n, float x)
{
    x = fmodf(x, 100.0f);
    if (x < 0.0f) x += 100.0f;
    int i = 0;
    while (i < n - 2 && x > k[i + 1].at) i++;
    float d[3] = {0}; /* slopes before, of and after the piece i..i+1 */
    for (int j = 0; j < 3; j++) {
        int a = i - 1 + j;
        if (a < 0) a = n - 2; /* the last piece wraps round to the first */
        if (a > n - 2) a = 0;
        d[j] = (k[a + 1].deg - k[a].deg) / (k[a + 1].at - k[a].at);
    }
    float m0 = d[0] * d[1] <= 0.0f ? 0.0f : 2.0f * d[0] * d[1] / (d[0] + d[1]);
    float m1 = d[1] * d[2] <= 0.0f ? 0.0f : 2.0f * d[1] * d[2] / (d[1] + d[2]);
    float h = k[i + 1].at - k[i].at, t = (x - k[i].at) / h, t2 = t * t, t3 = t2 * t;
    return (2.0f * t3 - 3.0f * t2 + 1.0f) * k[i].deg + (t3 - 2.0f * t2 + t) * h * m0 +
           (-2.0f * t3 + 3.0f * t2) * k[i + 1].deg + (t3 - t2) * h * m1;
}

/* Joint angles in degrees, per side (0 right, 1 left), in the gait tables'
 * sense: flexion positive, ankle positive toes up. */
typedef struct {
    float hip[2], knee[2], ankle[2], shoulder[2], elbow[2];
    float stance, abduct, lean, twist, drop, chest_twist;
    float neck;  /* the head raised, degrees: looking ahead down on the hands */
    float wrist; /* the wrists extended, degrees: flat on the ground under the shoulders */
    float shoulder_rot, pronate; /* the arms turned in and the forearms pronated, degrees: palms down */
    float fingers;               /* the knuckles bent, degrees */
} joints;

/* Fingers hang a little curled, toward the thigh. */
#define FINGERS_RELAXED 25.0f

static void gait_joints(const gait *g, float phase, joints *j)
{
    float ph = phase * 100.0f;
    float mid = 0.5f * (g->hip_hi + g->hip_lo), half = 0.5f * (g->hip_hi - g->hip_lo);
    for (int s = 0; s < 2; s++) {
        float p = s ? ph + 50.0f : ph;
        j->hip[s] = sample(g->hip, g->nhip, p);
        j->knee[s] = sample(g->knee, g->nknee, p);
        j->ankle[s] = sample(g->ankle, g->nankle, p);
        /* The arm follows the other leg's hip about 5% of a stride late. */
        float fwd = (sample(g->hip, g->nhip, p + 50.0f - 5.0f) - mid) / half;
        j->shoulder[s] = g->shoulder * fwd;
        j->elbow[s] = g->elbow_back + (g->elbow_fwd - g->elbow_back) * fmaxf(0.0f, fwd);
    }
    float a = 2.0f * PI_F * phase;
    j->stance = 0.0f;
    j->abduct = g->abduct;
    j->lean = g->lean;
    j->twist = g->twist * cosf(a);      /* the pelvis turns with the leading leg */
    j->drop = g->drop * sinf(2.0f * a); /* and dips on the swing side, once a step */
    j->chest_twist = -1.2f * j->twist;  /* the chest turns against it */
    j->fingers = FINGERS_RELAXED;
}

/* Standing: knees just off locked, feet a little apart, arms hanging clear
 * of the thighs. Crouched (sneaking in place): hips and knees bent with
 * the feet flat (ankle = knee - hip) and the trunk over the feet. */
static const joints STAND = {{0, 0}, {2, 2}, {0, 0}, {0, 0}, {10, 10}, 2.0f, 8.0f, 0,
                             0,      0,      0,      0,      0,        0,    0,    FINGERS_RELAXED};
static const joints CROUCH = {{60, 60}, {75, 75}, {15, 15}, {5, 5}, {40, 40}, 3.0f, 8.0f, 28.0f,
                              0,        0,        0,        0,      0,        0,    0,    FINGERS_RELAXED};
/* Sitting on the ground with the knees softly up: the hips about 2 cm off
 * the ground, the thighs rising 25 degrees to knees about 26 cm high and
 * the feet flat out in front (ankle = knee - hip again), the hands on the
 * thighs and the trunk tipped 5 degrees back. Higher knees would be truer
 * to life, but past 115 degrees at the hip a box thigh passes into a box
 * belly. */
static const joints SIT = {{115, 115}, {50, 50}, {-65, -65}, {20, 20}, {30, 30}, 4.0f, 10.0f, -5.0f,
                           0,          0,        0,          0,        0,        0,    0,     FINGERS_RELAXED};
/* Kneeling upright: the thighs straight down from the hips, the shins
 * flat on the ground behind and the feet on their tops (pointed back),
 * the hands at the sides. */
static const joints KNEEL = {{0, 0}, {90, 90}, {-85, -85}, {5, 5}, {15, 15}, 4.0f, 8.0f, 0,
                             0,      0,        0,          0,      0,        0,    0,    FINGERS_RELAXED};
/* On hands and knees the arms are longer than the thighs, so the trunk
 * tips CRAWL_TIP of the way to level, the shoulders above the hips: the
 * thighs and arms hang straight down (flexed as far as the trunk tips),
 * the shins lie flat behind and the head is raised to look ahead. The
 * hands lie flat, fingers forward: the arms turned in and the forearms
 * pronated until the palms face the ground, the wrists extended. */
#define CRAWL_TIP 0.8f
static const joints CRAWL = {{72, 72}, {90, 90}, {-85, -85}, {72, 72}, {5, 5}, 4.0f,  6.0f,  0,
                             0,        0,        0,          15.0f,    70.0f,  10.0f, 80.0f, 0};
/* Prone on the forearms the trunk rises PRONE_LIFT off flat about the
 * hips, onto upper arms that hang straight down to the elbows, the
 * forearms ahead on the ground; the legs lie straight out behind (the hips
 * extended as far as the trunk rose) with the feet pointed. */
#define PRONE_LIFT 0.33f
/* Sitting on an edge: the thighs level on the seat, the shins hanging
 * straight down from the knees with the feet relaxed, the hands on the
 * thighs. The figure then rests on its seat, not its feet. */
static const joints EDGE = {{90, 90}, {90, 90}, {0, 0}, {25, 25}, {45, 45}, 4.0f, 8.0f, 0,
                            0,        0,        0,      0,        0,        0,    0,    FINGERS_RELAXED};
/* The forearms lie palms down. */
static const joints PRONE = {{-30, -30}, {0, 0}, {-85, -85}, {60, 60}, {90, 90}, 4.0f,  12.0f, 0,
                             0,          0,      0,          10.0f,    0,        10.0f, 80.0f, 0};

static void mix(joints *a, const joints *b, float t)
{
    float *x = (float *)a;
    const float *y = (const float *)b;
    for (size_t i = 0; i < sizeof(joints) / sizeof(float); i++) x[i] += (y[i] - x[i]) * t;
}

static float smooth(float lo, float hi, float v)
{
    float t = anim_clamp01((v - lo) / (hi - lo));
    return t * t * (3.0f - 2.0f * t);
}

/* Below about 2 m/s people walk; by 2.8 m/s they run (the walk-run
 * transition is near 2 m/s). The game's 4 m/s walk is a jog. */
static float run_weight(float speed) { return smooth(1.8f, 2.8f, speed); }

float avatar_stride(float speed, float sneak)
{
    /* Stride grows with speed until the legs run out of reach, then the
     * cadence rises instead: 1.5 m at a 1.4 m/s walk (about 112 steps a
     * minute), 2.5 m jogging at 4 m/s, 3.4 m sprinting. */
    float v = isfinite(speed) ? fmaxf(speed, 0.0f) : 0.0f;
    float walk = fminf(0.65f + 0.6f * v, 1.6f), run = fminf(1.2f + 0.33f * v, 3.4f);
    float r = run_weight(v), s = isfinite(sneak) ? anim_clamp01(sneak) : 0.0f;
    return (1.0f - s) * (walk + (run - walk) * r) + s * 0.9f;
}

/* ---- animation state */

#define SPEED_TAU 0.15f /* s: the gait follows a change of pace this quickly */
#define SNEAK_RATE 5.0f /* 1/s */
#define TELEPORT 4.0    /* m in one frame */
#define BREATH_S 4.0f   /* 15 breaths a minute */
#define TIME_WRAP 3600.0f

void avatar_anim_update(avatar_anim *a, double x, double z, int sneaking, int flying, float dt)
{
    if (!isfinite(a->phase) || !isfinite(a->speed) || !isfinite(a->sneak) || !isfinite(a->time) || !isfinite(a->sit) ||
        !isfinite(a->lie) || !isfinite(a->roll) || !isfinite(a->kneel) || !isfinite(a->crawl) || !isfinite(a->prop) ||
        !isfinite(a->hang))
        memset(a, 0, sizeof *a);
    if (!isfinite(dt) || dt < 0.0f) dt = 0.0f;
    if (!isfinite(x) || !isfinite(z)) return;
    double dx = a->seen ? x - a->x : 0.0, dz = a->seen ? z - a->z : 0.0;
    double dist = sqrt(dx * dx + dz * dz);
    if (dist > TELEPORT) {
        dist = 0.0;
        a->speed = 0.0f;
    }
    a->x = x;
    a->z = z;
    a->seen = 1;
    a->time = fmodf(a->time + dt, TIME_WRAP);
    a->sneak = anim_approach(a->sneak, sneaking ? 1.0f : 0.0f, SNEAK_RATE, dt);
    if (flying) dist = 0.0;
    float before = avatar_stride(a->speed, a->sneak);
    if (dt > 0.0f) {
        float v = (float)(dist / (double)dt);
        a->speed += (v - a->speed) * (1.0f - expf(-dt / SPEED_TAU));
    }
    /* The stride moves on with the ground covered, not the clock, so the
     * feet keep pace at any frame rate; averaging the stride over the
     * frame keeps a change of pace from drifting with the frame rate. */
    float per_m = 0.5f * (1.0f / before + 1.0f / avatar_stride(a->speed, a->sneak));
    a->phase = fmodf(a->phase + (float)dist * per_m, 1.0f);
}

static float unit(float v) { return isfinite(v) ? anim_clamp01(v) : 0.0f; }

void avatar_anim_hold(avatar_anim *a, const posture_shape *s)
{
    a->sneak = unit(s->crouch);
    a->sit = unit(s->sit);
    a->lie = unit(s->lie);
    a->roll = isfinite(s->roll) ? s->roll : 0.0f;
    a->kneel = unit(s->kneel);
    a->crawl = unit(s->crawl);
    a->prop = unit(s->prop);
    a->hang = unit(s->hang);
}

/* ---- posing */

typedef struct {
    quat q;
    float p[3];
} xform;

static quat euler(float x, float y, float z)
{
    return quat_mul(quat_axis(1.0f, 0.0f, 0.0f, x),
                    quat_mul(quat_axis(0.0f, 1.0f, 0.0f, y), quat_axis(0.0f, 0.0f, 1.0f, z)));
}

/* The spine's parts share a lean in proportion to their ranges
 * (skeleton.c): the lumbar spine takes 50 of the 80 degrees of flexion,
 * the lower neck 70% of a nod. */
#define LUMBAR_SHARE 0.625f
#define NECK_SHARE 0.7f
#define THUMB_REST (-20.0f) /* degrees: the thumb held in by the palm */

/* Every bone's joint angles, degrees about its x, y and z, for these
 * joint angles; the left side turns the other way about y and z. */
static void bone_angles(const joints *j, float pitch, float breath, float r[SK_BONES][3])
{
    memset(r, 0, sizeof(float[SK_BONES][3]));
    r[SK_PELVIS][1] = j->twist;
    r[SK_PELVIS][2] = -j->drop;
    r[SK_ABDOMEN][0] = -LUMBAR_SHARE * j->lean;
    r[SK_CHEST][0] = -(1.0f - LUMBAR_SHARE) * j->lean + 0.6f * breath;
    r[SK_CHEST][1] = j->chest_twist;
    /* The head tilts back against the trunk's lean so the eyes stay level,
     * and the neck and head share the look up or down, the neck taking
     * more (bending at its base carries the head clear of the chest). The
     * head bows about 37 degrees and tips back about 43 from the trunk,
     * counting what it already tips over a lean; the eyes do the rest.
     * Further, a box chin or skull would sink into the chest or shoulders
     * where a real one only meets them. */
    float up = 0.75f - (0.8f * j->lean + j->neck) * DEG;
    float look = fminf(fmaxf(pitch, -0.65f), up);
    float nod = 0.8f * j->lean + j->neck + look / DEG;
    r[SK_NECK][0] = NECK_SHARE * nod;
    r[SK_HEAD][0] = (1.0f - NECK_SHARE) * nod;
    for (int s = 0; s < 2; s++) {
        float sx = s ? -1.0f : 1.0f;
        int arm = s ? SK_SHOULDER_L : SK_SHOULDER_R, leg = s ? SK_HIP_L : SK_HIP_R;
        r[arm][0] = j->shoulder[s];
        r[arm][1] = sx * j->shoulder_rot;
        r[arm][2] = sx * j->abduct;
        r[arm + 1][0] = j->elbow[s];
        r[arm + 1][1] = sx * j->pronate;
        r[arm + 2][2] = sx * j->wrist;
        r[arm + 3][2] = -sx * j->fingers;
        r[arm + 4][0] = THUMB_REST;
        r[leg][0] = j->hip[s];
        r[leg][2] = sx * j->stance;
        r[leg + 1][0] = -j->knee[s];
        r[leg + 2][0] = j->ankle[s];
    }
}

/* Local rotations of every bone for these joint angles. */
static void bone_turns(const joints *j, float pitch, float breath, quat *r)
{
    float a[SK_BONES][3] = {{0}};
    bone_angles(j, pitch, breath, a);
    for (int b = 0; b < SK_BONES; b++) r[b] = euler(a[b][0] * DEG, a[b][1] * DEG, a[b][2] * DEG);
}

static void pose_joints(const avatar_anim *a, joints *j)
{
    float v = isfinite(a->speed) ? fmaxf(a->speed, 0.0f) : 0.0f, s = isfinite(a->sneak) ? anim_clamp01(a->sneak) : 0.0f;
    float phase = isfinite(a->phase) ? a->phase : 0.0f;
    joints walk = {0}, run = {0}, sneak = {0};
    gait_joints(&WALK, phase, &walk);
    gait_joints(&RUN, phase, &run);
    gait_joints(&SNEAK, phase, &sneak);
    mix(&walk, &run, run_weight(v));
    mix(&walk, &sneak, s);
    /* Lying back from sitting, the hips open as the trunk goes down; lying
     * down from the hands, the knees straighten. */
    float lie = unit(a->lie), up = 1.0f - lie;
    float sit = unit(a->sit) * up, kneel = unit(a->kneel) * up, crawl = unit(a->crawl) * up, prop = unit(a->prop);
    *j = STAND;
    mix(j, &CROUCH, s);
    mix(j, &walk, smooth(0.05f, 0.6f, v) * (1.0f - sit)); /* from standing into the stride as it gets going */
    mix(j, &SIT, sit);
    mix(j, &EDGE, sit * unit(a->hang));
    mix(j, &KNEEL, kneel);
    mix(j, &CRAWL, crawl);
    mix(j, &PRONE, prop);
    /* Crawling, each knee comes forward with the opposite hand, the knee
     * bending with the hip so the shin stays flat behind it; prone, the
     * elbows drag the body on the same beat. */
    float beat = 20.0f * smooth(0.05f, 0.3f, v) * sinf(2.0f * PI_F * phase);
    float swing = beat * fminf(crawl + prop, 1.0f);
    /* Prone, the hips are already as far back as they go: each knee is
     * drawn up by bending its hip, then lies back down. */
    j->hip[0] += beat * crawl + fmaxf(beat, 0.0f) * prop;
    j->hip[1] += -beat * crawl + fmaxf(-beat, 0.0f) * prop;
    j->knee[0] += swing * crawl;
    j->knee[1] -= swing * crawl;
    j->shoulder[0] -= swing;
    j->shoulder[1] += swing;
}

/* The shins and feet: what hangs below the seat on an edge. */
static int hangs(int bone)
{
    return (bone > SK_HIP_R && bone < SK_HIP_R + SK_LEG_BONES) || (bone > SK_HIP_L && bone < SK_HIP_L + SK_LEG_BONES);
}

static int in_arm(int bone)
{
    return (bone >= SK_SHOULDER_R && bone < SK_SHOULDER_R + SK_ARM_BONES) ||
           (bone >= SK_SHOULDER_L && bone < SK_SHOULDER_L + SK_ARM_BONES);
}

/* The eyes, in the head bone's frame: halfway up the head, at the face. */
static const float EYES[3] = {0.0f, 0.115f, -0.1f};

/* Poses every box with the root at the origin, before standing the figure
 * on its lowest point (returned). eyes gets where the eyes are, and bones
 * (if not NULL) every bone. */
static float pose(const avatar_anim *a, float yaw, float pitch, int dead, float light, entity_instance *e,
                  float eyes[3], xform *bones)
{
    joints j = {0};
    pose_joints(a, &j);
    float t = isfinite(a->time) ? a->time : 0.0f;
    float breath = sinf(2.0f * PI_F * t / BREATH_S);
    quat turn[SK_BONES] = {{0}};
    bone_turns(&j, isfinite(pitch) ? pitch : 0.0f, breath, turn);

    /* Facing yaw: forward is -z turned toward +x, so -yaw about +y. Lying,
     * the figure tips forward about the pelvis until its head points along
     * the yaw, turned about its own length by the roll; dead and not held
     * lying, it lies on its front. */
    quat root = quat_axis(0.0f, 1.0f, 0.0f, isfinite(yaw) ? -yaw : 0.0f);
    float lie = unit(a->lie), roll = isfinite(a->roll) ? a->roll : 0.0f;
    if (dead && lie <= 0.0f) lie = 1.0f;
    lie += CRAWL_TIP * unit(a->crawl) * (1.0f - lie) - PRONE_LIFT * unit(a->prop); /* down on the hands or arms */
    root = quat_mul(root, quat_mul(quat_axis(1.0f, 0.0f, 0.0f, -0.5f * PI_F * lie), quat_axis(0.0f, 1.0f, 0.0f, roll)));
    xform w[SK_BONES] = {0};
    /* The pelvis stays over the feet whatever the tip: a body lies across
     * the spot it stood on, not a body's length beyond it. */
    const quat level = quat_axis(0.0f, 1.0f, 0.0f, isfinite(yaw) ? -yaw : 0.0f);
    for (int b = 0; b < SK_BONES; b++) {
        const sk_bone *bone = skel_bone(b);
        int p = bone->parent;
        quat pq = p < 0 ? root : w[p].q;
        float off[3] = {0};
        quat_apply(p < 0 ? level : pq, bone->at, off);
        for (int k = 0; k < 3; k++) w[b].p[k] = (p < 0 ? 0.0f : w[p].p[k]) + off[k];
        w[b].q = quat_norm(quat_mul(pq, turn[b]));
    }
    if (bones) memcpy(bones, w, sizeof w);

    float at[3] = {0};
    quat_apply(w[SK_HEAD].q, EYES, at);
    for (int k = 0; k < 3; k++) eyes[k] = w[SK_HEAD].p[k] + at[k];
    float low = 1e9f, seat = 1e9f;
    for (int i = 0; i < AVATAR_BOXES; i++) {
        const xform *x = &w[BOXES[i].bone];
        float sy = 1.0f, sz = 1.0f;
        if (i == CHEST_BOX) { /* the ribs rise and the chest deepens a little with each breath */
            sy += 0.008f * breath;
            sz += 0.02f * breath;
        }
        const float c[3] = {BOXES[i].x, 0.5f * (BOXES[i].y0 + BOXES[i].y1), BOXES[i].z};
        float r[3] = {0};
        quat_apply(x->q, c, r);
        for (int k = 0; k < 3; k++) e[i].pos[k] = x->p[k] + r[k];
        entity_set_rot(&e[i], x->q);
        e[i].scale[0] = BOXES[i].w;
        e[i].scale[1] = fabsf(BOXES[i].y1 - BOXES[i].y0) * sy;
        e[i].scale[2] = BOXES[i].d * sz;
        e[i].tex = i == FACE_BOX ? entity_tex(T_SKIN, T_SKIN, T_SKIN, T_FACE) : BOXES[i].tex;
        e[i].light = light;
        for (int c8 = 0; c8 < 8; c8++) {
            const float v[3] = {(c8 & 1 ? 0.5f : -0.5f) * e[i].scale[0], (c8 & 2 ? 0.5f : -0.5f) * e[i].scale[1],
                                (c8 & 4 ? 0.5f : -0.5f) * e[i].scale[2]};
            float o[3] = {0};
            quat_apply(x->q, v, o);
            low = fminf(low, e[i].pos[1] + o[1]);
            if (!hangs(BOXES[i].bone)) seat = fminf(seat, e[i].pos[1] + o[1]);
        }
    }
    return low + (seat - low) * unit(a->hang) * (1.0f - unit(a->lie));
}

int avatar_build(const avatar_anim *a, const float feet[3], float yaw, float pitch, int dead, float light,
                 entity_instance *out, int max)
{
    if (!out || max <= 0) return 0;
    entity_instance e[AVATAR_BOXES] = {0};
    float eyes[3] = {0};
    float low = pose(a, yaw, pitch, dead, light, e, eyes, NULL);
    /* Stand on the lowest point, a heel or a toe walking: the hips rise and
     * fall because the legs do, with no bob added. */
    int n = max < AVATAR_BOXES ? max : AVATAR_BOXES;
    for (int i = 0; i < n; i++) {
        out[i] = e[i];
        out[i].pos[0] += feet[0];
        out[i].pos[1] += feet[1] - low;
        out[i].pos[2] += feet[2];
    }
    return n;
}

int avatar_build_self(const avatar_anim *a, const float eye[3], float feet_y, float yaw, float pitch, float light,
                      entity_instance *out, int max)
{
    if (!out || max <= 0) return 0;
    entity_instance e[AVATAR_BOXES] = {0};
    float eyes[3] = {0};
    float low = pose(a, yaw, pitch, 0, light, e, eyes, NULL);
    const float shift[3] = {eye[0] - eyes[0], feet_y - low, eye[2] - eyes[2]};
    int n = 0;
    for (int i = 0; i < AVATAR_BOXES && n < max; i++) {
        int b = BOXES[i].bone;
        if (b == SK_HEAD || b == SK_NECK || b == SK_JAW || in_arm(b)) continue;
        out[n] = e[i];
        for (int k = 0; k < 3; k++) out[n].pos[k] += shift[k];
        n++;
    }
    return n;
}

void avatar_self_eyes(const avatar_pose *p, float lie, float out[3])
{
    int down = isfinite(lie) && lie > 0.0f;
    out[0] = down ? p->eyes[0] : 0.0f;
    out[1] = p->eyes[1];
    out[2] = down ? p->eyes[2] : 0.0f;
}

void avatar_angles(const avatar_anim *a, float pitch, float out[SK_BONES][3])
{
    joints j = {0};
    pose_joints(a, &j);
    float t = isfinite(a->time) ? a->time : 0.0f;
    bone_angles(&j, isfinite(pitch) ? pitch : 0.0f, sinf(2.0f * PI_F * t / BREATH_S), out);
}

void avatar_pose_get(const avatar_anim *a, float yaw, float pitch, int dead, avatar_pose *out)
{
    entity_instance e[AVATAR_BOXES] = {0};
    xform w[SK_BONES] = {0};
    float low = pose(a, yaw, pitch, dead, 1.0f, e, out->eyes, w);
    for (int b = 0; b < SK_BONES; b++) {
        for (int k = 0; k < 3; k++) out->at[b][k] = w[b].p[k];
        out->at[b][1] -= low;
        out->q[b] = w[b].q;
    }
    out->eyes[1] -= low;
}

void avatar_pose_map(const avatar_pose *p, int bone, const float at[3], const float dir[3], float at_out[3],
                     float dir_out[3])
{
    avatar_anim still = {0};
    avatar_pose ref = {0};
    avatar_pose_get(&still, 0.0f, 0.0f, 0, &ref);
    int b = bone >= 0 && bone < SK_BONES ? bone : SK_CHEST;
    /* Into the bone's own frame on the standing figure, then out of it
     * where the bone is now. */
    quat inv = {-ref.q[b].x, -ref.q[b].y, -ref.q[b].z, ref.q[b].w};
    const float rel[3] = {at[0] - ref.at[b][0], at[1] - ref.at[b][1], at[2] - ref.at[b][2]};
    float local[3] = {0}, ldir[3] = {0}, o[3] = {0};
    quat_apply(inv, rel, local);
    quat_apply(inv, dir, ldir);
    quat_apply(p->q[b], local, o);
    for (int k = 0; k < 3; k++) at_out[k] = p->at[b][k] + o[k];
    quat_apply(p->q[b], ldir, dir_out);
}
