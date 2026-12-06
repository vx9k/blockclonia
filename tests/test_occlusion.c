/* Occlusion culling: which faces of a section see each other, and the
 * search from the camera that skips what terrain hides. */
#include "block.h"
#include "jobs.h"
#include "occlusion.h"
#include "test_util.h"
#include "world.h"

#include <string.h>

static mesh_input *section_of(uint8_t id)
{
    static mesh_input in;
    memset(in.blocks, id, sizeof in.blocks);
    memset(in.meta, 0, sizeof in.meta);
    return &in;
}

/* Every pair but p closed. */
static uint16_t without(uint16_t p) { return (uint16_t)(OCC_ALL_CLOSED & ~(unsigned)p); }

static void put(mesh_input *in, int x, int y, int z, uint8_t id) { in->blocks[mesh_pidx(x, y, z)] = id; }

/* Every pair that includes face f. */
static uint16_t pairs_with(int f)
{
    uint16_t m = 0;
    for (int g = 0; g < 6; g++)
        if (g != f) m |= occ_pair(f, g);
    return m;
}

static void test_occ_pairs(void)
{
    uint16_t all = 0;
    for (int a = 0; a < 6; a++)
        for (int b = a + 1; b < 6; b++) {
            uint16_t p = occ_pair(a, b);
            CHECK(p && !(p & (p - 1)) && !(all & p)); /* one bit each, all different */
            CHECK(occ_pair(b, a) == p);
            all |= p;
        }
    CHECK(all == OCC_ALL_CLOSED);
}

static void test_occ_section(void)
{
    /* Air connects every face; rock none. */
    CHECK(occ_section_closed(section_of(B_AIR)) == 0);
    CHECK(occ_section_closed(section_of(B_STONE)) == OCC_ALL_CLOSED);
    /* A straight tunnel along x joins only its two ends. */
    mesh_input *in = section_of(B_STONE);
    for (int x = 0; x < 16; x++) put(in, x, 8, 8, B_AIR);
    CHECK(occ_section_closed(in) == without(occ_pair(OCC_PX, OCC_NX)));
    /* One that turns up to the top joins +X and +Y. */
    in = section_of(B_STONE);
    for (int x = 8; x < 16; x++) put(in, x, 8, 8, B_AIR);
    for (int y = 8; y < 16; y++) put(in, 8, y, 8, B_AIR);
    CHECK(occ_section_closed(in) == without(occ_pair(OCC_PX, OCC_PY)));
    /* Two tunnels that never meet join nothing across. */
    in = section_of(B_STONE);
    for (int x = 0; x < 8; x++) put(in, x, 4, 4, B_AIR);
    for (int z = 8; z < 16; z++) put(in, 12, 12, z, B_AIR);
    CHECK(occ_section_closed(in) == OCC_ALL_CLOSED);
    /* A cave sealed inside sees no face. */
    in = section_of(B_STONE);
    for (int i = 4; i < 12; i++) put(in, i, 7, 7, B_AIR);
    CHECK(occ_section_closed(in) == OCC_ALL_CLOSED);
    /* Leaves and glass are seen through. */
    CHECK(occ_section_closed(section_of(B_LEAVES)) == 0 && occ_section_closed(section_of(B_GLASS)) == 0);
    /* Flat ground in the lower half: the air above joins every face but the
     * floor. */
    in = section_of(B_AIR);
    for (int y = 0; y < 8; y++)
        for (int z = 0; z < 16; z++)
            for (int x = 0; x < 16; x++) put(in, x, y, z, B_DIRT);
    CHECK(occ_section_closed(in) == pairs_with(OCC_NY));
}

/* A test world of sections for the search: each holds its closed pairs,
 * and the view is a half-space. */
#define TR 6
#define TS 4
typedef struct {
    uint16_t closed[2 * TR + 1][2 * TR + 1][TS];
    int min_dx; /* the view sees dx >= min_dx */
} occ_world;

static uint16_t tw_closed(const void *user, int dx, int dz, int sy)
{
    const occ_world *w = user;
    return w->closed[dz + TR][dx + TR][sy];
}

static int tw_inside(const void *user, int dx, int dz, int sy)
{
    (void)dz;
    (void)sy;
    const occ_world *w = user;
    return dx >= w->min_dx;
}

static int reached_count(const occ_search *s)
{
    int n = 0;
    for (int dz = -TR; dz <= TR; dz++)
        for (int dx = -TR; dx <= TR; dx++)
            for (int sy = 0; sy < TS; sy++) n += occ_reached(s, dx, dz, sy);
    return n;
}

static void test_occ_search(void)
{
    static occ_world w;
    memset(&w, 0, sizeof w);
    w.min_dx = -TR;
    occ_search s = {0};
    /* Open everywhere: every section within the radius, and none past it. */
    occ_run(&s, TR, TS, 1, tw_closed, tw_inside, &w);
    int disc = 0;
    for (int dz = -TR; dz <= TR; dz++)
        for (int dx = -TR; dx <= TR; dx++) disc += dx * dx + dz * dz <= TR * TR;
    CHECK(reached_count(&s) == disc * TS);
    CHECK(!occ_reached(&s, TR, TR, 0) && !occ_reached(&s, 0, 0, TS) && !occ_reached(&s, 99, 0, 0));
    /* A wall of rock across x = 2: drawn (its face shows), but nothing past
     * it, and every other way round is closed too. */
    for (int dz = -TR; dz <= TR; dz++)
        for (int sy = 0; sy < TS; sy++) w.closed[dz + TR][2 + TR][sy] = OCC_ALL_CLOSED;
    occ_run(&s, TR, TS, 1, tw_closed, tw_inside, &w);
    CHECK(occ_reached(&s, 2, 0, 1) && occ_reached(&s, 1, 3, 0) && occ_reached(&s, -4, 0, 3));
    for (int dz = -TR; dz <= TR; dz++)
        for (int sy = 0; sy < TS; sy++) CHECK(!occ_reached(&s, 3, dz, sy));
    /* The camera's own section is left whatever it holds. */
    w.closed[TR][TR][1] = OCC_ALL_CLOSED;
    occ_run(&s, TR, TS, 1, tw_closed, tw_inside, &w);
    CHECK(occ_reached(&s, 1, 0, 1) && occ_reached(&s, -1, 0, 1));
    w.closed[TR][TR][1] = 0;
    /* A tunnel through the wall: +X to -X at (2, 0, 1) lets the search
     * through to the far side. */
    w.closed[TR][2 + TR][1] = without(occ_pair(OCC_PX, OCC_NX));
    occ_run(&s, TR, TS, 1, tw_closed, tw_inside, &w);
    CHECK(occ_reached(&s, 3, 0, 1) && occ_reached(&s, 5, 2, 3));
    /* ... but one that turns up joins faces that do not help. */
    w.closed[TR][2 + TR][1] = without(occ_pair(OCC_NX, OCC_PY));
    occ_run(&s, TR, TS, 1, tw_closed, tw_inside, &w);
    CHECK(!occ_reached(&s, 3, 0, 1)); /* the old marks are gone */
    /* Only what is in view: a camera looking along +x reaches nothing
     * behind it, even with the wall gone. */
    memset(w.closed, 0, sizeof w.closed);
    w.min_dx = 0;
    occ_run(&s, TR, TS, 1, tw_closed, tw_inside, &w);
    CHECK(!occ_reached(&s, -1, 0, 1) && occ_reached(&s, 4, -3, 0));
    /* It never turns back toward the camera. From the top section, the
     * only way through a wall at x = -1 is a tunnel at the bottom: down,
     * through, and on, but not up again on the far side. */
    w.min_dx = -TR;
    for (int dz = -TR; dz <= TR; dz++)
        for (int sy = 0; sy < TS; sy++) w.closed[dz + TR][TR - 1][sy] = OCC_ALL_CLOSED;
    w.closed[TR][TR - 1][0] = without(occ_pair(OCC_PX, OCC_NX));
    occ_run(&s, TR, TS, TS - 1, tw_closed, tw_inside, &w);
    CHECK(occ_reached(&s, -2, 0, 0) && occ_reached(&s, -4, 1, 0));
    CHECK(!occ_reached(&s, -2, 0, 1) && !occ_reached(&s, -2, 0, TS - 1));
    /* A bigger radius after a smaller one starts afresh. */
    occ_run(&s, 2, TS, 0, tw_closed, tw_inside, &w);
    CHECK(occ_reached(&s, 2, 0, 0) && !occ_reached(&s, 3, 0, 0));
    occ_free(&s);
    CHECK(!occ_reached(&s, 0, 0, 0));
}

static int take_mesh(void *user, column *c, int sy, const uint32_t *verts, const mesh_counts *mc, const mesh_extra *x)
{
    (void)user;
    (void)verts;
    (void)mc;
    (void)x;
    c->mesh[sy].vtx_capacity = 1;
    return 1;
}

/* The world keeps each meshed section's closed pairs, from its blocks. */
static void test_occ_world(void)
{
    jobs *js = jobs_create(0);
    world w = {0};
    world_init(&w, 1, 2, js, NULL);
    w.generator = test_flat_gen;
    w.on_mesh_ready = take_mesh;
    for (int i = 0; i < 400; i++) {
        world_update(&w, 0.5, 60.0, 0.5);
        world_schedule(&w);
        jobs_poll(js, -1);
    }
    const column *c = world_column(&w, 0, 0);
    CHECK(c && GROUND < SECTION_H && c->mesh[0].vtx_capacity);
    /* The ground's section: the air over the grass joins every face but the
     * floor; the open sky above joins them all. */
    CHECK(c && c->mesh[0].occ_closed == pairs_with(OCC_NY) && c->mesh[1].occ_closed == 0);
    world_destroy(&w);
    jobs_destroy(js);
}

void test_occlusion_all(void)
{
    test_occ_pairs();
    test_occ_section();
    test_occ_search();
    test_occ_world();
}
