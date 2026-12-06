/* The human skeleton as data: its bones, the joints between them with the
 * anatomical type, axes and normal range of each, and every bone's mass,
 * centre of mass and moments of inertia for a body of a given mass. The
 * figure (avatar.c) poses and draws boxes on these bones; the ragdoll and
 * the voxel body are meant to read the same table. Proportions are those
 * of a 1.75 m adult (Drillis & Contini, with the trunk divided at de
 * Leva's landmarks); only the mass varies between bodies.
 *
 * At rest every bone's frame is the body's: x to its right, y up, -z
 * forward, so a bone's place is only an offset from its parent. Angles
 * are about a bone's own x, y and z, in degrees, given for the right side
 * and the midline; the left side mirrors y and z (skel_limits). It holds
 * no state and moves nothing: no solver, no posing, no drawing. */
#ifndef MC_SKELETON_H
#define MC_SKELETON_H

/* Heights and lengths in metres (Drillis & Contini 1966, as tabulated in
 * Winter, Biomechanics and Motor Control of Human Movement; CREDITS.md). */
#define SK_HEIGHT 1.75f /* to the crown */
#define SK_HIP_Y (0.530f * SK_HEIGHT)
#define SK_KNEE_Y (0.285f * SK_HEIGHT)
#define SK_ANKLE_Y (0.039f * SK_HEIGHT)
#define SK_SHOULDER_Y (0.818f * SK_HEIGHT)
#define SK_CHIN_Y (0.870f * SK_HEIGHT)
#define SK_UPPER_ARM (0.186f * SK_HEIGHT)
#define SK_FOREARM (0.146f * SK_HEIGHT)
#define SK_FOOT_LEN (0.152f * SK_HEIGHT)
#define SK_SHOULDER_W (0.259f * SK_HEIGHT) /* between the shoulder joints' outer edges */
#define SK_HIP_W (0.191f * SK_HEIGHT)
#define SK_HEAD_H (SK_HEIGHT - SK_CHIN_Y)
#define SK_THIGH (SK_HIP_Y - SK_KNEE_Y)
#define SK_SHANK (SK_KNEE_Y - SK_ANKLE_Y)
/* The trunk, from the hip joints' midpoint to the suprasternal notch at
 * the neck's base, is cut where de Leva (1996) cuts it: at the navel and
 * the xiphoid, 145.7 and 361.2 of its 531.9 mm up (CREDITS.md). */
#define SK_TRUNK (SK_SHOULDER_Y - SK_HIP_Y + 0.04f)
#define SK_NAVEL ((145.7f / 531.9f) * SK_TRUNK)
#define SK_XIPHOID ((361.2f / 531.9f) * SK_TRUNK)
#define SK_CHEST_TOP (SK_SHOULDER_Y - SK_HIP_Y - SK_XIPHOID) /* shoulder joints in the chest's frame */
/* How far behind the trunk's middle the spine is, where the abdomen and
 * chest turn: the lumbar joint of Rajagopal et al.'s model (CREDITS.md),
 * at our size. Turning about the middle instead gave every back muscle
 * 5 cm of leverage it lacks, and took as much from the belly's. */
#define SK_SPINE_Z 0.048f
#define SK_HEEL 0.065f                                       /* the ankle sits this far forward of the heel */
#define SK_TOES 0.055f                                       /* from the ball of the foot to the tips */
#define SK_PALM 0.1f                                         /* wrist to knuckles */
#define SK_KNUCKLE 0.045f                                    /* knuckles to the fingers' middle joints */

/* The bones, parents before children; arms and legs run right then left.
 * Each bone turns at the joint where it meets its parent. */
enum {
    SK_PELVIS = 0,     /* the lower trunk, up to the navel; the root */
    SK_ABDOMEN = 1,    /* the middle trunk, at the lumbar spine (L1-L5) */
    SK_CHEST = 2,      /* the upper trunk, at the thoracic spine (T1-T12) */
    SK_NECK = 3,       /* at the lower cervical spine (C2-C7) */
    SK_HEAD = 4,       /* at the atlanto-occipital and atlanto-axial joints */
    SK_JAW = 5,        /* at the temporomandibular joints */
    SK_SCAPULA_R = 6,  /* the shoulder girdle, at the sternoclavicular joint */
    SK_SHOULDER_R = 7, /* then elbow, wrist, fingers (knuckles), thumb, finger tips */
    SK_SCAPULA_L = 13,
    SK_SHOULDER_L = 14,
    SK_HIP_R = 20, /* then knee, ankle, toes */
    SK_HIP_L = 24,
    SK_BONES = 28
};
#define SK_ARM_BONES 6 /* shoulder to finger tips */
#define SK_LEG_BONES 4

/* Joint types, after anatomy. */
typedef enum {
    SK_FREE,   /* the root: moves and turns freely */
    SK_BALL,   /* three axes: hips, shoulders, the spine's parts */
    SK_SADDLE, /* two axes: condyloid and saddle joints (wrist, thumb, ankle with the subtalar joint,
                * sternoclavicular), and the elbow with the forearm's pronation */
    SK_HINGE   /* one axis: knee, fingers, toes, jaw */
} sk_joint;

#define SK_X 1
#define SK_Y 2
#define SK_Z 4

typedef struct {
    int parent;      /* -1 for the root */
    float at[3];     /* m, the joint in the parent's frame (from the ground under the feet, for the root) */
    sk_joint type;
    int axes;        /* SK_X | SK_Y | SK_Z: the axes it turns about */
    float lo[3], hi[3]; /* degrees, the normal range about x, y and z for the right side and the midline (0 on an
                         * axis it lacks); skel_limits mirrors it for the left */
    int segment;        /* the de Leva segment it belongs to (skeleton.c) */
    float share; /* of that segment's mass, for a small part carved out of it; 0 for the bone carrying the rest */
    float size[3], mid[3]; /* a carved part's extent and centre in its frame, for its inertia, m */
} sk_bone;

/* The bone b, or NULL past the table. */
const sk_bone *skel_bone(int b);

/* +1 for a bone on the right, -1 on the left, 0 on the midline. */
int skel_side(int b);

/* The normal range of bone b's joint, in degrees about its x, y and z,
 * mirrored for the left side. Out of range bones get zeros. */
void skel_limits(int b, float lo[3], float hi[3]);

/* Where bone b's joint is at rest, from the ground under the feet. */
void skel_rest(int b, float out[3]);

/* A bone's share of the body's mass. */
typedef struct {
    float mass; /* kg */
    float com[3]; /* m, the centre of mass in the bone's frame */
    float inertia[3]; /* kg m^2, the principal moments about the centre of mass, along the bone's x, y and z */
} sk_mass;

/* Every bone's mass, centre of mass and inertia for a body of kg (the
 * whole body's mass): de Leva's segment parameters, with the jaw, neck,
 * shoulder girdles, fingers, thumbs and toes carved out of the segments
 * that hold them so each segment's total stays de Leva's. */
void skel_masses(float kg, sk_mass out[SK_BONES]);

/* The body's flesh as boxes on the bones: what the figure draws (avatar.c
 * adds the layers) and what the ragdoll collides with. Each sits on bone
 * `bone`, w wide (x) and d deep (z), spanning y0..y1 along it with its
 * centre at x and z, in the bone's frame. */
typedef struct {
    int bone;
    float w, d, y0, y1, x, z;
} sk_box;
#define SK_FLESH 35

/* Flesh box i, or NULL past the table. */
const sk_box *skel_flesh(int i);

#endif
