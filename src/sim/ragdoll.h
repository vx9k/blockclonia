/* The body as a passive ragdoll: the bones of skeleton.h as rigid bodies
 * joined at their joints, moved by gravity, soft tissue at the ends of
 * the joints' ranges and contact with the blocks, and nothing else. A body
 * that falls unconscious or dies goes limp and lands the way its mass and
 * the ground make it (primary flaccidity, issue #132 §6.3). Muscles
 * (muscle.h) act through each joint's drive: a spring toward an aimed
 * angle, as stiff as the muscles can make it, plus a torque.
 *
 * Featherstone's articulated-body algorithm in reduced coordinates: every
 * joint axis is an angle, so the joints can't come apart or drift. The
 * pelvis is a free root. Each 60 Hz physics step runs RAG_SUB sub-steps,
 * with the joints' end-of-range stiffness and damping integrated
 * implicitly (CREDITS.md). Contacts are springs at the flesh boxes'
 * corners against solid blocks, with Coulomb friction from the block's
 * table; each bone's contact impulse is kept for the injury model.
 *
 * Deterministic: fixed order, no randomness, no clock. It draws nothing
 * and decides nothing about health or posture; the game starts it from
 * the posed figure and reads the bones back. */
#ifndef MC_RAGDOLL_H
#define MC_RAGDOLL_H

#include "skeleton.h"
#include "world.h"

#define RAG_SUB 16                         /* sub-steps per physics step: 960 Hz */
#define RAG_LINKS (3 * (SK_BONES - 1))     /* at most: three axes a joint */
#define RAG_POINTS (SK_FLESH * 12)         /* contact points, at most */

typedef struct {
    /* State. The pelvis, the root: where its joint is in the world, how it
     * is turned (a quaternion x, y, z, w) and how it moves, in the world
     * frame (m/s of the joint, rad/s). */
    double root[3], rot[4], v[3], w[3];
    double q[RAG_LINKS], qd[RAG_LINKS]; /* rad and rad/s about each joint axis */
    double anchor[RAG_POINTS][3];       /* where each touching point is held by friction */
    unsigned char stuck[RAG_POINTS];    /* the point touched in the last sub-step: its anchor holds */
    float still;                        /* s it has barely moved */
    int asleep;                         /* settled: steps do nothing until its support changes */
    int support;                        /* points resting on a block when it fell asleep */
    /* What the last step did: each bone's contact impulse (N s), its
     * hardest contact force (N) and the speed (m/s) its fastest point was
     * going into a block as it struck one, and how many points touched.
     * Resting contact carries weight but strikes nothing. */
    float impulse[SK_BONES], hit[SK_BONES], strike[SK_BONES];
    int touching;
    /* For the tests: gravity (m/s^2) and a scale on the joints' damping;
     * no_limits leaves the joints free through any angle. */
    double g, damp;
    int no_limits;
    /* The joints' drive, set by the muscles before a step: a spring of kp
     * N m/rad toward aim (rad) with kd N m s/rad of damping, both taken
     * implicitly, and a torque tau (N m). Zero kp and kd: no drive. */
    double aim[RAG_LINKS], kp[RAG_LINKS], kd[RAG_LINKS], tau[RAG_LINKS];
    /* Springs holding the pelvis at pin[] (pin_k N/m) and turned as
     * pin_rot (pin_kr N m/rad), both damped critically, for a body the
     * player still moves: 0 lets it go. */
    double pin[3], pin_k, pin_rot[4], pin_kr;
    /* N on each bone at its centre of mass, in the world, for the next
     * step only: a blow's impulse over one step. */
    double push[SK_BONES][3];

    /* Fixed by ragdoll_init from the skeleton and the body's mass. */
    float kg;
    int links, points;
    int bone[RAG_LINKS], parent[RAG_LINKS], axis[RAG_LINKS]; /* parent -1: the pelvis */
    int last[SK_BONES];                                      /* each bone's last link: the one carrying it */
    double at[RAG_LINKS][3];                                 /* m, from the parent link, on a bone's first link */
    double lo[RAG_LINKS], hi[RAG_LINKS];                     /* rad, the normal range */
    double edge[RAG_LINKS];  /* N m, the tissue's moment at the end of the range */
    double hold[RAG_LINKS];  /* N m, the moment of the subtree below held out level against gravity */
    double drag[RAG_LINKS];  /* N m s/rad, the joint's damping */
    double rotor[RAG_LINKS]; /* kg m^2, armature: keeps a ball joint's axes solvable where two line up */
    sk_mass mass[SK_BONES];
    int pt_bone[RAG_POINTS];
    double pt[RAG_POINTS][3]; /* m, in the bone's frame */
    double pt_m[RAG_POINTS]; /* kg: the point's share of its bone */
    double pt_k[RAG_POINTS], pt_c[RAG_POINTS]; /* N/m and N s/m: the tissue's spring and damping there */
} ragdoll;

/* A body of kg, standing at rest at the origin. */
void ragdoll_init(ragdoll *r, float kg);

/* Takes over a posed body: the pelvis joint at root, every bone turned
 * as rot[b] in the world (quaternions x, y, z, w; a joint's turn about an
 * axis it lacks is dropped), all moving at vel (m/s). */
void ragdoll_start(ragdoll *r, const double root[3], const float rot[SK_BONES][4], const float vel[3]);

/* The angles of every link for a body posed as rot[b] (as ragdoll_start
 * takes it). */
void ragdoll_angles(const ragdoll *r, const float rot[SK_BONES][4], double q[RAG_LINKS]);

/* Where every link's joint is in the world and the axis it turns about,
 * and every bone's frame: rot[b] takes the bone's coordinates to the
 * world's, at[b] is its joint. */
void ragdoll_frames(const ragdoll *r, double pivot[RAG_LINKS][3], double axis[RAG_LINKS][3], double rot[SK_BONES][3][3],
                    double at[SK_BONES][3]);

/* One physics step of dt (PHYS_DT) in RAG_SUB sub-steps against w's blocks. */
void ragdoll_step(ragdoll *r, const world *w, double dt);

/* Where each bone's joint is in the world and how each bone is turned. */
void ragdoll_bones(const ragdoll *r, double at[SK_BONES][3], float rot[SK_BONES][4]);

/* J: the kinetic energy (with the armature's) and the potential energy
 * above y = 0; the centre of mass, m; and the momentum, kg m/s. */
double ragdoll_energy(const ragdoll *r);
void ragdoll_com(const ragdoll *r, double out[3]);
void ragdoll_momentum(const ragdoll *r, double out[3]);

/* m: the lowest point of the flesh. */
double ragdoll_low(const ragdoll *r);

/* How the body has come to lie: the posture kind (on its back, front or
 * a side) and the way its head points (a yaw, radians). */
int ragdoll_lying(const ragdoll *r, float *facing);

#endif
