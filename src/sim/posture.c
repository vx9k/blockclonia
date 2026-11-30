#include "posture.h"

#include <math.h>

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

static void start(posture *p, int kind, float dur)
{
    p->from = p->kind;
    p->kind = kind;
    p->t = 0.0f;
    p->dur = dur;
}

void posture_step(posture *p, const posture_input *in, float dt)
{
    if (!isfinite(p->t) || !isfinite(p->dur) || !isfinite(p->crouch) || p->kind < 0 || p->kind >= POSTURE_KINDS ||
        p->from < 0 || p->from >= POSTURE_KINDS)
        *p = (posture){0};
    if (!isfinite(dt) || dt < 0.0f) dt = 0.0f;
    const float vig = vigour(in);
    const float room = isfinite(in->headroom) ? in->headroom : STAND_H;

    /* In the water or in the air, nobody stays sitting. */
    if (p->kind == POSTURE_SIT && !in->can_sit) {
        *p = (posture){0};
    } else if (posture_settled(p)) {
        if (p->kind == POSTURE_STAND && in->sit && in->can_sit) {
            start(p, POSTURE_SIT, SIT_DOWN_S / vig);
        } else if (p->kind == POSTURE_SIT && !in->sit && room >= STAND_H - CROUCH_DROP) {
            /* Up through a deep crouch to upright; a low ceiling then
             * bends the legs again at the crouch's own speed. */
            start(p, POSTURE_STAND, STAND_UP_S / vig);
            p->crouch = 0.0f;
        }
    }
    /* The step that starts a move counts toward it; a move ends on the step
     * that reaches its length, not one later for float rounding. */
    if (p->t < p->dur) p->t = p->t + dt >= p->dur - 1e-4f ? p->dur : p->t + dt;
    if (p->kind != POSTURE_STAND || !posture_settled(p)) return;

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

posture_shape posture_get_shape(const posture *p)
{
    posture_shape s = {clamp01(p->crouch), 0.0f};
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
        if (p->kind == POSTURE_STAND && posture_settled(p)) s = (posture_shape){clamp01(p->crouch), 0.0f};
    }
    return s;
}

static float mix3(float stand, float crouch, float sit, posture_shape s)
{
    float v = stand + (crouch - stand) * s.crouch;
    return v + (sit - v) * s.sit;
}

float posture_height(const posture *p) { return mix3(STAND_H, STAND_H - CROUCH_DROP, SIT_H, posture_get_shape(p)); }

float posture_eye(const posture *p)
{
    return mix3(STAND_EYE, STAND_EYE - CROUCH_EYE_DROP, SIT_EYE, posture_get_shape(p));
}

posture_heights posture_get_heights(const posture *p)
{
    /* Standing, the head sits 30 cm above the heart, the carotid
     * receptors (shared with the aortic arch's, at heart level) 12 cm, the
     * legs' veins 60 cm below it and the gut's 20 cm. A crouch brings the
     * heart down toward the feet and folds the legs. Sitting on the floor
     * the trunk is upright but the legs lie out level with the seat, about
     * 35 cm below the heart. */
    posture_shape s = posture_get_shape(p);
    posture_heights h = {0};
    h.h_head = mix3(0.3f, 0.2f, 0.3f, s);
    h.h_neck = mix3(0.12f, 0.07f, 0.12f, s);
    h.h_legs = mix3(-0.6f, -0.3f, -0.35f, s);
    h.h_splanch = mix3(-0.2f, -0.1f, -0.15f, s);
    h.legs_folded = mix3(0.0f, 1.0f, 0.0f, s);
    return h;
}
