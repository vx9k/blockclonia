#include "posture.h"

#include <math.h>
#include <stddef.h>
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
/* Down onto the knees takes about a second, through a crouch, and back up
 * a little longer, one foot brought forward to push from. The hands go
 * down in under a second, the forearms after them; pushing up onto the
 * hands from a side takes longer, the trunk raised and turned at once.
 * Floor to standing through kneeling comes to about 4 s (3-5 s,
 * docs/design/body.md 1.2). */
#define KNEEL_S 1.2f
#define KNEEL_UP_S 1.5f
#define KNEEL_SIT_S 1.2f
#define HANDS_S 0.8f
#define HANDS_UP_S 1.0f
#define PRONE_S 1.0f
#define PRONE_UP_S 1.2f
#define FLAT_S 0.6f
#define PUSH_UP_S 1.8f
#define SIDE_DOWN_S 1.4f
/* Onto a ledge the body lowers itself straight down, no rocking back onto
 * the seat, so quicker than sitting on the floor; up again it pushes off
 * the edge with the hands. */
#define EDGE_DOWN_S 1.4f
#define EDGE_UP_S 1.6f
/* Self-selected speeds over the ground (docs/design/body.md 1.5): about
 * 0.5-0.8 m/s on hands and knees, 0.2-0.4 m/s prone on the forearms. */
#define CRAWL_SPEED 0.6f
#define PRONE_SPEED 0.3f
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
/* Kneeling upright the body loses the shins (about 28 % of stature below
 * the knee, less the shin's depth it kneels on). On hands and knees the
 * arms, longer than the thighs, hold the shoulders a little above the
 * hips, the head bowed between them to look ahead; prone on the forearms
 * the chest is raised to about the elbows' height. The tops stay under a
 * metre, so a body gets through a one-block gap. avatar.c's KNEEL, CRAWL
 * and PRONE poses put the eyes and tops here. */
#define KNEEL_H 1.31f
#define KNEEL_EYE 1.2f
#define CRAWL_H 0.92f
#define CRAWL_EYE 0.69f
#define PRONE_H 0.65f
#define PRONE_EYE 0.42f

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

void posture_land(posture *p, int kind, float facing)
{
    p->kind = p->from = posture_lying(kind) ? kind : POSTURE_LIE_BACK;
    p->t = p->dur = 0.0f;
    p->crouch = 0.0f;
    p->facing = isfinite(facing) ? facing : 0.0f;
    p->fell = 1;
}

int posture_lying(int kind) { return kind >= POSTURE_LIE_BACK && kind <= POSTURE_LIE_FRONT; }

int posture_long(int kind) { return posture_lying(kind) || kind == POSTURE_CRAWL || kind == POSTURE_PRONE; }

static int valid_kind(int k) { return k >= 0 && k < POSTURE_KINDS; }

float posture_speed(int kind)
{
    if (kind == POSTURE_STAND) return -1.0f;
    return kind == POSTURE_CRAWL ? CRAWL_SPEED : (kind == POSTURE_PRONE ? PRONE_SPEED : 0.0f);
}

/* The graph's edges (docs/design/body.md 1.2): standing goes down onto the
 * knees or the seat; kneeling onto the hands, which go down to the
 * forearms and then flat on the front; a body on its hands and knees can
 * also roll down onto a side, and push back up from one; sitting lies
 * back. The four lying kinds form a ring. */
float posture_move_s(int from, int to)
{
    static const struct {
        int a, b;
        float down, up; /* s from a to b, and back */
    } EDGES[] = {
        {POSTURE_STAND, POSTURE_SIT, SIT_DOWN_S, STAND_UP_S},
        {POSTURE_STAND, POSTURE_SIT_EDGE, EDGE_DOWN_S, EDGE_UP_S},
        {POSTURE_STAND, POSTURE_KNEEL, KNEEL_S, KNEEL_UP_S},
        {POSTURE_KNEEL, POSTURE_SIT, KNEEL_SIT_S, KNEEL_SIT_S},
        {POSTURE_SIT, POSTURE_LIE_BACK, LIE_BACK_S, SIT_UP_S},
        {POSTURE_KNEEL, POSTURE_CRAWL, HANDS_S, HANDS_UP_S},
        {POSTURE_CRAWL, POSTURE_PRONE, PRONE_S, PRONE_UP_S},
        {POSTURE_PRONE, POSTURE_LIE_FRONT, FLAT_S, FLAT_S},
        {POSTURE_CRAWL, POSTURE_LIE_SIDE_L, SIDE_DOWN_S, PUSH_UP_S},
        {POSTURE_CRAWL, POSTURE_LIE_SIDE_R, SIDE_DOWN_S, PUSH_UP_S},
        {POSTURE_LIE_BACK, POSTURE_LIE_SIDE_L, ROLL_S, ROLL_S},
        {POSTURE_LIE_BACK, POSTURE_LIE_SIDE_R, ROLL_S, ROLL_S},
        {POSTURE_LIE_FRONT, POSTURE_LIE_SIDE_L, ROLL_S, ROLL_S},
        {POSTURE_LIE_FRONT, POSTURE_LIE_SIDE_R, ROLL_S, ROLL_S},
    };
    for (size_t i = 0; i < sizeof EDGES / sizeof EDGES[0]; i++) {
        if (EDGES[i].a == from && EDGES[i].b == to) return EDGES[i].down;
        if (EDGES[i].b == from && EDGES[i].a == to) return EDGES[i].up;
    }
    return -1.0f;
}

/* The first step of the quickest path from at to want through the kinds
 * allowed (a bit each), or at if there is none. Dijkstra over nine kinds;
 * ties go to the lower-numbered kind, so the left side before the right. */
static int path_next(int at, int want, unsigned allowed)
{
    if (!valid_kind(at) || !valid_kind(want) || at == want || !(allowed >> want & 1u)) return at;
    float cost[POSTURE_KINDS];
    int first[POSTURE_KINDS], done[POSTURE_KINDS] = {0};
    for (int k = 0; k < POSTURE_KINDS; k++) {
        cost[k] = 1e9f;
        first[k] = at;
    }
    cost[at] = 0.0f;
    for (;;) {
        int u = -1;
        for (int k = 0; k < POSTURE_KINDS; k++)
            if (!done[k] && cost[k] < 1e8f && (u < 0 || cost[k] < cost[u])) u = k;
        if (u < 0) return at;
        if (u == want) return first[u];
        done[u] = 1;
        for (int k = 0; k < POSTURE_KINDS; k++) {
            float d = posture_move_s(u, k);
            if (d < 0.0f || done[k] || !(allowed >> k & 1u) || cost[u] + d >= cost[k] - 1e-4f) continue;
            cost[k] = cost[u] + d;
            first[k] = u == at ? k : first[u];
        }
    }
}

#define ALL_KINDS ((1u << POSTURE_KINDS) - 1u)

int posture_next(int at, int want) { return path_next(at, want, ALL_KINDS); }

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
 * side; sitting, it slumps back or over. On hands and knees or the
 * forearms it slumps forward onto its front, sometimes rolling aside. */
static void fall(posture *p, const posture_input *in)
{
    float u = draw(p->falls++), lean = isfinite(in->lean) ? fmaxf(-1.0f, fminf(in->lean, 1.0f)) : 0.0f;
    int sat = p->kind == POSTURE_SIT || p->kind == POSTURE_SIT_EDGE,
        low = p->kind == POSTURE_CRAWL || p->kind == POSTURE_PRONE;
    float front = sat ? 0.0f : (low ? (p->kind == POSTURE_PRONE ? 1.0f : 0.8f) : 0.45f + 0.35f * lean);
    float side = sat ? 0.3f : 0.2f;
    int kind = u < front ? POSTURE_LIE_FRONT
                         : (u < front + 0.5f * side ? POSTURE_LIE_SIDE_L
                                                    : (u < front + side ? POSTURE_LIE_SIDE_R : POSTURE_LIE_BACK));
    start(p, kind, sat || low ? FALL_SIT_S : FALL_S);
    p->fell = 1;
    p->crouch = 0.0f;
    if (!low) p->facing = in->yaw + (kind == POSTURE_LIE_BACK ? PI_F : 0.0f);
}

/* m of room a kind needs over the feet, and along its length. */
static float room_for(int kind)
{
    switch (kind) {
    case POSTURE_STAND: return STAND_H - CROUCH_DROP;
    case POSTURE_SIT:
    case POSTURE_SIT_EDGE: return SIT_H;
    case POSTURE_KNEEL: return KNEEL_H;
    case POSTURE_CRAWL: return CRAWL_H;
    case POSTURE_PRONE: return PRONE_H;
    default: return kind == POSTURE_LIE_SIDE_L || kind == POSTURE_LIE_SIDE_R ? LIE_H + SIDE_RISE : LIE_H;
    }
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
         * sitting, it goes no higher than the seat or the hands, never up
         * onto its knees or feet. */
        int want = valid_kind(in->want) ? in->want : POSTURE_STAND;
        unsigned allowed = ALL_KINDS;
        /* Sitting down at an edge sits on it, and stays there. */
        if (want == POSTURE_SIT && (p->kind == POSTURE_SIT_EDGE || (p->kind == POSTURE_STAND && in->edge)))
            want = POSTURE_SIT_EDGE;
        if (in->down == POSTURE_STAY_DOWN) {
            int down = posture_lying(p->kind) || p->kind == POSTURE_PRONE || p->kind == POSTURE_SIT_EDGE;
            want = down ? p->kind : POSTURE_LIE_BACK;
        } else if (in->down == POSTURE_UP_TO_SIT) {
            allowed &= ~(1u << POSTURE_STAND | 1u << POSTURE_KNEEL);
            if (want == POSTURE_STAND || want == POSTURE_KNEEL) want = POSTURE_SIT;
        }
        int next = path_next(p->kind, want, allowed);
        /* Every kind needs room for itself over the feet, and a long one
         * along its length too; sitting needs the ground. */
        float along = isfinite(in->length_room) ? in->length_room : room;
        int fits = room >= room_for(next) && (next != POSTURE_SIT || in->can_sit) &&
                   (next != POSTURE_SIT_EDGE || (in->can_sit && in->edge)) &&
                   (!posture_long(next) || posture_long(p->kind) || along >= room_for(next));
        if (next != p->kind && fits) {
            int from = p->kind;
            float c = p->crouch;
            start(p, next, posture_move_s(from, next) / vig);
            /* Up through a deep crouch to upright; a low ceiling then
             * bends the legs again at the crouch's own speed. */
            p->crouch = next == POSTURE_STAND ? 0.0f : c;
            if (next == POSTURE_LIE_BACK && from == POSTURE_SIT) p->facing = yaw + PI_F;
        }
    }
    /* Up, on the hands or the forearms, the head points where the body
     * faces. */
    if (!posture_lying(p->kind) && !(posture_lying(p->from) && !posture_settled(p))) p->facing = yaw;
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

/* A roll k of the way from a to b, the short way round. */
static float turn(float a, float b, float k) { return wrap_pi(a + wrap_pi(b - a) * k); }

/* The shape a kind settles in: on hands and knees is kneeling with the
 * trunk tipped onto the hands, prone is that lowered flat onto the
 * forearms. */
static posture_shape settled_shape(int kind, int other, float crouch)
{
    posture_shape s = {0};
    s.roll = roll_of(kind, other);
    switch (kind) {
    case POSTURE_STAND: s.crouch = clamp01(crouch); break;
    case POSTURE_SIT: s.sit = 1.0f; break;
    case POSTURE_SIT_EDGE: s.sit = s.hang = 1.0f; break;
    case POSTURE_KNEEL: s.kneel = 1.0f; break;
    case POSTURE_CRAWL: s.kneel = s.crawl = 1.0f; break;
    case POSTURE_PRONE: s.kneel = s.crawl = s.lie = s.prop = 1.0f; break;
    case POSTURE_LIE_BACK: s.sit = s.lie = 1.0f; break; /* lain back from the seat: hidden while flat */
    default: s.lie = 1.0f; break;
    }
    return s;
}

posture_shape posture_get_shape(const posture *p)
{
    const float u = p->dur > 0.0f ? clamp01(p->t / p->dur) : 1.0f;
    if (posture_settled(p)) return settled_shape(p->kind, -1, p->crouch); /* upright, unrolled */
    const int lk = posture_lying(p->kind), lf = posture_lying(p->from);
    if (lk && (p->from == POSTURE_STAND || p->from == POSTURE_SIT)) {
        posture_shape s = {0};
        s.roll = turn(roll_of(p->from, p->kind), roll_of(p->kind, p->from), smooth(u));
        if (p->from == POSTURE_SIT) {
            /* Lying back from sitting, or slumping: the trunk tips about
             * the hips as they open (avatar.c unfolds the sit by lie). */
            s.sit = 1.0f;
            s.lie = smooth(u);
        } else {
            /* Falling from standing: the knees give first, then the body
             * topples, the legs straightening as it lands. */
            s.crouch = 0.8f * smooth(u / 0.35f) * (1.0f - smooth((u - 0.5f) / 0.5f));
            s.lie = smooth((u - 0.15f) / 0.85f);
        }
        return s;
    }
    if (p->kind == POSTURE_SIT && lf) {
        posture_shape s = {0};
        s.roll = turn(roll_of(p->from, p->kind), roll_of(p->kind, p->from), smooth(u));
        s.sit = 1.0f;
        s.lie = smooth(1.0f - u);
        return s;
    }
    const int edge = p->kind == POSTURE_SIT_EDGE || p->from == POSTURE_SIT_EDGE;
    if (((p->kind == POSTURE_SIT || p->kind == POSTURE_SIT_EDGE) && p->from == POSTURE_STAND) ||
        (p->kind == POSTURE_STAND && (p->from == POSTURE_SIT || p->from == POSTURE_SIT_EDGE))) {
        /* w runs 0 standing .. 1 seated, whichever way the move goes. Down
         * into a deep crouch over the first 55 %, from however far the
         * body was already crouched, then back onto the seat as the crouch
         * unfolds into a sit. */
        float w = p->kind == POSTURE_STAND ? 1.0f - u : u;
        float c0 = p->kind != POSTURE_STAND ? clamp01(p->crouch) : 0.0f;
        posture_shape s = {0};
        if (edge) {
            /* Onto an edge: a shallower crouch straight down onto the
             * seat, the legs swinging over as it lands. */
            s.crouch = w < 0.5f ? c0 + (0.6f - c0) * smooth(w / 0.5f) : 0.6f * (1.0f - smooth((w - 0.5f) / 0.5f));
            s.sit = s.hang = smooth((w - 0.3f) / 0.7f);
            return s;
        }
        s.crouch = w < 0.55f ? c0 + (1.0f - c0) * smooth(w / 0.55f) : 1.0f - smooth((w - 0.55f) / 0.45f);
        s.sit = smooth((w - 0.4f) / 0.6f);
        return s;
    }
    if ((p->kind == POSTURE_KNEEL && p->from == POSTURE_STAND) ||
        (p->kind == POSTURE_STAND && p->from == POSTURE_KNEEL)) {
        /* Down onto the knees through a crouch, and up the same way. */
        float w = p->kind == POSTURE_STAND ? 1.0f - u : u;
        float c0 = p->kind == POSTURE_KNEEL ? clamp01(p->crouch) : 0.0f;
        posture_shape s = {0};
        s.crouch = w < 0.4f ? c0 + (0.8f - c0) * smooth(w / 0.4f) : 0.8f * (1.0f - smooth((w - 0.4f) / 0.6f));
        s.kneel = smooth((w - 0.2f) / 0.8f);
        return s;
    }
    /* Anything else blends the two settled shapes, the roll the short way
     * round. */
    posture_shape a = settled_shape(p->from, p->kind, p->crouch), b = settled_shape(p->kind, p->from, p->crouch);
    float k = smooth(u);
    posture_shape s = {0};
    s.crouch = a.crouch + (b.crouch - a.crouch) * k;
    s.sit = a.sit + (b.sit - a.sit) * k;
    s.kneel = a.kneel + (b.kneel - a.kneel) * k;
    s.crawl = a.crawl + (b.crawl - a.crawl) * k;
    s.lie = a.lie + (b.lie - a.lie) * k;
    s.prop = a.prop + (b.prop - a.prop) * k;
    s.hang = a.hang + (b.hang - a.hang) * k;
    s.roll = turn(a.roll, b.roll, k);
    return s;
}

/* A value standing, crouched, sitting, kneeling, on hands and knees and
 * lying, mixed as the shape is: each later weight overrides the earlier. */
typedef struct {
    float stand, crouch, sit, kneel, crawl, lie;
} levels;

static float mix(levels l, posture_shape s)
{
    float v = l.stand + (l.crouch - l.stand) * s.crouch;
    v += (l.sit - v) * s.sit;
    v += (l.kneel - v) * s.kneel;
    v += (l.crawl - v) * s.crawl;
    return v + (l.lie - v) * s.lie;
}

/* How much higher than flat a lying body is: on a side by half the
 * shoulders, on the forearms by the elbows' height. */
static float raised(posture_shape s, float side, float prone) { return side * fabsf(sinf(s.roll)) + prone * s.prop; }

float posture_height(const posture *p)
{
    posture_shape s = posture_get_shape(p);
    levels l = {STAND_H, STAND_H - CROUCH_DROP, SIT_H, KNEEL_H, CRAWL_H, LIE_H + raised(s, SIDE_RISE, PRONE_H - LIE_H)};
    return mix(l, s);
}

float posture_eye(const posture *p)
{
    posture_shape s = posture_get_shape(p);
    levels l = {STAND_EYE, STAND_EYE - CROUCH_EYE_DROP,
                SIT_EYE,   KNEEL_EYE,
                CRAWL_EYE, LIE_EYE + raised(s, SIDE_RISE, PRONE_EYE - LIE_EYE)};
    return mix(l, s);
}

posture_heights posture_get_heights(const posture *p)
{
    /* Standing, the head sits 30 cm above the heart, the carotid
     * receptors (shared with the aortic arch's, at heart level) 12 cm, the
     * legs' veins 60 cm below it and the gut's 20 cm. A crouch brings the
     * heart down toward the feet and folds the legs. Sitting on the floor
     * the trunk is upright but the legs lie out level with the seat, about
     * 35 cm below the heart. Kneeling the trunk is upright over thighs
     * that hang 45 cm below it, the knees folded under; on hands and knees
     * the trunk is level, the thighs hanging below it. Lying, all of it is
     * level with the heart. */
    posture_shape s = posture_get_shape(p);
    posture_heights h = {0};
    h.h_head = mix((levels){0.3f, 0.2f, 0.3f, 0.3f, 0.05f, 0.0f}, s);
    h.h_neck = mix((levels){0.12f, 0.07f, 0.12f, 0.12f, 0.02f, 0.0f}, s);
    h.h_legs = mix((levels){-0.6f, -0.3f, -0.35f, -0.45f, -0.3f, 0.0f}, s);
    h.h_splanch = mix((levels){-0.2f, -0.1f, -0.15f, -0.2f, -0.05f, 0.0f}, s);
    h.legs_folded = mix((levels){0.0f, 1.0f, 0.0f, 1.0f, 0.6f, 0.0f}, s);
    /* On an edge the shins hang from the knees: the legs' veins sit about
     * as far below the heart as standing, less the thighs held level. */
    h.h_legs += (-0.55f - h.h_legs) * clamp01(s.hang);
    if (s.lie > 0.5f) {
        float r = fabsf(s.roll);
        h.lying = r > 0.75f * PI_F ? 1 : (r > 0.25f * PI_F ? 2 : 3);
    }
    h.still_s = p->still;
    return h;
}
