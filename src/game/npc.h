/* NPCs: other people, for now test dummies. Each has a player's body
 * (physics, posture) and the whole human health model, stepped exactly as
 * a player's with no one at the keys: it stands, breathes, falls when out
 * cold, bleeds and comes round, and every injury, treatment and creature
 * that acts on a player acts on it too. They don't walk, talk or decide
 * anything yet. Saved with the world as player records (survival.h).
 * No window or GPU. */
#ifndef MC_NPC_H
#define MC_NPC_H

#include "health.h"
#include "limp.h"
#include "mob.h"
#include "physics.h"
#include "save_batch.h"
#include "save_db.h"
#include "survival.h"
#include "world.h"

#define NPC_MAX 8
#define NPC_REACH 5.0 /* m: the debug menu works on an NPC this near (--npcs stands them 4 m off), else the player */

typedef struct {
    player pl;
    health *hl; /* heap: the model keeps seconds of waveforms */
    limp lp;    /* the ragdoll, once it has gone limp */
} npc;

typedef struct npcs {
    npc n[NPC_MAX];
    int count;
    uint32_t seed;   /* the world's: each body's constitution comes from it */
    uint32_t spawned; /* bodies made so far, so no two are drawn alike */
    survival_before sb[NPC_MAX];
    int first; /* where npcs_bodies put the first one among the players */
} npcs;

void npcs_init(npcs *s, uint32_t seed);
void npcs_free(npcs *s);

/* A fresh, healthy body standing on the ground at (x, z), facing yaw.
 * Returns its index, or -1 when NPC_MAX are already about. */
int npcs_add(npcs *s, const world *w, double x, double z, float yaw);

/* npcs_add `ahead` metres in front of p and `aside` to its right, facing p. */
int npcs_add_ahead(npcs *s, const world *w, const player *p, double ahead, double aside);

void npcs_remove(npcs *s, int i);

/* The one nearest to `at` within range metres, or -1. */
int npcs_nearest(const npcs *s, dvec3 at, double range);

/* Appends the bodies to the n players about to be stepped together
 * (physics_step_players), each with what its health lets it do and no
 * one at the keys. Returns the new count, at most max. */
int npcs_bodies(npcs *s, physics *ph, player **ps, player_input *ins, int n, int max);

/* After that step: what it did to each body, then a step of each one's
 * health. mobs may be NULL. */
void npcs_live(npcs *s, const physics *ph, const world *w, const struct thermo *th, const mobs *m, float daylight);

/* Saved as player records "npc:0" .. "npc:<count - 1>" with the count in
 * the blob "npcs" ("NPC1", then one byte), in the batch that saves the
 * columns: records past the count are left over from removed bodies. */
int npcs_save(const npcs *s, save_batch *b);

/* Reads what npcs_save wrote; a record that doesn't decode is skipped.
 * Returns the number read, or -1 on a database error. */
int npcs_load(npcs *s, save_db *db);

#endif
