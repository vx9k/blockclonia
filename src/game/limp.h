/* A body gone limp: when it is knocked out or dies, the ragdoll
 * (ragdoll.h) takes it from the pose it was in and lets it fall, and the
 * body's position follows the pelvis. Hard contacts hurt the part that
 * struck. Once the ragdoll lies still the posture takes the body back,
 * lying as it landed, unless the body is dead: then the ragdoll keeps it,
 * asleep, at no cost until something moves under it. Out cold, the
 * muscles are slack (primary flaccidity): only the joints' tissue holds.
 *
 * An awake body is physical on demand: a blow that lands on it (limp_push)
 * hands its figure to the ragdoll for LIMP_REACT_S, the muscles (muscle.h) holding
 * the posture's pose and the pelvis held where the player is, so the part
 * struck gives and comes back; then the animation takes it again. The
 * player keeps moving it meanwhile.
 *
 * It decides nothing about consciousness (health.c) and draws nothing
 * (avatar_anim_limp takes limp.rot). Deterministic: the start pose comes
 * from the posture, not from the drawn figure's frame-rate animation. */
#ifndef MC_LIMP_H
#define MC_LIMP_H

#include "health.h"
#include "muscle.h"
#include "physics.h"
#include "ragdoll.h"

#define LIMP_HURT_DV 6.0    /* m/s a part strikes a block at before health_blunt hears of it (its own threshold) */
#define LIMP_TELEPORT 3.0   /* m between the body and the ragdoll that means the body was moved away */
#define LIMP_REACT_S 0.7f   /* s an awake body's figure stays physical after a blow */

typedef struct {
    ragdoll *rd;              /* heap, made on the first fall or blow */
    muscles *mu;              /* heap, with the ragdoll */
    muscle_cmd *cmd;
    int on;                   /* the ragdoll has the figure: limp, or reacting to a blow */
    float react;              /* s left of an awake body's reaction to a blow */
    float push[3];            /* N s of a blow not yet given to the ragdoll, and the part it struck */
    int push_part;
    float rot[SK_BONES][4];   /* every bone's turn in the world after the last step, for drawing */
} limp;

void limp_free(limp *l);

/* Whether a body with this health goes limp: dead or out cold, in a mode
 * with a body, not flying. */
int limp_wanted(const player *p, const health *h);

/* A blow of impulse (N s, in the world) landing on body part `part`
 * (BP_*): taken at the next limp_step. */
void limp_push(limp *l, int part, const float impulse[3]);

/* One physics step, before physics_step_players: starts the ragdoll when
 * the body goes limp or is struck, steps it with its muscles, moves a limp
 * player with it, and hands the figure back when it settles, comes round
 * or has reacted. Returns whether the body is limp, for player_input.limp. */
int limp_step(limp *l, player *p, health *h, const world *w);

/* Shares an arm's elevation with its shoulder girdle as the scapula does,
 * one part in three past the first 30 degrees (Inman, Saunders & Abbott
 * 1944): turns rot's girdles, leaving every other bone as it was in the
 * world. */
void limp_rhythm(float rot[SK_BONES][4]);

#endif
