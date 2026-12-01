/* How a body is held: standing, crouched, kneeling, sitting on the
 * ground, on hands and knees, prone on the forearms or lying on its back,
 * side or front, and the moves between them, which take real
 * time and slow down when the body is weak (docs/design/body.md, issue
 * #123). A body that loses consciousness falls; one that comes round gets
 * up step by step along the same graph. From the posture come
 * the body's height and eye height, the weights the figure is posed with,
 * and the heights of the head, legs and gut above the heart that the
 * circulation needs. It does not move the body (physics.c), draw it
 * (avatar.c) or decide whether the body may move at all (health.c).
 * Deterministic: it steps with the physics at the fixed 60 Hz. */
#ifndef MC_POSTURE_H
#define MC_POSTURE_H

/* What the body is doing. Crouching is a depth within STAND, not a kind:
 * it is a continuous bend of the legs, eased at the speed legs move. */
typedef enum {
    POSTURE_STAND,
    POSTURE_SIT,
    POSTURE_LIE_BACK,
    POSTURE_LIE_SIDE_L, /* on the left side */
    POSTURE_LIE_SIDE_R,
    POSTURE_LIE_FRONT,
    POSTURE_KNEEL, /* upright on both knees */
    POSTURE_CRAWL, /* on hands and knees */
    POSTURE_PRONE, /* on the front, propped on the forearms */
    POSTURE_SIT_EDGE, /* sitting on a ledge, the legs hanging over it */
    POSTURE_KINDS
} posture_kind;

/* How far a body may hold itself up (posture_input.down): free; no higher
 * than sitting (or on hands and knees, the head no higher than the heart);
 * staying where it lies; or out cold, which drops it. */
enum { POSTURE_FREE, POSTURE_UP_TO_SIT, POSTURE_STAY_DOWN, POSTURE_OUT };

typedef struct {
    int kind;     /* posture_kind the body is in, or moving into */
    int from;     /* the kind a move started from */
    float t, dur; /* s into the move, and its length; settled once t >= dur */
    float crouch; /* 0 upright .. 1 a full crouch (standing only) */
    float facing; /* radians, the way the head points once the body is down (a yaw) */
    int fell;     /* the move is a fall, not lying down on purpose */
    float still;  /* s standing without walking */
    unsigned falls; /* falls so far: which way the next goes is drawn from it */
} posture;

typedef struct {
    int crouch;     /* the crouch key is held */
    int want;       /* posture_kind the body wants to end up in */
    int can_sit;    /* on the ground, out of the water, not flying */
    float vigour;   /* 0..1: how briskly the body moves (health's move scale) */
    float headroom; /* m of free space above the feet */
    float length_room; /* m of free space at the head and feet of a body down along its length */
    int down;       /* POSTURE_FREE .. POSTURE_OUT, from health */
    float yaw;      /* radians, where the body faces while it is up */
    float lean;     /* -1 back .. 1 forward: momentum and the head's tip, for a fall */
    int moving;     /* walking, not standing still */
    int edge;       /* a drop just ahead to hang the legs over: sitting then sits on the edge */
} posture_input;

void posture_step(posture *p, const posture_input *in, float dt);

/* The body is in its posture, not moving between two. */
int posture_settled(const posture *p);

/* A body a ragdoll has let fall comes to rest lying as kind (a
 * POSTURE_LIE_*), its head toward facing: the posture takes it from there,
 * already settled, as a fall. */
void posture_land(posture *p, int kind, float facing);

/* A lying kind: on the back, a side or the front. */
int posture_lying(int kind);

/* A kind whose body lies along the ground, longer than it is wide: on
 * hands and knees, prone or lying. Its head and feet need room too. */
int posture_long(int kind);

/* m/s a body can move over the ground in a kind: crawling on hands and
 * knees or prone on the forearms; 0 for the kinds that can't move. Standing
 * walks at physics.c's own speeds (-1). */
float posture_speed(int kind);

/* The next kind on the way from `at` to `want` along the quickest path
 * through the graph (docs/design/body.md 1.2). */
int posture_next(int at, int want);

/* s a healthy body takes to move between two neighbouring kinds, or -1
 * where the graph has no edge. */
float posture_move_s(int from, int to);

/* The lying kind one roll over from `at`: dir -1 rolls to the body's
 * left (back, left side, front, right side, back), 1 to its right. */
int posture_roll(int at, int dir);

/* How far a figure is crouched, sat, knelt and down on its hands, 0..1
 * each, at this point of a move: sitting down goes through a deep crouch
 * before the body rocks back onto the seat, and standing up comes back the
 * same way. crawl tips the trunk level over the knees and hands (on top of
 * kneel). lie tips the body over (0 upright, 1 flat, head toward facing)
 * and roll turns it about its own length: 0 face down, pi on its back,
 * -pi/2 on its left side. prop raises a body lying face down onto its
 * forearms. Each later weight overrides the earlier ones as it grows. */
typedef struct {
    float crouch, sit, lie, roll, kneel, crawl, prop;
    float hang; /* sitting, the legs hang over an edge rather than lying out in front */
} posture_shape;
posture_shape posture_get_shape(const posture *p);

/* m from the feet to the top of the head, and to the eyes. */
float posture_height(const posture *p);
float posture_eye(const posture *p);

/* m above the heart of the head, the carotid sinus, the legs' veins and
 * the gut's, and how folded the legs are (0..1: a crouch squeezes their
 * veins and kinks their arteries), for the circulation; how the body lies
 * (0 up, 1 on its back, 2 on a side, 3 on its front: what an unconscious
 * airway depends on), and s it has stood without walking. */
typedef struct {
    float h_head, h_neck, h_legs, h_splanch, legs_folded;
    int lying;
    float still_s;
} posture_heights;
posture_heights posture_get_heights(const posture *p);

#endif
