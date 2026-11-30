/* How a body is held: standing, crouched, or sitting on the ground, and
 * the moves between them, which take real time and slow down when the
 * body is weak (docs/design/body.md, issue #123). From the posture come
 * the body's height and eye height, the weights the figure is posed with,
 * and the heights of the head, legs and gut above the heart that the
 * circulation needs. It does not move the body (physics.c), draw it
 * (avatar.c) or decide whether the body may move at all (health.c).
 * Deterministic: it steps with the physics at the fixed 60 Hz. */
#ifndef MC_POSTURE_H
#define MC_POSTURE_H

/* What the body is doing. Crouching is a depth within STAND, not a kind:
 * it is a continuous bend of the legs, eased at the speed legs move. */
typedef enum { POSTURE_STAND, POSTURE_SIT, POSTURE_KINDS } posture_kind;

typedef struct {
    int kind;     /* posture_kind the body is in, or moving into */
    int from;     /* the kind a move started from */
    float t, dur; /* s into the move, and its length; settled once t >= dur */
    float crouch; /* 0 upright .. 1 a full crouch (standing only) */
} posture;

typedef struct {
    int crouch;     /* the crouch key is held */
    int sit;        /* the body wants to sit (a latched toggle, not a press) */
    int can_sit;    /* on the ground, out of the water, not flying */
    float vigour;   /* 0..1: how briskly the body moves (health's move scale) */
    float headroom; /* m of free space above the feet */
} posture_input;

void posture_step(posture *p, const posture_input *in, float dt);

/* The body is in its posture, not moving between two. */
int posture_settled(const posture *p);

/* How far a figure is crouched and sat, 0..1 each, at this point of a
 * move: sitting down goes through a deep crouch before the body rocks
 * back onto the seat, and standing up comes back the same way. */
typedef struct {
    float crouch, sit;
} posture_shape;
posture_shape posture_get_shape(const posture *p);

/* m from the feet to the top of the head, and to the eyes. */
float posture_height(const posture *p);
float posture_eye(const posture *p);

/* m above the heart of the head, the carotid sinus, the legs' veins and
 * the gut's, and how folded the legs are (0..1: a crouch squeezes their
 * veins and kinks their arteries), for the circulation. */
typedef struct {
    float h_head, h_neck, h_legs, h_splanch, legs_folded;
} posture_heights;
posture_heights posture_get_heights(const posture *p);

#endif
