/* The players' figure: it stands on its lowest point, faces where it looks,
 * no two of its boxes pass into each other in any gait, and its legs keep
 * pace with the ground the same way at any frame rate. */
#include "avatar.h"
#include "block.h"
#include "posture.h"
#include "test_util.h"
#include "texgen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FACE 5 /* box order: pelvis, spine, chest, trapezius, neck, face, hair, back hair, nose */
#define NOSE 8

static const float FEET[3] = {0.0f, 0.0f, 0.0f};

static quat rot_of(const entity_instance *e) { return (quat){e->rot[0], e->rot[1], e->rot[2], e->rot[3]}; }

/* The box's corners' lowest and highest y. */
static void span_y(const entity_instance *e, float *lo, float *hi)
{
    *lo = 1e9f;
    *hi = -1e9f;
    for (int c = 0; c < 8; c++) {
        const float v[3] = {(c & 1 ? 0.5f : -0.5f) * e->scale[0], (c & 2 ? 0.5f : -0.5f) * e->scale[1],
                            (c & 4 ? 0.5f : -0.5f) * e->scale[2]};
        float r[3] = {0};
        quat_apply(rot_of(e), v, r);
        *lo = fminf(*lo, e->pos[1] + r[1]);
        *hi = fmaxf(*hi, e->pos[1] + r[1]);
    }
}

/* How far two boxes pass into each other (0 if apart), by separating
 * axes: the three faces of each and the nine edge pairs. */
static float overlap(const entity_instance *a, const entity_instance *b)
{
    float ax[3][3] = {{0}}, bx[3][3] = {{0}};
    for (int k = 0; k < 3; k++) {
        float u[3] = {0};
        u[k] = 1.0f;
        quat_apply(rot_of(a), u, ax[k]);
        quat_apply(rot_of(b), u, bx[k]);
    }
    float axes[15][3] = {{0}};
    int n = 0;
    for (int k = 0; k < 3; k++) {
        memcpy(axes[n++], ax[k], sizeof ax[k]);
        memcpy(axes[n++], bx[k], sizeof bx[k]);
    }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            float *c = axes[n];
            c[0] = ax[i][1] * bx[j][2] - ax[i][2] * bx[j][1];
            c[1] = ax[i][2] * bx[j][0] - ax[i][0] * bx[j][2];
            c[2] = ax[i][0] * bx[j][1] - ax[i][1] * bx[j][0];
            float len = sqrtf(c[0] * c[0] + c[1] * c[1] + c[2] * c[2]);
            if (len < 1e-5f) continue; /* parallel edges: a face axis covers it */
            for (int k = 0; k < 3; k++) c[k] /= len;
            n++;
        }
    const float d[3] = {b->pos[0] - a->pos[0], b->pos[1] - a->pos[1], b->pos[2] - a->pos[2]};
    float depth = 1e9f;
    for (int i = 0; i < n; i++) {
        const float *l = axes[i];
        float ra = 0.0f, rb = 0.0f;
        for (int k = 0; k < 3; k++) {
            ra += 0.5f * a->scale[k] * fabsf(ax[k][0] * l[0] + ax[k][1] * l[1] + ax[k][2] * l[2]);
            rb += 0.5f * b->scale[k] * fabsf(bx[k][0] * l[0] + bx[k][1] * l[1] + bx[k][2] * l[2]);
        }
        float gap = fabsf(d[0] * l[0] + d[1] * l[1] + d[2] * l[2]) - ra - rb;
        if (gap >= 0.0f) return 0.0f;
        depth = fminf(depth, -gap);
    }
    return depth;
}

/* Boxes on the same bone, or on bones meeting at a joint, are meant to
 * touch there; so are the bones hanging from one joint (fingers and thumb
 * from the wrist). */
static int joined(int i, int j)
{
    int a = avatar_box_bone(i), b = avatar_box_bone(j);
    int pa = avatar_bone_parent(a), pb = avatar_bone_parent(b);
    return a == b || pa == b || pb == a || (pa == pb && pa >= SK_SHOULDER_R && pa < SK_HIP_R);
}

static float worst_overlap(const avatar_anim *a, float pitch, int *bi, int *bj)
{
    entity_instance e[AVATAR_BOXES] = {0};
    avatar_build(a, FEET, 0.0f, pitch, 0, 1.0f, e, AVATAR_BOXES);
    float worst = 0.0f;
    for (int i = 0; i < AVATAR_BOXES; i++)
        for (int j = i + 1; j < AVATAR_BOXES; j++) {
            if (joined(i, j)) continue;
            float o = overlap(&e[i], &e[j]);
            if (o > worst) {
                worst = o;
                *bi = i;
                *bj = j;
            }
        }
    return worst;
}

/* A figure that has been going at speed for a while. */
static avatar_anim moving(float speed, int sneaking, float phase)
{
    avatar_anim a = {0};
    a.speed = speed;
    a.sneak = sneaking ? 1.0f : 0.0f;
    a.phase = phase;
    a.seen = 1;
    return a;
}

static void test_avatar_boxes(void)
{
    entity_instance e[AVATAR_BOXES + 2] = {0};
    avatar_anim a = moving(0.0f, 0, 0.0f);
    CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 0.8f, e, AVATAR_BOXES + 2) == AVATAR_BOXES);
    CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 0.8f, e, 3) == 3);
    CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 0.8f, NULL, 3) == 0);
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 0.8f, e, AVATAR_BOXES);
    /* The face is a front layer, which has 7 bits. */
    CHECK(T_FACE < 128 && (int)(e[FACE].tex >> 24 & 127u) == T_FACE);
    for (int i = 0; i < AVATAR_BOXES; i++) {
        CHECK(e[i].light == 0.8f);
        CHECK(e[i].scale[0] > 0.0f && e[i].scale[1] > 0.0f && e[i].scale[2] > 0.0f);
        CHECK(avatar_box_bone(i) >= 0 && avatar_box_bone(i) < SK_BONES);
    }
    CHECK(avatar_box_bone(-1) == -1 && avatar_box_bone(AVATAR_BOXES) == -1);
    /* Parents come before children, so one pass poses the skeleton. */
    CHECK(avatar_bone_parent(SK_PELVIS) == -1 && avatar_bone_parent(SK_BONES) == -1);
    for (int b = 1; b < SK_BONES; b++) CHECK(avatar_bone_parent(b) >= 0 && avatar_bone_parent(b) < b);
}

static void test_avatar_stands(void)
{
    /* Standing, the crown is at the full height and the feet on the ground. */
    entity_instance e[AVATAR_BOXES] = {0};
    const float at[3] = {3.0f, 10.0f, -2.0f};
    avatar_anim a = moving(0.0f, 0, 0.0f);
    avatar_build(&a, at, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    float low = 1e9f, high = -1e9f;
    for (int i = 0; i < AVATAR_BOXES; i++) {
        float lo = 0.0f, hi = 0.0f;
        span_y(&e[i], &lo, &hi);
        low = fminf(low, lo);
        high = fmaxf(high, hi);
    }
    CHECK(fabsf(low - 10.0f) < 1e-4f);
    CHECK(fabsf(high - 10.0f - SK_HEIGHT) < 0.03f);
    CHECK(fabsf(e[0].pos[0] - 3.0f) < 0.01f && fabsf(e[0].pos[2] + 2.0f) < 0.05f); /* centred over the feet */

    /* In every gait some part touches the ground at every point of the
     * stride, and nothing goes under it. */
    const float speeds[] = {1.4f, 4.0f, 6.5f, 1.3f};
    for (int g = 0; g < 4; g++)
        for (int k = 0; k < 20; k++) {
            avatar_anim m = moving(speeds[g], g == 3, (float)k / 20.0f);
            avatar_build(&m, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
            float lo = 1e9f;
            for (int i = 0; i < AVATAR_BOXES; i++) {
                float l = 0.0f, h = 0.0f;
                span_y(&e[i], &l, &h);
                lo = fminf(lo, l);
            }
            CHECK(fabsf(lo) < 1e-4f);
        }
}

static void test_avatar_faces(void)
{
    entity_instance e[AVATAR_BOXES] = {0};
    avatar_anim a = moving(0.0f, 0, 0.0f);
    /* Yaw 0 looks toward -z; the nose is in front of the face. */
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[NOSE].pos[2] < e[FACE].pos[2] - 0.08f && fabsf(e[NOSE].pos[0]) < 1e-3f);
    CHECK(e[FACE].pos[1] > 1.5f);
    float level = e[NOSE].pos[1];
    /* A quarter turn looks toward +x, as the camera does. */
    avatar_build(&a, FEET, 0.5f * 3.14159265f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[NOSE].pos[0] > e[FACE].pos[0] + 0.08f);
    /* Looking up lifts the nose; looking down lowers it. */
    avatar_build(&a, FEET, 0.0f, 0.6f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[NOSE].pos[1] > level + 0.02f);
    avatar_build(&a, FEET, 0.0f, -0.6f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[NOSE].pos[1] < level - 0.02f);
}

static void test_avatar_no_overlap(void)
{
    /* No box passes more than 5 mm into another it isn't jointed to, in
     * any gait, at any point of the stride, looking anywhere. */
    const float speeds[] = {0.0f, 0.8f, 1.4f, 2.3f, 4.0f, 6.5f, 0.0f, 1.3f};
    float worst = 0.0f;
    int wi = -1, wj = -1, wg = -1, wk = -1, wp = 0;
    for (int g = 0; g < 8; g++)
        for (int k = 0; k < 40; k++)
            for (int p = -2; p <= 2; p++) {
                avatar_anim a = moving(speeds[g], g >= 6, (float)k / 40.0f);
                int bi = -1, bj = -1;
                float o = worst_overlap(&a, 0.75f * (float)p, &bi, &bj);
                if (o > worst) {
                    worst = o;
                    wi = bi;
                    wj = bj;
                    wg = g;
                    wk = k;
                    wp = p;
                }
            }
    if (worst > 0.005f)
        printf("  avatar: boxes %d and %d pass %.1f mm into each other (gait %d, phase %d/40, pitch %d)\n", wi, wj,
               (double)worst * 1e3, wg, wk, wp);
    CHECK(worst <= 0.005f);
}

static float phase_after(float dt, float seconds, float speed)
{
    avatar_anim a = {0};
    int steps = (int)lroundf(seconds / dt);
    for (int i = 0; i <= steps; i++) avatar_anim_update(&a, (double)(speed * dt * (float)i), 0.0, 0, 0, dt);
    return a.phase;
}

static void test_avatar_pace(void)
{
    /* The stride lengthens with speed and the cadence stays human: about
     * 112 steps a minute at a 1.4 m/s walk, over 200 sprinting. */
    float last = 0.0f;
    for (int i = 0; i <= 32; i++) {
        float s = avatar_stride(0.25f * (float)i, 0.0f);
        CHECK(s >= last - 1e-6f && s > 0.5f && s <= 3.4f);
        last = s;
    }
    float walk = 2.0f * 1.4f / avatar_stride(1.4f, 0.0f) * 60.0f;
    float sprint = 2.0f * 6.5f / avatar_stride(6.5f, 0.0f) * 60.0f;
    CHECK(walk > 90.0f && walk < 125.0f);
    CHECK(sprint > 160.0f && sprint < 240.0f);
    CHECK(avatar_stride(1.3f, 1.0f) < avatar_stride(1.3f, 0.0f)); /* sneaking takes short steps */
    CHECK(avatar_stride(NAN, 0.0f) > 0.5f && avatar_stride(-3.0f, 0.0f) > 0.5f);

    /* The phase follows the distance, so it is the same at 30 and 144 fps. */
    float p30 = phase_after(1.0f / 30.0f, 3.0f, 4.0f), p144 = phase_after(1.0f / 144.0f, 3.0f, 4.0f);
    float d = fabsf(p30 - p144);
    CHECK(fminf(d, 1.0f - d) < 0.02f);

    /* Flying, standing still and teleporting don't move the legs. */
    avatar_anim a = {0};
    avatar_anim_update(&a, 0.0, 0.0, 0, 0, 1.0f / 60.0f);
    avatar_anim_update(&a, 0.1, 0.0, 0, 1, 1.0f / 60.0f);
    CHECK(a.phase == 0.0f && a.speed == 0.0f);
    avatar_anim_update(&a, 500.0, 0.0, 0, 0, 1.0f / 60.0f);
    CHECK(a.phase == 0.0f && a.speed == 0.0f && a.x == 500.0);
}

static void test_avatar_poses(void)
{
    entity_instance e[AVATAR_BOXES] = {0};
    avatar_anim a = moving(0.0f, 0, 0.0f);
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    float stand = e[FACE].pos[1];
    /* Sneaking crouches about a quarter lower. */
    a.sneak = 1.0f;
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[FACE].pos[1] < stand - 0.2f && e[FACE].pos[1] > 0.9f);
    float crouched = e[FACE].pos[1];
    /* Half eased into the sneak, the head is between the two heights. */
    a.sneak = 0.5f;
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[FACE].pos[1] < stand - 0.02f);
    CHECK(e[FACE].pos[1] > crouched + 0.02f);
    a.sneak = 1.0f;
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(fabsf(e[FACE].pos[1] - crouched) < 1e-5f);
    /* The sneak eases in rather than snapping. */
    avatar_anim b = {0};
    avatar_anim_update(&b, 0.0, 0.0, 1, 0, 1.0f / 60.0f);
    CHECK(b.sneak > 0.0f && b.sneak < 0.2f);
    /* Dead, it lies flat, face down along its facing, across the spot it
     * stood on. */
    a.sneak = 0.0f;
    avatar_build(&a, FEET, 0.0f, 0.0f, 1, 1.0f, e, AVATAR_BOXES);
    for (int i = 0; i < AVATAR_BOXES; i++) {
        float lo = 0.0f, hi = 0.0f;
        span_y(&e[i], &lo, &hi);
        CHECK(hi < 0.4f && lo > -1e-4f);
    }
    CHECK(e[FACE].pos[2] < -0.5f && e[FACE].pos[2] > -1.0f);
    CHECK(e[NOSE].pos[1] < e[FACE].pos[1]);
}

static void test_avatar_garbage(void)
{
    /* A broken state or a NaN position from the network draws a standing
     * figure rather than NaN boxes. */
    avatar_anim a = {0};
    a.phase = NAN;
    a.speed = INFINITY;
    avatar_anim_update(&a, (double)NAN, 0.0, 0, 0, 1.0f / 60.0f);
    CHECK(isfinite(a.phase) && isfinite(a.speed));
    avatar_anim_update(&a, 1.0, 1.0, 0, 0, NAN);
    avatar_anim_update(&a, 1.1, 1.0, 0, 0, -1.0f);
    CHECK(isfinite(a.phase) && isfinite(a.speed) && a.phase >= 0.0f && a.phase < 1.0f);
    avatar_anim bad = {NAN, NAN, NAN, NAN, 0.0, 0.0, 1, NAN, NAN, NAN, NAN, INFINITY, NAN, NAN, {{0}}, NAN};
    entity_instance e[AVATAR_BOXES] = {0};
    CHECK(avatar_build(&bad, FEET, NAN, INFINITY, 0, 1.0f, e, AVATAR_BOXES) == AVATAR_BOXES);
    for (int i = 0; i < AVATAR_BOXES; i++)
        for (int k = 0; k < 4; k++) CHECK(isfinite(e[i].pos[k % 3]) && isfinite(e[i].rot[k]));
}

/* The box hanging from a bone on the given side (0 right, 1 left): the
 * first one whose bone is that side's first bone plus k. */
static int side_box(int first_r, int first_l, int side, int k)
{
    int bone = (side ? first_l : first_r) + k;
    for (int i = 0; i < AVATAR_BOXES; i++)
        if (avatar_box_bone(i) == bone) return i;
    CHECK(0); /* no box on that bone */
    return 0;
}

static void test_avatar_symmetry(void)
{
    /* Standing still with the breath at rest, the left side mirrors the
     * right across x = 0, and the trunk and head sit on the midline. */
    entity_instance e[AVATAR_BOXES] = {0};
    avatar_anim a = moving(0.0f, 0, 0.0f);
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    for (int k = 0; k < 5; k++) {
        const entity_instance *r = &e[side_box(SK_SHOULDER_R, SK_SHOULDER_L, 0, k)];
        const entity_instance *l = &e[side_box(SK_SHOULDER_R, SK_SHOULDER_L, 1, k)];
        CHECK(fabsf(r->pos[0] + l->pos[0]) < 1e-4f && fabsf(r->pos[1] - l->pos[1]) < 1e-4f);
        CHECK(fabsf(r->pos[2] - l->pos[2]) < 1e-4f && r->pos[0] > 0.0f);
    }
    for (int k = 0; k < 3; k++) {
        const entity_instance *r = &e[side_box(SK_HIP_R, SK_HIP_L, 0, k)];
        const entity_instance *l = &e[side_box(SK_HIP_R, SK_HIP_L, 1, k)];
        CHECK(fabsf(r->pos[0] + l->pos[0]) < 1e-4f && fabsf(r->pos[1] - l->pos[1]) < 1e-4f);
        CHECK(r->pos[0] > 0.0f);
    }
    for (int i = 0; i < AVATAR_BOXES; i++)
        if (skel_side(avatar_box_bone(i)) == 0) CHECK(fabsf(e[i].pos[0]) < 1e-4f);
    /* Every box hangs from a bone that leads back to the pelvis. */
    for (int i = 0; i < AVATAR_BOXES; i++) {
        int b = avatar_box_bone(i), steps = 0;
        while (b != SK_PELVIS && b >= 0 && steps++ < SK_BONES) b = avatar_bone_parent(b);
        CHECK(b == SK_PELVIS);
    }
}

static void test_avatar_stride_shape(void)
{
    /* Walking, the right foot leads at heel strike and the left half a
     * stride later, and each arm swings forward with the other leg. */
    const int foot_r = side_box(SK_HIP_R, SK_HIP_L, 0, 2), foot_l = side_box(SK_HIP_R, SK_HIP_L, 1, 2);
    const int hand_r = side_box(SK_SHOULDER_R, SK_SHOULDER_L, 0, 2);
    const int hand_l = side_box(SK_SHOULDER_R, SK_SHOULDER_L, 1, 2);
    entity_instance e[AVATAR_BOXES] = {0};
    avatar_anim a = moving(1.4f, 0, 0.0f);
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[foot_r].pos[2] < e[foot_l].pos[2] - 0.3f); /* forward is -z */
    CHECK(e[hand_l].pos[2] < e[hand_r].pos[2] - 0.05f);
    a.phase = 0.5f;
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    CHECK(e[foot_l].pos[2] < e[foot_r].pos[2] - 0.3f);
    CHECK(e[hand_r].pos[2] < e[hand_l].pos[2] - 0.05f);

    /* Running leans further forward than walking: the head is further
     * ahead of the pelvis. */
    float ahead[2] = {0};
    const float speeds[2] = {1.4f, 6.5f};
    for (int g = 0; g < 2; g++) {
        float sum = 0.0f;
        for (int k = 0; k < 8; k++) {
            avatar_anim m = moving(speeds[g], 0, (float)k / 8.0f);
            avatar_build(&m, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
            sum += e[0].pos[2] - e[FACE].pos[2];
        }
        ahead[g] = sum / 8.0f;
    }
    CHECK(ahead[1] > ahead[0] + 0.05f);
}

static void test_avatar_turns(void)
{
    /* Turning the yaw turns the whole figure about its feet: every box
     * keeps its height and its distance from the vertical axis. */
    entity_instance a0[AVATAR_BOXES] = {0}, a1[AVATAR_BOXES] = {0};
    avatar_anim a = moving(4.0f, 0, 0.3f);
    avatar_build(&a, FEET, 0.0f, 0.2f, 0, 1.0f, a0, AVATAR_BOXES);
    avatar_build(&a, FEET, 2.1f, 0.2f, 0, 1.0f, a1, AVATAR_BOXES);
    float c = cosf(2.1f), s = sinf(2.1f);
    for (int i = 0; i < AVATAR_BOXES; i++) {
        CHECK(fabsf(a0[i].pos[1] - a1[i].pos[1]) < 1e-4f);
        /* Turning by yaw toward +x is -yaw about +y. */
        float x = c * a0[i].pos[0] - s * a0[i].pos[2], z = s * a0[i].pos[0] + c * a0[i].pos[2];
        CHECK(fabsf(x - a1[i].pos[0]) < 1e-4f && fabsf(z - a1[i].pos[2]) < 1e-4f);
    }
}

static void test_avatar_wrist(void)
{
    /* The forearm tapers: a second, slimmer box below it makes the wrist,
     * and the flat palm hangs from that. */
    entity_instance e[AVATAR_BOXES] = {0};
    avatar_anim a = moving(0.0f, 0, 0.0f);
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES);
    for (int s = 0; s < 2; s++) {
        int fore = side_box(SK_SHOULDER_R, SK_SHOULDER_L, s, 1), wrist = fore + 1;
        int palm = side_box(SK_SHOULDER_R, SK_SHOULDER_L, s, 2);
        CHECK(avatar_box_bone(wrist) == avatar_box_bone(fore) && palm == wrist + 1);
        CHECK(e[wrist].scale[0] < e[fore].scale[0] - 0.01f && e[wrist].scale[2] < e[fore].scale[2] - 0.005f);
        CHECK(e[wrist].pos[1] < e[fore].pos[1] && e[palm].pos[1] < e[wrist].pos[1]);
        CHECK(e[palm].scale[0] < 0.5f * e[palm].scale[2]); /* flat, seen from the side */
    }
}

/* A box's distance from the point p (0 inside it). */
static float box_dist(const entity_instance *e, const float p[3])
{
    const float d[3] = {p[0] - e->pos[0], p[1] - e->pos[1], p[2] - e->pos[2]};
    quat q = rot_of(e);
    q.x = -q.x;
    q.y = -q.y;
    q.z = -q.z;
    float l[3] = {0};
    quat_apply(q, d, l);
    float sum = 0.0f;
    for (int k = 0; k < 3; k++) {
        float out = fmaxf(fabsf(l[k]) - 0.5f * e->scale[k], 0.0f);
        sum += out * out;
    }
    return sqrtf(sum);
}

/* The boxes the first-person figure keeps: all but the head, the neck and
 * the arms. */
/* First person leaves out the head, neck and jaw (the camera is inside
 * them) and the arms, shoulder to finger tips; the shoulder girdles stay. */
static int self_kept(int box)
{
    int b = avatar_box_bone(box);
    int arm = (b >= SK_SHOULDER_R && b < SK_SHOULDER_R + SK_ARM_BONES) ||
              (b >= SK_SHOULDER_L && b < SK_SHOULDER_L + SK_ARM_BONES);
    return b != SK_HEAD && b != SK_NECK && b != SK_JAW && !arm;
}

static void test_avatar_self(void)
{
    entity_instance all[AVATAR_BOXES] = {0}, self[AVATAR_BOXES] = {0};
    const float eye[3] = {0.0f, 0.0f, 0.0f}, feet_y = -1.62f;
    int kept = 0;
    for (int i = 0; i < AVATAR_BOXES; i++) kept += self_kept(i);
    CHECK(kept >= 10 && kept < AVATAR_BOXES - 12);
    const float speeds[] = {0.0f, 1.4f, 4.0f, 6.5f, 1.3f};
    int same = 1, clear = 1, below = 1, grounded = 1;
    float nearest = 9.0f;
    for (int g = 0; g < 5; g++)
        for (int k = 0; k < 8; k++)
            for (int p = -3; p <= 2; p++) {
                avatar_anim m = moving(speeds[g], g == 4, (float)k / 8.0f);
                float pitch = 0.5f * (float)p;
                CHECK(avatar_build_self(&m, eye, feet_y, 0.3f, pitch, 0.7f, self, AVATAR_BOXES) == kept);
                avatar_build(&m, FEET, 0.3f, pitch, 0, 0.7f, all, AVATAR_BOXES);
                /* The same pose others see, moved as one: every box keeps its
                 * turn and is shifted by the same amount. */
                const float shift[3] = {self[0].pos[0] - all[0].pos[0], self[0].pos[1] - all[0].pos[1],
                                        self[0].pos[2] - all[0].pos[2]};
                float low = 9.0f;
                for (int i = 0, j = 0; i < AVATAR_BOXES; i++) {
                    if (!self_kept(i)) continue;
                    for (int c = 0; c < 3; c++) same &= fabsf(self[j].pos[c] - all[i].pos[c] - shift[c]) < 1e-4f;
                    for (int c = 0; c < 4; c++) same &= fabsf(self[j].rot[c] - all[i].rot[c]) < 1e-5f;
                    same &= self[j].light == 0.7f && self[j].tex == all[i].tex;
                    float lo = 0.0f, hi = 0.0f;
                    span_y(&self[j], &lo, &hi);
                    low = fminf(low, lo);
                    below &= hi < eye[1] - 0.05f;
                    float d = box_dist(&self[j], eye);
                    nearest = fminf(nearest, d);
                    clear &= d > 0.1f; /* well past the 5 cm near plane */
                    j++;
                }
                grounded &= fabsf(low - feet_y) < 1e-4f;
            }
    if (!clear) printf("  avatar_build_self: a box comes %.0f mm from the eye\n", (double)nearest * 1e3);
    CHECK(same && clear && below && grounded);

    /* Looking down bends the neck forward over the chest, so the body
     * slips back beneath the view instead of filling it; looking ahead the
     * chest is below and a little behind the eye. Yaw 0 faces -z. */
    avatar_anim a = moving(0.0f, 0, 0.0f);
    avatar_build_self(&a, eye, feet_y, 0.0f, 0.0f, 1.0f, self, AVATAR_BOXES);
    float ahead = self[2].pos[2]; /* pelvis, spine, chest */
    CHECK(ahead > 0.02f && fabsf(self[2].pos[0]) < 1e-3f);
    avatar_build_self(&a, eye, feet_y, 0.0f, -1.4f, 1.0f, self, AVATAR_BOXES);
    CHECK(self[2].pos[2] > ahead + 0.05f);
    /* The eye is where it was asked to be, wherever that is. */
    const float there[3] = {5.0f, 2.0f, -3.0f};
    avatar_build_self(&a, there, 0.4f, 0.0f, 0.0f, 1.0f, all, AVATAR_BOXES);
    avatar_build_self(&a, eye, 0.4f - 2.0f, 0.0f, 0.0f, 1.0f, self, AVATAR_BOXES);
    for (int i = 0; i < kept; i++)
        CHECK(fabsf(all[i].pos[0] - self[i].pos[0] - 5.0f) < 1e-4f &&
              fabsf(all[i].pos[1] - self[i].pos[1] - 2.0f) < 1e-4f &&
              fabsf(all[i].pos[2] - self[i].pos[2] + 3.0f) < 1e-4f);
    /* Limits and garbage. */
    CHECK(avatar_build_self(&a, eye, feet_y, 0.0f, 0.0f, 1.0f, self, 3) == 3);
    CHECK(avatar_build_self(&a, eye, feet_y, 0.0f, 0.0f, 1.0f, NULL, 3) == 0);
    avatar_anim bad = {NAN, NAN, NAN, NAN, 0.0, 0.0, 1, NAN, NAN, NAN, NAN, INFINITY, NAN, NAN, {{0}}, NAN};
    CHECK(avatar_build_self(&bad, eye, feet_y, NAN, INFINITY, 1.0f, self, AVATAR_BOXES) == kept);
    for (int i = 0; i < kept; i++)
        for (int k = 0; k < 4; k++) CHECK(isfinite(self[i].pos[k % 3]) && isfinite(self[i].rot[k]));
}

static void test_avatar_breath(void)
{
    /* Breathing moves only the chest, and never by more than a few
     * millimetres. */
    entity_instance a0[AVATAR_BOXES] = {0}, a1[AVATAR_BOXES] = {0};
    avatar_anim a = moving(0.0f, 0, 0.0f);
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, a0, AVATAR_BOXES);
    a.time = 1.0f; /* a quarter breath in: full inhale */
    avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, a1, AVATAR_BOXES);
    CHECK(a1[2].scale[2] > a0[2].scale[2] + 0.002f && a1[2].scale[2] < a0[2].scale[2] + 0.01f);
    CHECK(fabsf(a1[0].pos[1] - a0[0].pos[1]) < 1e-4f); /* the hips stay put */
    for (int i = 0; i < AVATAR_BOXES; i++) {
        float d = fabsf(a1[i].pos[0] - a0[i].pos[0]) + fabsf(a1[i].pos[1] - a0[i].pos[1]) +
                  fabsf(a1[i].pos[2] - a0[i].pos[2]);
        CHECK(d < 0.01f);
    }
    /* The clock wraps instead of losing precision over a long session. */
    avatar_anim b = {0};
    for (int i = 0; i < 200; i++) avatar_anim_update(&b, 0.0, 0.0, 0, 0, 30.0f);
    CHECK(b.time >= 0.0f && b.time < 3600.0f);
}

static void test_avatar_settles(void)
{
    /* The speed follows a change of pace within a fraction of a second,
     * and sneaking eases out again when it stops. */
    avatar_anim a = {0};
    const float dt = 1.0f / 60.0f;
    for (int i = 0; i <= 60; i++) avatar_anim_update(&a, (double)(2.0f * dt * (float)i), 0.0, 1, 0, dt);
    CHECK(fabsf(a.speed - 2.0f) < 0.05f && a.sneak > 0.99f);
    for (int i = 61; i <= 120; i++) avatar_anim_update(&a, (double)(2.0f * dt * 60.0f), 0.0, 0, 0, dt);
    CHECK(a.speed < 0.05f && a.sneak < 0.01f);
    float p = a.phase;
    avatar_anim_update(&a, (double)(2.0f * dt * 60.0f), 0.0, 0, 0, dt);
    CHECK(a.phase == p); /* standing still, the stride waits */
}

static void test_avatar_textures(void)
{
    /* The linen, the shorts, the hair and the skin are told apart at a
     * glance, and the face has dark pupils on light eyes. */
    const int layers[4] = {T_LINEN, T_LINEN_DARK, T_HAIR, T_SKIN};
    int mean[4] = {0};
    for (int l = 0; l < 4; l++) {
        int sum = 0;
        for (int y = 0; y < TEX_SIZE; y++)
            for (int x = 0; x < TEX_SIZE; x++) {
                uint8_t px[4] = {0};
                texgen_texel(layers[l], x, y, px);
                CHECK(px[3] == 255);
                sum += px[0] + px[1] + px[2];
            }
        mean[l] = sum / (TEX_SIZE * TEX_SIZE);
    }
    for (int i = 0; i < 4; i++)
        for (int j = i + 1; j < 4; j++) CHECK(abs(mean[i] - mean[j]) > 20);
    uint8_t pupil[4] = {0}, white[4] = {0}, cheek[4] = {0};
    texgen_texel(T_FACE, 5, 7, pupil);
    texgen_texel(T_FACE, 4, 7, white);
    texgen_texel(T_FACE, 2, 9, cheek);
    CHECK(pupil[0] < 80 && white[0] > 200 && cheek[0] > pupil[0] + 100);
}

/* The bones avatar_pose_get gives are the ones the boxes hang from, in
 * any pose: each box turns with its bone and sits within reach of it. */
static void test_avatar_pose_bones(void)
{
    avatar_anim a = {.speed = 1.4f, .sneak = 1.0f, .phase = 0.3f, .time = 1.1f};
    for (int dead = 0; dead < 2; dead++) {
        avatar_pose p = {0};
        avatar_pose_get(&a, 0.7f, -0.3f, dead, &p);
        entity_instance e[AVATAR_BOXES] = {0};
        CHECK(avatar_build(&a, FEET, 0.7f, -0.3f, dead, 1.0f, e, AVATAR_BOXES) == AVATAR_BOXES);
        for (int i = 0; i < AVATAR_BOXES; i++) {
            int b = avatar_box_bone(i);
            quat q = rot_of(&e[i]);
            float dot = q.x * p.q[b].x + q.y * p.q[b].y + q.z * p.q[b].z + q.w * p.q[b].w;
            CHECK(fabsf(fabsf(dot) - 1.0f) < 1e-4f);
            float d = sqrtf(powf(e[i].pos[0] - p.at[b][0], 2.0f) + powf(e[i].pos[1] - p.at[b][1], 2.0f) +
                            powf(e[i].pos[2] - p.at[b][2], 2.0f));
            CHECK(d < 0.45f);
        }
    }
}

/* A point on the still standing figure maps onto itself there, and onto
 * the same place on the bone however the figure is posed: the crown of the
 * head comes down with the eyes in a crouch. */
static void test_avatar_pose_map(void)
{
    avatar_anim still = {0}, crouch = {.sneak = 1.0f};
    avatar_pose st = {0}, low = {0};
    avatar_pose_get(&still, 0.0f, 0.0f, 0, &st);
    avatar_pose_get(&crouch, 0.0f, 0.0f, 0, &low);
    const float crown[3] = {0.0f, SK_HEIGHT, 0.0f}, up[3] = {0.0f, 1.0f, 0.0f};
    float at[3] = {0}, dir[3] = {0};
    avatar_pose_map(&st, SK_HEAD, crown, up, at, dir);
    CHECK(fabsf(at[0]) < 1e-4f && fabsf(at[1] - SK_HEIGHT) < 1e-4f && fabsf(at[2]) < 1e-4f);
    CHECK(fabsf(dir[1] - 1.0f) < 1e-4f);
    avatar_pose_map(&low, SK_HEAD, crown, up, at, dir);
    float drop = st.eyes[1] - low.eyes[1];
    CHECK(drop > 0.2f && fabsf((SK_HEIGHT - at[1]) - drop) < 0.05f);
    CHECK(fabsf(sqrtf(dir[0] * dir[0] + dir[1] * dir[1] + dir[2] * dir[2]) - 1.0f) < 1e-4f);
}

/* Sat on the ground: the seat and the feet both rest on it, the eyes and
 * the crown where posture.c says they are, and no box passes into
 * another anywhere on the way down. */
static void test_avatar_sits(void)
{
    avatar_anim a = {0};
    avatar_anim_hold(&a, &(posture_shape){.sit = 1.0f});
    entity_instance e[AVATAR_BOXES] = {0};
    CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES) == AVATAR_BOXES);
    float seat = 1e9f, foot = 1e9f, top = -1e9f;
    for (int i = 0; i < AVATAR_BOXES; i++) {
        float lo = 0.0f, hi = 0.0f;
        span_y(&e[i], &lo, &hi);
        int b = avatar_box_bone(i);
        if (b == SK_PELVIS) seat = fminf(seat, lo);
        if (b == SK_HIP_R + 2 || b == SK_HIP_L + 2) foot = fminf(foot, lo);
        top = fmaxf(top, hi);
    }
    CHECK(fabsf(seat - FEET[1]) < 0.06f);
    CHECK(fabsf(foot - FEET[1]) < 0.02f);
    posture seated = {.kind = POSTURE_SIT, .from = POSTURE_SIT};
    CHECK(fabsf(top - FEET[1] - posture_height(&seated)) < 0.05f);
    avatar_pose p = {0};
    avatar_pose_get(&a, 0.0f, 0.0f, 0, &p);
    CHECK(fabsf(p.eyes[1] - posture_eye(&seated)) < 0.03f);
    /* Crouched, the eyes drop as far as posture.c says, within 5 cm. */
    posture low = {.crouch = 1.0f};
    avatar_anim c = {0};
    avatar_anim_hold(&c, &(posture_shape){.crouch = 1.0f});
    avatar_pose_get(&c, 0.0f, 0.0f, 0, &p);
    CHECK(fabsf(p.eyes[1] - posture_eye(&low)) < 0.05f);
    /* Every step of sitting down, as posture.c shapes it. */
    float worst = 0.0f;
    int wi = -1, wj = -1, wk = -1;
    posture s = {0};
    posture_input in = {.want = POSTURE_SIT, .can_sit = 1, .vigour = 1.0f, .headroom = 3.0f, .length_room = 3.0f};
    for (int k = 0; k < 150; k++) {
        posture_step(&s, &in, 1.0f / 60.0f);
        posture_shape sh = posture_get_shape(&s);
        avatar_anim m = {0};
        avatar_anim_hold(&m, &sh);
        int bi = -1, bj = -1;
        float o = worst_overlap(&m, 0.0f, &bi, &bj);
        if (o > worst) {
            worst = o;
            wi = bi;
            wj = bj;
            wk = k;
        }
    }
    if (worst > 0.005f)
        printf("  avatar: boxes %d and %d pass %.1f mm into each other sitting down (step %d)\n", wi, wj,
               (double)worst * 1e3, wk);
    CHECK(worst <= 0.005f);
    /* Holding is not easing: the next update leaves the sit alone. */
    avatar_anim_update(&a, 0.0, 0.0, 0, 0, 0.1f);
    CHECK(a.sit == 1.0f);
    avatar_anim_hold(&a, &(posture_shape){NAN, INFINITY, NAN, INFINITY, NAN, -INFINITY, NAN, INFINITY});
    CHECK(a.sneak == 0.0f && a.sit == 0.0f && a.lie == 0.0f && a.roll == 0.0f);
    CHECK(a.kneel == 0.0f && a.crawl == 0.0f && a.prop == 0.0f);
}

/* The worst overlap over every step of a posture move, printed if it is
 * more than 5 mm. */
static float move_overlap(posture *s, const posture_input *in, int steps, const char *what)
{
    float worst = 0.0f;
    int wi = -1, wj = -1, wk = -1;
    for (int k = 0; k < steps; k++) {
        posture_step(s, in, 1.0f / 60.0f);
        posture_shape sh = posture_get_shape(s);
        avatar_anim m = {0};
        avatar_anim_hold(&m, &sh);
        int bi = -1, bj = -1;
        float o = worst_overlap(&m, 0.0f, &bi, &bj);
        if (o > worst) {
            worst = o;
            wi = bi;
            wj = bj;
            wk = k;
        }
    }
    if (worst > 0.005f)
        printf("  avatar: boxes %d and %d pass %.1f mm into each other %s (step %d)\n", wi, wj, (double)worst * 1e3,
               what, wk);
    return worst;
}

/* Kneeling, on hands and knees and prone on the forearms: the eyes and
 * the top where posture.c puts them, the knees (and the hands, down on
 * them) on the ground, the head ahead of the hips, and nothing passing into
 * anything on the way down from standing to flat on the front. */
/* Sitting on an edge the figure rests on its seat: the thighs on the
 * ground's level, the shins and feet hanging below it, the eyes where
 * posture.c puts them. */
static void test_avatar_edge(void)
{
    posture ps = {.kind = POSTURE_SIT_EDGE, .from = POSTURE_SIT_EDGE};
    posture_shape sh = posture_get_shape(&ps);
    avatar_anim a = {0};
    avatar_anim_hold(&a, &sh);
    entity_instance e[AVATAR_BOXES] = {0};
    CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES) == AVATAR_BOXES);
    float seat = 1e9f, feet = 1e9f, top = -1e9f;
    for (int i = 0; i < AVATAR_BOXES; i++) {
        float lo = 0.0f, hi = 0.0f;
        span_y(&e[i], &lo, &hi);
        int b = avatar_box_bone(i);
        if (b == SK_HIP_L + 2 || b == SK_HIP_R + 2 || b == SK_HIP_L + 3 || b == SK_HIP_R + 3) feet = fminf(feet, lo);
        else if (b != SK_HIP_L + 1 && b != SK_HIP_R + 1) seat = fminf(seat, lo);
        top = fmaxf(top, hi);
    }
    avatar_pose p = {0};
    avatar_pose_get(&a, 0.0f, 0.0f, 0, &p);
    CHECK(fabsf(seat - FEET[1]) < 0.01f && feet - FEET[1] < -0.35f);
    CHECK(fabsf(top - FEET[1] - posture_height(&ps)) < 0.02f && fabsf(p.eyes[1] - posture_eye(&ps)) < 0.02f);
    /* Lying back from it, the figure lies on the ground again, not on its feet's level. */
    a.lie = 1.0f;
    CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES) == AVATAR_BOXES);
    float low = 1e9f;
    for (int i = 0; i < AVATAR_BOXES; i++) {
        float lo = 0.0f, hi = 0.0f;
        span_y(&e[i], &lo, &hi);
        low = fminf(low, lo);
    }
    CHECK(fabsf(low - FEET[1]) < 0.01f);
}

static void test_avatar_low(void)
{
    static const int KIND[3] = {POSTURE_KNEEL, POSTURE_CRAWL, POSTURE_PRONE};
    for (int k = 0; k < 3; k++) {
        posture ps = {.kind = KIND[k], .from = KIND[k]};
        posture_shape sh = posture_get_shape(&ps);
        avatar_anim a = {0};
        avatar_anim_hold(&a, &sh);
        entity_instance e[AVATAR_BOXES] = {0};
        CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES) == AVATAR_BOXES);
        float top = -1e9f, knee = 1e9f, hand = 1e9f;
        for (int i = 0; i < AVATAR_BOXES; i++) {
            float lo = 0.0f, hi = 0.0f;
            span_y(&e[i], &lo, &hi);
            top = fmaxf(top, hi);
            int b = avatar_box_bone(i);
            if (b == SK_HIP_R + 1 || b == SK_HIP_L + 1) knee = fminf(knee, lo);
            if ((b >= SK_SHOULDER_R + 2 && b <= SK_SHOULDER_R + 4) ||
                (b >= SK_SHOULDER_L + 2 && b <= SK_SHOULDER_L + 4))
                hand = fminf(hand, lo);
        }
        avatar_pose p = {0};
        avatar_pose_get(&a, 0.0f, 0.0f, 0, &p);
        CHECK(fabsf(p.eyes[1] - posture_eye(&ps)) < 0.05f);
        CHECK(fabsf(top - FEET[1] - posture_height(&ps)) < 0.06f);
        CHECK(knee - FEET[1] < (k == 2 ? 0.08f : 0.03f));
        CHECK(k == 0 || hand - FEET[1] < 0.03f);
        if (k > 0) CHECK(p.eyes[2] < -0.3f);
    }
    posture s = {0};
    posture_input in = {.want = POSTURE_LIE_FRONT, .can_sit = 1, .vigour = 1.0f, .headroom = 3.0f, .length_room = 3.0f};
    CHECK(move_overlap(&s, &in, 60 * 6, "going down onto the front") <= 0.005f);
    CHECK(s.kind == POSTURE_LIE_FRONT && posture_settled(&s));
    in.want = POSTURE_STAND;
    CHECK(move_overlap(&s, &in, 60 * 6, "getting up off the front") <= 0.005f);
    CHECK(s.kind == POSTURE_STAND);
}

/* Crawling along: each knee comes forward with the opposite hand, the
 * reach swinging both ways through a stride and gone standing still, and
 * the head stays about level all the while. */
static void test_avatar_crawl_gait(void)
{
    posture ps = {.kind = POSTURE_CRAWL, .from = POSTURE_CRAWL};
    posture_shape sh = posture_get_shape(&ps);
    float lo_reach = 1e9f, hi_reach = -1e9f, lifted = 0.0f;
    avatar_anim a = {0};
    for (int f = 0; f < 120; f++) {
        avatar_anim_update(&a, 0.0, -0.01 * (double)f, 0, 0, 1.0f / 60.0f);
        avatar_anim_hold(&a, &sh);
        avatar_pose p = {0};
        avatar_pose_get(&a, 0.0f, 0.0f, 0, &p);
        float reach = p.at[SK_SHOULDER_R + 2][2] - p.at[SK_HIP_L + 1][2]; /* right hand to left knee */
        if (f > 30) {
            lo_reach = fminf(lo_reach, reach);
            hi_reach = fmaxf(hi_reach, reach);
            CHECK(fabsf((p.at[SK_SHOULDER_R + 2][2] - p.at[SK_SHOULDER_L + 2][2]) +
                        (p.at[SK_HIP_R + 1][2] - p.at[SK_HIP_L + 1][2])) < 0.4f);
            lifted = fmaxf(lifted, fabsf(p.eyes[1] - posture_eye(&ps)));
        }
    }
    CHECK(hi_reach - lo_reach > 0.05f && lifted < 0.04f);
    /* Still, nothing swings. */
    avatar_anim s = {0};
    avatar_anim_hold(&s, &sh);
    s.phase = 0.25f;
    avatar_pose p0 = {0}, p1 = {0};
    avatar_pose_get(&s, 0.0f, 0.0f, 0, &p0);
    s.phase = 0.75f;
    avatar_pose_get(&s, 0.0f, 0.0f, 0, &p1);
    CHECK(fabsf(p0.at[SK_SHOULDER_R + 2][2] - p1.at[SK_SHOULDER_R + 2][2]) < 1e-5f);
}

/* Lying: flat and low, its head toward the yaw it is built with; looking
 * at the sky on its back, at the ground on its front, the left shoulder
 * under the right on its left side. Its eyes are where posture.c puts
 * them, and nothing passes into anything lying back, rolling or falling. */
static void test_avatar_lies(void)
{
    static const float ROLLS[4] = {3.14159265f, -1.5707963f, 0.0f, 1.5707963f}; /* back, left, front, right */
    for (int r = 0; r < 4; r++) {
        avatar_anim a = {0};
        avatar_anim_hold(&a, &(posture_shape){.sit = r == 0 ? 1.0f : 0.0f, .lie = 1.0f, .roll = ROLLS[r]});
        entity_instance e[AVATAR_BOXES] = {0};
        CHECK(avatar_build(&a, FEET, 0.0f, 0.0f, 0, 1.0f, e, AVATAR_BOXES) == AVATAR_BOXES);
        float top = -1e9f;
        for (int i = 0; i < AVATAR_BOXES; i++) {
            float lo = 0.0f, hi = 0.0f;
            span_y(&e[i], &lo, &hi);
            top = fmaxf(top, hi);
        }
        CHECK(top - FEET[1] < (r & 1 ? 0.7f : 0.4f));
        avatar_pose p = {0};
        avatar_pose_get(&a, 0.0f, 0.0f, 0, &p);
        static const int KIND[4] = {POSTURE_LIE_BACK, POSTURE_LIE_SIDE_L, POSTURE_LIE_FRONT, POSTURE_LIE_SIDE_R};
        posture lying = {.kind = KIND[r], .from = KIND[r]};
        CHECK(fabsf(p.eyes[1] - posture_eye(&lying)) < 0.08f && p.eyes[2] < -0.5f && p.eyes[2] > -1.0f);
        const float fwd[3] = {0.0f, 0.0f, -1.0f};
        float f[3] = {0};
        quat_apply(p.q[SK_HEAD], fwd, f);
        if (r == 0) CHECK(f[1] > 0.8f);
        if (r == 2) CHECK(f[1] < -0.8f);
        if (r == 1) CHECK(p.at[SK_SHOULDER_R][1] > p.at[SK_SHOULDER_L][1] + 0.2f);
        if (r == 3) CHECK(p.at[SK_SHOULDER_L][1] > p.at[SK_SHOULDER_R][1] + 0.2f);
    }
    /* Dead and not held lying, it lies on its front as before. */
    avatar_anim d = {0};
    avatar_pose dp = {0};
    avatar_pose_get(&d, 0.0f, 0.0f, 1, &dp);
    CHECK(dp.eyes[1] < 0.3f && dp.eyes[2] < -0.5f);
    /* Sitting down, lying back and rolling over; then falling each way. */
    posture s = {0};
    posture_input in = {.want = POSTURE_LIE_BACK, .can_sit = 1, .vigour = 1.0f, .headroom = 3.0f, .length_room = 3.0f};
    CHECK(move_overlap(&s, &in, 240, "lying back") <= 0.005f);
    in.want = POSTURE_LIE_FRONT;
    CHECK(move_overlap(&s, &in, 240, "rolling over") <= 0.005f);
    in.down = POSTURE_OUT;
    for (int k = 0; k < 8; k++) {
        posture f = {.falls = (unsigned)k};
        in.lean = k < 4 ? 1.0f : -1.0f;
        CHECK(move_overlap(&f, &in, 60, "falling") <= 0.005f);
    }
}

/* Getting up from any lying posture in first person, the body drawn
 * below the camera is the figure the camera's eyes are in, box for box:
 * the head and the torso never part (they did by the head's reach, up to
 * most of a metre, while the camera followed the posed head and the body
 * stood its eyes over the feet). */
static void test_avatar_self_gets_up(void)
{
    static const int LYING[] = {POSTURE_LIE_BACK, POSTURE_LIE_SIDE_L, POSTURE_LIE_SIDE_R, POSTURE_LIE_FRONT};
    for (size_t l = 0; l < sizeof LYING / sizeof LYING[0]; l++) {
        posture s = {.kind = LYING[l], .from = LYING[l], .facing = 0.4f};
        posture_input in = {
            .want = POSTURE_STAND, .can_sit = 1, .vigour = 1.0f, .headroom = 3.0f, .length_room = 3.0f, .yaw = 0.4f};
        float worst = 0.0f, reach = 0.0f;
        int downs = 0;
        for (int k = 0; k < 600; k++) {
            posture_step(&s, &in, 1.0f / 60.0f);
            posture_shape sh = posture_get_shape(&s);
            if (sh.lie <= 0.0f) continue;
            downs++;
            avatar_anim a = {0};
            avatar_anim_hold(&a, &sh);
            const float yaw = s.facing, pitch = 0.2f * (1.0f - sh.lie);
            avatar_pose p = {0};
            avatar_pose_get(&a, yaw, pitch, 0, &p);
            float eyes[3] = {0};
            avatar_self_eyes(&p, sh.lie, eyes);
            reach = fmaxf(reach, hypotf(p.eyes[0], p.eyes[2]));
            const float feet[3] = {0};
            entity_instance all[AVATAR_BOXES] = {0}, self[AVATAR_BOXES] = {0};
            avatar_build(&a, feet, yaw, pitch, 0, 1.0f, all, AVATAR_BOXES);
            int n = avatar_build_self(&a, eyes, 0.0f, yaw, pitch, 1.0f, self, AVATAR_BOXES), j = 0;
            for (int i = 0; i < AVATAR_BOXES && j < n; i++) {
                if (!self_kept(i)) continue;
                for (int c = 0; c < 3; c++) worst = fmaxf(worst, fabsf(self[j].pos[c] - all[i].pos[c]));
                j++;
            }
        }
        if (worst > 1e-3f)
            printf("  avatar: getting up from %d, the body is %.0f mm off the head\n", LYING[l], (double)worst * 1e3);
        CHECK(downs > 30 && reach > 0.3f && worst <= 1e-3f);
    }
}

/* The worst a figure's joints go past their normal ranges, in degrees;
 * names the joint in `who`. */
static float past_range(const avatar_anim *a, float pitch, int *who)
{
    float ang[SK_BONES][3] = {{0}};
    avatar_angles(a, pitch, ang);
    float worst = 0.0f;
    for (int b = 1; b < SK_BONES; b++) {
        float lo[3] = {0}, hi[3] = {0};
        skel_limits(b, lo, hi);
        for (int i = 0; i < 3; i++) {
            float past = fmaxf(lo[i] - ang[b][i], ang[b][i] - hi[i]);
            if (past > worst) {
                worst = past;
                *who = b * 3 + i;
            }
        }
    }
    return worst;
}

/* Every gait and posture, looking anywhere, keeps each joint within the
 * normal range the skeleton gives it: the figure moves the way a body can. */
static void test_avatar_ranges(void)
{
    const posture_shape shapes[] = {
        {0},
        {.crouch = 1.0f},
        {.sit = 1.0f},
        {.sit = 1.0f, .hang = 1.0f},
        {.kneel = 1.0f},
        {.kneel = 1.0f, .crawl = 1.0f},
        {.kneel = 1.0f, .crawl = 1.0f, .lie = 1.0f, .prop = 1.0f},
        {.lie = 1.0f},
        {.lie = 0.5f, .sit = 1.0f},
    };
    const float speeds[] = {0.0f, 0.6f, 1.4f, 4.0f, 6.5f};
    float worst = 0.0f;
    int who = -1, kind = -1;
    for (int s = 0; s < (int)(sizeof shapes / sizeof shapes[0]); s++)
        for (int g = 0; g < 10; g++)
            for (int k = 0; k < 16; k++)
                for (int p = -4; p <= 4; p++) {
                    avatar_anim a = moving(speeds[g % 5], g >= 5, (float)k / 16.0f);
                    avatar_anim_hold(&a, &shapes[s]);
                    if (s == 0) a.sneak = g >= 5 ? 1.0f : 0.0f; /* standing: walking, running and sneaking */
                    int w = -1;
                    float past = past_range(&a, 0.3f * (float)p, &w);
                    if (past > worst) {
                        worst = past;
                        who = w;
                        kind = s;
                    }
                }
    if (worst > 0.01f)
        printf("  avatar: bone %d axis %d %.1f degrees past its range (shape %d)\n", who / 3, who % 3, (double)worst,
               kind);
    CHECK(worst <= 0.01f);
}

/* A lean bends the lumbar and thoracic spine, and a nod the neck and the
 * head, each part in proportion to how far it can go (skel_limits), so
 * neither part runs out of range while the other has room. */
static void test_avatar_spine_shares(void)
{
    const posture_shape shapes[] = {{.crouch = 1.0f}, {.sit = 1.0f}, {.kneel = 1.0f, .crawl = 1.0f}};
    float lumbar_lo[3] = {0}, lumbar_hi[3] = {0}, chest_lo[3] = {0}, chest_hi[3] = {0};
    float neck_lo[3] = {0}, neck_hi[3] = {0}, head_lo[3] = {0}, head_hi[3] = {0};
    skel_limits(SK_ABDOMEN, lumbar_lo, lumbar_hi);
    skel_limits(SK_CHEST, chest_lo, chest_hi);
    skel_limits(SK_NECK, neck_lo, neck_hi);
    skel_limits(SK_HEAD, head_lo, head_hi);
    int leaning = 0, nodding = 0;
    for (int s = 0; s < (int)(sizeof shapes / sizeof shapes[0]); s++)
        for (int p = -2; p <= 2; p++) {
            avatar_anim a = moving(0.0f, 0, 0.0f); /* time 0: no breath in the chest */
            avatar_anim_hold(&a, &shapes[s]);
            float ang[SK_BONES][3] = {{0}};
            avatar_angles(&a, 0.25f * (float)p, ang);
            if (fabsf(ang[SK_ABDOMEN][0]) > 1.0f) {
                leaning++;
                CHECK(fabsf(ang[SK_ABDOMEN][0] * chest_lo[0] - ang[SK_CHEST][0] * lumbar_lo[0]) < 1e-3f);
            }
            if (fabsf(ang[SK_NECK][0]) > 1.0f) {
                nodding++;
                const float *neck = ang[SK_NECK][0] > 0.0f ? neck_hi : neck_lo;
                const float *head = ang[SK_NECK][0] > 0.0f ? head_hi : head_lo;
                CHECK(fabsf(ang[SK_NECK][0] * head[0] - ang[SK_HEAD][0] * neck[0]) < 1e-3f);
            }
        }
    CHECK(leaning >= 10 && nodding >= 10);
    /* Looking down bows the head further than looking up. */
    avatar_anim a = moving(0.0f, 0, 0.0f);
    float down[SK_BONES][3] = {{0}}, up[SK_BONES][3] = {{0}};
    avatar_angles(&a, -0.4f, down);
    avatar_angles(&a, 0.4f, up);
    CHECK(down[SK_NECK][0] + down[SK_HEAD][0] < up[SK_NECK][0] + up[SK_HEAD][0]);
}

/* Standing still, sitting or kneeling, the left side's joints turn as the
 * right side's mirrored: the same about x, the other way about y and z. */
static void test_avatar_mirrored(void)
{
    const posture_shape shapes[] = {
        {0}, {.crouch = 1.0f}, {.sit = 1.0f}, {.kneel = 1.0f, .crawl = 1.0f}, {.lie = 1.0f}};
    for (int s = 0; s < (int)(sizeof shapes / sizeof shapes[0]); s++) {
        avatar_anim a = moving(0.0f, 0, 0.0f);
        avatar_anim_hold(&a, &shapes[s]);
        float ang[SK_BONES][3] = {{0}};
        avatar_angles(&a, 0.0f, ang);
        for (int k = 0; k < SK_SCAPULA_L - SK_SCAPULA_R; k++) {
            const float *r = ang[SK_SCAPULA_R + k], *l = ang[SK_SCAPULA_L + k];
            CHECK(fabsf(r[0] - l[0]) < 1e-4f && fabsf(r[1] + l[1]) < 1e-4f && fabsf(r[2] + l[2]) < 1e-4f);
        }
        for (int k = 0; k < SK_LEG_BONES; k++) {
            const float *r = ang[SK_HIP_R + k], *l = ang[SK_HIP_L + k];
            CHECK(fabsf(r[0] - l[0]) < 1e-4f && fabsf(r[1] + l[1]) < 1e-4f && fabsf(r[2] + l[2]) < 1e-4f);
        }
    }
    /* Walking, each leg does what the other did half a stride before. */
    for (int k = 0; k < 8; k++) {
        avatar_anim a = moving(1.4f, 0, (float)k / 8.0f), b = moving(1.4f, 0, (float)k / 8.0f + 0.5f);
        float now[SK_BONES][3] = {{0}}, half[SK_BONES][3] = {{0}};
        avatar_angles(&a, 0.0f, now);
        avatar_angles(&b, 0.0f, half);
        for (int j = 0; j < SK_LEG_BONES; j++) CHECK(fabsf(now[SK_HIP_R + j][0] - half[SK_HIP_L + j][0]) < 1e-3f);
        CHECK(fabsf(now[SK_SHOULDER_R][0] - half[SK_SHOULDER_L][0]) < 1e-3f);
    }
}

/* On hands and knees, and prone on the forearms, the hands lie palm down:
 * the flat palm's broad faces (its x) point up and down. */
static void test_avatar_palms_down(void)
{
    const posture_shape shapes[] = {{.kneel = 1.0f, .crawl = 1.0f},
                                    {.kneel = 1.0f, .crawl = 1.0f, .lie = 1.0f, .prop = 1.0f}};
    for (int s = 0; s < 2; s++) {
        avatar_anim a = moving(0.0f, 0, 0.0f);
        avatar_anim_hold(&a, &shapes[s]);
        avatar_pose p = {0};
        avatar_pose_get(&a, 0.0f, 0.0f, 0, &p);
        for (int side = 0; side < 2; side++) {
            int wrist = (side ? SK_SHOULDER_L : SK_SHOULDER_R) + 2;
            const float x[3] = {1.0f, 0.0f, 0.0f};
            float n[3] = {0};
            quat_apply(p.q[wrist], x, n);
            CHECK(fabsf(n[1]) > 0.9f);
        }
    }
    /* Standing, they hang palm to the thigh. */
    avatar_anim a = moving(0.0f, 0, 0.0f);
    avatar_pose p = {0};
    avatar_pose_get(&a, 0.0f, 0.0f, 0, &p);
    const float x[3] = {1.0f, 0.0f, 0.0f};
    float n[3] = {0};
    quat_apply(p.q[SK_SHOULDER_R + 2], x, n);
    CHECK(fabsf(n[0]) > 0.9f);
}

void test_avatar_all(void)
{
    test_avatar_ranges();
    test_avatar_palms_down();
    test_avatar_spine_shares();
    test_avatar_mirrored();
    test_avatar_self_gets_up();
    test_avatar_sits();
    test_avatar_lies();
    test_avatar_low();
    test_avatar_edge();
    test_avatar_crawl_gait();
    test_avatar_pose_bones();
    test_avatar_pose_map();
    test_avatar_symmetry();
    test_avatar_stride_shape();
    test_avatar_turns();
    test_avatar_breath();
    test_avatar_wrist();
    test_avatar_self();
    test_avatar_settles();
    test_avatar_textures();
    test_avatar_boxes();
    test_avatar_stands();
    test_avatar_faces();
    test_avatar_no_overlap();
    test_avatar_pace();
    test_avatar_poses();
    test_avatar_garbage();
}
