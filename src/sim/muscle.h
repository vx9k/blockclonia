/* The body's skeletal muscles: 144 a side, each a path of points on the
 * bones of skeleton.h taken from published musculoskeletal models
 * (muscle_data.c, CREDITS.md), pulling along its path with a Hill-type
 * force (rigid tendon, De Groote's curves), after activation dynamics,
 * three-compartment fatigue (Xia & Frey-Law) and Umberger's energy
 * model. From the ragdoll's pose it works out every path's length and its
 * moment arm about every joint axis.
 *
 * To move the body it shares a joint-space aim among the muscles (least
 * activation that delivers it, within what each muscle can do now) and
 * hands the ragdoll a drive as stiff as the muscles can make it, plus
 * their passive pull. Fatigue, energy and heat follow the activations it
 * chose. It decides nothing about posture or consciousness: the caller
 * says how much drive reaches the muscles and what pose to hold.
 * Deterministic: no randomness, no clock. */
#ifndef HM_MUSCLE_H
#define HM_MUSCLE_H

#include "ragdoll.h"

#define MU_SIDE 144              /* muscles on one side */
#define MU_COUNT (2 * MU_SIDE)   /* the right side's, then the left's mirror */
#define MU_POINTS 512            /* path points of the right side */
#define MU_WRAPS 100             /* surfaces the right side's paths wrap over */
#define MU_LINKS 16              /* most joint axes one muscle crosses */

/* The joint whose fatigue rates a muscle takes (Frey-Law et al. 2012). */
typedef enum { MU_ELBOW, MU_HAND, MU_SHOULDER, MU_TRUNK, MU_KNEE, MU_ANKLE, MU_GENERAL, MU_CLASSES } mu_class;

typedef struct {
    int bone;
    float x, y, z; /* m, in the bone's frame */
} mu_point;

typedef struct {
    const char *name;
    float fmax;      /* N, maximum isometric force */
    float slow;      /* share of slow-twitch fibres */
    mu_class cls;
    int first, n;    /* its points in MUSCLE_POINTS, origin first */
} mu_def;

/* A surface on a bone that muscle m's path bends over where its straight
 * line would pass through: a cylinder along its own z, or an ellipsoid. */
typedef struct {
    int m, bone, cylinder;
    int side;      /* the side it bends the path to: +-1..3 for its own +-x..z, 0 the nearer */
    int from, to;  /* the pieces it can bend, between those points */
    float c[3];    /* m, its centre in the bone's frame */
    float rot[9];  /* its axes in the bone's frame, as the columns of a row-major 3x3 */
    float r[3];    /* m, its radii along them */
} mu_wrap;

extern const mu_point MUSCLE_POINTS[MU_POINTS];
extern const mu_wrap MUSCLE_WRAPS[MU_WRAPS];
extern const mu_def MUSCLE_DEFS[MU_SIDE];

/* What muscle m (< MU_COUNT) is made of, fitted once to the skeleton:
 * its optimal fibre length and tendon slack length chosen so the fibres
 * span 0.75 to 1.05 of optimal over the joints' normal ranges (as MuJoCo
 * does) over sampled poses, its mass, and the joint axes (ragdoll links)
 * it crosses. */
typedef struct {
    float lopt, lslack, kg;
    int links, link[MU_LINKS];
} mu_fit;

const mu_fit *muscle_fit(int m);

/* Muscle m's point i in its bone's frame and the bone, the left side
 * mirrored. */
int muscle_point(int m, int i, double out[3]);

/* Muscle m's path in the world for the pose r is in, bent over its wrapping
 * surfaces: up to MU_PATH points and their bones; returns how many. */
#define MU_PATH 24
int muscle_path(const ragdoll *r, int m, double p[MU_PATH][3], int bone[MU_PATH]);

/* Path length (m) of every muscle with the body posed as r is, and each
 * one's moment arm about the links it crosses (m: -dL/dq, so a muscle
 * pulling F turns link fit->link[k] by F arm[k]). */
void muscle_paths(const ragdoll *r, double len[MU_COUNT], double arm[MU_COUNT][MU_LINKS]);

/* Normalised Hill curves (De Groote et al. 2016): force against fibre
 * length (of optimal), against velocity (of the maximum, lengthening
 * positive), and the passive fibre's. */
double muscle_fl(double l);
double muscle_fv(double v);
double muscle_fpe(double l);

/* Activation a after dt toward excitation u: up in about 10 ms, down in
 * 40 (Thelen 2003). */
double muscle_activate(double a, double u, double dt);

/* Fatigue after dt holding load u (0..1 of the strongest), for a muscle
 * of class c: ma active and mf fatigued shares of its motor units, the
 * rest resting. What it can still give is 1 - mf. */
void muscle_fatigue(mu_class c, double u, double dt, float *ma, float *mf);

typedef struct {
    float drive;               /* 0..1 of the voluntary drive reaching the muscles: 0 out cold */
    float tone;                /* 0..1 resting activation */
    const double *aim;         /* rad, the angle to hold at every ragdoll link; NULL holds nothing */
    float strength[MU_COUNT];  /* 0..1 each muscle can still be driven: palsy, injury; muscle_cmd_init sets 1 */
} muscle_cmd;

void muscle_cmd_init(muscle_cmd *c);

typedef struct {
    float a[MU_COUNT];             /* activation, 0..1 */
    float u[MU_COUNT];             /* excitation asked of it */
    float ma[MU_COUNT], mf[MU_COUNT]; /* fatigue: active and fatigued shares of motor units; the rest rest */
    float force[MU_COUNT];         /* N */
    float fibre[MU_COUNT];         /* fibre length, of optimal */
    float watts;                   /* metabolic power of all the muscles, W */
    float work;                    /* mechanical power they deliver, W */
    double gain[RAG_LINKS];        /* 0..1 of the drive each joint got */
} muscles;

void muscle_init(muscles *m);

/* One physics step of dt before ragdoll_step: shares the aim among the
 * muscles, advances activation, fatigue and energy, and sets r's drive. */
void muscle_step(muscles *ms, ragdoll *r, const muscle_cmd *c, double dt);

/* N m of the strongest moment the muscles could hold about link j in
 * each direction at the pose r is in, fresh and fully driven. */
void muscle_capacity(const ragdoll *r, int j, double *pos, double *neg);

#endif
