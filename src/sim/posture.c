#include "posture.h"

#include <math.h>
#include <stdint.h>

/* Self-selected speeds of a rested adult. A partial crouch (the knees to
 * about 75 degrees) goes down in about half a second and comes up a little
 * slower, against gravity. Getting down to sit on the floor without the
 * hands takes about 2 s, and getting back up from it longer, since the
 * body must bring its weight over the feet first. A weak body (the move
 * scale health gives) is slower, down to a quarter of the speed. */
#define CROUCH_DOWN_S 0.5f
#define CROUCH_UP_S 0.6f
#define SIT_DOWN_S 2.0f
#define STAND_UP_S 2.6f
#define MIN_VIGOUR 0.25f
/* Lying back from sitting takes about 1.5 s; sitting up from the back
 * longer, the trunk raised against gravity; a roll over about 1.5 s (1-2 s,
 * docs/design/body.md 1.2). A body whose legs give way meets the ground
 * in under a second, knees first: its centre of mass alone would fall the
 * metre in 0.45 s, but the buckling legs slow the start. Sitting, it only
 * slumps back. */
#define LIE_BACK_S 1.5f
#define SIT_UP_S 2.0f
#define ROLL_S 1.5f
#define FALL_S 0.9f
#define FALL_SIT_S 0.6f
#define PI_F 3.14159265f

/* Body height and eyes standing, fully crouched and sitting on the floor
 * (a 1.8 m body: sitting height is about 52 % of stature, less the few
 * centimetres a slight lean back takes off; the eyes about 11 cm below
 * the crown). avatar.c's SIT pose puts them here. */
#define STAND_H 1.8f
#define STAND_EYE 1.62f
#define CROUCH_DROP 0.35f /* the crown; the eyes drop a little less, the head tipping up */
#define CROUCH_EYE_DROP 0.3f
#define SIT_H 0.9f
#define SIT_EYE 0.79f
/* Lying, the body is about as deep as a chest (0.25 m) with the arms and
 * clothes about it, and the eyes about 0.15 m off the ground on the back
 * or the front; on a side both are higher by about half the shoulders. */
#define LIE_H 0.35f
#define LIE_EYE 0.15f
#define SIDE_RISE 0.2f /* m higher on a side: the shoulder's half-width under the head */

static float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

static float smooth(float v)
{
    float t = clamp01(v);
    return t * t * (3.0f - 2.0f * t);
}

static float vigour(const posture_input *in)
{
    float v = isfinite(in->vigour) ? in->vigour : 1.0f;
    return v < MIN_VIGOUR ? MIN_VIGOUR : (v > 1.0f ? 1.0f : v);
}

int posture_settled(const posture *p) { return !(p->t < p->dur); }

int posture_lying(int kind) { return kind >= POSTURE_LIE_BACK && kind <= POSTURE_LIE_FRONT; }

static int valid_kind(int k) { return k >= 0 && k < POSTURE_KINDS; }

int posture_next(int at, int want)
{
    if (!valid_kind(at) || !valid_kind(want) || at == want) return at;
    switch (at) {
    case POSTURE_STAND: return POSTURE_SIT;
    case POSTURE_SIT: return want == POSTURE_STAND ? POSTURE_STAND : POSTURE_LIE_BACK;
    case POSTURE_LIE_BACK:
        if (want == POSTURE_STAND || want == POSTURE_SIT) return POSTURE_SIT;
        return want == POSTURE_LIE_SIDE_R ? POSTURE_LIE_SIDE_R : POSTURE_LIE_SIDE_L;
    case POSTURE_LIE_SIDE_L:
    case POSTURE_LIE_SIDE_R: return want == POSTURE_LIE_FRONT ? POSTURE_LIE_FRONT : POSTURE_LIE_BACK;
    default: return want == POSTURE_LIE_SIDE_R ? POSTURE_LIE_SIDE_R : POSTURE_LIE_SIDE_L; /* off the front */
    }
}

int posture_roll(int at, int dir)
{
    static const int RING[4] = {POSTURE_LIE_BACK, POSTURE_LIE_SIDE_L, POSTURE_LIE_FRONT, POSTURE_LIE_SIDE_R};
    for (int i = 0; i < 4; i++)
        if (RING[i] == at) return RING[(i + (dir < 0 ? 1 : 3)) % 4];
    return at;
}

static void start(posture *p, int kind, float dur)
{
    p->from = p->kind;
    p->kind = kind;
    p->t = 0.0f;
    p->dur = dur;
    p->fell = 0;
}

/* s for a healthy body to move from one kind to the next. */
static float move_s(int from, int to)
{
    if (from == POSTURE_STAND) return SIT_DOWN_S;
    if (from == POSTURE_SIT) return to == POSTURE_STAND ? STAND_UP_S : LIE_BACK_S;
    if (to == POSTURE_SIT) return SIT_UP_S;
    return ROLL_S;
}

/* 0..1 from the count of falls: deterministic, and different each time. */
static float draw(uint32_t n)
{
    uint32_t x = n * 0x9E3779B9u + 0x7F4A7C15u;
    x = (x ^ (x >> 16)) * 0x85EBCA6Bu;
    x = (x ^ (x >> 13)) * 0xC2B2AE35u;
    x ^= x >> 16;
    return (float)(x >> 8) / 16777216.0f;
}

/* Legs that give way: the body goes down the way it leans, onto its front
 * leaning forward and its back leaning back, sometimes twisting onto a
 * side; sitting, it slumps back or over. */
static void fall(posture *p, const posture_input *in)
{
    float u = draw(p->falls++), lean = isfinite(in->lean) ? fmaxf(-1.0f, fminf(in->lean, 1.0f)) : 0.0f;
    int sat = p->kind == POSTURE_SIT;
    float front = sat ? 0.0f : 0.45f + 0.35f * lean, side = sat ? 0.3f : 0.2f;
    int kind = u < front ? POSTURE_LIE_FRONT
                         : (u < front + 0.5f * side ? POSTURE_LIE_SIDE_L
                                                    : (u < front + side ? POSTURE_LIE_SIDE_R : POSTURE_LIE_BACK));
    start(p, kind, sat ? FALL_SIT_S : FALL_S);
    p->fell = 1;
    p->crouch = 0.0f;
    p->facing = in->yaw + (kind == POSTURE_LIE_BACK ? PI_F : 0.0f);
}

void posture_step(posture *p, const posture_input *in, float dt)
{
    if (!isfinite(p->t) || !isfinite(p->dur) || !isfinite(p->crouch) || !isfinite(p->facing) || !isfinite(p->still) ||
        !valid_kind(p->kind) || !valid_kind(p->from))
        *p = (posture){0};
    if (!isfinite(dt) || dt < 0.0f) dt = 0.0f;
    const float vig = vigour(in);
    const float room = isfinite(in->headroom) ? in->headroom : STAND_H;
    const float yaw = isfinite(in->yaw) ? in->yaw : 0.0f;

    /* In the water or in the air, nobody stays sitting or lying. */
    if (p->kind != POSTURE_STAND && !in->can_sit) {
        *p = (posture){.falls = p->falls, .facing = yaw};
    } else if (in->down == POSTURE_OUT && !posture_lying(p->kind)) {
        fall(p, in);
    } else if (posture_settled(p) && in->down != POSTURE_OUT) {
        /* Held down, the body stays where it lies; allowed up only to
         * sitting, it goes no further. */
        int want = valid_kind(in->want) ? in->want : POSTURE_STAND;
        if (in->down == POSTURE_STAY_DOWN) want = posture_lying(p->kind) ? p->kind : POSTURE_LIE_BACK;
        else if (in->down == POSTURE_UP_TO_SIT && want == POSTURE_STAND) want = POSTURE_SIT;
        int next = posture_next(p->kind, want);
        /* Standing up needs room for a crouch, sitting up room to sit. */
        int fits = next == POSTURE_STAND ? room >= STAND_H - CROUCH_DROP
                   : next == POSTURE_SIT ? room >= SIT_H && in->can_sit
                                         : 1;
        if (next != p->kind && fits) {
            int from = p->kind;
            float c = p->crouch;
            start(p, next, move_s(from, next) / vig);
            /* Up through a deep crouch to upright; a low ceiling then
             * bends the legs again at the crouch's own speed. */
            p->crouch = next == POSTURE_STAND ? 0.0f : c;
            if (next == POSTURE_LIE_BACK && from == POSTURE_SIT) p->facing = yaw + PI_F;
        }
    }
    /* Up, the head points where the body faces. */
    if (!posture_lying(p->kind) && !posture_lying(p->from)) p->facing = yaw;
    /* The step that starts a move counts toward it; a move ends on the step
     * that reaches its length, not one later for float rounding. */
    if (p->t < p->dur) p->t = p->t + dt >= p->dur - 1e-4f ? p->dur : p->t + dt;
    int upright = p->kind == POSTURE_STAND && posture_settled(p);
    p->still = upright && !in->moving ? p->still + dt : 0.0f;
    if (!upright) return;

    /* The crouch the key asks for, but never taller than the space over
     * the head. */
    float want = in->crouch ? 1.0f : 0.0f;
    float forced = clamp01((STAND_H - room) / CROUCH_DROP);
    if (want < forced) want = forced;
    float rate = (want > p->crouch ? 1.0f / CROUCH_DOWN_S : 1.0f / CROUCH_UP_S) * vig;
    float step = rate * dt;
    if (fabsf(want - p->crouch) <= step) p->crouch = want;
    else p->crouch += want > p->crouch ? step : -step;
}

/* The roll of a lying kind about the body's length; an upright one takes
 * the roll of the lying kind at the other end of the move, pi for the
 * back, whose head points away from where the body faced. */
static float roll_of(int kind, int other)
{
    switch (kind) {
    case POSTURE_LIE_BACK: return PI_F;
    case POSTURE_LIE_SIDE_L: return -0.5f * PI_F;
    case POSTURE_LIE_SIDE_R: return 0.5f * PI_F;
    case POSTURE_LIE_FRONT: return 0.0f;
    default: return other == POSTURE_LIE_BACK ? PI_F : 0.0f;
    }
}

static float wrap_pi(float a)
{
    while (a > PI_F) a -= 2.0f * PI_F;
    while (a <= -PI_F) a += 2.0f * PI_F;
    return a;
}

posture_shape posture_get_shape(const posture *p)
{
    posture_shape s = {clamp01(p->crouch), 0.0f, 0.0f, 0.0f};
    int lk = posture_lying(p->kind), lf = posture_lying(p->from);
    if (lk || (lf && !posture_settled(p))) {
        float u = p->dur > 0.0f ? clamp01(p->t / p->dur) : 1.0f;
        float a = roll_of(p->from, p->kind);
        s.roll = wrap_pi(a + wrap_pi(roll_of(p->kind, p->from) - a) * smooth(u));
        s.crouch = 0.0f;
        s.lie = 1.0f;
        if (lk && lf) return s; /* rolling over */
        /* v runs 0 up .. 1 down, whichever way the move goes. */
        float v = lk ? u : 1.0f - u;
        if ((lk ? p->from : p->kind) == POSTURE_SIT) {
            /* Lying back from sitting, or sitting up: the trunk tips about
             * the hips as they open (avatar.c unfolds the sit by lie). */
            s.sit = 1.0f;
            s.lie = smooth(v);
        } else {
            /* Falling from standing: the knees give first, then the body
             * topples, the legs straightening as it lands. */
            s.crouch = 0.8f * smooth(v / 0.35f) * (1.0f - smooth((v - 0.5f) / 0.5f));
            s.lie = smooth((v - 0.15f) / 0.85f);
        }
        return s;
    }
    if (p->kind == POSTURE_SIT || p->from == POSTURE_SIT) {
        /* u runs 0 standing .. 1 seated, whichever way the move goes. */
        float u = p->dur > 0.0f ? clamp01(p->t / p->dur) : 1.0f;
        if (p->kind == POSTURE_STAND) u = 1.0f - u;
        /* Down into a deep crouch over the first 55 %, from however far
         * the body was already crouched, then back onto the seat as the
         * crouch unfolds into a sit. Standing up ends upright (crouch 0). */
        float c0 = p->kind == POSTURE_SIT ? clamp01(p->crouch) : 0.0f;
        s.crouch = u < 0.55f ? c0 + (1.0f - c0) * smooth(u / 0.55f) : 1.0f - smooth((u - 0.55f) / 0.45f);
        s.sit = smooth((u - 0.4f) / 0.6f);
        if (p->kind == POSTURE_STAND && posture_settled(p)) s = (posture_shape){clamp01(p->crouch), 0.0f, 0.0f, 0.0f};
    }
    return s;
}

/* A value standing, crouched, sitting and lying, mixed as the shape is. */
static float mix4(float stand, float crouch, float sit, float lie, posture_shape s)
{
    float v = stand + (crouch - stand) * s.crouch;
    v += (sit - v) * s.sit;
    return v + (lie - v) * s.lie;
}

float posture_height(const posture *p)
{
    posture_shape s = posture_get_shape(p);
    return mix4(STAND_H, STAND_H - CROUCH_DROP, SIT_H, LIE_H + SIDE_RISE * fabsf(sinf(s.roll)), s);
}

float posture_eye(const posture *p)
{
    posture_shape s = posture_get_shape(p);
    return mix4(STAND_EYE, STAND_EYE - CROUCH_EYE_DROP, SIT_EYE, LIE_EYE + SIDE_RISE * fabsf(sinf(s.roll)), s);
}

posture_heights posture_get_heights(const posture *p)
{
    /* Standing, the head sits 30 cm above the heart, the carotid
     * receptors (shared with the aortic arch's, at heart level) 12 cm, the
     * legs' veins 60 cm below it and the gut's 20 cm. A crouch brings the
     * heart down toward the feet and folds the legs. Sitting on the floor
     * the trunk is upright but the legs lie out level with the seat, about
     * 35 cm below the heart. Lying, all of it is level with the heart. */
    posture_shape s = posture_get_shape(p);
    posture_heights h = {0};
    h.h_head = mix4(0.3f, 0.2f, 0.3f, 0.0f, s);
    h.h_neck = mix4(0.12f, 0.07f, 0.12f, 0.0f, s);
    h.h_legs = mix4(-0.6f, -0.3f, -0.35f, 0.0f, s);
    h.h_splanch = mix4(-0.2f, -0.1f, -0.15f, 0.0f, s);
    h.legs_folded = mix4(0.0f, 1.0f, 0.0f, 0.0f, s);
    if (s.lie > 0.5f) {
        float r = fabsf(s.roll);
        h.lying = r > 0.75f * PI_F ? 1 : (r > 0.25f * PI_F ? 2 : 3);
    }
    h.still_s = p->still;
    return h;
}
