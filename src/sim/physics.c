#include "physics.h"
#include "entity.h"
#include "fluid.h"
#include "gamemode.h"
#include "item.h"
#include "mem.h"
#include "noise.h"
#include "wire.h"

#include <math.h>
#include <string.h>

/* Contact tolerance: a box this close to a face touches it rather than
 * entering it. It has to outlast a step's rounding of the position, a few
 * units in the last place, anywhere in the world: 2^-18 m (3.8 um) is 16
 * of them at the edge, where doubles are 2^-22 m apart (world.h), and
 * still far below anything that shows. 1e-7 was, so boxes against a wall
 * past 2^30 snagged on it or slid in. */
#define EPS (1.0 / 262144.0)
#define REGION_W (2 * STRUCT_RADIUS + 1)
#define REGION_CELLS (REGION_W * REGION_W * REGION_W)
#define ITEM_BODY_SWEEP_MAX 64 /* falling blocks items still collide with */
#define GROUNDED (STRUCT_MAX_SPAN + 1)
/* Structural work per step, after the first check, in units of one block
 * reached by the bucket queue (~28 ns on an i3-N305, measured). Reading a
 * region cell costs a tenth of that, a falling block about one more. The
 * Pi 4 is taken as 4x slower, so 3600 units is about 0.4 ms there. Counted
 * in work rather than time so collapses replay the same on any machine. */
#define STRUCT_BUDGET 3600

enum { SWEEP_BODIES = 1 };

static inline double getc3(dvec3 v, int a) { return a == 0 ? v.x : (a == 1 ? v.y : v.z); }
static inline void addc3(dvec3 *v, int a, double d)
{
    if (a == 0) v->x += d;
    else if (a == 1) v->y += d;
    else v->z += d;
}
static inline void setc3(dvec3 *v, int a, double d)
{
    if (a == 0) v->x = d;
    else if (a == 1) v->y = d;
    else v->z = d;
}

static int is_structural(uint8_t id) { return id == B_UNLOADED || (id < B_COUNT && (g_blocks[id].flags & BF_SOLID)); }

/* A solid lighter than the liquid floats on it, and counts as supported. */
static int floats_on(uint8_t id, uint8_t liquid)
{
    return id < B_COUNT && (g_blocks[id].flags & BF_SOLID) && block_fluid(liquid) &&
           g_blocks[id].density < g_blocks[liquid].density;
}

static int is_free(uint8_t id) { return id == B_AIR || block_fluid(id); }

/* Would a block placed at (x, y, z) be supported right away? */
static int supported_below(const world *w, int x, int y, int z, uint8_t id)
{
    if (y <= 0) return 1;
    uint8_t below = world_get(w, x, y - 1, z);
    return is_structural(below) || floats_on(id, below);
}

static int span_of(uint8_t id)
{
    if (id == B_UNLOADED) return STRUCT_MAX_SPAN;
    int s = block_get(id)->span;
    return s > STRUCT_MAX_SPAN ? STRUCT_MAX_SPAN : s;
}

static int boxes_overlap(aabb a, aabb b)
{
    return a.min.x < b.max.x - EPS && a.max.x > b.min.x + EPS && a.min.y < b.max.y - EPS && a.max.y > b.min.y + EPS &&
           a.min.z < b.max.z - EPS && a.max.z > b.min.z + EPS;
}

/* ------------------------------------------------------------------ init */

void physics_init(physics *ph, world *w)
{
    memset(ph, 0, sizeof *ph);
    ph->w = w;
    ph->bodies = mem_alloc(sizeof(body) * MAX_BODIES);
    ph->items = mem_alloc(sizeof(item_ent) * MAX_ITEMS);
    fluid_init(&ph->fl, w);
    ph->st_s = mem_alloc(REGION_CELLS);
    ph->st_id = mem_alloc(REGION_CELLS);
    for (int i = 0; i <= GROUNDED; i++) ph->st_bucket[i] = mem_alloc(sizeof(int32_t) * REGION_CELLS);
}

void physics_destroy(physics *ph)
{
    mem_free(ph->bodies);
    mem_free(ph->items);
    fluid_destroy(&ph->fl);
    mem_free(ph->st_s);
    mem_free(ph->st_id);
    for (int i = 0; i <= GROUNDED; i++) mem_free(ph->st_bucket[i]);
    memset(ph, 0, sizeof *ph);
}

/* ------------------------------------------------------------- collision */

aabb player_box(const player *p)
{
    aabb b = {0};
    double hw = p->half_w > 0.0f ? (double)p->half_w : PLAYER_HALF_W;
    double ht = p->height > 0.0f ? (double)p->height : (double)posture_height(&p->posture);
    b.min = dv3(p->pos.x - hw, p->pos.y, p->pos.z - hw);
    b.max = dv3(p->pos.x + hw, p->pos.y + ht, p->pos.z + hw);
    return b;
}

/* Clamp a move of `delta` along `axis` against an obstacle box. */
static double clip_against(aabb box, aabb ob, int axis, double delta)
{
    for (int a = 0; a < 3; a++) {
        if (a == axis) continue;
        if (getc3(box.min, a) >= getc3(ob.max, a) - EPS || getc3(box.max, a) <= getc3(ob.min, a) + EPS) return delta;
    }
    if (delta > 0) {
        double gap = getc3(ob.min, axis) - getc3(box.max, axis);
        if (gap >= -EPS && gap < delta) delta = gap > 0 ? gap : 0;
    } else {
        double gap = getc3(ob.max, axis) - getc3(box.min, axis);
        if (gap <= EPS && gap > delta) delta = gap < 0 ? gap : 0;
    }
    return delta;
}

static double sweep(const physics *ph, aabb box, int axis, double delta, int flags, int skip_body)
{
    if (delta == 0.0) return 0.0;
    /* A single step never needs to move further than this; clamping keeps
     * the block scan bounded even if a velocity explodes. */
    delta = clampd(delta, -8.0, 8.0);

    int lo[3] = {0}, hi[3] = {0};
    for (int a = 0; a < 3; a++) {
        if (a == axis) continue;
        lo[a] = (int)floor(getc3(box.min, a) + EPS);
        hi[a] = (int)floor(getc3(box.max, a) - EPS);
    }
    if (delta > 0) {
        lo[axis] = (int)ceil(getc3(box.max, axis) - EPS);
        hi[axis] = (int)floor(getc3(box.max, axis) + delta - EPS);
    } else {
        lo[axis] = (int)floor(getc3(box.min, axis) + delta + EPS);
        hi[axis] = (int)floor(getc3(box.min, axis) + EPS) - 1;
    }

    const world *w = ph->w;
    if (lo[axis] <= hi[axis]) {
        /* Walk cells nearest-first along the axis so we can stop early. */
        int n = hi[axis] - lo[axis] + 1;
        for (int t = 0; t < n; t++) {
            int c = delta > 0 ? lo[axis] + t : hi[axis] - t;
            int found = 0;
            int p[3] = {0};
            p[axis] = c;
            int a1 = (axis + 1) % 3, a2 = (axis + 2) % 3;
            for (p[a1] = lo[a1]; p[a1] <= hi[a1] && !found; p[a1]++)
                for (p[a2] = lo[a2]; p[a2] <= hi[a2]; p[a2]++)
                    if (block_solid(world_get(w, p[0], p[1], p[2]))) {
                        found = 1;
                        break;
                    }
            if (found) {
                double lim = delta > 0 ? c - getc3(box.max, axis) : (c + 1) - getc3(box.min, axis);
                if (delta > 0) delta = lim > 0 ? (lim < delta ? lim : delta) : 0;
                else delta = lim < 0 ? (lim > delta ? lim : delta) : 0;
                break;
            }
        }
    }

    if ((flags & SWEEP_BODIES)) {
        /* Only bodies overlapping the swept box can shorten the move;
         * rejecting the rest is a few compares instead of a clip. */
        aabb sw = box;
        if (delta > 0) addc3(&sw.max, axis, delta);
        else addc3(&sw.min, axis, delta);
        for (int i = 0; i < ph->body_count; i++) {
            const body *b = &ph->bodies[i];
            if (b->pos.x >= sw.max.x || b->pos.x + 1 <= sw.min.x || b->pos.y >= sw.max.y || b->pos.y + 1 <= sw.min.y ||
                b->pos.z >= sw.max.z || b->pos.z + 1 <= sw.min.z || i == skip_body)
                continue;
            aabb ob = {b->pos, dv3(b->pos.x + 1, b->pos.y + 1, b->pos.z + 1)};
            delta = clip_against(box, ob, axis, delta);
        }
    }
    return delta;
}

/* Fraction of the box's height that is in liquid, sampled on the box's
 * central column (good enough for bodies up to one block wide), and the
 * liquid's mean density in *rho (water's when it is dry), for lift and
 * drag: a body floats higher in brine and sinks in oil. */
static double fluid_fraction(const world *w, aabb box, double *rho)
{
    int x = (int)floor((box.min.x + box.max.x) * 0.5);
    int z = (int)floor((box.min.z + box.max.z) * 0.5);
    double h = box.max.y - box.min.y, wet = 0.0, mass = 0.0;
    for (int y = (int)floor(box.min.y); y <= (int)floor(box.max.y - EPS); y++) {
        int level = world_fluid_level(w, x, y, z);
        if (!level) continue;
        double top = y + level / (double)FLUID_FULL;
        double lo = box.min.y > y ? box.min.y : y;
        double hi = box.max.y < top ? box.max.y : top;
        if (hi <= lo) continue;
        wet += hi - lo;
        mass += (hi - lo) * (double)block_get(world_get(w, x, y, z))->density;
    }
    *rho = wet > 0.0 ? mass / wet : 1000.0;
    return h > 0 ? clampd(wet / h, 0.0, 1.0) : 0.0;
}

/* --------------------------------------------------------------- player */

#define PF(f) WIRE_F64(player, f)
static const wire_field PLAYER_FIELDS[] = {
    PF(pos.x),
    PF(pos.y),
    PF(pos.z),
    PF(prev_pos.x),
    PF(prev_pos.y),
    PF(prev_pos.z),
    PF(vel.x),
    PF(vel.y),
    PF(vel.z),
    WIRE_F32(player, yaw),
    WIRE_F32(player, pitch),
    WIRE_I32(player, on_ground),
    WIRE_I32(player, flying),
    WIRE_I32(player, mode),
    PF(submerged),
    WIRE_I32(player, sprinting),
    WIRE_I32(player, sneaking),
    WIRE_I32(player, hit_wall),
    PF(fall_speed),
    WIRE_I32(player, posture.kind),
    WIRE_I32(player, posture.from),
    WIRE_F32(player, posture.t),
    WIRE_F32(player, posture.dur),
    WIRE_F32(player, posture.crouch),
    WIRE_F32(player, posture.facing),
    WIRE_I32(player, posture.fell),
    WIRE_F32(player, posture.still),
};
#undef PF

/* A posture as posture_step could have left it. */
static int posture_sane(const posture *q)
{
    return q->kind >= 0 && q->kind < POSTURE_KINDS && q->from >= 0 && q->from < POSTURE_KINDS && q->t >= 0.0f &&
           q->t <= 60.0f && q->dur >= 0.0f && q->dur <= 60.0f && q->crouch >= 0.0f && q->crouch <= 1.0f &&
           fabsf(q->facing) <= 20.0f && (q->fell == 0 || q->fell == 1) && q->still >= 0.0f && q->still <= 1e7f;
}

size_t player_encode(const player *p, uint8_t *out, size_t cap)
{
    wire_w w = wire_writer(out, cap);
    wire_put_fields(&w, p, PLAYER_FIELDS, sizeof PLAYER_FIELDS / sizeof PLAYER_FIELDS[0]);
    return w.bad ? 0 : w.len;
}

static int pos_sane(dvec3 v)
{
    return fabs(v.x) <= WORLD_LIMIT && fabs(v.z) <= WORLD_LIMIT && v.y > -1024.0 && v.y < WORLD_H + 4096.0;
}

int player_decode(player *p, const uint8_t *in, size_t len)
{
    player t = *p;
    wire_r r = wire_reader(in, len);
    wire_get_fields(&r, &t, PLAYER_FIELDS, sizeof PLAYER_FIELDS / sizeof PLAYER_FIELDS[0]);
    /* Terminal velocity in air is ~55 m/s; 1000 leaves room for anything
     * physics can do while keeping a step's travel small. */
    if (r.bad || r.pos != len || !pos_sane(t.pos) || !pos_sane(t.prev_pos) || dv3_len(t.vel) > 1000.0 ||
        fabsf(t.yaw) > 100.0f || fabsf(t.pitch) > 2.0f || t.submerged < 0.0 || t.submerged > 1.0 ||
        fabs(t.fall_speed) > 1000.0 || !mode_valid(t.mode) || !posture_sane(&t.posture))
        return -1;
    *p = t;
    return 0;
}

void player_spawn(player *p, const world *w, double x, double z)
{
    /* A respawn keeps the player's mode; the spawn point does not change it. */
    int mode = mode_valid(p->mode) ? p->mode : MODE_SURVIVAL;
    memset(p, 0, sizeof *p);
    gamemode_apply(p, mode);
    /* Inside the last block, for a player joining beside a host at the edge. */
    x = clampd(x, -WORLD_LIMIT, WORLD_LIMIT - 1);
    z = clampd(z, -WORLD_LIMIT, WORLD_LIMIT - 1);
    int sy = world_surface_y(w, (int)floor(x), (int)floor(z));
    p->pos = dv3(floor(x) + 0.5, sy < 0 ? WORLD_H : sy, floor(z) + 0.5);
    p->prev_pos = p->pos;
}

static double ground_friction(const physics *ph, const player *p)
{
    int y = (int)floor(p->pos.y - 0.05);
    double best = 0.0;
    const double off[5][2] = {{0, 0},
                              {-PLAYER_HALF_W, -PLAYER_HALF_W},
                              {PLAYER_HALF_W, -PLAYER_HALF_W},
                              {-PLAYER_HALF_W, PLAYER_HALF_W},
                              {PLAYER_HALF_W, PLAYER_HALF_W}};
    for (int i = 0; i < 5; i++) {
        uint8_t id = world_get(ph->w, (int)floor(p->pos.x + off[i][0] * 0.99), y,
                               (int)floor(p->pos.z + off[i][1] * 0.99));
        if (!block_solid(id)) continue;
        double mu = id == B_UNLOADED ? 0.6 : (double)block_get(id)->friction;
        if (i == 0) return mu; /* standing squarely on one block */
        if (mu > best) best = mu;
    }
    return best > 0 ? best : 0.6; /* standing on a falling body */
}

/* Anything solid within 5 cm under the box's footprint? */
static int has_support(const physics *ph, aabb box)
{
    int y = (int)floor(box.min.y - 0.05);
    for (int x = (int)floor(box.min.x + EPS); x <= (int)floor(box.max.x - EPS); x++)
        for (int z = (int)floor(box.min.z + EPS); z <= (int)floor(box.max.z - EPS); z++)
            if (block_solid(world_get(ph->w, x, y, z))) return 1;
    for (int i = 0; i < ph->body_count; i++) {
        const body *b = &ph->bodies[i];
        if (b->pos.x < box.max.x && b->pos.x + 1 > box.min.x && b->pos.z < box.max.z && b->pos.z + 1 > box.min.z &&
            b->pos.y + 1 <= box.min.y + EPS && b->pos.y + 1 > box.min.y - 0.05)
            return 1;
    }
    return 0;
}

/* Sneaking: shorten a horizontal move until the feet keep some support,
 * so the player can lean over an edge but not walk off it. */
static double edge_guard(const physics *ph, aabb box, int axis, double d)
{
    while (fabs(d) > 1e-4) {
        aabb t = box;
        addc3(&t.min, axis, d);
        addc3(&t.max, axis, d);
        if (has_support(ph, t)) return d;
        d = fabs(d) <= 0.02 ? 0.0 : d - copysign(0.02, d);
    }
    return 0.0;
}

static void player_move(const physics *ph, player *p, double dt)
{
    aabb box = player_box(p);
    int was_ground = p->on_ground;
    double vy0 = p->vel.y;
    double dy = p->vel.y * dt;
    double my = sweep(ph, box, 1, dy, SWEEP_BODIES, -1);
    box.min.y += my;
    box.max.y += my;
    p->on_ground = dy < 0 && my > dy + EPS;
    p->fall_speed = p->on_ground && !was_ground ? -vy0 : 0.0;
    if (my != dy) p->vel.y = 0;
    int guard = p->sneaking && p->on_ground && !p->flying;
    p->hit_wall = 0;

    double dx = p->vel.x * dt;
    double mx = sweep(ph, box, 0, dx, SWEEP_BODIES, -1);
    if (guard) mx = edge_guard(ph, box, 0, mx);
    box.min.x += mx;
    box.max.x += mx;
    if (mx != dx) {
        p->hit_wall |= fabs(dx - mx) > 1e-3 && !guard;
        p->vel.x = 0;
    }

    double dz = p->vel.z * dt;
    double mz = sweep(ph, box, 2, dz, SWEEP_BODIES, -1);
    if (guard) mz = edge_guard(ph, box, 2, mz);
    box.min.z += mz;
    box.max.z += mz;
    if (mz != dz) {
        p->hit_wall |= fabs(dz - mz) > 1e-3 && !guard;
        p->vel.z = 0;
    }

    p->pos = dv3((box.min.x + box.max.x) * 0.5, box.min.y, (box.min.z + box.max.z) * 0.5);
    p->pos.x = clampd(p->pos.x, -WORLD_LIMIT, WORLD_LIMIT);
    p->pos.z = clampd(p->pos.z, -WORLD_LIMIT, WORLD_LIMIT);
}

/* Getting out of deep water. Nobody jumps out of it: a swimmer puts their
 * hands on the edge and presses up and over, as out of a pool. That works
 * onto an edge up to about a metre above the water, within reach of the
 * arms above the head, with room to stand on top. */
#define LEDGE_MAX 1.05 /* m an edge may stand above the water */
#define ARM_REACH 0.5  /* m the hands reach above the head */
#define PULL_UP 1.2    /* m/s the arms press the body up */
#define PULL_OVER 0.6  /* m/s the body is drawn over the edge */

/* The top of the edge a swimmer heading (dx, dz) can press out onto, or
 * -1 if there is none. */
static double ledge_out(const physics *ph, const player *p, double dx, double dz)
{
    aabb box = player_box(p);
    double feet = box.min.y, ht = box.max.y - box.min.y, hw = (box.max.x - box.min.x) * 0.5;
    /* The water the swimmer is in, or just pulling out of. */
    int cx = (int)floor(p->pos.x), cz = (int)floor(p->pos.z), wy = -1;
    for (int y = (int)floor(feet + ht); y >= (int)floor(feet) - 1 && wy < 0; y--)
        if (y >= 0 && y < WORLD_H && block_fluid(world_get(ph->w, cx, y, cz))) wy = y;
    if (wy < 0) return -1.0;
    double surface = wy + (double)world_fluid_level(ph->w, cx, wy, cz) / FLUID_FULL;
    int ix = (int)floor(p->pos.x + dx * (hw + 0.2)), iz = (int)floor(p->pos.z + dz * (hw + 0.2));
    if (ix == cx && iz == cz) return -1.0;
    double reach = fmin(surface + LEDGE_MAX, feet + ht + ARM_REACH);
    for (int y = (int)floor(feet); y + 1 <= reach && y < WORLD_H; y++) {
        if (y < 0 || !block_solid(world_get(ph->w, ix, y, iz))) continue;
        int room = 1;
        for (int k = 1; k <= (int)ceil(ht) && room; k++)
            room = y + k >= WORLD_H || !block_solid(world_get(ph->w, ix, y + k, iz));
        if (!room) continue;
        return y + 1 > feet + 0.02 ? (double)(y + 1) : -1.0;
    }
    return -1.0;
}

double player_eye(const player *p) { return p->height > 0.0f ? PLAYER_EYE : (double)posture_eye(&p->posture); }

/* m of free space over the feet, up to a standing body's height: the
 * lowest solid block above them anywhere under the body's footprint. */
static double room_at(const physics *ph, double cx, double cz, double feet, double hw)
{
    double room = PLAYER_HEIGHT;
    int x0 = (int)floor(cx - hw + 1e-6), x1 = (int)floor(cx + hw - 1e-6);
    int z0 = (int)floor(cz - hw + 1e-6), z1 = (int)floor(cz + hw - 1e-6);
    for (int y = (int)floor(feet + 0.05); y < feet + PLAYER_HEIGHT; y++)
        for (int x = x0; x <= x1; x++)
            for (int z = z0; z <= z1; z++)
                if (y >= 0 && y < WORLD_H && block_solid(world_get(ph->w, x, y, z)) && (double)y - feet < room)
                    room = fmax((double)y - feet, 0.0);
    return room;
}

static double headroom(const physics *ph, const player *p)
{
    return room_at(ph, p->pos.x, p->pos.z, p->pos.y, p->half_w > 0.0f ? (double)p->half_w : PLAYER_HALF_W);
}

/* A body down on the ground is longer than its box: on hands and knees
 * about 1.2 m from hands to feet, lying about 1.8 m. Probes 0.2 m wide at
 * the head and the feet, along the way the body faces, find the lowest
 * room over either, so it can't crawl or lie into a gap lower than itself. */
#define LENGTH_PROBE 0.6
#define PROBE_HALF_W 0.2

static double length_room_at(const physics *ph, double x, double z, double feet, float facing)
{
    double dx = sin((double)facing) * LENGTH_PROBE, dz = -cos((double)facing) * LENGTH_PROBE;
    return fmin(room_at(ph, x + dx, z + dz, feet, PROBE_HALF_W), room_at(ph, x - dx, z - dz, feet, PROBE_HALF_W));
}

/* Sitting on a ledge, the thighs reach about 0.45 m ahead of the hips and
 * the shins hang from the knees: there has to be a drop there, the block
 * under the seat's level open, with the block at the seat's level open
 * for the thighs. */
#define EDGE_PROBE 0.45

static int edge_at(const physics *ph, double x, double z, double feet, float yaw)
{
    int ix = (int)floor(x + sin((double)yaw) * EDGE_PROBE), iz = (int)floor(z - cos((double)yaw) * EDGE_PROBE);
    int y = (int)floor(feet + 0.05);
    if (y < 1 || y >= WORLD_H) return 0;
    return !block_solid(world_get(ph->w, ix, y - 1, iz)) && !block_solid(world_get(ph->w, ix, y, iz));
}

static void player_step(const physics *ph, player *p, const player_input *in)
{
    const double dt = PHYS_DT;
    if (in->limp) {
        /* The ragdoll's strikes are its own landings: a stale one here would
         * be heard and felt every step until it lets go. */
        p->sprinting = p->sneaking = p->hit_wall = 0;
        p->fall_speed = 0.0;
        return;
    }
    p->prev_pos = p->pos;

    double sy = sin((double)p->yaw), cy = cos((double)p->yaw);
    double fwd = (double)in->forward, side = (double)in->right;
    double fx = fwd * sy + side * cy;
    double fz = -fwd * cy + side * sy;
    double len = hypot(fx, fz);
    if (len > 1.0) {
        fx /= len;
        fz /= len;
        len = 1.0;
    }

    if (p->flying) {
        p->sneaking = 0;
        p->posture = (posture){0};
        p->sprinting = in->sprint && in->forward > 0.5f;
        double speed = p->sprinting ? 24.0 : 10.0;
        p->vel = dv3(fx * speed, (in->jump - in->descend) * speed, fz * speed);
        if (mode_noclip(p->mode)) {
            /* A spectator passes through everything, but stays in the world. */
            p->on_ground = 0;
            p->pos = dv3_add(p->pos, dv3_scale(p->vel, dt));
            p->pos.x = clampd(p->pos.x, -WORLD_LIMIT, WORLD_LIMIT);
            p->pos.z = clampd(p->pos.z, -WORLD_LIMIT, WORLD_LIMIT);
            p->pos.y = clampd(p->pos.y, -32.0, WORLD_H + 32.0);
            return;
        }
        player_move(ph, p, dt);
        return;
    }

    double rho_l = 0.0;
    double sub = fluid_fraction(ph->w, player_box(p), &rho_l);
    p->submerged = sub;

    /* Sprinting is a state: it starts from the ground or in water, carries
     * through a jump, and ends when forward is let go, a wall stops the
     * player, or they sneak. */
    int held = 0;       /* down off the feet, or getting down or up: the legs are busy */
    float crawl = 0.0f; /* m/s on hands and knees or the forearms, held */
    if (p->height <= 0.0f) {
        /* A body that drops goes the way it leans: its momentum along the
         * way it faces (1 m/s is a stagger) and its head tipped down. */
        double ahead = p->vel.x * sy - p->vel.z * cy;
        float along = posture_long(p->posture.kind) ? p->posture.facing : p->yaw;
        posture_input pi = {in->sneak && sub <= 0.5,
                            in->pose,
                            p->on_ground && sub <= 0.3,
                            1.0f - (float)clampd((double)in->weak, 0.0, 1.0),
                            (float)headroom(ph, p),
                            (float)length_room_at(ph, p->pos.x, p->pos.z, p->pos.y, along),
                            in->down,
                            p->yaw,
                            (float)clampd(ahead - 0.6 * (double)p->pitch, -1.0, 1.0),
                            hypot(p->vel.x, p->vel.z) > 0.3,
                            p->on_ground && edge_at(ph, p->pos.x, p->pos.z, p->pos.y, p->yaw)};
        posture_step(&p->posture, &pi, (float)dt);
        /* Getting up off the ground the body faces where its head pointed,
         * or sitting up from the back, its feet. */
        const posture *po = &p->posture;
        if (!posture_settled(po) && posture_lying(po->from) && !posture_lying(po->kind)) {
            double turn = po->kind == POSTURE_SIT && po->from == POSTURE_LIE_BACK ? HM_PI : 0.0;
            p->yaw = (float)fmod((double)po->facing + turn, 2.0 * HM_PI);
        }
        held = po->kind != POSTURE_STAND || !posture_settled(po);
        crawl = posture_settled(po) ? posture_speed(po->kind) : 0.0f;
        p->sneaking = !held && p->posture.crouch > 0.5f && sub <= 0.5;
    } else {
        p->sneaking = in->sneak && sub <= 0.5;
    }
    if (held && crawl <= 0.0f) fx = fz = len = 0.0;
    int can_start = p->on_ground || sub > 0.3;
    if (!in->sprint || in->forward <= 0.5f || p->sneaking || held || p->hit_wall) p->sprinting = 0;
    else if (can_start) p->sprinting = 1;

    /* Gravity and Archimedes: a human is slightly less dense than water. */
    p->vel.y -= GRAVITY * dt;
    p->vel.y += GRAVITY * (rho_l / PLAYER_DENSITY) * sub * dt;

    /* Quadratic drag, 0.5 * rho * Cd*A * v^2 / m, integrated implicitly so
     * it stays stable in dense water. */
    const double k_air = 0.5 * 1.225 * 0.5 / PLAYER_MASS;
    const double k_water = 0.5 * rho_l * 0.25 / PLAYER_MASS;
    double k = k_air * (1.0 - sub) + k_water * sub;
    double speed = dv3_len(p->vel);
    p->vel = dv3_scale(p->vel, 1.0 / (1.0 + k * speed * dt));

    /* Locomotion: feet can only push as hard as friction allows. */
    double target = p->sprinting ? SPRINT_SPEED : (p->sneaking ? SNEAK_SPEED : WALK_SPEED);
    if (held) target = (double)crawl;
    double amax = 0.0;
    if (sub > 0.5) {
        target = p->sprinting ? SWIM_SPRINT_SPEED : SWIM_SPEED;
        amax = 3.0;
    } else if (p->on_ground) {
        /* The block table holds sliding friction, which suits a skidding
         * body. A walking foot is planted, not skidding: static friction
         * of a sole is about twice that, more where the tread bites into
         * soil or grass. Above that the legs are the limit, about 1.2 g,
         * which stops a sprint in two strides. Ice stays ice. */
        amax = fmin(FOOT_GRIP * ground_friction(ph, p), LEG_ACCEL_G) * GRAVITY;
    } else {
        amax = 0.6; /* a little mid-air body English, nothing more */
    }
    double dvx = fx * target - p->vel.x, dvz = fz * target - p->vel.z;
    double dv = hypot(dvx, dvz), maxdv = amax * dt;
    if (dv > maxdv) {
        dvx *= maxdv / dv;
        dvz *= maxdv / dv;
    }
    if (!p->on_ground && sub <= 0.5 && len < 1e-3) dvx = dvz = 0; /* keep momentum */
    p->vel.x += dvx;
    p->vel.z += dvz;

    if (in->jump && !held) {
        if (sub > 0.3) {
            p->vel.y += 14.0 * dt; /* swim stroke */
            if (p->vel.y > 2.0) p->vel.y = 2.0;
        } else if (p->on_ground) {
            p->vel.y = sqrt(2.0 * GRAVITY * 1.15); /* just clears one block */
            p->on_ground = 0;
        }
        if (len > 0.5 && !p->on_ground && ledge_out(ph, p, fx / len, fz / len) > 0.0) {
            p->vel.y = fmax(p->vel.y, PULL_UP);
            p->vel.x = fx / len * PULL_OVER;
            p->vel.z = fz / len * PULL_OVER;
        }
    }

    /* A long body moves only where its head and feet have room: never
     * into less than it has where it is. */
    double x0 = p->pos.x, z0 = p->pos.z;
    player_move(ph, p, dt);
    if (p->height <= 0.0f && posture_long(p->posture.kind) && (p->pos.x != x0 || p->pos.z != z0)) {
        double need = (double)posture_height(&p->posture) - 0.02;
        double now = length_room_at(ph, p->pos.x, p->pos.z, p->pos.y, p->posture.facing);
        if (now < need && now < length_room_at(ph, x0, z0, p->pos.y, p->posture.facing)) {
            p->pos.x = x0;
            p->pos.z = z0;
            p->vel.x = p->vel.z = 0.0;
            p->hit_wall = 1;
        }
    }
}

/* --------------------------------------------------------------- bodies */

static void spawn_body(physics *ph, int x, int y, int z, uint8_t id)
{
    body *b = &ph->bodies[ph->body_count++];
    memset(b, 0, sizeof *b);
    b->pos = dv3(x, y, z);
    b->prev_pos = b->pos;
    b->block = id;
    b->rot[3] = 1.0f;
}

/* Returns 1 if the body is finished (placed or destroyed). */
static int solidify(physics *ph, const body *b)
{
    world *w = ph->w;
    int x = (int)floor(b->pos.x + 0.5), y = (int)floor(b->pos.y + 0.5), z = (int)floor(b->pos.z + 0.5);
    for (int t = 0; t < 3; t++, y++) {
        if (y >= WORLD_H) return 1;
        uint8_t id = world_get(w, x, y, z);
        if (id != B_AIR && !block_fluid(id)) continue;
        aabb cell = {dv3(x, y, z), dv3(x + 1, y + 1, z + 1)};
        /* Never inside the player, flying or not; and only where it will
         * stay put, or the structural check would knock it loose again. A
         * body resting on the player just rests until they move. */
        for (int k = 0; k < ph->pl_count; k++)
            if (!mode_noclip(ph->pls[k]->mode) && boxes_overlap(cell, player_box(ph->pls[k]))) return 0;
        if (!supported_below(w, x, y, z, b->block)) return 0;
        int displaced = world_fluid_level(w, x, y, z);
        world_set(w, x, y, z, b->block, b->meta);
        fluid_displace(w, x, y, z, id, displaced, 0);
        return 1;
    }
    return 1; /* no room: crushed to rubble */
}

/* A body ran into the player: report it for the health model. Slow
 * contacts (a block resting on the player's head) are not blows. */
static void record_hit(physics *ph, int who, const body *b, aabb box, int axis)
{
    const player *pl = ph->pls[who];
    player_contact *c = &ph->contact[who];
    double rel = fabs(getc3(b->vel, axis) - getc3(pl->vel, axis));
    if (rel < 1.0 || c->hit_count >= MAX_PLAYER_HITS) return;
    double height = axis == 1 ? (getc3(b->vel, 1) < 0 ? 1.0 : 0.0)
                              : ((box.min.y + box.max.y) * 0.5 - pl->pos.y) / PLAYER_HEIGHT;
    player_hit *k = &c->hits[c->hit_count++];
    k->mass = block_get(b->block)->density; /* one cubic metre */
    k->speed = (float)rel;
    k->height = (float)clampd(height, 0.0, 1.0);
    k->block = b->block;
}

/* Impacts. A landing bounces only when it is hard, above 2.5 m/s (a drop
 * of 32 cm), and would throw the block up faster than 1 m/s (5 cm); a
 * gentler one thuds down and sets, as a real block does. The rebound is
 * the impact speed times the material's restitution (block.c), at most
 * three times, so even lively timber comes to rest within a second. */
#define BOUNCE_MIN_SPEED 2.5
#define BOUNCE_MIN_UP 1.0
#define MAX_BOUNCES 3
/* Glass and ice break above 5 m/s, a drop of about 1.3 m (v^2 / 2g) or
 * 12.5 J/kg: a pane or a slab of ice dropped from chest height onto hard
 * ground breaks, from knee height it usually survives. */
#define SHATTER_SPEED 5.0
/* Horizontal speed below which a sliding body has stopped and may set. */
#define SLIDE_STOP 0.05
/* A 75 kg person shoved to 5 m/s has taken a 375 N s blow, already a
 * violent one; the rest of a heavy block's momentum goes into crushing,
 * which health_struck() models from mass and speed. Staying under the
 * 6 m/s at which survival.c counts running into a wall keeps one blow
 * from being counted twice. */
#define KNOCK_MAX 5.0
/* Entering water faster than this throws up spray. */
#define SPLASH_SPEED 3.0
/* A block resting with its centre past a ledge pivots on the edge. With
 * I = (2/3) m a^2 about an edge (a = 1 m), gravity acting at an overhang s
 * gives an angular acceleration of 1.5 g s, and the centre, h = 0.5 m above
 * the pivot, moves outward at s' = h theta': s'' = 1.5 g h s, so the
 * overhang grows as exp(t sqrt(1.5 g h)), 2.7 per second. */
#define TIP_RATE 2.7
#define TIP_MIN_OVERHANG 0.05 /* m; a block balanced on the edge still goes */

static float hash_unit(uint32_t h) { return (float)(h >> 8) / 16777216.0f; }

/* Deterministic per body and step: from the cell it is in and the step. */
static uint32_t body_hash(const physics *ph, const body *b, uint32_t salt)
{
    ipos c = {(int)floor(b->pos.x + 0.5), (int)floor(b->pos.y + 0.5), (int)floor(b->pos.z + 0.5)};
    return hash_u32(ipos_hash(c) ^ (uint32_t)ph->step_count * 2654435761u ^ salt * 0x85EBCA77u);
}

/* Adds spin about the horizontal axis that rolls the block's top toward
 * (dx, dz): omega x up = (dx, 0, dz) gives omega = (dz, 0, -dx). */
static void add_roll(body *b, double dx, double dz, double rate)
{
    double l = hypot(dx, dz);
    if (l < 1e-9) return;
    b->spin[0] += (float)(dz / l * rate);
    b->spin[2] += (float)(-dx / l * rate);
}

/* A block a collapse lets go of tips away from where its support was:
 * about the horizontal axis across the direction from the check's centre,
 * at 1 rad/s next to it rising to 3 rad/s 8 blocks out (the far end of a
 * failing arm swings fastest). One right above the centre drops almost
 * straight, with a slight wobble. */
static void collapse_spin(body *b, int dx, int dz)
{
    ipos c = {(int)b->pos.x, (int)b->pos.y, (int)b->pos.z};
    uint32_t h = hash_u32(ipos_hash(c));
    double u = (double)hash_unit(h), dist = hypot(dx, dz);
    if (dist < 0.5) {
        double a = u * 2.0 * HM_PI;
        add_roll(b, cos(a), sin(a), 0.3);
        return;
    }
    add_roll(b, dx, dz, 1.0 + 1.8 * clampd((dist - 1.0) / 7.0, 0.0, 1.0) + 0.2 * u);
}

/* Throws a landed body back up at impact * e. A real block never lands
 * perfectly flat, so part of the rebound goes sideways (5-20 % of it, in a
 * hashed direction) and the off-centre impulse sets it spinning: omega =
 * J r / I with J = m v (1 + e), I = m a^2 / 6 for a 1 m cube and the
 * contact about r = 3 cm off the centre line. */
static void bounce(const physics *ph, body *b, double impact, double e)
{
    double up = impact * e;
    uint32_t h = body_hash(ph, b, b->bounces);
    double ang = (double)hash_unit(h) * 2.0 * HM_PI;
    double side = up * (0.05 + 0.15 * (double)hash_unit(hash_u32(h)));
    b->vel.y = up;
    b->vel.x += side * cos(ang);
    b->vel.z += side * sin(ang);
    add_roll(b, cos(ang), sin(ang), 6.0 * 0.03 * (1.0 + e) * impact);
    b->bounces++;
}

static void record_shatter(physics *ph, const body *b)
{
    if (ph->shatter_count >= MAX_SHATTERS) return;
    ph->shatter_pos[ph->shatter_count] = (ipos){(int)floor(b->pos.x + 0.5), (int)floor(b->pos.y + 0.5),
                                                (int)floor(b->pos.z + 0.5)};
    ph->shatter_block[ph->shatter_count++] = b->block;
}

/* A box that was dry at the start of the step and is wet now crossed a
 * water surface; going down fast, that is a splash at the surface. */
static void check_splash(physics *ph, aabb before, aabb after)
{
    double v = (before.min.y - after.min.y) / PHYS_DT;
    if (v < SPLASH_SPEED || ph->splash_count >= MAX_SPLASHES) return;
    double h = after.max.y - after.min.y;
    double rho_l = 0.0;
    if (fluid_fraction(ph->w, before, &rho_l) * h > 1e-3) return;
    double wet = fluid_fraction(ph->w, after, &rho_l) * h;
    if (wet <= 0.0) return;
    ph->splash_pos[ph->splash_count] = dv3((after.min.x + after.max.x) * 0.5, after.min.y + wet,
                                           (after.min.z + after.max.z) * 0.5);
    ph->splash_speed[ph->splash_count++] = (float)v;
}

/* A body ran into the player along `axis`. A blow (1 m/s or more) is
 * reported and shoves the player as a perfectly inelastic collision would:
 * they gain m_b v_rel / (m_p + m_b), at most KNOCK_MAX, and the body loses
 * the matching momentum. Standing on the ground the player cannot be
 * driven down; the ground takes that. A body still closing afterwards (the
 * shove was capped, or the ground took it) stops against the player.
 * Slower contacts are a block leaning or lying on them; one lying on top
 * adds its weight to pinned_mass. Returns 1 if a brittle body broke. */
static int strike_player(physics *ph, int who, body *b, aabb box, int axis)
{
    player *pl = ph->pls[who];
    player_contact *c = &ph->contact[who];
    double vb = getc3(b->vel, axis), vp = getc3(pl->vel, axis), rel = vb - vp;
    double mb = (double)block_get(b->block)->density; /* one cubic metre */
    if (fabs(rel) < 1.0) {
        if (axis == 1 && vb < 0.0 && vb > -1.0) {
            double at = clampd((box.min.y - pl->pos.y) / PLAYER_HEIGHT, 0.0, 1.0);
            double m0 = (double)c->pinned_mass;
            c->pinned_height = (float)(((double)c->pinned_height * m0 + at * mb) / (m0 + mb));
            c->pinned_mass = (float)(m0 + mb);
        }
        setc3(&b->vel, axis, 0.0);
        return 0;
    }
    record_hit(ph, who, b, box, axis);
    double dv = mb * rel / (PLAYER_MASS + mb);
    if (axis == 1 && dv < 0.0 && pl->on_ground) dv = 0.0;
    dv = clampd(dv, -KNOCK_MAX, KNOCK_MAX);
    addc3(&pl->vel, axis, dv);
    double nb = vb - PLAYER_MASS * dv / mb, np = vp + dv;
    if ((nb - np) * rel > 0.0) nb = np;
    setc3(&b->vel, axis, nb);
    return (block_get(b->block)->flags & BF_BRITTLE) && fabs(rel) > SHATTER_SPEED;
}

/* How far a tipping body's box moves along one axis this step, toward
 * alignment with the cell its centre is over (o is the offset left, at
 * most 0.5 m; the overhang past the edge is 0.5 - |o|). */
static double tip_move(double o)
{
    double s = 0.5 - fabs(o);
    double step = TIP_RATE * (s > TIP_MIN_OVERHANG ? s : TIP_MIN_OVERHANG) * PHYS_DT;
    return fabs(o) < step ? o : copysign(step, o);
}

/* A body resting on the ground slides to a stop at mu g on the block under
 * its centre, or, with its centre past the edge of what holds it, pivots
 * off: the box moves toward the cell its centre is over until it no longer
 * rests on the ledge and drops straight down. That move stays inside cells
 * the box already overlaps, so it cannot enter a block. Returns 1 once it
 * has stopped where it can set. */
static int ground_contact(const physics *ph, body *b)
{
    const double dt = PHYS_DT;
    int x = (int)floor(b->pos.x + 0.5), y = (int)floor(b->pos.y + 0.5), z = (int)floor(b->pos.z + 0.5);
    if (!supported_below(ph->w, x, y, z, b->block)) {
        dvec3 to = dv3(b->pos.x + tip_move(x - b->pos.x), b->pos.y, b->pos.z + tip_move(z - b->pos.z));
        aabb nb = {to, dv3(to.x + 1, to.y + 1, to.z + 1)};
        int blocked = 0;
        for (int k = 0; k < ph->pl_count; k++)
            blocked |= !ph->pls[k]->flying && boxes_overlap(nb, player_box(ph->pls[k]));
        if (!blocked) b->pos = to;
        b->vel.x = b->vel.z = 0.0;
        return 0;
    }
    uint8_t under = world_get(ph->w, x, y - 1, z);
    double mu = under < B_COUNT && block_solid(under) ? (double)block_get(under)->friction : 0.6;
    double hs = hypot(b->vel.x, b->vel.z), dv = mu * GRAVITY * dt;
    double f = hs > dv ? (hs - dv) / hs : 0.0;
    b->vel.x *= f;
    b->vel.z *= f;
    return hs * f < SLIDE_STOP;
}

/* Turns the drawn orientation by the spin, q' = rot(omega dt) q, and
 * renormalizes against float drift. Air barely slows a tumbling block
 * (the aerodynamic torque on a 1 m cube at 3 rad/s is under 1 N m against
 * a moment of inertia of m/6, tens of kg m^2); water, 800 times denser,
 * does; friction at a contact stops it within a fraction of a second.
 * Only the drawing turns: the collision box stays axis-aligned, and a body
 * that sets simply stops being drawn. */
static void spin_step(body *b, int contact, double sub)
{
    const float dt = (float)PHYS_DT;
    float rate = contact ? 8.0f : 0.1f + 3.0f * (float)sub;
    float k = 1.0f / (1.0f + rate * dt);
    for (int a = 0; a < 3; a++) b->spin[a] *= k;
    float w = sqrtf(b->spin[0] * b->spin[0] + b->spin[1] * b->spin[1] + b->spin[2] * b->spin[2]);
    if (w < 1e-4f) return;
    quat q = {b->rot[0], b->rot[1], b->rot[2], b->rot[3]};
    q = quat_norm(quat_mul(quat_axis(b->spin[0], b->spin[1], b->spin[2], w * dt), q));
    b->rot[0] = q.x;
    b->rot[1] = q.y;
    b->rot[2] = q.z;
    b->rot[3] = q.w;
}

static void bodies_step(physics *ph)
{
    const double dt = PHYS_DT;
    for (int i = 0; i < ph->body_count; i++) {
        body *b = &ph->bodies[i];
        b->prev_pos = b->pos;
        int bx = (int)floor(b->pos.x + 0.5), bz = (int)floor(b->pos.z + 0.5);
        if (!world_column(ph->w, chunk_of(bx), chunk_of(bz))) {
            /* Its terrain streamed out: nothing sensible to simulate. */
            ph->bodies[i--] = ph->bodies[--ph->body_count];
            continue;
        }
        const block_def *def = block_get(b->block);
        double rho = (double)def->density;
        aabb box = {b->pos, dv3(b->pos.x + 1, b->pos.y + 1, b->pos.z + 1)};
        const aabb start = box;
        double rho_l = 0.0;
        double sub = fluid_fraction(ph->w, box, &rho_l);

        b->vel.y -= GRAVITY * dt;
        b->vel.y += GRAVITY * (rho_l / rho) * sub * dt;
        /* Cube face-on: Cd ~1.05, A = 1 m^2, m = rho * 1 m^3. */
        double k = 0.5 * 1.05 * (1.225 * (1.0 - sub) + rho_l * sub) / rho;
        double speed = dv3_len(b->vel);
        /* Quadratic drag fades at low speed; a floating block also sheds
         * energy into the waves it makes, so it settles in seconds. */
        b->vel = dv3_scale(b->vel, 1.0 / (1.0 + (k * speed + 2.0 * sub) * dt));

        int landed = 0, contact = 0, shatter = 0;
        double impact = 0.0; /* downward speed the ground stopped */
        for (int axis = 0; axis < 3; axis++) {
            double d = getc3(b->vel, axis) * dt;
            if (d == 0.0) continue;
            /* The world first, then whichever player is in the way. */
            double mw = sweep(ph, box, axis, d, 0, i), m = mw;
            int who = -1;
            for (int q = 0; q < ph->pl_count; q++) {
                if (ph->pls[q]->flying) continue;
                double mq = clip_against(box, player_box(ph->pls[q]), axis, m);
                if (fabs(mq) < fabs(m)) {
                    m = mq;
                    who = q;
                }
            }
            if (m != d) {
                contact = 1;
                if (who >= 0) {
                    shatter |= strike_player(ph, who, b, box, axis); /* a player stopped it */
                } else {
                    /* The world stopped it: a landing, or a wall. */
                    double v = fabs(getc3(b->vel, axis));
                    if (axis == 1 && d < 0) {
                        landed = 1;
                        impact = v;
                    }
                    if ((def->flags & BF_BRITTLE) && v > SHATTER_SPEED) shatter = 1;
                    setc3(&b->vel, axis, 0.0);
                }
            }
            addc3(&box.min, axis, m);
            addc3(&box.max, axis, m);
        }
        b->pos = box.min;

        if (shatter) {
            /* Broken to shards: nothing is left to set. */
            record_shatter(ph, b);
            ph->bodies[i--] = ph->bodies[--ph->body_count];
            continue;
        }
        check_splash(ph, start, box);

        int settled = 0, bounced = 0;
        if (landed && impact > 1.0 && ph->thud_count < MAX_SPLASHES) {
            ph->thud_pos[ph->thud_count] = dv3(box.min.x + 0.5, box.min.y, box.min.z + 0.5);
            ph->thud_speed[ph->thud_count] = (float)impact;
            ph->thud_block[ph->thud_count++] = b->block;
        }
        if (landed) {
            double e = (double)def->restitution;
            if (impact > BOUNCE_MIN_SPEED && impact * e > BOUNCE_MIN_UP && b->bounces < MAX_BOUNCES) {
                bounce(ph, b, impact, e);
                bounced = 1;
            } else {
                settled = ground_contact(ph, b);
            }
        }
        spin_step(b, contact && !bounced, sub);

        if (dv3_len(b->vel) < 0.05) b->rest_time += (float)dt;
        else b->rest_time = 0.0f;

        if ((settled || b->rest_time > 1.0f) && solidify(ph, b)) { ph->bodies[i--] = ph->bodies[--ph->body_count]; }
    }
}

/* Puts a body back into the world where it would have come to rest:
 * straight down onto support, then up to the first free cell. */
static void settle_body(physics *ph, const body *b)
{
    world *w = ph->w;
    int x = (int)floor(b->pos.x + 0.5), z = (int)floor(b->pos.z + 0.5);
    int y = (int)floor(b->pos.y + 0.5);
    y = y < 0 ? 0 : (y >= WORLD_H ? WORLD_H - 1 : y);
    while (y > 0 && is_free(world_get(w, x, y, z)) && !supported_below(w, x, y, z, b->block)) y--;
    while (y < WORLD_H && !is_free(world_get(w, x, y, z))) y++;
    if (y < WORLD_H) world_set(w, x, y, z, b->block, b->meta);
}

void physics_settle_bodies(physics *ph, const column *only)
{
    ph->suppress_struct++;
    for (int i = 0; i < ph->body_count; i++) {
        const body *b = &ph->bodies[i];
        int bx = (int)floor(b->pos.x + 0.5), bz = (int)floor(b->pos.z + 0.5);
        if (only && (chunk_of(bx) != only->cx || chunk_of(bz) != only->cz)) continue;
        settle_body(ph, b);
        ph->bodies[i--] = ph->bodies[--ph->body_count];
    }
    ph->suppress_struct--;
}

void physics_on_column_unload(void *user, const column *c) { physics_settle_bodies(user, c); }

/* ---------------------------------------------------------------- items */

static double item_density(item_id id)
{
    return item_is_block(id) ? (double)block_get((uint8_t)id)->density : (double)item_get(id)->density;
}

static double item_restitution(item_id id)
{
    if (!item_is_block(id)) return 0.3;
    return (double)block_get((uint8_t)id)->restitution;
}

int physics_drop_item(physics *ph, dvec3 pos, dvec3 vel, item_id id, int count, float delay)
{
    if (!item_valid(id) || count <= 0) return 1;
    return physics_drop_stack(ph, pos, vel, (item_stack){id, (uint8_t)(count > 255 ? 255 : count), 0}, delay);
}

int physics_drop_stack(physics *ph, dvec3 pos, dvec3 vel, item_stack s, float delay)
{
    item_id id = s.id;
    int count = s.count;
    if (!item_valid(id) || count <= 0) return 1;
    if (ph->item_count >= MAX_ITEMS) return 0;
    item_ent *it = &ph->items[ph->item_count++];
    memset(it, 0, sizeof *it);
    it->pos = it->prev_pos = pos;
    it->vel = vel;
    it->id = id;
    it->count = (uint8_t)count;
    it->wear = s.wear;
    it->delay = delay;
    it->spin = (float)(hash_u32((uint32_t)ph->step_count * 2654435761u + (uint32_t)ph->item_count) % 628u) * 0.01f;
    return 1;
}

int physics_pickup(physics *ph, int who, int (*accept)(void *user, item_stack s), void *user)
{
    int done = 0;
    for (int i = 0; i < ph->item_count; i++) {
        item_ent *it = &ph->items[i];
        if (it->touching != who + 1) continue;
        int took = accept(user, (item_stack){it->id, it->count, it->wear});
        if (took >= it->count) {
            ph->items[i--] = ph->items[--ph->item_count];
            done++;
        } else if (took > 0) {
            it->count = (uint8_t)(it->count - took);
        }
    }
    return done;
}

/* Identical stacks lying together become one, up to the stack size. */
static void items_merge(physics *ph)
{
    for (int i = 0; i < ph->item_count; i++) {
        item_ent *a = &ph->items[i];
        int ms = item_get(a->id)->stack;
        for (int j = i + 1; j < ph->item_count && a->count < ms; j++) {
            item_ent *b = &ph->items[j];
            if (b->id != a->id) continue;
            dvec3 d = dv3(b->pos.x - a->pos.x, b->pos.y - a->pos.y, b->pos.z - a->pos.z);
            if (dv3_len(d) > 0.6) continue;
            int t = ms - a->count < b->count ? ms - a->count : b->count;
            a->count = (uint8_t)(a->count + t);
            b->count = (uint8_t)(b->count - t);
            if (a->age > b->age) a->age = b->age; /* the fresher lifetime wins */
            if (!b->count) ph->items[j--] = ph->items[--ph->item_count];
        }
    }
}

static void items_step(physics *ph)
{
    const double dt = PHYS_DT;
    const world *w = ph->w;
    for (int i = 0; i < ph->item_count; i++) {
        item_ent *it = &ph->items[i];
        it->prev_pos = it->pos;
        it->age += (float)dt;
        it->touching = 0;
        int ix = (int)floor(it->pos.x), iy = (int)floor(it->pos.y), iz = (int)floor(it->pos.z);
        if (it->age > ITEM_LIFETIME) {
            ph->items[i--] = ph->items[--ph->item_count];
            continue;
        }
        /* Its column streamed out (the player respawned far away): keep it
         * where it is until the column is back, within its lifetime. This
         * comes before the solid check, which unloaded terrain would pass. */
        if (!world_column(w, chunk_of(ix), chunk_of(iz))) {
            it->vel = dv3(0, 0, 0);
            it->prev_pos = it->pos;
            continue;
        }
        /* A block placed over an item pushes it out of the top. */
        if (block_solid(world_get(w, ix, iy, iz))) {
            it->pos.y = iy + 1 + ITEM_HALF;
            it->vel = dv3(0, 0, 0);
            continue;
        }
        aabb box = {dv3(it->pos.x - ITEM_HALF, it->pos.y - ITEM_HALF, it->pos.z - ITEM_HALF),
                    dv3(it->pos.x + ITEM_HALF, it->pos.y + ITEM_HALF, it->pos.z + ITEM_HALF)};
        double rho_l = 0.0;
        double sub = fluid_fraction(w, box, &rho_l), rho = item_density(it->id);

        it->vel.y -= GRAVITY * dt;
        it->vel.y += GRAVITY * (rho_l / rho) * sub * dt;
        /* A 25 cm cube face-on: Cd 1.05, A = 0.0625 m^2, m = rho * 0.0156 m^3;
         * plus wave damping when floating. */
        double k = 2.1 * (1.225 * (1.0 - sub) + rho_l * sub) / rho;
        double speed = dv3_len(it->vel);
        it->vel = dv3_scale(it->vel, 1.0 / (1.0 + (k * speed + 2.0 * sub) * dt));
        it->spin += (float)(dt * (it->on_ground ? 1.2 : 3.0));

        /* The pickup magnet: close items accelerate toward the chest of
         * the nearest player taking them. */
        int near = -1;
        dvec3 to = dv3(0, 0, 0);
        double dist = ITEM_PICKUP_RANGE;
        for (int q = 0; q < ph->pl_count && it->age >= it->delay; q++) {
            const player *pl = ph->pls[q];
            if (!ph->contact[q].magnet) continue;
            dvec3 dq = dv3(pl->pos.x - it->pos.x, pl->pos.y + 0.8 - it->pos.y, pl->pos.z - it->pos.z);
            double lq = dv3_len(dq);
            if (lq < dist) {
                near = q;
                to = dq;
                dist = lq;
            }
        }
        if (near >= 0) {
            if (dist < 0.55) {
                it->touching = (uint8_t)(near + 1);
            } else {
                double a = 30.0 * dt / dist;
                it->vel = dv3_add(it->vel, dv3(to.x * a, to.y * a + GRAVITY * dt, to.z * a));
                double v = dv3_len(it->vel);
                if (v > 8.0) it->vel = dv3_scale(it->vel, 8.0 / v);
            }
        }

        int landed = 0;
        for (int axis = 0; axis < 3; axis++) {
            double d = getc3(it->vel, axis) * dt;
            if (d == 0.0) continue;
            /* Items land on falling blocks only while there are few of those:
             * a big collapse would make every item test every block. */
            double m = sweep(ph, box, axis, d, ph->body_count <= ITEM_BODY_SWEEP_MAX ? SWEEP_BODIES : 0, -1);
            if (m != d) {
                double e = item_restitution(it->id);
                double v = getc3(it->vel, axis);
                if (axis == 1 && v < 0) {
                    landed = 1;
                    setc3(&it->vel, 1, -v > 1.5 ? -v * e : 0.0); /* bounce, or settle */
                } else {
                    setc3(&it->vel, axis, -v * e * 0.5);
                }
            }
            addc3(&box.min, axis, m);
            addc3(&box.max, axis, m);
        }
        it->pos = dv3((box.min.x + box.max.x) * 0.5, (box.min.y + box.max.y) * 0.5, (box.min.z + box.max.z) * 0.5);

        /* Sliding friction on whatever it rests on. */
        uint8_t under = world_get(w, (int)floor(it->pos.x), (int)floor(box.min.y - 0.02), (int)floor(it->pos.z));
        it->on_ground = (uint8_t)(landed || (block_solid(under) && it->vel.y <= 0.0 &&
                                             box.min.y - floor(box.min.y - 0.02) - 1.0 < 0.021));
        if (it->on_ground && !it->touching) {
            double mu = under == B_UNLOADED || !block_solid(under) ? 0.6 : (double)block_get(under)->friction;
            double hs = hypot(it->vel.x, it->vel.z), dv = mu * GRAVITY * dt;
            double f = hs > dv ? (hs - dv) / hs : 0.0;
            it->vel.x *= f;
            it->vel.z *= f;
        }
    }
    if (ph->step_count % 10 == 0) items_merge(ph);
}

/* ------------------------------------------------------------ structure */

static void queue_structure(physics *ph, int x, int y, int z)
{
    if (ph->struct_count >= (int)(sizeof ph->struct_queue / sizeof ph->struct_queue[0])) return;
    int tail = (ph->struct_head + ph->struct_count) % (int)(sizeof ph->struct_queue / sizeof ph->struct_queue[0]);
    ph->struct_queue[tail] = (ipos){x, y, z};
    ph->struct_count++;
}

int physics_check_structure(physics *ph, int x, int y, int z)
{
    const int rad = STRUCT_RADIUS;
    const int x0 = x - rad, z0 = z - rad;
    const int y0 = y - rad < 0 ? 0 : y - rad;
    const int y1 = y + rad >= WORLD_H ? WORLD_H - 1 : y + rad;
    const int ny = y1 - y0 + 1;
    world *w = ph->w;
    int8_t *s = ph->st_s;
    uint8_t *ids = ph->st_id;
    int32_t **bucket = ph->st_bucket;
    int *blen = ph->st_bucket_len;
    int solid = 0;
    for (int i = 0; i <= GROUNDED; i++) blen[i] = 0;

#define RIDX(i, j, k) (((j) * REGION_W + (k)) * REGION_W + (i))
    /* Read the region once, one column lookup per (x, z); every later pass
     * works on this copy. */
    for (int k = 0; k < REGION_W; k++)
        for (int i = 0; i < REGION_W; i++) {
            int wx = x0 + i, wz = z0 + k;
            const column *c = world_column(w, chunk_of(wx), chunk_of(wz));
            const uint8_t *col = c ? &c->blocks[col_index(wx & (CHUNK_W - 1), 0, wz & (CHUNK_W - 1))] : NULL;
            for (int j = 0; j < ny; j++) ids[RIDX(i, j, k)] = col ? col[(y0 + j) * COL_AREA] : B_UNLOADED;
        }

    /* s = -2: not structural, -1: unsupported (so far), >= 0: stability. */
    for (int j = 0; j < ny; j++)
        for (int k = 0; k < REGION_W; k++)
            for (int i = 0; i < REGION_W; i++) {
                int idx = RIDX(i, j, k);
                uint8_t id = ids[idx];
                if (!is_structural(id)) {
                    s[idx] = -2;
                    continue;
                }
                solid++;
                int wy = y0 + j;
                /* Cells on the region boundary are assumed supported: we
                 * cannot see their load path, and a false collapse is far
                 * worse than a missed one. */
                int anchor = id == B_UNLOADED || (block_get(id)->flags & BF_ANCHOR) || wy == 0 || i == 0 ||
                             i == REGION_W - 1 || k == 0 || k == REGION_W - 1 || (j == 0 && y0 > 0) ||
                             (j == ny - 1 && y1 < WORLD_H - 1) ||
                             (j > 0 && floats_on(id, ids[RIDX(i, j - 1, k)])); /* floating */
                if (anchor) {
                    s[idx] = GROUNDED;
                    bucket[GROUNDED][blen[GROUNDED]++] = idx;
                } else {
                    s[idx] = -1;
                }
            }

    /* Bucket queue, strongest first. GROUNDED blocks have an unbroken
     * vertical load path to the ground. A block resting on a grounded block
     * is grounded; resting on anything else it inherits that block's
     * remaining budget. Each sideways or hanging step spends one block of
     * budget, capped by the material's own span. Granular blocks accept
     * only support from directly below. */
    static const int N6[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    for (int lvl = GROUNDED; lvl >= 0; lvl--) {
        while (blen[lvl] > 0) {
            int idx = bucket[lvl][--blen[lvl]];
            if (s[idx] != lvl) continue;
            int i = idx % REGION_W, k = (idx / REGION_W) % REGION_W, j = idx / (REGION_W * REGION_W);
            for (int d = 0; d < 6; d++) {
                int ni = i + N6[d][0], nj = j + N6[d][1], nk = k + N6[d][2];
                if (ni < 0 || ni >= REGION_W || nk < 0 || nk >= REGION_W || nj < 0 || nj >= ny) continue;
                int nidx = RIDX(ni, nj, nk);
                if (s[nidx] < -1) continue;
                uint8_t nid = ids[nidx];
                int sp = span_of(nid), cand = 0;
                int capped = sp < lvl ? sp : lvl;
                if (d == 2) cand = lvl == GROUNDED ? GROUNDED : capped;   /* resting on us */
                else if (nid < B_COUNT && (g_blocks[nid].flags & BF_GRANULAR)) continue;
                else cand = capped - 1;                                   /* cantilever / hanging */
                if (cand > s[nidx]) {
                    s[nidx] = (int8_t)cand;
                    bucket[cand][blen[cand]++] = nidx;
                }
            }
        }
    }

    /* Everything unreached falls, lowest first so the pile stacks. */
    int fell = 0;
    ph->suppress_struct++;
    for (int j = 0; j < ny; j++)
        for (int k = 0; k < REGION_W; k++)
            for (int i = 0; i < REGION_W; i++) {
                if (s[RIDX(i, j, k)] != -1) continue;
                if (ph->body_count >= MAX_BODIES) goto done;
                int wx = x0 + i, wy = y0 + j, wz = z0 + k;
                uint8_t id = ids[RIDX(i, j, k)]; /* only this pass edits, one cell at a time */
                if (id >= B_COUNT) continue;
                spawn_body(ph, wx, wy, wz, id);
                ph->bodies[ph->body_count - 1].meta = world_get_meta(w, wx, wy, wz); /* a campfire keeps its fuel */
                collapse_spin(&ph->bodies[ph->body_count - 1], wx - x, wz - z);
                world_set(w, wx, wy, wz, B_AIR, 0);
                /* Vines hanging from it come down with it. */
                for (int vy = wy - 1; vy > 0 && world_get(w, wx, vy, wz) == B_VINES; vy--)
                    world_set(w, wx, vy, wz, B_AIR, 0);
                fell++;
            }
done:
    ph->suppress_struct--;
#undef RIDX
    /* Out of bodies: check again once some have landed, so the rest of the
     * collapse is not left hanging. */
    if (ph->body_count >= MAX_BODIES) queue_structure(ph, x, y, z);
    if (fell) ph->last_collapse = fell;
    ph->struct_work = ny * REGION_W * REGION_W / 10 + solid + fell;
    return fell;
}

/* 1 if every cell from (x, y, z) down to bedrock is structural. */
static int grounded_column(const world *w, int x, int y, int z)
{
    if (y < 0) return 1;
    const column *c = world_column(w, chunk_of(x), chunk_of(z));
    if (!c) return 1; /* unloaded: treated as an anchor, as in the full check */
    const uint8_t *col = &c->blocks[col_index(x & (CHUNK_W - 1), 0, z & (CHUNK_W - 1))];
    for (int yy = y; yy >= 0; yy--)
        if (!is_structural(col[yy * COL_AREA])) return 0;
    return 1;
}

/* Exact shortcut for a removed block: when nothing structural rests on it
 * and each structural neighbour stands on its own unbroken column, no load
 * path ran only through it, so the full check would find nothing to drop.
 * Skips about a third of surface digs. */
static int removal_is_safe(const world *w, int x, int y, int z)
{
    if (y + 1 < WORLD_H && is_structural(world_get(w, x, y + 1, z))) return 0;
    static const int N5[5][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 0, 1}, {0, 0, -1}, {0, -1, 0}};
    for (int d = 0; d < 5; d++) {
        int nx = x + N5[d][0], ny = y + N5[d][1], nz = z + N5[d][2];
        if (ny < 0 || !is_structural(world_get(w, nx, ny, nz))) continue;
        if (!grounded_column(w, nx, ny, nz)) return 0;
    }
    return 1;
}

void physics_on_block_changed(void *user, int x, int y, int z, uint8_t old_id, uint8_t new_id)
{
    physics *ph = user;
    if (new_id == B_AIR || block_fluid(new_id) || block_fluid(old_id)) fluid_wake(&ph->fl, x, y, z);
    if (ph->suppress_struct) return;
    /* Liquid drained from under a floating block: it may now hang. */
    if (new_id != old_id && floats_on(world_get(ph->w, x, y + 1, z), old_id)) queue_structure(ph, x, y + 1, z);
    int was = is_structural(old_id), is = is_structural(new_id);
    if (was && !is) {
        if (!removal_is_safe(ph->w, x, y, z)) queue_structure(ph, x, y, z);
    } else if (is && !was) {
        /* A block resting on a supported block is always supported (the
         * invariant is that every existing block is), so only sideways or
         * hanging placements need a check. */
        if (!is_structural(world_get(ph->w, x, y - 1, z))) queue_structure(ph, x, y, z);
    }
}

/* ------------------------------------------------------------------ step */

/* The player's own move, and a splash if it went into water fast. */
static void move_player(physics *ph, player *p, const player_input *in)
{
    player_step(ph, p, in);
    aabb now = player_box(p), was = now;
    double dy = p->prev_pos.y - p->pos.y;
    was.min.y += dy;
    was.max.y += dy;
    check_splash(ph, was, now);
}

void physics_move_player(physics *ph, player *p, const player_input *in)
{
    ph->shatter_count = ph->splash_count = ph->thud_count = 0;
    move_player(ph, p, in);
}

void physics_step(physics *ph, player *p, const player_input *in) { physics_step_players(ph, &p, in, 1); }

void physics_step_players(physics *ph, player *const *ps, const player_input *ins, int n)
{
    ph->pl_count = n < PHYS_MAX_PLAYERS ? n : PHYS_MAX_PLAYERS;
    ph->shatter_count = ph->splash_count = ph->thud_count = 0;
    for (int k = 0; k < ph->pl_count; k++) {
        player_contact *c = &ph->contact[k];
        c->hit_count = 0;
        c->pinned_mass = c->pinned_height = 0.0f;
        ph->pls[k] = ps[k];
        move_player(ph, ps[k], &ins[k]);
    }
    bodies_step(ph);
    items_step(ph);

    /* At least one structural check per step, more while the budget allows. */
    for (int work = 0; ph->struct_count > 0 && ph->body_count < MAX_BODIES && work < STRUCT_BUDGET;) {
        ipos q = ph->struct_queue[ph->struct_head];
        ph->struct_head = (ph->struct_head + 1) % (int)(sizeof ph->struct_queue / sizeof ph->struct_queue[0]);
        ph->struct_count--;
        physics_check_structure(ph, q.x, q.y, q.z);
        work += ph->struct_work;
    }

    /* Fluids tick at 10 Hz, but each tick's cells are spread over the
     * steps until the next one instead of landing in a single step. */
    ph->step_count++;
    if (ph->step_count % FLUID_TICK_EVERY == 0)
        fluid_begin_tick(&ph->fl, (uint32_t)(ph->step_count / FLUID_TICK_EVERY));
    fluid_run(&ph->fl, ph->fl.per_step);
}

/* --------------------------------------------------------------- raycast */

ray_hit physics_raycast(const world *w, dvec3 o, vec3 dir, double max_dist)
{
    ray_hit r = {0};
    int x = (int)floor(o.x), y = (int)floor(o.y), z = (int)floor(o.z);
    int px = x, py = y, pz = z;
    double dx = (double)dir.x, dy = (double)dir.y, dz = (double)dir.z;
    int sx = dx > 0 ? 1 : -1, sy = dy > 0 ? 1 : -1, sz = dz > 0 ? 1 : -1;
    double tdx = dx != 0 ? fabs(1.0 / dx) : HUGE_VAL;
    double tdy = dy != 0 ? fabs(1.0 / dy) : HUGE_VAL;
    double tdz = dz != 0 ? fabs(1.0 / dz) : HUGE_VAL;
    double tmx = dx != 0 ? ((dx > 0 ? (x + 1 - o.x) : (o.x - x)) * tdx) : HUGE_VAL;
    double tmy = dy != 0 ? ((dy > 0 ? (y + 1 - o.y) : (o.y - y)) * tdy) : HUGE_VAL;
    double tmz = dz != 0 ? ((dz > 0 ? (z + 1 - o.z) : (o.z - z)) * tdz) : HUGE_VAL;
    double t = 0.0;
    for (int steps = 0; steps < 256 && t <= max_dist; steps++) {
        uint8_t id = world_get(w, x, y, z);
        if (id == B_UNLOADED) return r;
        if (id != B_AIR && !block_fluid(id)) {
            r.hit = 1;
            r.block = (ipos){x, y, z};
            r.before = (ipos){px, py, pz};
            r.id = id;
            return r;
        }
        px = x;
        py = y;
        pz = z;
        if (tmx < tmy && tmx < tmz) {
            x += sx;
            t = tmx;
            tmx += tdx;
        } else if (tmy < tmz) {
            y += sy;
            t = tmy;
            tmy += tdy;
        } else {
            z += sz;
            t = tmz;
            tmz += tdz;
        }
    }
    return r;
}

void physics_fluid_tick(physics *ph) { fluid_tick(&ph->fl, (uint32_t)(ph->step_count / FLUID_TICK_EVERY)); }
