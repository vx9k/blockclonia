/* Blood leaving a body's wounds (the player's, and NPCs'): drops that fly and land, and the
 * stains they leave on whatever block face they hit, floor, wall or
 * ceiling. A venous wound oozes and drips at its bleed rate; an arterial
 * one streams out in a jet as fast as the pressure behind it drives it
 * (Bernoulli), surging with each beat's systole and shortening as the
 * blood pressure falls. Arterial blood is scarlet, darkening toward
 * venous red as the blood's oxygen falls; both dry to brown over
 * BLOOD_DRY_S. A drop landing on a stain pools into it, so a bleeding
 * body standing still leaves a pool and a moving one a trail. Stains
 * clean themselves up after BLOOD_STAIN_S so the world never fills with
 * them, and water washes them off sooner.
 *
 * Visual only: it runs on the frame's dt with its own random state and
 * never feeds back into the deterministic simulation. The wounds and
 * their bleeding come from health.h; this does not decide how much a body
 * bleeds, only shows it. No window or GPU. */
#ifndef MC_BLOOD_H
#define MC_BLOOD_H

#include "avatar.h"
#include "entity.h"
#include "lightfx.h"
#include "mathlib.h"
#include "world.h"

#define BLOOD_MAX_DROPS 512
#define BLOOD_STAIN_S 600.0f  /* s a stain lasts on dry ground */
#define BLOOD_DRY_S 180.0f    /* s for a stain to dry dark brown */
#define BLOOD_LOBE_R 0.045f   /* m: a stain grows no wider; more blood spills into a new lobe */
#define BLOOD_DROP_ML 0.05f   /* a drop of blood (about 4.6 mm across) */
#define BLOOD_JET 0.6f        /* of the Bernoulli speed a jet keeps through the wound */

/* A bleeding wound as the blood sees it. */
typedef struct {
    dvec3 at;     /* where it opens, world */
    dvec3 out;    /* unit: the way it faces */
    float ml_min; /* bleeding right now, mL/min */
    int arterial; /* spurts with the beat */
    float p_column; /* mmHg the blood above the wound adds to the heart's (less above the heart) */
} blood_source;

typedef struct {
    dvec3 pos, vel;
    float ml;
    uint8_t shade; /* 0 venous dark red .. 255 bright arterial */
} blood_drop;

typedef struct {
    dvec3 pos;     /* on the face, world */
    float ml;      /* blood in it, which sets its size */
    float age;     /* s */
    uint8_t face;  /* the face's outward normal: 0 -x, 1 +x, 2 -y, 3 +y, 4 -z, 5 +z */
    uint8_t shade;
    uint8_t live;
} blood_stain;

#define BLOOD_SOURCES 8 /* wounds followed at once (health.h's wounds, the worst first) */
#define BLOOD_BODIES 9  /* bodies bleeding at once: the player and npc.h's NPC_MAX */

/* What one body's wounds have bled but not yet let go of. */
typedef struct {
    float owed[BLOOD_SOURCES];  /* mL bled, still in the wound */
    float ready[BLOOD_SOURCES]; /* mL out of the wound but short of a whole drop */
} blood_carry;

typedef struct {
    blood_drop drop[BLOOD_MAX_DROPS];
    int drops;
    blood_stain *stain; /* a ring of max_stains (sys_plan's blood_stains) */
    int max_stains, next;
    blood_carry body[BLOOD_BODIES]; /* 0 the player's, 1 + i NPC i's */
    uint32_t rng;
} blood_state;

void blood_init(blood_state *b, int max_stains, uint32_t seed);
void blood_free(blood_state *b);

/* This frame's bleeding from body who's n sources (at most BLOOD_SOURCES;
 * source i keeps its place from frame to frame; who out of range bleeds
 * nothing). p_now is the arterial pressure
 * this moment (mmHg, the pulse's wave), p_mean its mean, sat the arterial
 * oxygen saturation (0..1), and body the body's velocity, which the blood
 * leaves with. Venous blood drips out as it bleeds; arterial blood
 * streams out, more and faster while p_now is above the mean. */
void blood_bleed(blood_state *b, int who, const blood_source *s, int n, float p_now, float p_mean, float sat,
                 dvec3 body, float dt);

/* Drops fly under gravity and air drag and stain the face they hit (a
 * drop in water is gone); stains age, and wash off under water. */
void blood_step(blood_state *b, const world *w, float dt);

/* The drops and stains as instanced boxes relative to eye, lit by their
 * cells (lf, or daylight alone without one), into out (at most max).
 * Returns how many; all opaque. */
int blood_build(const blood_state *b, const world *w, const lightfx_frame *lf, dvec3 eye, float daylight,
                entity_instance *out, int max);

/* A stain's colour (0xRRGGBB) for its shade and age: wet blood dries to
 * brown. */
uint32_t blood_colour(int shade, float age);

/* Where a wound on body part (health.h's BP_*) opens on the figure posed
 * as pose (avatar.h) with its feet at feet, and the way it faces: it rides
 * on the part's bone, so it stays on the body crouched or lying. salt
 * spreads several wounds on one part apart. */
void blood_spot(int part, int salt, const avatar_pose *pose, dvec3 feet, dvec3 *at, dvec3 *out);

/* The sources for a body's wounds (health.h) on the figure posed as pose
 * with its feet at feet: wound i is source i, up to BLOOD_SOURCES of them, and a
 * bandaged wound bleeds into its bandage. Returns how many. */
struct health;
int blood_from_health(const struct health *h, const avatar_pose *pose, dvec3 feet, blood_source *out);

#endif
