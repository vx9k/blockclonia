/* A body gone limp: when it is knocked out or dies, the ragdoll
 * (ragdoll.h) takes it from the pose it was in and lets it fall, and the
 * body's position follows the pelvis. Hard contacts hurt the part that
 * struck. Once the ragdoll lies still the posture takes the body back,
 * lying as it landed, unless the body is dead: then the ragdoll keeps it,
 * asleep, at no cost until something moves under it.
 *
 * It decides nothing about consciousness (health.c) and draws nothing
 * (avatar_anim_limp takes limp.rot). Deterministic: the start pose comes
 * from the posture, not from the drawn figure's frame-rate animation. */
#ifndef MC_LIMP_H
#define MC_LIMP_H

#include "health.h"
#include "physics.h"
#include "ragdoll.h"

#define LIMP_HURT_DV 6.0    /* m/s a part strikes a block at before health_blunt hears of it (its own threshold) */
#define LIMP_TELEPORT 3.0   /* m between the body and the ragdoll that means the body was moved away */

typedef struct {
    ragdoll *rd;              /* heap, made on the first fall */
    int on;                   /* the ragdoll has the body */
    float rot[SK_BONES][4];   /* every bone's turn in the world after the last step, for drawing */
} limp;

void limp_free(limp *l);

/* Whether a body with this health goes limp: dead or out cold, in a mode
 * with a body, not flying. */
int limp_wanted(const player *p, const health *h);

/* One physics step, before physics_step_players: starts the ragdoll when
 * the body goes limp, steps it and moves the player with it, and hands the
 * body back when it settles or comes round. Returns l->on, for
 * player_input.limp. */
int limp_step(limp *l, player *p, health *h, const world *w);

#endif
