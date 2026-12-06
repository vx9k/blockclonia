/* World storage: a ring grid of 16 x 384 x 16 block columns streamed around
 * the player, and on a multiplayer host the columns around the other
 * players too (anchors), kept loaded but never meshed. Generation and
 * meshing run on worker threads; everything else (edits, physics,
 * streaming decisions) runs on the main thread. */
#ifndef HM_WORLD_H
#define HM_WORLD_H

#include "block.h"
#include "mesher.h"
#include <stddef.h>
#include <stdint.h>

#define CHUNK_W 16
#define CHUNK_SHIFT 4
/* 384 m: room for mountains above a sea at 48 and for towers on top of
 * them. */
#define WORLD_H 384
#define SECTION_H 16
#define SECTIONS (WORLD_H / SECTION_H)
#define COL_AREA (CHUNK_W * CHUNK_W)
#define COL_VOL (COL_AREA * WORLD_H)
#define SEA_LEVEL 48

/* Horizontal limit on block coordinates: blocks lie in -WORLD_LIMIT ..
 * WORLD_LIMIT - 1 on x and z, positions within +-WORLD_LIMIT. Just under
 * 2^31, with 147 million blocks of headroom, so a coordinate plus any reach
 * the game adds to it (a few thousand blocks at most) still fits an int;
 * the difference of two may not, and is taken in 64 bits.
 * Doubles hold positions there to 2^-22 m (0.24 micrometres), inside the
 * physics tolerance (physics.c, EPS). */
#define WORLD_LIMIT 2000000000

_Static_assert(WORLD_LIMIT % CHUNK_W == 0, "the world ends at a column boundary");
_Static_assert((-1 >> 1) == -1, "arithmetic right shift required for chunk coordinates");

static inline int chunk_of(int x) { return x >> CHUNK_SHIFT; }
static inline int col_index(int x, int y, int z) { return (y * CHUNK_W + z) * CHUNK_W + x; }
/* Is block column (x, z) inside the world? Takes 64 bits so callers can
 * pass untrusted or offset values without overflowing first. */
static inline int world_xz_inside(long long x, long long z)
{
    return x >= -WORLD_LIMIT && x < WORLD_LIMIT && z >= -WORLD_LIMIT && z < WORLD_LIMIT;
}
/* Is column (cx, cz) inside? Those outside never load, so nothing should
 * wait for them. */
static inline int world_column_inside(int cx, int cz)
{
    return world_xz_inside((long long)cx * CHUNK_W, (long long)cz * CHUNK_W);
}

/* A cell's integer coordinates. */
typedef struct {
    int x, y, z;
} ipos;

/* A well-mixed hash of a cell, for hash tables and per-cell variety. */
static inline uint32_t ipos_hash(ipos p)
{
    uint32_t h = (uint32_t)p.x * 73856093U ^ (uint32_t)p.y * 19349663U ^ (uint32_t)p.z * 83492791U;
    h ^= h >> 16; /* the finaliser of hash_u32 (noise.h) */
    h *= 0x7feb352dU;
    h ^= h >> 15;
    h *= 0x846ca68bU;
    h ^= h >> 16;
    return h;
}

/* Liquid level 1..8 (8 = full block). Stored in meta, with a full cell
 * stored as 0 so oceans need no meta array at all. */
#define FLUID_FULL 8

typedef struct {
    uint32_t vtx_offset;   /* first vertex in its vertex pool block */
    uint32_t vtx_capacity; /* vertices reserved (0 = no allocation) */
    uint32_t opaque_quads;
    uint32_t trans_quads;
    uint16_t face_end[6];  /* opaque quads grouped by face, see mesh_counts */
    uint16_t leaf_end;     /* the cut-out quads' leaves end here, plants follow */
    uint8_t block;         /* which vertex pool block holds it */
    uint8_t glow;          /* a translucent quad glows: bloom's glow pass draws it (bloom.h) */
    uint32_t light_slot;   /* the renderer's light texels for it */
    uint16_t *props;       /* models in it (mesh_extra), owned by the renderer */
    uint16_t prop_count;
    uint16_t occ_closed;   /* face pairs its cells do not connect (occlusion.h); 0: open, as before meshing */
} section_mesh;

typedef enum { COL_LOADING, COL_READY } col_state;

/* A column's light, by section (light.h). A section whose footprint is
 * one value throughout (open sky above the ground, solid rock below)
 * keeps no array: cells[sy] is NULL and fill[sy] is that value. */
typedef struct column_light {
    uint16_t *cells[SECTIONS]; /* LIGHT_SEC_VOL each, or NULL */
    uint16_t fill[SECTIONS];
} column_light;

/* What a finished mesh brings besides its vertices. */
typedef struct {
    const uint16_t *light; /* LIGHT_TEX^3 texels (light.h), NULL when they are all light_fill */
    uint16_t light_fill;
    const uint16_t *props; /* cells drawn as models, not faces (torches): x | z << 4 | y << 8 */
    int prop_count;
} mesh_extra;

typedef struct column {
    int cx, cz;
    col_state state;
    uint8_t want_unload;   /* unload once the in-flight load job finishes */
    uint8_t modified;      /* differs from generated terrain: keep a save file */
    uint8_t unsaved;       /* edited since it was last saved (2: going into a save) */
    uint8_t keep_stored;   /* its saved row could not be read: generated instead, never saved over the row */
    uint8_t waited;        /* asked of the host and still loading at the last world_retry_requests */
    uint8_t *blocks;       /* COL_VOL block ids */
    uint8_t *meta;         /* COL_VOL fluid levels, NULL when all zero */
    uint8_t dirty[SECTIONS];        /* needs re-meshing */
    uint8_t meshing[SECTIONS];      /* a mesh job is in flight */
    uint32_t version[SECTIONS];     /* bumped on every edit */
    uint32_t pending_version[SECTIONS];
    uint16_t solid_count[SECTIONS]; /* non-air blocks, 0 = skip meshing */
    uint16_t opaque_count[SECTIONS];/* opaque blocks, for the enclosed test */
    section_mesh mesh[SECTIONS];
    column_light light;    /* the column's light and a one-block border; valid once lit */
    uint8_t lit;           /* light computed at least once: meshing waits for it */
    uint8_t light_dirty;   /* light may have changed since the last light job started */
    uint8_t light_urgent;  /* and the player's own edit changed it: re-mesh first */
    uint8_t lighting;      /* a light job is in flight */
} column;

/* A section the renderer holds something for: vertices or props. */
static inline int mesh_held(const section_mesh *m) { return m->vtx_capacity || m->prop_count; }

struct jobs;
struct save_db;
struct save_batch;
struct light_emitter;

#define WORLD_URGENT 64
#define WORLD_ANCHORS 8

struct mesh_job;

typedef struct world {
    uint32_t seed;
    int radius;          /* render radius in columns */
    int grid_w;          /* ring grid side, a power of two covering the load ring */
    int grid_mask;
    column **grid;
    int center_cx, center_cz;
    int have_center;
    uint32_t version_counter;
    struct save_db *db;  /* NULL: saving disabled; not owned */
    struct jobs *jobs;
    int gen_in_flight, mesh_in_flight, light_in_flight;
    int max_gen_in_flight, max_mesh_in_flight;
    int light_pending;   /* some column may need its light computed */
    int (*spiral)[2];    /* column offsets sorted by distance (load ring) */
    int spiral_count;
    int gen_cursor;      /* spiral entries before this are loaded or loading */
    int sched_pending;   /* something may be ready to mesh */
    int eye_sy;          /* section the camera is in, meshed first */
    int urgent[WORLD_URGENT][3]; /* sections edited by the player: cx, cz, sy */
    int urgent_count;
    struct mesh_job *retry;      /* finished meshes the renderer had no room for */
    /* Renderer hooks, called on the main thread. on_mesh_ready returns 0
     * if it could not take the mesh this frame (the section is re-meshed
     * later). */
    void *render_user;
    int (*on_mesh_ready)(void *user, column *c, int sy, const uint32_t *verts, const mesh_counts *mc,
                         const mesh_extra *x);
    void (*on_mesh_free)(void *user, section_mesh *m);
    /* Called whenever a block changes, for physics wake-ups. */
    void *edit_user;
    void (*on_block_changed)(void *user, int x, int y, int z, uint8_t old_id, uint8_t new_id);
    /* Called with edit_user just before a loaded column is saved and freed,
     * so state living outside it (falling bodies) can be written back. */
    void (*on_column_unload)(void *user, const column *c);
    /* Called with save_user for every batch that saves columns, to add the
     * rest of the game (the player) to it, so the world and the player on
     * disk always come from the same moment. Returns 0, or -1 to abandon
     * the whole save. */
    void *save_user;
    int (*on_save)(void *user, struct save_batch *b);
    /* Light sources besides blocks (the heat field's hot cells), asked for
     * on the main thread when a column's light job starts: those in the
     * box x0 <= x < x0 + 48, z0 <= z < z0 + 48, y < top, written to out
     * in that box's coordinates (at most cap). Returns how many. */
    const void *glow_user;
    int (*glow)(const void *user, int x0, int z0, int top, struct light_emitter *out, int cap);
    /* Test hook: replaces terrain generation when set. */
    void (*generator)(uint32_t seed, column *c);
    /* A multiplayer client's world comes from the host: when set, a column
     * entering the ring is asked for here instead of generated, and stays
     * loading until world_column_arrived. Called on the main thread. */
    void *remote_user;
    void (*on_column_request)(void *user, int cx, int cz);
    /* Places besides the camera to keep loaded (world_set_anchors), and
     * the columns held for them outside the ring: an open-addressing
     * table by position, at most half full. A position is in the ring or
     * here, never both. */
    int anchor[WORLD_ANCHORS][2];
    int anchor_n, anchor_r;
    column **far;
    int far_cap, far_count;
} world;

/* An empty world: columns stream in from world_update. radius is clamped
 * to 2..32 columns; js runs generation and meshing; db NULL means nothing
 * is loaded or saved. The world reads db on the main thread only and hands
 * the bytes to its load jobs. */
void world_init(world *w, uint32_t seed, int radius, struct jobs *js, struct save_db *db);
/* Waits for outstanding jobs and frees everything. Does not save: call
 * world_save_all first. Logs how many edited columns are dropped unsaved. */
void world_destroy(world *w);

/* A loaded column held for an anchor, or NULL; world_column's slow path. */
column *world_far_column(const world *w, int cx, int cz);

/* Inline: every physics query goes through these. */
static inline column *world_column(const world *w, int cx, int cz)
{
    column *c = w->grid[(cz & w->grid_mask) * w->grid_w + (cx & w->grid_mask)];
    if (c && c->cx == cx && c->cz == cz) return c->state == COL_READY ? c : 0;
    return w->far_count ? world_far_column(w, cx, cz) : 0;
}

static inline uint8_t world_get(const world *w, int x, int y, int z)
{
    if (y < 0) return B_BEDROCK;
    if (y >= WORLD_H) return B_AIR;
    const column *c = world_column(w, chunk_of(x), chunk_of(z));
    if (!c) return B_UNLOADED;
    return c->blocks[col_index(x & (CHUNK_W - 1), y, z & (CHUNK_W - 1))];
}

/* The 0..7 meta value of a cell (see block_has_meta); 0 when unloaded. */
uint8_t world_get_meta(const world *w, int x, int y, int z);
/* Liquid of any kind in a cell, 0 (none) .. FLUID_FULL. */
int world_fluid_level(const world *w, int x, int y, int z);
/* The same, counting water only. */
int world_water_level(const world *w, int x, int y, int z);

/* Raw edit: marks meshes dirty and the column modified, then fires
 * on_block_changed. Returns 0 if the column is not loaded. */
int world_set(world *w, int x, int y, int z, uint8_t id, uint8_t meta);
/* Same, for the player's own edits: their sections are re-meshed first. */
int world_set_player(world *w, int x, int y, int z, uint8_t id, uint8_t meta);

/* Streams columns around the camera position and the anchors, and
 * schedules jobs. Call once per frame. */
void world_update(world *w, double px, double py, double pz);
/* A host's other players: the columns within radius (a square, in
 * columns) of each of n column positions (x, z pairs in xz) are loaded too, so physics,
 * creatures and edits work there; they are saved like any column but not
 * meshed. Replaces the previous set; n 0 clears it. Ignored on a client,
 * whose world comes from the host. */
void world_set_anchors(world *w, const int *xz, int n, int radius);

/* Schedules meshing again and retries uploads the renderer deferred. Call
 * after jobs_poll() so finished work is refilled in the same frame. */
void world_schedule(world *w);

/* Changes the render radius in place (clamped to 2..32): columns past the
 * new ring are saved and unloaded, and world_update streams in the ones
 * it adds, nearest first. */
void world_set_radius(world *w, int radius);

/* Hands every mesh back through on_mesh_free and marks every section to
 * mesh again, for a renderer about to be replaced (another GPU). Meshes
 * still being built are dropped when they arrive. */
void world_release_meshes(world *w);

/* Blocking load of every column within `radius` of (px, pz), used by tests
 * and at spawn so the player never falls through ungenerated terrain. Also
 * moves the streaming centre there, so it works for teleports too. */
void world_load_blocking(world *w, double px, double pz, int radius);

/* The light of a cell (light.h): open sky where nothing is loaded or lit
 * yet, so nothing turns black while the world streams in. */
uint16_t world_light(const world *w, int x, int y, int z);
/* Light around x, z may have changed for a reason other than a block edit
 * (a hot cell's glow): the columns it can reach relight. */
void world_light_touch(world *w, int x, int z);

/* Surface height (first air above ground) at x,z, or -1 if not loaded. */
int world_surface_y(const world *w, int x, int z);

/* Writes every column edited since its last save. Cheap when nothing
 * changed, so it doubles as the autosave, and it retries columns kept
 * loaded because their save on unloading failed. */
void world_save_all(world *w);
/* The same, but the save is synced to the disk, so it survives a power cut
 * or an OS crash as well as the game crashing: for what must not be lost
 * (the body getting worse or better, death, quitting). */
void world_save_now(world *w);

/* A requested column's bytes (save format, untrusted) from the host. A
 * column that does not decode is generated from the seed instead. Returns
 * 0 if it was used, -1 if that column is no longer wanted. */
int world_column_arrived(world *w, int cx, int cz, const uint8_t *data, size_t len);
/* A multiplayer client's columns the host has not sent: asks again for
 * those that were already waiting at the previous call (a host that
 * dropped a request would otherwise leave them loading for good), and
 * lets go of those no longer wanted. Call every few seconds. */
void world_retry_requests(world *w);
/* A column for a multiplayer client, in the save format: from memory if
 * it is loaded, else its saved row, else freshly generated. Returns the
 * length written to out (capacity SAVE_MAX_FILE), 0 if out of limits. */
size_t world_column_encode(world *w, int cx, int cz, uint8_t *out, size_t cap);

/* Worker-side entry point for generating one column (also used by bench). */
void worldgen_column(uint32_t seed, column *c);
/* Bump when worldgen_column makes different terrain for the same seed:
 * worlds record the version they were made with, and a build refuses a
 * world from any other generator instead of joining new terrain onto it. */
#define WORLDGEN_VERSION 8
/* The ground's height (the first block above it: air, or the water of the
 * sea, a river or a lake) before trees; needs nothing loaded. */
int worldgen_height(uint32_t seed, int x, int z);

/* Column lifetime. alloc returns a COL_LOADING column whose blocks are
 * not initialised yet; recount refreshes the per-section block counts that
 * let meshing skip empty and fully buried sections. */
column *column_alloc(int cx, int cz);
void column_free(column *c);
void column_recount(column *c);

#endif
