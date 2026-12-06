/* The players' figure: boxes on the skeleton of skeleton.h (segment
 * lengths as fractions of a 1.75 m height, after Drillis & Contini) in a
 * bare linen base layer, posed from joint angles measured in human gait
 * studies. It walks, runs and sneaks at the speed it is moved, with the
 * stride growing with speed so the cadence stays human, and stands on its
 * lowest point. The player sees their own figure from its eyes, without
 * the head. Clothing, held items and the first-person arm are not here;
 * this only draws the body. No window or GPU. */
#ifndef HM_AVATAR_H
#define HM_AVATAR_H

#include "entity.h"
#include "posture.h"
#include "skeleton.h"

#define AVATAR_BOXES 35

/* How a figure is moving, kept between frames. */
typedef struct {
    float phase;   /* 0..1 through the stride; 0 is the right heel striking */
    float speed;   /* smoothed ground speed, m/s */
    float sneak;   /* 0..1, eased toward sneaking; or the crouch avatar_anim_hold set */
    float time;    /* s, for breathing; wraps */
    double x, z;   /* feet last frame */
    int seen;      /* x, z hold a position */
    float sit;     /* 0..1 sat down on the ground (avatar_anim_hold) */
    float lie;     /* 0 upright .. 1 lying flat, the head toward the facing yaw */
    float roll;    /* radians about the body's length: 0 face down, pi on the back */
    float kneel;   /* 0..1 down on the knees */
    float crawl;   /* 0..1 the trunk tipped level onto the hands, on top of kneel */
    float prop;    /* 0..1 lying face down, raised onto the forearms */
    float hang;    /* 0..1 sitting on an edge, the legs over it (on top of sit) */
    quat limp[SK_BONES]; /* every bone's turn in the world while a ragdoll carries the body */
    float limp_w;        /* 0..1 how far those replace the animated pose */
} avatar_anim;

/* Moves the stride on by how far the feet went since the last call (a jump
 * of more than a few metres is a teleport and restarts it), so the legs
 * keep pace with the ground at any frame rate. Flying figures stand. */
void avatar_anim_update(avatar_anim *a, double x, double z, int sneaking, int flying, float dt);

/* Holds the figure in a posture after avatar_anim_update, shaped as
 * posture_get_shape says, for a body whose posture is known rather than
 * guessed from it sneaking. Lying or on its hands, the yaw the figure is
 * built with is the way its head points. */
void avatar_anim_hold(avatar_anim *a, const posture_shape *s);

/* A body gone limp (ragdoll.h): rot is every bone's turn in the world
 * (x, y, z, w) and the figure takes it whole; with rot NULL the figure
 * eases back to its animated pose over AVATAR_LIMP_EASE seconds, so a
 * body handed back to its posture doesn't jump. Call it after
 * avatar_anim_hold. */
#define AVATAR_LIMP_EASE 0.4f
void avatar_anim_limp(avatar_anim *a, const float rot[SK_BONES][4], float dt);

/* The figure with its feet at feet (relative to the camera), facing yaw
 * (radians; 0 looks toward -z, turning toward +x) with the head pitched up
 * by pitch, lying as avatar_anim_hold put it, or on its front when dead
 * and not held lying. Writes AVATAR_BOXES instances
 * (fewer if max is smaller) and returns how many. */
int avatar_build(const avatar_anim *a, const float feet[3], float yaw, float pitch, int dead, float light,
                 entity_instance *out, int max);

/* The player's own figure, seen from its eyes in first person: the same
 * pose avatar_build gives everyone else, standing at height feet_y, moved
 * level so its eyes are at eye's x and z. The head and neck (the camera is
 * inside them) and the arms (the view model draws those) are left out.
 * Looking down bends the neck forward over the chest, so the body slips
 * back beneath the view the way a real one does. Writes up to max
 * instances and returns how many. */
int avatar_build_self(const avatar_anim *a, const float eye[3], float feet_y, float yaw, float pitch, float light,
                      entity_instance *out, int max);

/* Where each bone of the figure avatar_build draws sits, relative to its
 * feet, and how it is turned; and where its eyes are. For what follows
 * the body as it moves, such as the wounds bleeding. */
typedef struct {
    float at[SK_BONES][3];
    quat q[SK_BONES];
    float eyes[3];
} avatar_pose;

void avatar_pose_get(const avatar_anim *a, float yaw, float pitch, int dead, avatar_pose *out);

/* Where the eyes are in first person, from the player's position (the
 * feet), for a figure posed as p with lie (posture_shape's) of it down:
 * standing, over the feet, as the camera has always been; going down,
 * lying or getting up, the posed eyes, so the camera stays in the head and
 * avatar_build_self, given these eyes, keeps the body on the feet under
 * it rather than shifted by the head's reach. */
void avatar_self_eyes(const avatar_pose *p, float lie, float out[3]);

/* Carries a point and a direction given on the still standing figure
 * facing -z (x its right, y up, from its feet) to the same place on bone
 * `bone` of the posed figure p. */
void avatar_pose_map(const avatar_pose *p, int bone, const float at[3], const float dir[3], float at_out[3],
                     float dir_out[3]);

/* Every bone's joint angles for the figure posed as avatar_build poses
 * it, in degrees about the bone's x, y and z as skeleton.h measures them;
 * the root's are its turn and dip. For the tests that hold every posture
 * and gait to the joints' normal ranges. */
void avatar_angles(const avatar_anim *a, float pitch, float out[SK_BONES][3]);

/* The bone box i hangs from, and a bone's parent (-1 for the pelvis); for
 * the tests that look for boxes passing into each other. */
int avatar_box_bone(int box);
int avatar_bone_parent(int bone);

/* Metres per stride (two steps) at a ground speed, for sneaking 0..1. */
float avatar_stride(float speed, float sneak);

#endif
