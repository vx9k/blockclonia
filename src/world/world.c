#include "world.h"
#include "jobs.h"
#include "light.h"
#include "log.h"
#include "mathlib.h"
#include "mem.h"
#include "mesher.h"
#include "occlusion.h"
#include "os.h"
#include "save.h"
#include "save_batch.h"
#include "save_db.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* ---------------------------------------------------------------- columns */

column *column_alloc(int cx, int cz)
{
    column *c = mem_calloc(1, sizeof *c);
    c->cx = cx;
    c->cz = cz;
    c->state = COL_LOADING;
    c->blocks = mem_alloc(COL_VOL);
    return c;
}

void column_free(column *c)
{
    if (!c) return;
    light_free(&c->light);
    mem_free(c->blocks);
    mem_free(c->meta);
    mem_free(c);
}

void column_recount(column *c)
{
    for (int s = 0; s < SECTIONS; s++) {
        const uint8_t *b = &c->blocks[s * SECTION_H * COL_AREA];
        /* Most of a 384-block column is sky: an all-air section is found
         * eight bytes at a time, without the per-block opacity lookup. */
        uint64_t any = 0;
        for (int i = 0; i < SECTION_H * COL_AREA; i += 8) {
            uint64_t v = 0;
            memcpy(&v, b + i, sizeof v);
            any |= v;
        }
        int n = 0, o = 0;
        _Static_assert(B_AIR == 0, "air sections are all zero bytes");
        for (int i = 0; any && i < SECTION_H * COL_AREA; i++) {
            n += b[i] != B_AIR;
            o += block_opaque(b[i]);
        }
        c->solid_count[s] = (uint16_t)n;
        c->opaque_count[s] = (uint16_t)o;
    }
}

static int slot_of(const world *w, int cx, int cz) { return (cz & w->grid_mask) * w->grid_w + (cx & w->grid_mask); }

static int in_limits(int cx, int cz) { return world_column_inside(cx, cz); }

/* Columns are loaded one ring beyond the mesh radius so every meshable
 * column has all eight neighbours; `slack` adds unload hysteresis. A
 * column left behind by a teleport can be 250 million columns away, so
 * the squares are taken in 64 bits. */
static int in_ring(int dx, int dz, int radius, int slack)
{
    long long ax = llabs((long long)dx) - 1 - slack, az = llabs((long long)dz) - 1 - slack;
    if (ax < 0) ax = 0;
    if (az < 0) az = 0;
    return ax * ax + az * az <= (long long)radius * radius;
}

/* ------------------------------------------------------------ far columns */

/* Columns held for anchors outside the ring, in an open-addressing table
 * with linear probing. It stays at most half full, so a probe always
 * meets an empty slot. */

static uint32_t far_home(const world *w, int cx, int cz)
{
    uint32_t h = (uint32_t)cx * 73856093u ^ (uint32_t)cz * 19349663u;
    return h & (uint32_t)(w->far_cap - 1);
}

static int far_find(const world *w, int cx, int cz)
{
    if (!w->far_count) return -1;
    uint32_t mask = (uint32_t)(w->far_cap - 1);
    for (uint32_t i = far_home(w, cx, cz);; i = (i + 1) & mask) {
        const column *c = w->far[i];
        if (!c) return -1;
        if (c->cx == cx && c->cz == cz) return (int)i;
    }
}

column *world_far_column(const world *w, int cx, int cz)
{
    int i = far_find(w, cx, cz);
    column *c = i < 0 ? NULL : w->far[i];
    return c && c->state == COL_READY ? c : NULL;
}

/* Into the first empty slot of c's probe run; the table has room. */
static void far_put(world *w, column *c)
{
    uint32_t mask = (uint32_t)(w->far_cap - 1), i = far_home(w, c->cx, c->cz);
    while (w->far[i]) i = (i + 1) & mask;
    w->far[i] = c;
    w->far_count++;
}

static void far_grow(world *w)
{
    column **old = w->far;
    int old_cap = w->far_cap;
    w->far_cap = old_cap ? 2 * old_cap : 256;
    w->far = mem_calloc((size_t)w->far_cap, sizeof *w->far);
    w->far_count = 0;
    for (int i = 0; i < old_cap; i++)
        if (old[i]) far_put(w, old[i]);
    mem_free(old);
}

static void far_insert(world *w, column *c)
{
    if (2 * (w->far_count + 1) > w->far_cap) far_grow(w);
    far_put(w, c);
}

/* Backward-shift deletion: later entries of the probe run move up into
 * the hole, so lookups never need tombstones. */
static void far_remove(world *w, int slot)
{
    uint32_t mask = (uint32_t)(w->far_cap - 1), i = (uint32_t)slot;
    w->far[i] = NULL;
    w->far_count--;
    for (uint32_t j = (i + 1) & mask; w->far[j]; j = (j + 1) & mask) {
        uint32_t home = far_home(w, w->far[j]->cx, w->far[j]->cz);
        if (((j - home) & mask) >= ((j - i) & mask)) {
            w->far[i] = w->far[j];
            w->far[j] = NULL;
            i = j;
        }
    }
}

/* Every column held: the ring's slots, then the far table's. */
static int held_slots(const world *w) { return w->grid_w * w->grid_w + w->far_cap; }

static column *held(const world *w, int i)
{
    int g = w->grid_w * w->grid_w;
    return i < g ? w->grid[i] : w->far[i - g];
}

/* Takes a column out of the ring or the far table, wherever it is. */
static void detach(world *w, const column *c)
{
    int slot = slot_of(w, c->cx, c->cz);
    if (w->grid[slot] == c) {
        w->grid[slot] = NULL;
        return;
    }
    int f = far_find(w, c->cx, c->cz);
    if (f >= 0 && w->far[f] == c) far_remove(w, f);
}

static int anchor_wants(const world *w, int cx, int cz, int slack)
{
    for (int i = 0; i < w->anchor_n; i++)
        if (abs(cx - w->anchor[i][0]) <= w->anchor_r + slack && abs(cz - w->anchor[i][1]) <= w->anchor_r + slack)
            return 1;
    return 0;
}

void world_set_anchors(world *w, const int *xz, int n, int radius)
{
    if (w->on_column_request) n = 0;
    w->anchor_n = n < WORLD_ANCHORS ? (n > 0 ? n : 0) : WORLD_ANCHORS;
    w->anchor_r = clampi(radius, 1, 8);
    for (int i = 0; i < w->anchor_n; i++) {
        w->anchor[i][0] = xz[2 * i];
        w->anchor[i][1] = xz[2 * i + 1];
    }
}

/* ------------------------------------------------------------ block access */

uint8_t world_get_meta(const world *w, int x, int y, int z)
{
    if (y < 0 || y >= WORLD_H) return 0;
    const column *c = world_column(w, chunk_of(x), chunk_of(z));
    if (!c || !c->meta) return 0;
    return c->meta[col_index(x & (CHUNK_W - 1), y, z & (CHUNK_W - 1))];
}

int world_fluid_level(const world *w, int x, int y, int z)
{
    if (y < 0 || y >= WORLD_H) return 0;
    const column *c = world_column(w, chunk_of(x), chunk_of(z));
    if (!c) return 0;
    int i = col_index(x & (CHUNK_W - 1), y, z & (CHUNK_W - 1));
    if (!block_fluid(c->blocks[i])) return 0;
    uint8_t m = c->meta ? c->meta[i] : 0;
    return m ? m : FLUID_FULL;
}

int world_water_level(const world *w, int x, int y, int z)
{
    if (world_get(w, x, y, z) != B_WATER) return 0;
    return world_fluid_level(w, x, y, z);
}

static void mark_section(world *w, int cx, int cz, int sy, int urgent)
{
    if (sy < 0 || sy >= SECTIONS) return;
    column *c = world_column(w, cx, cz);
    if (!c) return;
    c->dirty[sy] = 1;
    c->version[sy] = ++w->version_counter;
    w->sched_pending = 1;
    if (urgent && w->urgent_count < WORLD_URGENT) {
        int *u = w->urgent[w->urgent_count++];
        u[0] = cx;
        u[1] = cz;
        u[2] = sy;
    }
}

/* Light changes at most LIGHT_MAX blocks (counted along the axes) from
 * where it changes, and sky light that a removed roof lets down the
 * column spreads no farther sideways: every column whose footprint lies
 * within that relights. */
static void light_touch(world *w, int x, int z, int urgent)
{
    int cx = chunk_of(x), cz = chunk_of(z);
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++) {
            int x0 = (cx + dx) * CHUNK_W - 1, z0 = (cz + dz) * CHUNK_W - 1;
            int ddx = x < x0 ? x0 - x : (x > x0 + LIGHT_FOOT - 1 ? x - (x0 + LIGHT_FOOT - 1) : 0);
            int ddz = z < z0 ? z0 - z : (z > z0 + LIGHT_FOOT - 1 ? z - (z0 + LIGHT_FOOT - 1) : 0);
            if (ddx + ddz > LIGHT_MAX) continue;
            column *c = world_column(w, cx + dx, cz + dz);
            if (!c) continue;
            c->light_dirty = 1;
            c->light_urgent = (uint8_t)(c->light_urgent | urgent);
            w->light_pending = 1;
        }
}

void world_light_touch(world *w, int x, int z) { light_touch(w, x, z, 0); }

uint16_t world_light(const world *w, int x, int y, int z)
{
    const column *c = world_column(w, chunk_of(x), chunk_of(z));
    if (!c || !c->lit) return LIGHT_OPEN_SKY;
    return light_get(&c->light, x & (CHUNK_W - 1), y, z & (CHUNK_W - 1));
}

static int set_block(world *w, int x, int y, int z, uint8_t id, uint8_t meta, int urgent)
{
    if (y < 0 || y >= WORLD_H || id >= B_COUNT) return 0;
    column *c = world_column(w, chunk_of(x), chunk_of(z));
    if (!c) return 0;
    int lx = x & (CHUNK_W - 1), lz = z & (CHUNK_W - 1);
    int i = col_index(lx, y, lz);
    uint8_t old = c->blocks[i];
    uint8_t old_meta = c->meta ? c->meta[i] : 0;
    if (!block_has_meta(id) || meta >= FLUID_FULL) meta = 0;
    if (old == id && old_meta == meta) return 1;

    c->blocks[i] = id;
    if (meta && !c->meta) c->meta = mem_calloc(COL_VOL, 1);
    if (c->meta) c->meta[i] = meta;
    int sy = y / SECTION_H;
    c->solid_count[sy] = (uint16_t)(c->solid_count[sy] + (id != B_AIR) - (old != B_AIR));
    c->opaque_count[sy] = (uint16_t)(c->opaque_count[sy] + block_opaque(id) - block_opaque(old));
    c->modified = 1;
    c->unsaved = !c->keep_stored;

    /* Sections the block's neighbourhood reaches: at most two per axis. */
    int cx = chunk_of(x), cz = chunk_of(z);
    int xs[2] = {cx, cx}, zs[2] = {cz, cz}, ys[2] = {sy, sy};
    int nx = 1, nz = 1, ny = 1;
    if (lx == 0) xs[nx++] = cx - 1;
    else if (lx == CHUNK_W - 1) xs[nx++] = cx + 1;
    if (lz == 0) zs[nz++] = cz - 1;
    else if (lz == CHUNK_W - 1) zs[nz++] = cz + 1;
    if (y % SECTION_H == 0 && sy > 0) ys[ny++] = sy - 1;
    else if (y % SECTION_H == SECTION_H - 1 && sy + 1 < SECTIONS) ys[ny++] = sy + 1;
    if (block_opaque(id) != block_opaque(old)) {
        /* Opacity changes neighbours' ambient occlusion, diagonals included. */
        for (int a = 0; a < nx; a++)
            for (int b = 0; b < nz; b++)
                for (int k = 0; k < ny; k++) mark_section(w, xs[a], zs[b], ys[k], urgent);
    } else {
        /* Otherwise only faces shared with the six direct neighbours change. */
        mark_section(w, cx, cz, sy, urgent);
        if (nx > 1) mark_section(w, xs[1], cz, sy, urgent);
        if (nz > 1) mark_section(w, cx, zs[1], sy, urgent);
        if (ny > 1) mark_section(w, cx, cz, ys[1], urgent);
    }

    if (block_opaque(id) != block_opaque(old) || light_emission(id) != light_emission(old))
        light_touch(w, x, z, urgent);
    if (w->on_block_changed) w->on_block_changed(w->edit_user, x, y, z, old, id);
    return 1;
}

int world_set(world *w, int x, int y, int z, uint8_t id, uint8_t meta) { return set_block(w, x, y, z, id, meta, 0); }

int world_set_player(world *w, int x, int y, int z, uint8_t id, uint8_t meta)
{
    return set_block(w, x, y, z, id, meta, 1);
}

int world_surface_y(const world *w, int x, int z)
{
    const column *c = world_column(w, chunk_of(x), chunk_of(z));
    if (!c) return -1;
    int lx = x & (CHUNK_W - 1), lz = z & (CHUNK_W - 1);
    for (int y = WORLD_H - 1; y >= 0; y--) {
        uint8_t b = c->blocks[col_index(lx, y, lz)];
        if (block_solid(b) || block_fluid(b)) return y + 1;
    }
    return 0;
}

/* -------------------------------------------------------------- load jobs */

typedef struct {
    job base;
    world *w;                                    /* for gen_done, on the main thread */
    void (*generator)(uint32_t seed, column *c); /* copied from w: gen_run never reads the world */
    uint32_t seed;
    column *c;
    uint8_t *saved; /* the column's saved bytes, fetched on the main thread */
    long saved_len; /* -1: never saved, -2: unusable row */
} gen_job;

static void gen_run(job *j)
{
    gen_job *g = (gen_job *)j;
    int loaded = 0;
    if (g->saved_len != -1) {
        loaded = g->saved_len >= 0 && save_decode_column(g->c, g->saved, (size_t)g->saved_len) == 0;
        if (!loaded) log_warn("column %d,%d: saved data corrupt, regenerating", g->c->cx, g->c->cz);
        mem_free(g->saved);
        g->saved = NULL;
    }
    if (!loaded) {
        /* The generator writes its own meta (a felled log's axis). */
        mem_free(g->c->meta);
        g->c->meta = NULL;
        g->generator(g->seed, g->c);
    }
    g->c->modified = (uint8_t)loaded; /* keep saved columns saved */
    g->c->unsaved = 0;
    column_recount(g->c);
}

static void gen_done(job *j)
{
    gen_job *g = (gen_job *)j;
    world *w = g->w;
    column *c = g->c;
    w->gen_in_flight--;
    if (c->want_unload) {
        detach(w, c);
        column_free(c);
        w->gen_cursor = 0;
    } else {
        c->state = COL_READY;
        for (int s = 0; s < SECTIONS; s++) {
            c->dirty[s] = 1;
            c->version[s] = ++w->version_counter;
        }
        w->sched_pending = 1;
        c->light_dirty = 1;
        w->light_pending = 1;
    }
    mem_free(g);
}

/* Loads a column already placed in the ring or the far table, where the
 * load's completion (gen_done) finds it. */
static void start_load(world *w, column *c)
{
    int cx = c->cx, cz = c->cz;
    if (w->on_column_request) {
        w->gen_in_flight++;
        w->on_column_request(w->remote_user, cx, cz);
        return;
    }
    gen_job *g = mem_calloc(1, sizeof *g);
    g->base.run = gen_run;
    g->base.done = gen_done;
    g->w = w;
    g->generator = w->generator ? w->generator : worldgen_column;
    g->seed = w->seed;
    g->c = c;
    g->saved_len = w->db ? save_db_get_column(w->db, cx, cz, &g->saved) : -1;
    if (g->saved_len == -3) {
        /* Generated terrain stands in, but saving it would overwrite the
         * player's real column for good; the next load reads it again. */
        log_warn("column %d,%d: cannot read its saved data; showing generated terrain, and changes to it are not saved",
                 cx, cz);
        c->keep_stored = 1;
        g->saved_len = -1;
    }
    w->gen_in_flight++;
    jobs_submit(w->jobs, &g->base);
}

/* A column entering the ring: taken over from the far table if an anchor
 * already holds it (edits and all), else loaded. */
static void request_column(world *w, int cx, int cz)
{
    int f = far_find(w, cx, cz);
    if (f >= 0) {
        column *c = w->far[f];
        far_remove(w, f);
        c->want_unload = 0;
        w->grid[slot_of(w, cx, cz)] = c;
        for (int s = 0; s < SECTIONS; s++) {
            c->dirty[s] = 1;
            c->version[s] = ++w->version_counter;
        }
        w->sched_pending = 1;
        return;
    }
    column *c = column_alloc(cx, cz);
    w->grid[slot_of(w, cx, cz)] = c;
    start_load(w, c);
}

/* An unloading column is saved together with every other edited column
 * and the player (world_save_all). Saved alone, a crash before the next
 * autosave would find it newer than the player's inventory, duplicating
 * or losing what was placed or mined since. */
static void store_column(world *w, const column *c)
{
    if (c->unsaved && w->db) world_save_all(w);
}

/* Saves and frees a column that left the ring. Its edits are safe once
 * handed to the database's writer, which keeps them (and serves them to a
 * reload) until they are on disk, however long a full disk holds out. */
static void unload_column(world *w, column *c)
{
    if (c->state == COL_LOADING) {
        c->want_unload = 1;
        return;
    }
    if (w->on_column_unload) w->on_column_unload(w->edit_user, c);
    store_column(w, c);
    if (w->on_mesh_free)
        for (int s = 0; s < SECTIONS; s++)
            if (mesh_held(&c->mesh[s])) w->on_mesh_free(w->render_user, &c->mesh[s]);
    detach(w, c);
    column_free(c);
}

/* Gives a column's meshes back to the renderer; mesh jobs still out for
 * it are dropped as stale when they finish, and it meshes again once in
 * range. */
static void drop_meshes(world *w, column *c)
{
    for (int s = 0; s < SECTIONS; s++) {
        if (mesh_held(&c->mesh[s]) && w->on_mesh_free) w->on_mesh_free(w->render_user, &c->mesh[s]);
        memset(&c->mesh[s], 0, sizeof c->mesh[s]);
        c->meshing[s] = 0;
        c->dirty[s] = 1;
    }
}

void world_release_meshes(world *w)
{
    for (int i = 0; i < w->grid_w * w->grid_w; i++)
        if (w->grid[i]) drop_meshes(w, w->grid[i]);
    w->sched_pending = 1;
}

/* A column leaving the ring that an anchor still needs moves to the far
 * table, without its meshes. */
static void move_far(world *w, column *c)
{
    drop_meshes(w, c);
    w->grid[slot_of(w, c->cx, c->cz)] = NULL;
    far_insert(w, c);
}

/* -------------------------------------------------------------- mesh jobs */

typedef struct mesh_job {
    job base;
    world *w;
    int cx, cz, sy;
    uint32_t version;
    uint32_t *verts;
    mesh_counts mc;
    struct mesh_job *retry_next;
    uint16_t *props;
    int prop_count;
    int light_uniform;
    uint16_t light_fill;
    uint16_t occ_closed;
    mesh_input in;
    uint16_t light[LIGHT_TEX_VOL];
} mesh_job;

static void mesh_run(job *j)
{
    mesh_job *m = (mesh_job *)j;
    uint32_t *scratch = jobs_scratch(sizeof(uint32_t) * MESH_OUT_VERTS);
    uint32_t quads = mesh_section_counts(&m->in, scratch, &m->mc);
    if (quads) {
        m->verts = mem_alloc(sizeof(uint32_t) * 4 * quads);
        memcpy(m->verts, scratch, sizeof(uint32_t) * 4 * quads);
    }
    m->light_uniform = light_fix_texels(m->in.blocks, m->light, &m->light_fill);
    m->occ_closed = occ_section_closed(&m->in);
    /* Torches are drawn as models: the renderer gets their cells. */
    int n = 0;
    for (int y = 0; y < SECTION_H; y++)
        for (int z = 0; z < CHUNK_W; z++)
            for (int x = 0; x < CHUNK_W; x++) n += m->in.blocks[mesh_pidx(x, y, z)] == B_TORCH;
    if (!n) return;
    m->props = mem_alloc(mem_array_size((size_t)n, sizeof *m->props));
    for (int y = 0; y < SECTION_H; y++)
        for (int z = 0; z < CHUNK_W; z++)
            for (int x = 0; x < CHUNK_W; x++)
                if (m->in.blocks[mesh_pidx(x, y, z)] == B_TORCH)
                    m->props[m->prop_count++] = (uint16_t)(x | z << 4 | y << 8);
}

static void mesh_free(mesh_job *m)
{
    mem_free(m->verts);
    mem_free(m->props);
    mem_free(m);
}

/* Hands a finished mesh to the renderer. Returns 0 if the renderer had no
 * room this frame; the job then waits on the retry list. */
static int deliver(world *w, mesh_job *m)
{
    column *c = world_column(w, m->cx, m->cz);
    if (!c || !c->meshing[m->sy] || c->pending_version[m->sy] != m->version) {
        /* Stale: the column went away or the section was meshed again. */
        if (c && c->pending_version[m->sy] == m->version) c->meshing[m->sy] = 0;
        return 1;
    }
    mesh_extra x = {m->light_uniform ? NULL : m->light, m->light_fill, m->props, m->prop_count};
    if (w->on_mesh_ready && !w->on_mesh_ready(w->render_user, c, m->sy, m->verts, &m->mc, &x)) return 0;
    c->mesh[m->sy].occ_closed = m->occ_closed;
    c->meshing[m->sy] = 0;
    return 1;
}

static void mesh_done(job *j)
{
    mesh_job *m = (mesh_job *)j;
    world *w = m->w;
    w->mesh_in_flight--;
    w->sched_pending = 1;
    if (deliver(w, m)) {
        mesh_free(m);
    } else {
        m->retry_next = w->retry;
        w->retry = m;
    }
}

/* Copies the section plus a 1-block border out of up to 9 columns. The
 * worker then meshes a private snapshot, so edits never race with it.
 * Past the world's edge the border repeats the last block column, as if
 * the terrain went on: no wall is drawn facing out, and the ground along
 * the edge is not shaded by blocks that are not there. */
static void gather(const world *w, int cx, int cz, int sy, mesh_input *in)
{
    int ox[3] = {0}, oz[3] = {0}; /* neighbour offsets, 0 where that side is past the edge */
    for (int d = -1; d <= 1; d++) {
        ox[d + 1] = in_limits(cx + d, cz) ? d : 0;
        oz[d + 1] = in_limits(cx, cz + d) ? d : 0;
    }
    const column *cols[3][3] = {0};
    for (int zi = 0; zi < 3; zi++)
        for (int xi = 0; xi < 3; xi++) cols[zi][xi] = world_column(w, cx + ox[xi], cz + oz[zi]);
    int edge_x = !ox[0] || !ox[2];

    for (int py = -1; py <= SECTION_H; py++) {
        int y = sy * SECTION_H + py;
        for (int pz = -1; pz <= CHUNK_W; pz++) {
            int zi = pz < 0 ? 0 : (pz >= CHUNK_W ? 2 : 1);
            int lz = zi == 1 || oz[zi] ? pz & (CHUNK_W - 1) : (zi ? CHUNK_W - 1 : 0);
            uint8_t *dst = &in->blocks[mesh_pidx(-1, py, pz)];
            uint8_t *dstm = &in->meta[mesh_pidx(-1, py, pz)];
            if (y < 0 || y >= WORLD_H) {
                memset(dst, y < 0 ? B_BEDROCK : B_AIR, MESH_PAD);
                memset(dstm, 0, MESH_PAD);
                continue;
            }
            const column *cw = cols[zi][0], *cc = cols[zi][1], *ce = cols[zi][2];
            if (cw && cc && ce && !edge_x) {
                /* The usual case: one fixed 16-byte row plus two border
                 * bytes, which the compiler turns into plain moves. */
                size_t row = (size_t)col_index(0, y, lz);
                dst[0] = cw->blocks[row + CHUNK_W - 1];
                memcpy(dst + 1, &cc->blocks[row], CHUNK_W);
                dst[CHUNK_W + 1] = ce->blocks[row];
                if (cw->meta || cc->meta || ce->meta) {
                    dstm[0] = cw->meta ? cw->meta[row + CHUNK_W - 1] : 0;
                    if (cc->meta) memcpy(dstm + 1, &cc->meta[row], CHUNK_W);
                    else memset(dstm + 1, 0, CHUNK_W);
                    dstm[CHUNK_W + 1] = ce->meta ? ce->meta[row] : 0;
                } else {
                    memset(dstm, 0, MESH_PAD);
                }
                continue;
            }
            /* x = -1, 0..15, 16 */
            for (int xi = 0; xi < 3; xi++) {
                const column *c = cols[zi][xi];
                int x0 = (xi == 0 && ox[0]) || (xi == 2 && !ox[2]) ? CHUNK_W - 1 : 0;
                int n = xi == 1 ? CHUNK_W : 1;
                int off = xi == 0 ? 0 : (xi == 1 ? 1 : CHUNK_W + 1);
                if (!c) {
                    memset(dst + off, B_STONE, (size_t)n);
                    memset(dstm + off, 0, (size_t)n);
                    continue;
                }
                size_t src = (size_t)col_index(x0, y, lz);
                memcpy(dst + off, &c->blocks[src], (size_t)n);
                if (c->meta) memcpy(dstm + off, &c->meta[src], (size_t)n);
                else memset(dstm + off, 0, (size_t)n);
            }
        }
    }
}

/* Past the world's edge nothing will ever load: the last column meshes
 * without that neighbour (gather repeats its own border there). */
static int neighbours_ready(const world *w, int cx, int cz)
{
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++)
            if (!world_column(w, cx + dx, cz + dz) && in_limits(cx + dx, cz + dz)) return 0;
    return 1;
}

/* A face is only emitted where a block meets a non-opaque neighbour, so a
 * section that is opaque throughout and whose six bordering planes are
 * opaque too produces nothing. Deep underground that is most sections. */
static int plane_y_opaque(const column *c, int y)
{
    if (y < 0) return 1; /* gather pads below the world with bedrock */
    if (y >= WORLD_H) return 0;
    const uint8_t *b = &c->blocks[y * COL_AREA];
    for (int i = 0; i < COL_AREA; i++)
        if (!block_opaque(b[i])) return 0;
    return 1;
}

static int plane_x_opaque(const column *c, int lx, int y0)
{
    if (!c) return 1; /* gather pads missing columns with stone */
    for (int y = y0; y < y0 + SECTION_H; y++)
        for (int z = 0; z < CHUNK_W; z++)
            if (!block_opaque(c->blocks[col_index(lx, y, z)])) return 0;
    return 1;
}

static int plane_z_opaque(const column *c, int lz, int y0)
{
    if (!c) return 1;
    for (int y = y0; y < y0 + SECTION_H; y++) {
        const uint8_t *row = &c->blocks[col_index(0, y, lz)];
        for (int x = 0; x < CHUNK_W; x++)
            if (!block_opaque(row[x])) return 0;
    }
    return 1;
}

static int section_enclosed(const world *w, const column *c, int sy)
{
    int y0 = sy * SECTION_H;
    return c->opaque_count[sy] == SECTION_H * COL_AREA && plane_y_opaque(c, y0 - 1) &&
           plane_y_opaque(c, y0 + SECTION_H) && plane_x_opaque(world_column(w, c->cx - 1, c->cz), CHUNK_W - 1, y0) &&
           plane_x_opaque(world_column(w, c->cx + 1, c->cz), 0, y0) &&
           plane_z_opaque(world_column(w, c->cx, c->cz - 1), CHUNK_W - 1, y0) &&
           plane_z_opaque(world_column(w, c->cx, c->cz + 1), 0, y0);
}

/* Starts a mesh job for one section if it needs one. Returns 1 if a job
 * (and so a gather on this thread) was started. */
static int schedule_section(world *w, column *c, int sy, int urgent)
{
    if (!c->dirty[sy] || c->meshing[sy]) return 0;
    c->dirty[sy] = 0;
    if (c->solid_count[sy] == 0 || section_enclosed(w, c, sy)) {
        if (mesh_held(&c->mesh[sy]) && w->on_mesh_free) w->on_mesh_free(w->render_user, &c->mesh[sy]);
        memset(&c->mesh[sy], 0, sizeof c->mesh[sy]);
        return 0;
    }
    mesh_job *m = mem_alloc(sizeof *m);
    memset(m, 0, offsetof(mesh_job, in));
    m->base.run = mesh_run;
    m->base.done = mesh_done;
    m->w = w;
    m->cx = c->cx;
    m->cz = c->cz;
    m->sy = sy;
    m->version = c->version[sy];
    gather(w, c->cx, c->cz, sy, &m->in);
    light_copy_texels(&c->light, sy, m->light);
    c->meshing[sy] = 1;
    c->pending_version[sy] = m->version;
    w->mesh_in_flight++;
    if (urgent) jobs_submit_front(w->jobs, &m->base);
    else jobs_submit(w->jobs, &m->base);
    return 1;
}

#define GATHER_BUDGET_S 0.0015 /* main-thread time per frame spent copying sections */

/* backlog: the renderer is still refusing finished meshes, so only the
 * player's own edits are started until it catches up. */
static void schedule_meshes(world *w, int backlog)
{
    /* The player's own edits jump the queue. */
    for (int i = 0; i < w->urgent_count; i++) {
        column *c = world_column(w, w->urgent[i][0], w->urgent[i][1]);
        if (c && c->lit && neighbours_ready(w, c->cx, c->cz)) schedule_section(w, c, w->urgent[i][2], 1);
    }
    w->urgent_count = 0;
    if (!w->sched_pending || backlog) return;

    double t0 = os_now();
    int started = 0, capped = 0;
    for (int i = 0; i < w->spiral_count && !capped; i++) {
        int dx = w->spiral[i][0], dz = w->spiral[i][1];
        if (dx * dx + dz * dz > w->radius * w->radius) break; /* spiral is sorted by distance */
        column *c = world_column(w, w->center_cx + dx, w->center_cz + dz);
        if (!c || !c->lit || !neighbours_ready(w, c->cx, c->cz)) continue;
        /* Nearest the camera's height first: ey, ey+1, ey-1, ey+2, ... */
        for (int k = 0; k < 2 * SECTIONS; k++) {
            int sy = w->eye_sy + ((k & 1) ? (k + 1) / 2 : -(k / 2));
            if (sy < 0 || sy >= SECTIONS) continue;
            if (w->mesh_in_flight >= w->max_mesh_in_flight) {
                capped = 1;
                break;
            }
            started += schedule_section(w, c, sy, 0);
            if ((started & 7) == 7 && os_now() - t0 > GATHER_BUDGET_S) {
                capped = 1;
                break;
            }
        }
    }
    if (!capped) w->sched_pending = 0; /* full pass found nothing left to start */
}

/* ------------------------------------------------------------- light */

#define LIGHT_GLOW_MAX 4096 /* hot cells a snapshot takes; the heat field holds 16384 in all */

typedef struct {
    job base;
    world *w;
    int cx, cz;
    int urgent;
    int top;
    uint8_t *blocks; /* the snapshot, LIGHT_REGION^2 * top */
    light_emitter *extra;
    int extra_count;
    uint16_t *foot; /* the result */
} light_job;

static void light_run(job *j)
{
    light_job *l = (light_job *)j;
    l->foot = mem_alloc(sizeof(uint16_t) * LIGHT_FOOT * LIGHT_FOOT * WORLD_H);
    light_region(l->blocks, l->top, l->extra, l->extra_count, l->foot);
    mem_free(l->blocks);
    l->blocks = NULL;
}

static void light_done(job *j)
{
    light_job *l = (light_job *)j;
    world *w = l->w;
    w->light_in_flight--;
    w->light_pending = 1;
    column *c = world_column(w, l->cx, l->cz);
    if (c && c->lighting) {
        c->lighting = 0;
        uint64_t changed = light_store(l->foot, &c->light);
        if (!c->lit) {
            c->lit = 1; /* its sections are dirty since it loaded */
            w->sched_pending = 1;
        } else {
            /* A section's texels reach one cell into the sections above
             * and below. */
            for (int s = 0; s < SECTIONS; s++)
                if (changed >> s & 1)
                    for (int k = -1; k <= 1; k++) mark_section(w, c->cx, c->cz, s + k, l->urgent);
        }
    }
    mem_free(l->foot);
    mem_free(l->extra);
    mem_free(l);
}

/* Copies a column and its eight neighbours up to the highest section any
 * of them uses, for a worker to light. Past the world's edge is rock. */
static void start_light(world *w, column *c)
{
    const column *cols[3][3] = {{0}};
    int top = 0;
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++) {
            const column *n = world_column(w, c->cx + dx, c->cz + dz);
            cols[dz + 1][dx + 1] = n;
            if (!n) continue;
            for (int s = SECTIONS - 1; s >= 0; s--)
                if (n->solid_count[s]) {
                    if ((s + 1) * SECTION_H > top) top = (s + 1) * SECTION_H;
                    break;
                }
        }
    light_job *l = mem_calloc(1, sizeof *l);
    l->base.run = light_run;
    l->base.done = light_done;
    l->w = w;
    l->cx = c->cx;
    l->cz = c->cz;
    l->urgent = c->light_urgent;
    l->top = top;
    l->blocks = mem_alloc((size_t)LIGHT_REGION * LIGHT_REGION * (size_t)(top ? top : 1));
    for (int y = 0; y < top; y++)
        for (int zi = 0; zi < 3; zi++)
            for (int z = 0; z < CHUNK_W; z++) {
                uint8_t *dst = &l->blocks[((size_t)y * LIGHT_REGION + (size_t)(zi * CHUNK_W + z)) * LIGHT_REGION];
                for (int xi = 0; xi < 3; xi++) {
                    const column *n = cols[zi][xi];
                    if (n) memcpy(dst + xi * CHUNK_W, &n->blocks[col_index(0, y, z)], CHUNK_W);
                    else memset(dst + xi * CHUNK_W, B_STONE, CHUNK_W);
                }
            }
    if (w->glow) {
        l->extra = mem_alloc(sizeof *l->extra * LIGHT_GLOW_MAX);
        l->extra_count = w->glow(w->glow_user, (c->cx - 1) * CHUNK_W, (c->cz - 1) * CHUNK_W, top, l->extra,
                                 LIGHT_GLOW_MAX);
    }
    c->light_dirty = 0;
    c->light_urgent = 0;
    c->lighting = 1;
    w->light_in_flight++;
    if (l->urgent) jobs_submit_front(w->jobs, &l->base);
    else jobs_submit(w->jobs, &l->base);
}

/* Starts light jobs for the columns that need one, nearest first. They
 * wait for the same neighbours meshing does. */
static void schedule_lights(world *w)
{
    if (!w->light_pending) return;
    int capped = 0;
    for (int i = 0; i < w->spiral_count; i++) {
        int dx = w->spiral[i][0], dz = w->spiral[i][1];
        if (dx * dx + dz * dz > w->radius * w->radius) break;
        column *c = world_column(w, w->center_cx + dx, w->center_cz + dz);
        if (!c || !c->light_dirty || c->lighting || !neighbours_ready(w, c->cx, c->cz)) continue;
        if (w->light_in_flight >= w->max_gen_in_flight) {
            capped = 1;
            break;
        }
        start_light(w, c);
    }
    if (!capped) w->light_pending = 0;
}

void world_schedule(world *w)
{
    schedule_lights(w);
    mesh_job **pp = &w->retry;
    while (*pp) {
        mesh_job *m = *pp;
        if (deliver(w, m)) {
            *pp = m->retry_next;
            mesh_free(m);
        } else {
            pp = &m->retry_next;
        }
    }
    schedule_meshes(w, w->retry != NULL);
}

/* -------------------------------------------------------------- streaming */

static int cmp_dist(const void *a, const void *b)
{
    const int *p = a, *q = b;
    int da = p[0] * p[0] + p[1] * p[1], db = q[0] * q[0] + q[1] * q[1];
    return (da > db) - (da < db);
}

/* The ring grid's side for a radius: kept columns reach radius + 2 each
 * way, and a power of two makes the slot lookup a mask. */
static int grid_side(int radius)
{
    int n = 1;
    while (n < 2 * (radius + 2) + 1) n <<= 1;
    return n;
}

/* The load ring's offsets, nearest first. */
static void build_spiral(world *w)
{
    int r = w->radius + 1;
    mem_free(w->spiral);
    w->spiral = mem_alloc(mem_array_size((size_t)(2 * r + 1) * (size_t)(2 * r + 1), sizeof *w->spiral));
    w->spiral_count = 0;
    for (int dz = -r; dz <= r; dz++)
        for (int dx = -r; dx <= r; dx++)
            if (in_ring(dx, dz, w->radius, 0)) {
                w->spiral[w->spiral_count][0] = dx;
                w->spiral[w->spiral_count][1] = dz;
                w->spiral_count++;
            }
    qsort(w->spiral, (size_t)w->spiral_count, sizeof *w->spiral, cmp_dist);
}

void world_init(world *w, uint32_t seed, int radius, jobs *js, struct save_db *db)
{
    memset(w, 0, sizeof *w);
    w->seed = seed;
    w->radius = clampi(radius, 2, 32);
    w->grid_w = grid_side(w->radius);
    w->grid_mask = w->grid_w - 1;
    w->grid = mem_calloc((size_t)w->grid_w * (size_t)w->grid_w, sizeof(column *));
    w->jobs = js;
    int workers = jobs_worker_count(js);
    w->max_gen_in_flight = workers ? 8 * workers : 1;
    w->max_mesh_in_flight = workers ? 16 * workers : 1;
    w->eye_sy = SEA_LEVEL / SECTION_H;
    w->db = db;
    build_spiral(w);
}

/* Moves the streaming centre and unloads columns that fell out of range. */
static void set_center(world *w, int pcx, int pcz)
{
    if (w->have_center && pcx == w->center_cx && pcz == w->center_cz) return;
    w->center_cx = pcx;
    w->center_cz = pcz;
    w->have_center = 1;
    w->gen_cursor = 0;
    w->sched_pending = 1;
    for (int i = 0; i < w->grid_w * w->grid_w; i++) {
        column *c = w->grid[i];
        if (!c || in_ring(c->cx - pcx, c->cz - pcz, w->radius, 1)) continue;
        if (anchor_wants(w, c->cx, c->cz, 0)) move_far(w, c);
        else unload_column(w, c);
    }
}

/* Loads what the anchors need that neither store holds, nearest first,
 * and lets go of far columns no anchor needs any more. */
static void stream_far(world *w)
{
    for (int i = 0; i < w->far_cap; i++) {
        column *c = w->far[i];
        if (!c || anchor_wants(w, c->cx, c->cz, 1)) continue;
        if (c->state == COL_LOADING) c->want_unload = 1;
        else {
            unload_column(w, c);
            i--; /* the slot now holds the next of its probe run */
        }
    }
    for (int a = 0; a < w->anchor_n; a++)
        for (int d = 0; d <= w->anchor_r; d++)
            for (int dz = -d; dz <= d; dz++)
                for (int dx = -d; dx <= d; dx++) {
                    if (abs(dx) != d && abs(dz) != d) continue; /* the square ring at distance d */
                    if (w->gen_in_flight >= w->max_gen_in_flight) return;
                    int cx = w->anchor[a][0] + dx, cz = w->anchor[a][1] + dz;
                    if (!in_limits(cx, cz)) continue;
                    const column *g = w->grid[slot_of(w, cx, cz)];
                    if (g && g->cx == cx && g->cz == cz) continue;
                    int f = far_find(w, cx, cz);
                    if (f >= 0) {
                        w->far[f]->want_unload = 0;
                        continue;
                    }
                    column *c = column_alloc(cx, cz);
                    far_insert(w, c);
                    start_load(w, c);
                }
}

void world_set_radius(world *w, int radius)
{
    radius = clampi(radius, 2, 32);
    if (radius == w->radius) return;
    w->radius = radius;
    build_spiral(w);
    w->gen_cursor = 0;
    w->sched_pending = 1;
    /* Columns past the new ring go as they would when walking away; those
     * kept past the mesh radius give their meshes back, which are no
     * longer drawn, and mesh again when they come into range. */
    if (w->have_center)
        for (int i = 0; i < w->grid_w * w->grid_w; i++) {
            column *c = w->grid[i];
            if (!c) continue;
            int dx = c->cx - w->center_cx, dz = c->cz - w->center_cz;
            if (in_ring(dx, dz, w->radius, 1)) {
                if (dx * dx + dz * dz > radius * radius) drop_meshes(w, c);
                continue;
            }
            if (anchor_wants(w, c->cx, c->cz, 0)) move_far(w, c);
            else unload_column(w, c);
        }
    int side = grid_side(radius);
    if (side == w->grid_w) return;
    column **old = w->grid;
    int old_n = w->grid_w * w->grid_w;
    w->grid_w = side;
    w->grid_mask = side - 1;
    w->grid = mem_calloc((size_t)side * (size_t)side, sizeof(column *));
    for (int i = 0; i < old_n; i++) {
        column *c = old[i];
        if (!c) continue;
        /* Everything kept is within radius + 2 and gets a slot of its own;
         * only a load still running for a column already let go can
         * collide, and the far table holds it until gen_done frees it. */
        column **slot = &w->grid[slot_of(w, c->cx, c->cz)];
        if (!*slot) *slot = c;
        else if (c->want_unload) far_insert(w, c);
        else {
            far_insert(w, *slot);
            *slot = c;
        }
    }
    mem_free(old);
}

void world_update(world *w, double px, double py, double pz)
{
    int pcx = chunk_of((int)floor(px)), pcz = chunk_of((int)floor(pz));
    w->eye_sy = clampi((int)floor(py) / SECTION_H, 0, SECTIONS - 1);

    set_center(w, pcx, pcz);

    for (int i = w->gen_cursor; i < w->spiral_count && w->gen_in_flight < w->max_gen_in_flight; i++) {
        int cx = pcx + w->spiral[i][0], cz = pcz + w->spiral[i][1];
        if (i == w->gen_cursor) w->gen_cursor++; /* everything before i is loaded or requested */
        if (!in_limits(cx, cz)) continue;
        column *c = w->grid[slot_of(w, cx, cz)];
        if (c) {
            /* Came back into range before its load finished: keep it. */
            if (c->cx == cx && c->cz == cz) c->want_unload = 0;
            else w->gen_cursor = i; /* slot still held by an old column: revisit */
            continue;
        }
        request_column(w, cx, cz);
    }
    if (w->anchor_n || w->far_count) stream_far(w);

    schedule_meshes(w, w->retry != NULL);
}

void world_load_blocking(world *w, double px, double pz, int radius)
{
    int pcx = chunk_of((int)floor(px)), pcz = chunk_of((int)floor(pz));
    radius = clampi(radius, 0, w->radius + 1);
    set_center(w, pcx, pcz);
    for (int dz = -radius; dz <= radius; dz++)
        for (int dx = -radius; dx <= radius; dx++) {
            int cx = pcx + dx, cz = pcz + dz;
            if (!in_limits(cx, cz)) continue;
            column *c = w->grid[slot_of(w, cx, cz)];
            while (c && (c->cx != cx || c->cz != cz)) {
                unload_column(w, c);
                if (w->grid[slot_of(w, cx, cz)] == c) {
                    jobs_wait_idle(w->jobs);
                    jobs_poll(w->jobs, -1);
                }
                c = w->grid[slot_of(w, cx, cz)];
            }
            if (c) c->want_unload = 0; /* a pending unload would drop it */
            else request_column(w, cx, cz);
        }
    jobs_wait_idle(w->jobs);
    jobs_poll(w->jobs, -1);
    w->gen_cursor = 0;
}

static void save_world(world *w, int durable)
{
    if (!w->db) return;
    /* One batch for the columns and the player (on_save), which the
     * database's writer commits whole, so the two on disk always come from
     * the same moment. Encoding happens here, the disk work on the writer.
     * A column counts as saved once its bytes are handed over: the writer
     * keeps them, and loads read them, until they are on disk. */
    save_batch b = {0};
    uint8_t *buf = mem_alloc(SAVE_MAX_FILE);
    int ok = 1;
    for (int i = 0; ok && i < held_slots(w); i++) {
        column *c = held(w, i);
        if (!c || c->state != COL_READY || !c->unsaved) continue;
        size_t len = save_encode_column(c, buf, SAVE_MAX_FILE);
        if (len && save_batch_column(&b, c->cx, c->cz, buf, len) == 0) c->unsaved = 2;
        else {
            log_error("failed to save column %d,%d", c->cx, c->cz);
            ok = 0;
        }
    }
    mem_free(buf);
    if (ok && w->on_save) ok = w->on_save(w->save_user, &b) == 0;
    for (int i = 0; i < held_slots(w); i++) {
        column *c = held(w, i);
        if (c && c->unsaved == 2) c->unsaved = ok ? 0 : 1;
    }
    b.durable = durable;
    if (ok) save_db_submit(w->db, &b);
    else save_batch_free(&b);
}

void world_save_all(world *w) { save_world(w, 0); }
void world_save_now(world *w) { save_world(w, 1); }

int world_column_arrived(world *w, int cx, int cz, const uint8_t *data, size_t len)
{
    if (!in_limits(cx, cz)) return -1;
    int slot = slot_of(w, cx, cz);
    column *c = w->grid[slot];
    if (!c || c->cx != cx || c->cz != cz || c->state != COL_LOADING) return -1;
    w->gen_in_flight--;
    if (c->want_unload) {
        w->grid[slot] = NULL;
        column_free(c);
        w->gen_cursor = 0;
        return -1;
    }
    /* Decoded here rather than on a worker: a block edit the host sends
     * after the column must find it loaded. */
    if (save_decode_column(c, data, len) != 0) {
        log_warn("column %d,%d from the host does not decode; generating it instead", cx, cz);
        mem_free(c->meta);
        c->meta = NULL;
        (w->generator ? w->generator : worldgen_column)(w->seed, c);
    }
    c->modified = c->unsaved = 0;
    column_recount(c);
    c->state = COL_READY;
    for (int s = 0; s < SECTIONS; s++) {
        c->dirty[s] = 1;
        c->version[s] = ++w->version_counter;
    }
    w->sched_pending = 1;
    return 0;
}

void world_retry_requests(world *w)
{
    if (!w->on_column_request) return;
    for (int i = 0; i < w->grid_w * w->grid_w; i++) {
        column *c = w->grid[i];
        if (!c || c->state != COL_LOADING) continue;
        if (!c->waited) {
            c->waited = 1;
            continue;
        }
        if (c->want_unload) {
            w->grid[i] = NULL;
            column_free(c);
            w->gen_in_flight--;
            w->gen_cursor = 0;
            continue;
        }
        w->on_column_request(w->remote_user, c->cx, c->cz);
    }
}

size_t world_column_encode(world *w, int cx, int cz, uint8_t *out, size_t cap)
{
    if (!in_limits(cx, cz) || cap < SAVE_MAX_FILE) return 0;
    const column *c = world_column(w, cx, cz);
    if (c) return save_encode_column(c, out, cap);
    uint8_t *saved = NULL;
    long n = w->db ? save_db_get_column(w->db, cx, cz, &saved) : -1;
    if (n > 0 && (size_t)n <= cap) {
        memcpy(out, saved, (size_t)n);
        mem_free(saved);
        return (size_t)n;
    }
    mem_free(saved);
    /* Never edited (or unreadable here): the client gets fresh terrain,
     * 0.35 ms of generation on the main thread. */
    /* On the stack: the column only lives for the encode. Generators
     * write every block, like they do into column_alloc's. */
    /* cppcheck-suppress unassignedVariable ; written through g.blocks */
    uint8_t blocks[COL_VOL];
    column g = {.cx = cx, .cz = cz, .state = COL_LOADING, .blocks = blocks};
    (w->generator ? w->generator : worldgen_column)(w->seed, &g);
    size_t len = save_encode_column(&g, out, cap);
    mem_free(g.meta);
    light_free(&g.light);
    return len;
}

void world_destroy(world *w)
{
    jobs_wait_idle(w->jobs);
    jobs_poll(w->jobs, -1);
    while (w->retry) {
        mesh_job *m = w->retry;
        w->retry = m->retry_next;
        mesh_free(m);
    }
    int lost = 0;
    for (int i = 0; i < held_slots(w); i++) {
        column *c = held(w, i);
        if (!c) continue;
        lost += c->unsaved && w->db;
        if (w->on_mesh_free)
            for (int s = 0; s < SECTIONS; s++)
                if (mesh_held(&c->mesh[s])) w->on_mesh_free(w->render_user, &c->mesh[s]);
        column_free(c);
    }
    if (lost) log_error("%d edited columns could not be saved; their latest changes are lost", lost);
    mem_free(w->grid);
    mem_free(w->far);
    mem_free(w->spiral);
    memset(w, 0, sizeof *w);
}
