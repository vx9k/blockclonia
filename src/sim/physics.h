/* Physics: fixed-timestep rigid bodies against a voxel world.
 *
 * - Player: swept-AABB collision, gravity, quadratic air drag, friction-
 *   limited acceleration (ice is slippery because mu is low, not because
 *   of a special case), buoyancy and drag in water.
 * - Structural integrity: every solid block needs a load path to the
 *   ground. A material can stick out `span` blocks sideways (or hang
 *   below) from something grounded; granular blocks (sand, gravel) only
 *   rest on what is directly below. Unsupported blocks turn into falling
 *   rigid bodies.
 * - Falling blocks: gravity, drag and buoyancy from their real density
 *   (a log floats, stone sinks). They re-solidify when they land.
 *   A hard landing bounces by the material's restitution, glass and ice
 *   shatter, a body sliding on the ground brakes by friction first, and a
 *   body that strikes the player shoves them. Bodies tumble as they fall;
 *   the rotation is only drawn, collisions stay axis-aligned.
 * - Water: volume-conserving cellular automaton with 8 levels per block.
 *
 * Units: metres, seconds, kilograms. 1 block = 1 m. */
#ifndef MC_PHYSICS_H
#define MC_PHYSICS_H

#include "fluid.h"
#include "item.h"
#include "mathlib.h"
#include "posture.h"
#include "world.h"
#include <stddef.h>
#include <stdint.h>

#define PHYS_HZ 60
#define PHYS_DT (1.0 / PHYS_HZ)
#define GRAVITY 9.81
#define MAX_BODIES 4096
#define STRUCT_RADIUS 12
#define STRUCT_MAX_SPAN 15

#define PLAYER_HALF_W 0.3
#define PLAYER_HEIGHT 1.8
#define PLAYER_EYE 1.62
#define PLAYER_MASS 75.0
#define PLAYER_DENSITY 985.0

typedef struct {
    dvec3 min, max;
} aabb;

typedef struct {
    dvec3 pos, prev_pos; /* min corner of the cell it occupies */
    dvec3 vel;
    float rest_time;
    float rot[4];        /* drawn orientation (unit quaternion); collisions stay axis-aligned */
    float spin[3];       /* rad/s: tumbling from the collapse and from bounces */
    uint8_t block;
    uint8_t meta;        /* the block's meta while it falls (a campfire's fuel) */
    uint8_t bounces;
} body;

#define WALK_SPEED 4.0      /* m/s, a brisk walk (game pace) */
#define SPRINT_SPEED 6.5    /* m/s */
#define SNEAK_SPEED 1.3     /* m/s */
#define FOOT_GRIP 2.0     /* static over sliding friction, for a planted sole */
#define LEG_ACCEL_G 1.2   /* the most the legs push or brake with, in g */
#define SWIM_SPEED 1.2
#define SWIM_SPRINT_SPEED 1.8

typedef struct {
    dvec3 pos, prev_pos; /* centre of the feet */
    dvec3 vel;
    float yaw, pitch;
    int on_ground;
    int flying;
    int mode;            /* MODE_* (gamemode.h): what this player may do */
    double submerged;    /* 0..1 fraction of the body in water */
    int sprinting;       /* running flat out (see player_input.sprint) */
    int sneaking;
    int hit_wall;        /* horizontal movement was blocked last step */
    double fall_speed;   /* downward speed lost on the last landing, m/s */
    float height;        /* body height in metres; 0 means the posture's (animals are shorter) */
    float half_w;        /* half the body's width; 0 means PLAYER_HALF_W */
    posture posture;     /* standing, crouched or sitting; only for a body whose height is 0 */
} player;

typedef struct {
    float forward, right; /* -1..1 */
    int jump, descend;
    /* Sprint request. Sprinting starts only moving forward, on the ground
     * or swimming; it stops when forward is released, when a wall stops
     * the player, and while sneaking. */
    int sprint;
    int sneak;           /* crouch: a slow walk that will not step off an edge */
    int pose;            /* posture_kind the body wants to get to (held until it wants another) */
    int down;            /* POSTURE_FREE .. POSTURE_OUT: how far health lets the body up */
    float weak;          /* 0..1 how much the body holds back changes of posture; 0 is full strength */
    int limp;            /* a ragdoll carries the body (limp.h): physics leaves it where it is put */
} player_input;

/* A falling block that struck the player during the last step. */
typedef struct {
    float mass;          /* kg */
    float speed;         /* m/s relative to the player */
    float height;        /* 0 feet .. 1 top of the head */
    uint8_t block;
} player_hit;

#define MAX_PLAYER_HITS 8
#define PHYS_MAX_PLAYERS 16 /* bodies and items collide with this many players (and NPCs) at once */

/* What the last step did to one player, for survival_impacts, and
 * whether items should come to them. */
typedef struct {
    player_hit hits[MAX_PLAYER_HITS];
    int hit_count;
    float pinned_mass;   /* kg of falling blocks resting on them (crush injuries) */
    float pinned_height; /* 0 feet .. 1 head, where the weight bears */
    int magnet;          /* set by the caller: pull nearby items to this player */
} player_contact;

/* Per-step event lists for the effects: brittle blocks that shattered on
 * impact (their cell and material, for shards) and fast entries into water
 * by a body or the player (where the surface was crossed, and how fast). */
#define MAX_SHATTERS 16
#define MAX_SPLASHES 16

/* A dropped item: a small box that falls, bounces, slides, floats or
 * sinks, merges with identical stacks nearby and is pulled toward the
 * player when close. */
#define MAX_ITEMS 512
#define ITEM_HALF 0.125           /* 25 cm box */
#define ITEM_LIFETIME 300.0f      /* s before an unclaimed item despawns */
#define ITEM_PICKUP_RANGE 1.8

typedef struct {
    dvec3 pos, prev_pos;          /* centre */
    dvec3 vel;
    float age;                    /* s since dropped */
    float delay;                  /* s before it can be picked up */
    float spin;                   /* radians, for drawing */
    item_id id;
    uint8_t count;
    uint8_t wear;                 /* a tool keeps its wear on the ground */
    uint8_t on_ground;
    uint8_t touching;             /* reached a player this step: their index + 1 */
} item_ent;

typedef struct physics {
    world *w;
    body *bodies;
    int body_count;
    fluids fl;
    ipos struct_queue[256];
    int struct_head, struct_count;
    int struct_work;             /* cost of the last check, in STRUCT_BUDGET units */
    int suppress_struct;
    uint64_t step_count;
    /* Scratch for structural checks. */
    int8_t *st_s;
    uint8_t *st_id;              /* block ids of the region, read once per check */
    int32_t *st_bucket[STRUCT_MAX_SPAN + 2];
    int st_bucket_len[STRUCT_MAX_SPAN + 2];
    /* The players of the last step, for collisions with bodies and items.
     * Their contacts are reset at the start of each step, all but magnet. */
    player *pls[PHYS_MAX_PLAYERS];
    int pl_count;
    player_contact contact[PHYS_MAX_PLAYERS];
    item_ent *items;
    int item_count;
    /* Effects events of the last step, reset at the start of each step. */
    ipos shatter_pos[MAX_SHATTERS];
    uint8_t shatter_block[MAX_SHATTERS];
    int shatter_count;
    dvec3 splash_pos[MAX_SPLASHES];   /* on the surface, centred on what went in */
    float splash_speed[MAX_SPLASHES]; /* downward m/s when it crossed the surface */
    int splash_count;
    dvec3 thud_pos[MAX_SPLASHES];     /* falling blocks hitting the ground (sound) */
    float thud_speed[MAX_SPLASHES];   /* m/s of the impact */
    uint8_t thud_block[MAX_SPLASHES];
    int thud_count;
    /* Stats for the HUD/bench. */
    int last_collapse;
} physics;

/* Allocates the body, item and fluid queues; w must outlive ph. */
void physics_init(physics *ph, world *w);
void physics_destroy(physics *ph);

/* Hook for world->on_block_changed. */
void physics_on_block_changed(void *user, int x, int y, int z, uint8_t old_id, uint8_t new_id);

/* One fixed step of PHYS_DT: the player, falling bodies, dropped items,
 * queued structural checks (at least one, more while a fixed work budget
 * allows, so the same checks run on every machine; one check through solid
 * ground alone exceeds it) and this step's share of the 10 Hz fluid tick.
 * The per-step event lists (hits, shatters, splashes, thuds) are cleared,
 * then refilled for the caller to turn into injuries, effects and sounds. */
void physics_step(physics *ph, player *p, const player_input *in);
/* The same with n players (at most PHYS_MAX_PLAYERS), each with its own
 * input and contact[i]; the world steps once after they have all moved.
 * physics_step is this with one player. */
void physics_step_players(physics *ph, player *const *ps, const player_input *ins, int n);
/* Moves one player through the world without stepping anything else:
 * a multiplayer client predicting its own movement between snapshots. */
void physics_move_player(physics *ph, player *p, const player_input *in);

/* Resets the player and stands them on the surface at (x, z), centred in
 * the block; at the top of the world if that column is not loaded. */
void player_spawn(player *p, const world *w, double x, double z);
/* The player's collision box at its current position. */
aabb player_box(const player *p);
/* m from the feet to the eyes: where the posture holds them. */
double player_eye(const player *p);

/* A player's whole movement state as bytes, for multiplayer: the
 * authority sends it so a client can correct its prediction. Decoding
 * checks every field (positions inside WORLD_LIMIT and the world's
 * height, angles and speeds sane) and leaves p untouched on failure (-1). */
#define PLAYER_NET_BYTES 192
size_t player_encode(const player *p, uint8_t *out, size_t cap);
int player_decode(player *p, const uint8_t *in, size_t len);

/* Voxel raycast (Amanatides-Woo). Returns 1 on hit, with the block and the
 * empty cell in front of the hit face. */
typedef struct {
    int hit;
    ipos block, before;
    uint8_t id;
} ray_hit;
ray_hit physics_raycast(const world *w, dvec3 o, vec3 dir, double max_dist);

/* Runs a structural check around (x,y,z) immediately. Returns the number of
 * blocks that became falling bodies. Exposed for tests. */
int physics_check_structure(physics *ph, int x, int y, int z);

/* Runs one whole fluid tick at once (tests and --bench); the game spreads
 * each tick over the physics steps instead. */
void physics_fluid_tick(physics *ph);

/* Drops an item stack at pos (centre) with an initial velocity. delay is
 * how long before it can be picked up (a thrown item flies clear first).
 * Returns 0 if there is no room for more items. */
int physics_drop_item(physics *ph, dvec3 pos, dvec3 vel, item_id id, int count, float delay);
/* physics_drop_item for a stack that may carry wear (a used tool). */
int physics_drop_stack(physics *ph, dvec3 pos, dvec3 vel, item_stack s, float delay);
/* Hands items that reached player `who` (an index into the last step's
 * players) to `accept`, which returns how many it took (the inventory may
 * be full). Returns the number of stacks picked up completely. */
int physics_pickup(physics *ph, int who, int (*accept)(void *user, item_stack s), void *user);

/* Places falling bodies back into the world (all of them, or only those in
 * one column) so they survive a save. */
void physics_settle_bodies(physics *ph, const column *only);
/* Hook for world->on_column_unload. */
void physics_on_column_unload(void *user, const column *c);

#endif
