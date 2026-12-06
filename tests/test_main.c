/* Unit tests for the engine core (no GPU, no window). */
#include "ambi_decode.h"
#include "bloom.h"
#include "camera.h"
#include "debug.h"
#include "fx.h"
#include "gpupool.h"
#include "health.h"
#include "hud.h"
#include "interact.h"
#include "inventory.h"
#include "jobs.h"
#include "mem.h"
#include "menu.h"
#include "mesher.h"
#include "os.h"
#include "palette.h"
#include "physics.h"
#include "save.h"
#include "settings.h"
#include "shadow.h"
#include "survival.h"
#include "sysinfo.h"
#include "test_util.h"
#include "ui.h"
#include "world.h"
#include "worldgen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* --------------------------------------------------------------- tests */

static void test_gpupool(void)
{
    gpupool p = {0};
    gpupool_init(&p, 1024, 64);
    uint32_t got = 0;
    uint32_t a = gpupool_alloc(&p, 10, &got);
    CHECK(a == 0 && got == 64);
    uint32_t b = gpupool_alloc(&p, 100, &got);
    CHECK(b == 64 && got == 128);
    uint32_t c = gpupool_alloc(&p, 64, &got);
    CHECK(c == 192);
    gpupool_free(&p, b, 128);
    CHECK(gpupool_alloc(&p, 2000, NULL) == GPUPOOL_FAIL);
    uint32_t d = gpupool_alloc(&p, 128, &got);
    CHECK(d == 64); /* first fit reuses the hole */
    gpupool_free(&p, a, 64);
    gpupool_free(&p, d, 128);
    gpupool_free(&p, c, 64);
    CHECK(p.count == 1 && p.free[0].len == 1024 && p.used == 0); /* fully coalesced */
    gpupool_destroy(&p);
}

/* The vertex pool gives memory back only once more than half of it idles,
 * and never below what the render radius keeps. */
static void test_gpupool_shrink(void)
{
    /* Busy enough, or at the radius's size: keep every block. */
    const uint32_t t1[2] = {1000, 1000}, u1[2] = {600, 300};
    gpupool_plan p = gpupool_plan_shrink(t1, u1, 2, 500);
    CHECK(p.evacuate == -1 && p.add == 0);
    const uint32_t u0[2] = {0, 0};
    p = gpupool_plan_shrink(t1, u0, 2, 1000);
    CHECK(p.evacuate == -1);
    /* Mostly idle: empty the block cheapest to move, if the rest holds
     * what is left with a quarter of headroom. */
    const uint32_t t2[3] = {1000, 1000, 1000}, u2[3] = {200, 50, 100};
    p = gpupool_plan_shrink(t2, u2, 3, 100);
    CHECK(p.evacuate == 1 && p.add == 0);
    /* A tie goes to the bigger block, and gaps are skipped. */
    const uint32_t t3[4] = {500, 0, 2000, 500}, u3[4] = {10, 0, 10, 10};
    p = gpupool_plan_shrink(t3, u3, 4, 100);
    CHECK(p.evacuate == 2 && p.add == 0);
    /* The others cannot take the cheapest block's meshes: pick one they can. */
    const uint32_t t4[3] = {3000, 600, 600}, u4[3] = {0, 500, 500};
    p = gpupool_plan_shrink(t4, u4, 3, 100);
    CHECK(p.evacuate == 1 && p.add == 0);
    /* One big block after the render distance fell: move into a new block
     * sized for what is held, plus headroom, and give the big one back. */
    const uint32_t t5[1] = {40000}, u5[1] = {4000};
    p = gpupool_plan_shrink(t5, u5, 1, 2000);
    CHECK(p.evacuate == 0 && p.add == 5000);
    /* ... or for the radius, when that is more. */
    p = gpupool_plan_shrink(t5, u5, 1, 8000);
    CHECK(p.evacuate == 0 && p.add == 8000);
    /* Not twice the size it should be: no point copying everything. */
    const uint32_t t6[1] = {9000};
    p = gpupool_plan_shrink(t6, u5, 1, 2000);
    CHECK(p.evacuate == -1 && p.add == 0);
    /* An empty pool. */
    p = gpupool_plan_shrink(t6, u5, 0, 0);
    CHECK(p.evacuate == -1 && p.add == 0);

    /* Run to a fixed point the way the renderer does: each step empties one
     * block into the others, until the pool is at most twice its need. */
    uint32_t t7[8] = {4096, 4096, 4096, 4096, 4096, 4096, 0, 0}, u7[8] = {300, 0, 200, 0, 100, 0, 0, 0};
    int n = 6, steps = 0;
    for (;;) {
        p = gpupool_plan_shrink(t7, u7, n, 1024);
        if (p.evacuate < 0) break;
        CHECK(++steps < 8);
        if (p.add) {
            CHECK(n < 8);
            if (n == 8) break;
            t7[n] = p.add;
            u7[n++] = 0;
        }
        int dst = 0;
        while (dst < n && (dst == p.evacuate || !t7[dst])) dst++;
        CHECK(dst < n);
        if (dst == n) break;
        u7[dst] += u7[p.evacuate];
        t7[p.evacuate] = u7[p.evacuate] = 0;
    }
    uint32_t cap = 0, held = 0;
    for (int i = 0; i < n; i++) {
        cap += t7[i];
        held += u7[i];
    }
    CHECK(held == 600 && cap >= 1024 && cap <= 2 * 1024);
}

static void test_save_roundtrip(void)
{
    column *c = column_alloc(-3, 7);
    test_flat_gen(0, c);
    c->blocks[col_index(3, 20, 4)] = B_WATER;
    c->meta = mem_calloc(COL_VOL, 1);
    c->meta[col_index(3, 20, 4)] = 5;
    uint8_t *buf = mem_alloc(SAVE_MAX_FILE);
    size_t len = save_encode_column(c, buf, SAVE_MAX_FILE);
    CHECK(len > 24 && len < 4096); /* flat terrain compresses well */

    column *d = column_alloc(-3, 7);
    CHECK(save_decode_column(d, buf, len) == 0);
    CHECK(memcmp(c->blocks, d->blocks, COL_VOL) == 0);
    CHECK(d->meta && d->meta[col_index(3, 20, 4)] == 5);

    /* Corruption is always rejected. */
    buf[len - 1] ^= 0x55;
    CHECK(save_decode_column(d, buf, len) == -1);
    buf[len - 1] ^= 0x55;
    CHECK(save_decode_column(d, buf, len - 1) == -1);
    column *wrong = column_alloc(0, 0);
    CHECK(save_decode_column(wrong, buf, len) == -1);
    CHECK(save_decode_column(d, buf, 10) == -1);

    column_free(c);
    column_free(d);
    column_free(wrong);
    mem_free(buf);
}

/* Sets a column file's payload length and checksum after a test edited the
 * payload, so the input gets past them to the checks behind. */
static void reseal_column(uint8_t *buf, size_t len)
{
    uint32_t n = (uint32_t)(len - 24), h = 2166136261U;
    for (size_t i = 24; i < len; i++) {
        h ^= buf[i];
        h *= 16777619U;
    }
    for (int k = 0; k < 4; k++) {
        buf[16 + k] = (uint8_t)(n >> (8 * k));
        buf[20 + k] = (uint8_t)(h >> (8 * k));
    }
}

/* Columns store only the sections up to their highest block, with air
 * above; rows from the 128-block world (version 1) and bad heights are
 * refused. */
static void test_save_heights(void)
{
    /* A version 1 file as the old builds wrote it: 128 layers of stone
     * runs (256 blocks per run, one layer), at column (2, -1). */
    uint8_t *buf = mem_alloc(SAVE_MAX_FILE);
    memset(buf, 0, 24);
    memcpy(buf, "HMCL", 4);
    buf[4] = 1;
    buf[8] = 2;
    memset(buf + 12, 0xff, 4);
    size_t len = 24;
    for (int y = 0; y < 128; y++) {
        buf[len++] = 255;
        buf[len++] = y == 0 ? B_BEDROCK : B_STONE;
    }
    reseal_column(buf, len);
    column *d = column_alloc(2, -1);
    memset(d->blocks, B_WATER, COL_VOL);
    CHECK(save_decode_column(d, buf, len) == -1);
    CHECK(d->blocks[col_index(5, 0, 5)] == B_WATER); /* untouched */

    /* The same ground written now: version 2, 128 layers. */
    memset(d->blocks, B_AIR, COL_VOL);
    for (int y = 0; y < 128; y++)
        for (int i = 0; i < COL_AREA; i++) d->blocks[y * COL_AREA + i] = y == 0 ? B_BEDROCK : B_STONE;
    uint8_t *again = mem_alloc(SAVE_MAX_FILE);
    size_t n = save_encode_column(d, again, SAVE_MAX_FILE);
    CHECK(n > 24 && again[4] == 2 && (again[6] | again[7] << 8) == 128);
    /* An empty column still stores one section. */
    column *empty = column_alloc(0, 0);
    memset(empty->blocks, B_AIR, COL_VOL);
    n = save_encode_column(empty, again, SAVE_MAX_FILE);
    CHECK(n > 24 && (again[6] | again[7] << 8) == SECTION_H && save_decode_column(empty, again, n) == 0);
    column_free(empty);

    /* A block at the top makes a version 2 file with the full height. */
    d->blocks[col_index(1, WORLD_H - 1, 2)] = B_PLANKS;
    d->blocks[col_index(1, 200, 2)] = B_WATER;
    d->meta = mem_calloc(COL_VOL, 1);
    d->meta[col_index(1, 200, 2)] = 3;
    len = save_encode_column(d, buf, SAVE_MAX_FILE);
    CHECK(len > 24 && buf[4] == 2 && (buf[6] | buf[7] << 8) == WORLD_H);
    column *e = column_alloc(2, -1);
    CHECK(save_decode_column(e, buf, len) == 0);
    CHECK(memcmp(e->blocks, d->blocks, COL_VOL) == 0 && e->meta && e->meta[col_index(1, 200, 2)] == 3);
    /* One just over the old ceiling stores only the sections it needs. */
    d->blocks[col_index(1, WORLD_H - 1, 2)] = B_AIR;
    d->blocks[col_index(1, 200, 2)] = B_AIR;
    d->blocks[col_index(0, 128, 0)] = B_PLANKS;
    mem_free(d->meta);
    d->meta = NULL;
    len = save_encode_column(d, buf, SAVE_MAX_FILE);
    CHECK(buf[4] == 2 && (buf[6] | buf[7] << 8) == 128 + SECTION_H);
    CHECK(save_decode_column(e, buf, len) == 0 && memcmp(e->blocks, d->blocks, COL_VOL) == 0 && !e->meta);
    /* The counts that let meshing skip sections: the sky is empty, the
     * plank found in its section. */
    column_recount(e);
    CHECK(e->solid_count[0] == SECTION_H * COL_AREA && e->opaque_count[0] == SECTION_H * COL_AREA);
    CHECK(e->solid_count[128 / SECTION_H] == 1 && e->opaque_count[128 / SECTION_H] == 1);
    CHECK(e->solid_count[SECTIONS - 1] == 0 && e->opaque_count[SECTIONS - 1] == 0);

    /* Heights that are zero, too tall or not whole sections are refused,
     * as is a version 1 header, whatever its height. */
    const int bad[] = {0, WORLD_H + SECTION_H, 136, 0x10000 - SECTION_H};
    for (int i = 0; i < 4; i++) {
        buf[6] = (uint8_t)bad[i];
        buf[7] = (uint8_t)(bad[i] >> 8);
        CHECK(save_decode_column(e, buf, len) == -1);
    }
    buf[4] = 1;
    buf[6] = 128 + SECTION_H;
    buf[7] = 0;
    CHECK(save_decode_column(e, buf, len) == -1);
    buf[6] = 0;
    CHECK(save_decode_column(e, buf, len) == -1);
    CHECK(memcmp(e->blocks, d->blocks, COL_VOL) == 0); /* untouched */

    column_free(d);
    column_free(e);
    mem_free(buf);
    mem_free(again);
}

/* A rejected column leaves the destination exactly as it was: valid blocks
 * ahead of a bad meta pass, or of trailing bytes, are not half-applied. */
static void test_save_reject_untouched(void)
{
    column *c = column_alloc(0, 0);
    test_flat_gen(0, c);
    c->blocks[col_index(1, 1, 1)] = B_STONE;
    c->meta = mem_calloc(COL_VOL, 1);
    c->meta[col_index(1, 1, 1)] = 2; /* a level on stone: well-formed RLE, invalid column */
    uint8_t *bad_meta = mem_alloc(SAVE_MAX_FILE);
    size_t bad_meta_len = save_encode_column(c, bad_meta, SAVE_MAX_FILE);
    mem_free(c->meta);
    c->meta = NULL;
    uint8_t *trailing = mem_alloc(SAVE_MAX_FILE);
    size_t trailing_len = save_encode_column(c, trailing, SAVE_MAX_FILE) + 1;
    trailing[trailing_len - 1] = 0; /* one byte after the blocks, no meta flagged */
    reseal_column(trailing, trailing_len);
    CHECK(bad_meta_len > 24 && trailing_len > 25);

    column *d = column_alloc(0, 0);
    memset(d->blocks, B_WATER, COL_VOL);
    uint8_t *want = mem_alloc(COL_VOL);
    memcpy(want, d->blocks, COL_VOL);
    CHECK(save_decode_column(d, bad_meta, bad_meta_len) == -1);
    CHECK(memcmp(d->blocks, want, COL_VOL) == 0 && d->meta == NULL);

    d->meta = mem_calloc(COL_VOL, 1);
    memset(d->meta, 3, COL_VOL);
    const uint8_t *meta = d->meta;
    CHECK(save_decode_column(d, bad_meta, bad_meta_len) == -1);
    CHECK(memcmp(d->blocks, want, COL_VOL) == 0 && d->meta == meta);
    CHECK(d->meta[0] == 3 && d->meta[col_index(1, 1, 1)] == 3 && d->meta[COL_VOL - 1] == 3);
    CHECK(save_decode_column(d, trailing, trailing_len) == -1);
    CHECK(memcmp(d->blocks, want, COL_VOL) == 0 && d->meta == meta);
    CHECK(d->meta[0] == 3 && d->meta[COL_VOL - 1] == 3);

    /* Without the extra byte the same blocks load. */
    CHECK(save_decode_column(d, trailing, trailing_len - 1) == -1); /* the header still counts the byte */
    reseal_column(trailing, trailing_len - 1);
    CHECK(save_decode_column(d, trailing, trailing_len - 1) == 0 && memcmp(d->blocks, c->blocks, COL_VOL) == 0);
    CHECK(d->meta == NULL);

    column_free(c);
    column_free(d);
    mem_free(want);
    mem_free(bad_meta);
    mem_free(trailing);
}

static void fill_input(mesh_input *in, uint8_t fill)
{
    memset(in->blocks, fill, sizeof in->blocks);
    memset(in->meta, 0, sizeof in->meta);
}

static int file_is(const char *path, const char *text)
{
    char buf[64] = {0};
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    (void)fclose(f);
    return n == strlen(text) && memcmp(buf, text, n) == 0;
}

/* A shared world folder must not be able to redirect saves elsewhere. */
static void test_save_files(void)
{
    char dir[256] = {0};
    int made = tmp_dir_make(dir, sizeof dir, "hm_test_");
    CHECK(made);
    if (!made) return;
    char victim[300] = {0}, p[340] = {0};
    snprintf(victim, sizeof victim, "%s/victim.txt", dir);
    FILE *f = fopen(victim, "wb");
    CHECK(f && fputs("precious", f) >= 0);
    if (f) (void)fclose(f);

    snprintf(p, sizeof p, "%s/level.dat", dir);
    int linked = tmp_symlink(victim, p);
    CHECK(linked != 0);
    uint32_t seed = 0;
    if (linked == 1) CHECK(save_read_seed(dir, &seed) == -1); /* symlinks are not followed */
    CHECK(save_write_file(p, "seed 77\n", 8) == 0);
    CHECK(file_is(victim, "precious"));
    CHECK(save_read_seed(dir, &seed) == 0 && seed == 77);
    CHECK(os_path_kind(p) == OS_FILE); /* the link was replaced */

    column *c = column_alloc(0, 0);
    test_flat_gen(0, c);
    uint8_t *buf = mem_alloc(SAVE_MAX_FILE);
    size_t len = save_encode_column(c, buf, SAVE_MAX_FILE);
    snprintf(p, sizeof p, "%s/c.0.0.bin.tmp", dir);
    CHECK(tmp_symlink(victim, p) != 0);
    snprintf(p, sizeof p, "%s/c.0.0.bin", dir);
    CHECK(len && save_write_file(p, buf, len) == 0);
    CHECK(file_is(victim, "precious"));
    column *d = column_alloc(0, 0);
    long n = save_read_file(p, buf, SAVE_MAX_FILE);
    CHECK(n == (long)len && save_decode_column(d, buf, (size_t)n) == 0 && memcmp(c->blocks, d->blocks, COL_VOL) == 0);

    /* A FIFO in place of a column file is rejected, not waited on. */
    snprintf(p, sizeof p, "%s/c.1.0.bin", dir);
    CHECK(mkfifo(p, 0600) == 0);
    CHECK(save_read_file(p, buf, SAVE_MAX_FILE) == -1);

    column_free(c);
    column_free(d);
    mem_free(buf);
    const char *names[] = {"victim.txt", "level.dat", "c.0.0.bin", "c.1.0.bin"};
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        snprintf(p, sizeof p, "%s/%s", dir, names[i]);
        tmp_remove(p);
    }
    tmp_remove(dir);
}

static void test_mesher(void)
{
    mesh_input *in = mem_alloc(sizeof *in);
    uint32_t *out = mem_alloc(sizeof(uint32_t) * MESH_OUT_VERTS);
    uint32_t o = 0, t = 0;

    fill_input(in, B_AIR);
    in->blocks[mesh_pidx(5, 5, 5)] = B_STONE;
    CHECK(mesh_section(in, out, &o, &t) == 6 && o == 6 && t == 0);

    /* Greedy merge: a 4x1x1 bar is still 6 quads. */
    for (int x = 5; x < 9; x++) in->blocks[mesh_pidx(x, 5, 5)] = B_STONE;
    CHECK(mesh_section(in, out, &o, &t) == 6);

    /* Leaves sway and nothing else does: a log and a leaf side by side both
     * keep the faces between them, and leaves never merge, since a merged
     * quad's straight edge would not follow the sway of its neighbours.
     * They are cut out, so two leaves keep the faces between them too, or
     * the sky would show through a canopy's gaps into its inside; and the
     * leaves' quads come after the opaque face groups. */
    fill_input(in, B_AIR);
    in->blocks[mesh_pidx(5, 5, 5)] = B_LOG;
    in->blocks[mesh_pidx(6, 5, 5)] = B_LEAVES;
    mesh_counts mc = {0};
    CHECK(mesh_section_counts(in, out, &mc) == 12 && mc.opaque == 12 && mc.face_end[5] == 6);
    in->blocks[mesh_pidx(5, 5, 5)] = B_SPRUCE_LEAVES;
    CHECK(mesh_section_counts(in, out, &mc) == 12 && mc.opaque == 12 && mc.face_end[5] == 0);
    /* Unloaded space next to a leaf still hides its face. */
    in->blocks[mesh_pidx(-1, 5, 5)] = B_UNLOADED;
    in->blocks[mesh_pidx(0, 5, 5)] = B_LEAVES;
    CHECK(mesh_section(in, out, &o, &t) == 17);
    /* The cut-out quads sit between the opaque and the translucent ones. */
    in->blocks[mesh_pidx(9, 9, 9)] = B_STONE;
    in->blocks[mesh_pidx(12, 9, 9)] = B_GLASS;
    CHECK(mesh_section_counts(in, out, &mc) == 29 && mc.opaque == 23 && mc.face_end[5] == 6 && mc.trans == 6);
    uint32_t layer_cut = out[4 * 6] >> 20 & 0xFFu, layer_trans = out[4 * 23] >> 20 & 0xFFu;
    CHECK(layer_cut == (uint32_t)tree_tex_leaves(TREE_OAK) && layer_trans == T_GLASS &&
          (out[0] >> 20 & 0xFFu) == T_STONE);
    CHECK(mc.leaf_end == 23);

    /* A plant is four quads, two crossed on the cell's diagonals each
     * wound both ways, after the leaves in the cut-out range. It hides no
     * face: the grass under it keeps its top. Its top edge (AO 3) is the
     * one that sways, its foot sits on the cell's floor. */
    fill_input(in, B_AIR);
    in->blocks[mesh_pidx(3, 4, 3)] = B_GRASS;
    in->blocks[mesh_pidx(3, 5, 3)] = B_POPPY;
    in->blocks[mesh_pidx(8, 8, 8)] = B_LEAVES;
    CHECK(mesh_section_counts(in, out, &mc) == 16 && mc.opaque == 16 && mc.trans == 0);
    CHECK(mc.face_end[5] == 6 && mc.leaf_end == 12);
    int faces[8] = {0}, tops = 0, feet = 0;
    for (int v = 4 * 12; v < 4 * 16; v++) {
        uint32_t d = out[v];
        int x = (int)(d & 31u), y = (int)(d >> 5 & 31u), z = (int)(d >> 10 & 31u), ao = (int)(d >> 18 & 3u);
        faces[d >> 15 & 7u]++;
        CHECK((d >> 20 & 0xFFu) == T_POPPY && (d >> 28) == 0);
        CHECK(x >= 3 && x <= 4 && z >= 3 && z <= 4 && (y == 5 || y == 6));
        CHECK((ao == 3) == (y == 6));
        tops += y == 6;
        feet += y == 5;
    }
    CHECK(faces[6] == 8 && faces[7] == 8 && tops == 8 && feet == 8);
    /* Each diagonal's two quads are the same corners in opposite order. */
    CHECK(out[4 * 12] == out[4 * 13 + 1] && out[4 * 12 + 1] == out[4 * 13] && out[4 * 12 + 2] == out[4 * 13 + 3]);
    /* Plants only: the leaves' range is empty, the cut-out range is not. */
    in->blocks[mesh_pidx(8, 8, 8)] = B_AIR;
    in->blocks[mesh_pidx(15, 15, 15)] = B_REEDS;
    CHECK(mesh_section_counts(in, out, &mc) == 14 && mc.leaf_end == 6 && mc.opaque == 14);
    CHECK((out[4 * 13 + 2] & 31u) <= 16 && (out[4 * 13 + 2] >> 5 & 31u) == 16);

    /* Fully buried section has nothing to draw. */
    fill_input(in, B_STONE);
    CHECK(mesh_section(in, out, &o, &t) == 0);

    /* A full 16^3 cube of glass in air: 6 merged faces, all translucent. */
    fill_input(in, B_AIR);
    for (int y = 0; y < 16; y++)
        for (int z = 0; z < 16; z++)
            for (int x = 0; x < 16; x++) in->blocks[mesh_pidx(x, y, z)] = B_GLASS;
    CHECK(mesh_section(in, out, &o, &t) == 6 && o == 0 && t == 6);

    /* Checkerboard worst case stays within MESH_MAX_QUADS. */
    fill_input(in, B_AIR);
    for (int y = 0; y < 16; y++)
        for (int z = 0; z < 16; z++)
            for (int x = 0; x < 16; x++)
                if ((x + y + z) & 1) in->blocks[mesh_pidx(x, y, z)] = B_STONE;
    CHECK(mesh_section(in, out, &o, &t) == 2048 * 6);

    /* Partial water gets a lowered surface. */
    fill_input(in, B_AIR);
    in->blocks[mesh_pidx(2, 2, 2)] = B_WATER;
    in->meta[mesh_pidx(2, 2, 2)] = 4;
    mesh_section(in, out, &o, &t);
    CHECK(t == 6);
    int found_drop = 0;
    for (uint32_t i = 0; i < t * 4; i++) found_drop |= (out[i] >> 28) == 4;
    CHECK(found_drop);

    /* Full water beside a half-full block shows the step between the two
     * surfaces: one side face from the higher surface (1/8 below the top)
     * down to the lower one (4/8), on the higher block only. */
    fill_input(in, B_AIR);
    in->blocks[mesh_pidx(2, 2, 2)] = B_WATER;
    in->blocks[mesh_pidx(3, 2, 2)] = B_WATER;
    in->meta[mesh_pidx(3, 2, 2)] = 4;
    mesh_section(in, out, &o, &t);
    CHECK(t == 11);
    int top = 0, foot = 0;
    for (uint32_t i = 0; i < t * 4; i++) {
        uint32_t v = out[i], x = v & 31u, y = (v >> 5) & 31u, face = (v >> 15) & 7u, dr = v >> 28;
        if (face > 1 || x != 3) continue;
        top += y == 3 && dr == 1;
        foot += y == 3 && dr == 4;
    }
    CHECK(top == 2 && foot == 2);
    /* Level surfaces have no step between them. */
    in->meta[mesh_pidx(3, 2, 2)] = 0;
    mesh_section(in, out, &o, &t);
    CHECK(t == 8); /* tops and bottoms merge */

    mem_free(in);
    mem_free(out);
}

static void test_world_basics(void)
{
    test_world t = {0};
    tw_init(&t);
    CHECK(world_get(&t.w, 0, 0, 0) == B_BEDROCK);
    CHECK(world_get(&t.w, -5, 12, -9) == B_GRASS);
    CHECK(world_get(&t.w, 3, 13, 3) == B_AIR);
    CHECK(world_get(&t.w, 1000, 20, 0) == B_UNLOADED);
    CHECK(world_surface_y(&t.w, 4, 4) == GROUND);
    CHECK(world_set(&t.w, 3, 13, 3, B_BRICK, 0));
    CHECK(world_get(&t.w, 3, 13, 3) == B_BRICK);
    const column *c = world_column(&t.w, 0, 0);
    CHECK(c && c->modified && c->unsaved && c->dirty[0]);
    /* Edits on a column border dirty the neighbour's section too. */
    column *n = world_column(&t.w, -1, 0);
    n->dirty[0] = 0;
    world_set(&t.w, 0, 13, 5, B_BRICK, 0);
    CHECK(n->dirty[0]);
    tw_free(&t);
}

static int g_asked;
static void count_request(void *user, int cx, int cz)
{
    (void)user;
    (void)cx;
    (void)cz;
    g_asked++;
}

static void stream_at(world *w, double x, double z)
{
    for (int i = 0; i < 400; i++) {
        world_update(w, x, 60.0, z);
        jobs_poll(w->jobs, -1);
    }
}

/* A host's other players are anchors: the terrain around one far from
 * the camera loads and takes edits, the camera arriving there takes the
 * columns over (edits and all) and leaving hands them back, and they
 * unload once no anchor needs them. */
static void test_world_anchors(void)
{
    jobs *js = jobs_create(0);
    world w = {0};
    world_init(&w, 1, 2, js, NULL);
    w.generator = test_flat_gen;
    w.max_gen_in_flight = 64; /* no workers: one load per update otherwise */
    stream_at(&w, 0.5, 0.5);
    CHECK(world_column(&w, 0, 0) != NULL && w.far_count == 0);
    const int at[2] = {100, 0};
    world_set_anchors(&w, at, 1, 2);
    stream_at(&w, 0.5, 0.5);
    CHECK(w.far_count == 25);
    CHECK(world_get(&w, 1603, GROUND - 1, 3) == B_GRASS && world_get(&w, 1603 + 3 * 16, 20, 3) == B_UNLOADED);
    CHECK(world_set(&w, 1603, GROUND, 3, B_BRICK, 0));
    CHECK(world_get(&w, 1603, GROUND, 3) == B_BRICK);
    stream_at(&w, 1603.5, 3.5);
    CHECK(world_get(&w, 1603, GROUND, 3) == B_BRICK && w.far_count == 0);
    stream_at(&w, 0.5, 0.5);
    CHECK(world_get(&w, 1603, GROUND, 3) == B_BRICK && w.far_count == 25);
    CHECK(world_column(&w, 0, 0) != NULL);
    world_set_anchors(&w, NULL, 0, 2);
    stream_at(&w, 0.5, 0.5);
    CHECK(w.far_count == 0 && world_get(&w, 1603, GROUND, 3) == B_UNLOADED);
    /* Many anchors at once, crossing the table's growth. */
    int many[2 * WORLD_ANCHORS] = {0};
    for (int i = 0; i < WORLD_ANCHORS; i++) {
        many[2 * i] = -200 + 20 * i;
        many[2 * i + 1] = 50;
    }
    world_set_anchors(&w, many, WORLD_ANCHORS, 4);
    stream_at(&w, 0.5, 0.5);
    CHECK(w.far_count == WORLD_ANCHORS * 81);
    int all = 1;
    for (int i = 0; i < WORLD_ANCHORS; i++)
        for (int dz = -4; dz <= 4; dz++)
            for (int dx = -4; dx <= 4; dx++) all &= world_column(&w, many[2 * i] + dx, 50 + dz) != NULL;
    CHECK(all);
    world_set_anchors(&w, many, 3, 4);
    stream_at(&w, 0.5, 0.5);
    CHECK(w.far_count == 3 * 81 && world_column(&w, many[0], 50) && !world_column(&w, many[2 * 7], 50));
    world_destroy(&w);
    jobs_destroy(js);
}

static int loaded_within(const world *w, int r)
{
    int all = 1;
    for (int dz = -r; dz <= r; dz++)
        for (int dx = -r; dx <= r; dx++)
            if (dx * dx + dz * dz <= r * r) all &= world_column(w, dx, dz) != NULL;
    return all;
}

static int held_columns(const world *w)
{
    int n = 0;
    for (int i = 0; i < w->grid_w * w->grid_w; i++) n += w->grid[i] != NULL;
    return n + w->far_count;
}

static int g_meshes_freed;
static int keep_mesh(void *user, column *c, int sy, const uint32_t *verts, const mesh_counts *mc, const mesh_extra *x)
{
    (void)user;
    (void)verts;
    (void)mc;
    (void)x;
    c->mesh[sy].vtx_capacity = 1;
    return 1;
}

static void free_mesh(void *user, section_mesh *m)
{
    (void)user;
    g_meshes_freed++;
    memset(m, 0, sizeof *m);
}

/* Meshes held by columns at a squared distance above r2 (or, with
 * outside 0, within it). */
static int meshes_held(const world *w, int r2, int outside)
{
    int n = 0;
    for (int i = 0; i < w->grid_w * w->grid_w; i++) {
        const column *c = w->grid[i];
        if (!c) continue;
        int d2 = c->cx * c->cx + c->cz * c->cz;
        if ((d2 > r2) != outside) continue;
        for (int s = 0; s < SECTIONS; s++) n += mesh_held(&c->mesh[s]);
    }
    return n;
}

/* The render distance changes without a restart: the ring grows and
 * shrinks across grid sizes, an edit near the player stays, and loads
 * still running when it changes land or are dropped cleanly. */
static void test_world_radius(void)
{
    jobs *js = jobs_create(0);
    world w = {0};
    world_init(&w, 1, 3, js, NULL);
    w.generator = test_flat_gen;
    w.max_gen_in_flight = 64;
    w.on_mesh_ready = keep_mesh;
    w.on_mesh_free = free_mesh;
    stream_at(&w, 0.5, 0.5);
    CHECK(w.grid_w == 16 && loaded_within(&w, 3));
    CHECK(world_set(&w, 3, GROUND, 3, B_BRICK, 0));
    int small = held_columns(&w), spiral = w.spiral_count;
    world_set_radius(&w, 9);
    CHECK(w.radius == 9 && w.grid_w == 32 && w.spiral_count > spiral);
    CHECK(world_get(&w, 3, GROUND, 3) == B_BRICK && held_columns(&w) == small);
    stream_at(&w, 0.5, 0.5);
    CHECK(loaded_within(&w, 9) && world_get(&w, 3, GROUND, 3) == B_BRICK);
    /* Shrink while loads for the outer ring are still out. */
    world_set_radius(&w, 12);
    world_update(&w, 0.5, 60.0, 0.5);
    CHECK(w.gen_in_flight > 0);
    world_set_radius(&w, 2);
    CHECK(w.grid_w == 16 && w.radius == 2);
    stream_at(&w, 0.5, 0.5);
    CHECK(w.gen_in_flight == 0 && w.far_count == 0);
    CHECK(loaded_within(&w, 2) && world_get(&w, 3, GROUND, 3) == B_BRICK);
    CHECK(world_column(&w, 6, 0) == NULL && held_columns(&w) <= 9 * 9);
    world_set_radius(&w, 1); /* clamped */
    CHECK(w.radius == 2);
    world_set_radius(&w, 6);
    for (int i = 0; i < 400; i++) {
        world_update(&w, 0.5, 60.0, 0.5);
        world_schedule(&w);
        jobs_poll(js, -1);
    }
    CHECK(loaded_within(&w, 6) && world_get(&w, 3, GROUND, 3) == B_BRICK);
    /* Shrinking hands back the meshes past the new radius, and only them:
     * the renderer's light atlas is sized for what is drawn. */
    int inside = meshes_held(&w, 9, 0), outside = meshes_held(&w, 9, 1);
    CHECK(inside > 0 && outside > 0);
    g_meshes_freed = 0;
    world_set_radius(&w, 3);
    CHECK(meshes_held(&w, 9, 1) == 0 && meshes_held(&w, 9, 0) == inside && g_meshes_freed == outside);
    /* A GPU switch: every mesh goes back to the old renderer, and the next
     * frames mesh it all again for the new one, with nothing else asking. */
    for (int i = 0; i < 50; i++) {
        world_schedule(&w);
        jobs_poll(js, -1);
    }
    CHECK(!w.sched_pending); /* settled */
    g_meshes_freed = 0;
    world_release_meshes(&w);
    CHECK(meshes_held(&w, 9, 0) == 0 && g_meshes_freed == inside);
    for (int i = 0; i < 400; i++) { /* the player stands still: no streaming wakes the mesher */
        world_schedule(&w);
        jobs_poll(js, -1);
    }
    CHECK(meshes_held(&w, 9, 0) == inside);
    /* ... also while a section is being meshed: its result is dropped. */
    world_set(&w, 1, GROUND, 1, B_STONE, 0);
    world_schedule(&w);
    world_release_meshes(&w);
    for (int i = 0; i < 400; i++) {
        world_update(&w, 0.5, 60.0, 0.5);
        world_schedule(&w);
        jobs_poll(js, -1);
    }
    CHECK(meshes_held(&w, 9, 0) == inside && world_get(&w, 1, GROUND, 1) == B_STONE);
    world_destroy(&w);
    jobs_destroy(js);
}

/* A multiplayer client asks the host again for columns it never sent,
 * and lets go of the ones it no longer wants. */
static void test_world_retry(void)
{
    jobs *js = jobs_create(0);
    world w = {0};
    world_init(&w, 1, 2, js, NULL);
    w.on_column_request = count_request;
    w.max_gen_in_flight = 1000;
    g_asked = 0;
    world_update(&w, 0.5, 60.0, 0.5);
    int asked = g_asked;
    CHECK(asked > 1 && w.gen_in_flight == asked);
    world_retry_requests(&w); /* marks them as waiting */
    CHECK(g_asked == asked);
    uint8_t *col = mem_alloc(SAVE_MAX_FILE);
    column *c = column_alloc(0, 0);
    test_flat_gen(1, c);
    size_t len = save_encode_column(c, col, SAVE_MAX_FILE);
    column_free(c);
    CHECK(len && world_column_arrived(&w, 0, 0, col, len) == 0);
    world_retry_requests(&w);
    CHECK(g_asked == 2 * asked - 1);
    /* Out of range now: the old requests are dropped, not asked again. */
    world_update(&w, 128.5, 60.0, 0.5); /* 8 columns: no ring slot in common */
    CHECK(g_asked == 3 * asked - 1 && w.gen_in_flight == 2 * asked - 1);
    world_retry_requests(&w);
    CHECK(w.gen_in_flight == asked && g_asked == 3 * asked - 1);
    CHECK(world_column_arrived(&w, 1, 0, col, len) == -1);
    world_retry_requests(&w);
    CHECK(g_asked == 4 * asked - 1);
    mem_free(col);
    world_destroy(&w);
    jobs_destroy(js);
}

static void test_player_physics(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    CHECK(fabs(p.pos.y - GROUND) < 1e-9);

    /* Free fall from 20 m: lands on the ground, doesn't tunnel, and takes
     * about sqrt(2h/g) = 2.02 s (air drag adds a little). */
    p.pos.y = GROUND + 20;
    player_input idle = {0};
    int steps = 0;
    while (!p.on_ground && steps < 600) {
        physics_step(&t.ph, &p, &idle);
        steps++;
    }
    double tfall = steps * PHYS_DT;
    CHECK(p.on_ground);
    CHECK(fabs(p.pos.y - GROUND) < 1e-6);
    CHECK(tfall > 1.95 && tfall < 2.15);

    /* A very fast fall still stops on a 1-block platform. (It must be a
     * pillar: a lone floating block would collapse.) */
    for (int y = GROUND; y <= 40; y++) world_set(&t.w, 0, y, 0, B_STONE, 0);
    p.pos = dv3(0.5, 90.0, 0.5);
    p.vel = dv3(0, -60, 0);
    run_steps(&t, &p, &idle, 300);
    CHECK(fabs(p.pos.y - 41.0) < 1e-6);
    /* High in the 384-block world (bedrock: anchored, so it hangs): a fall
     * from near the top lands on it, and spawning finds it as the surface. */
    world_set(&t.w, 3, 300, 3, B_BEDROCK, 0);
    p.pos = dv3(3.5, WORLD_H - 2.0, 3.5);
    p.vel = dv3(0, 0, 0);
    run_steps(&t, &p, &idle, 300);
    CHECK(p.on_ground && fabs(p.pos.y - 301.0) < 1e-6);
    CHECK(world_surface_y(&t.w, 3, 3) == 301);
    player_spawn(&p, &t.w, 3.5, 3.5);
    CHECK(fabs(p.pos.y - 301.0) < 1e-9);
    CHECK(world_set(&t.w, 3, WORLD_H - 1, 3, B_BEDROCK, 0) && !world_set(&t.w, 3, WORLD_H, 3, B_BEDROCK, 0));
    CHECK(world_get(&t.w, 3, WORLD_H - 1, 3) == B_BEDROCK && world_get(&t.w, 3, WORLD_H, 3) == B_AIR);
    world_set(&t.w, 3, WORLD_H - 1, 3, B_AIR, 0);
    world_set(&t.w, 3, 300, 3, B_AIR, 0);

    /* Walls stop horizontal motion. */
    player_spawn(&p, &t.w, 8.5, 8.5);
    for (int y = GROUND; y < GROUND + 3; y++) world_set(&t.w, 8, y, 4, B_STONE, 0);
    player_input fwd = {.forward = 1.0f}; /* yaw 0 faces -Z */
    run_steps(&t, &p, &fwd, 240);
    CHECK(fabs(p.pos.z - (5.0 + PLAYER_HALF_W)) < 1e-6);

    /* Jumping clears exactly one block. */
    player_spawn(&p, &t.w, 5.5, 5.5);
    player_input jump = {.jump = 1};
    double peak = p.pos.y;
    for (int i = 0; i < 90; i++) {
        jump.jump = i < 5; /* hold briefly: the first step only finds the ground */
        physics_step(&t.ph, &p, &jump);
        if (p.pos.y > peak) peak = p.pos.y;
    }
    CHECK(peak - GROUND > 1.0 && peak - GROUND < 1.3);
    tw_free(&t);
}

static void test_sprint_sneak(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};

    /* Sprinting forward reaches sprint speed; walking stays at walking pace. */
    player_spawn(&p, &t.w, 0.5, 20.5);
    player_input walk = {.forward = 1.0f};
    run_steps(&t, &p, &walk, 120);
    CHECK(!p.sprinting && fabs(hypot(p.vel.x, p.vel.z) - WALK_SPEED) < 0.05);
    player_input run = {.forward = 1.0f, .sprint = 1};
    run_steps(&t, &p, &run, 120);
    CHECK(p.sprinting && fabs(hypot(p.vel.x, p.vel.z) - SPRINT_SPEED) < 0.05);
    /* Letting go of forward, or sneaking, ends the sprint. */
    player_input side = {.right = 1.0f, .sprint = 1};
    physics_step(&t.ph, &p, &side);
    CHECK(!p.sprinting);
    player_input sneak_run = {.forward = 1.0f, .sprint = 1, .sneak = 1};
    run_steps(&t, &p, &sneak_run, 120);
    CHECK(!p.sprinting && p.sneaking && fabs(hypot(p.vel.x, p.vel.z) - SNEAK_SPEED) < 0.05);

    /* Feet grip: a sprint on grass stops within 0.6 s and 2 m of letting
     * go, the legs' 1.2 g, not the 3.6 m a skidding body would take. On
     * ice the same stop is a long skate. */
    player_spawn(&p, &t.w, 0.5, 20.5);
    run_steps(&t, &p, &run, 120);
    double z0 = p.pos.z;
    player_input none = {0};
    int steps = 0;
    while (steps < 600 && hypot(p.vel.x, p.vel.z) > 1e-3) {
        physics_step(&t.ph, &p, &none);
        steps++;
    }
    double grass_stop = fabs(p.pos.z - z0);
    CHECK(steps <= 36 && grass_stop < 2.0 && grass_stop > 1.5);
    for (int x = -2; x <= 2; x++)
        for (int z = -40; z <= 21; z++) world_set(&t.w, x, GROUND - 1, z, B_ICE, 0);
    player_spawn(&p, &t.w, 0.5, 20.5);
    run_steps(&t, &p, &walk, 600);
    z0 = p.pos.z;
    run_steps(&t, &p, &none, 300);
    CHECK(fabs(p.pos.z - z0) > 5.0);

    /* A sprint does not start in mid-air, but carries through a jump. */
    player_spawn(&p, &t.w, 0.5, 20.5);
    p.pos.y += 3.0;
    physics_step(&t.ph, &p, &run);
    CHECK(!p.sprinting);
    player_spawn(&p, &t.w, 0.5, 20.5);
    run_steps(&t, &p, &run, 30);
    player_input run_jump = run;
    run_jump.jump = 1;
    physics_step(&t.ph, &p, &run_jump);
    physics_step(&t.ph, &p, &run);
    CHECK(!p.on_ground && p.sprinting);

    /* Running into a wall stops the sprint. */
    player_spawn(&p, &t.w, 8.5, 8.5);
    for (int y = GROUND; y < GROUND + 3; y++) world_set(&t.w, 8, y, 5, B_STONE, 0);
    run_steps(&t, &p, &run, 120);
    CHECK(!p.sprinting && p.hit_wall);

    /* Sneaking off a ledge: the player stops at the edge instead. The pad
     * is two blocks up, so the edge is a real drop. */
    for (int z = -8; z <= -4; z++)
        for (int y = GROUND; y < GROUND + 2; y++) world_set(&t.w, -8, y, z, B_STONE, 0);
    player_spawn(&p, &t.w, -7.5, -6.5);
    CHECK(fabs(p.pos.y - (GROUND + 2)) < 1e-9);
    player_input edge = {.forward = 1.0f, .sneak = 1};
    run_steps(&t, &p, &edge, 300);
    CHECK(fabs(p.pos.y - (GROUND + 2)) < 1e-6);        /* still on the pad */
    CHECK(p.pos.z < -8.0 + 0.05 && p.pos.z > -8.0 - PLAYER_HALF_W - 0.05); /* leaning over the edge */
    player_input off = {.forward = 1.0f};
    run_steps(&t, &p, &off, 120);
    CHECK(p.pos.y < GROUND + 0.5 && p.fall_speed == 0.0); /* walked off without the guard */
    tw_free(&t);
}

static double cam_dist(dvec3 a, dvec3 b) { return dv3_len(dv3(a.x - b.x, a.y - b.y, a.z - b.z)); }

/* No solid block within r of p, in any of the box's corners or its centre. */
static int cam_clear(const world *w, dvec3 p, double r)
{
    for (int i = 0; i < 9; i++) {
        double x = p.x + (i == 8 ? 0.0 : ((i & 1) ? r : -r));
        double y = p.y + (i == 8 ? 0.0 : ((i & 2) ? r : -r));
        double z = p.z + (i == 8 ? 0.0 : ((i & 4) ? r : -r));
        if (block_solid(world_get(w, (int)floor(x), (int)floor(y), (int)floor(z)))) return 0;
    }
    return 1;
}

/* Eases a third-person arm from `from` metres for `secs` at `fps` in open
 * air, and returns its length. */
static float cam_ease(const world *w, dvec3 head, float from, float secs, int fps)
{
    float arm = from;
    for (int i = 0; i < (int)(secs * (float)fps + 0.5f); i++)
        (void)camera_third(w, &arm, head, 0.3f, -0.2f, 0, 4.0f, 1.0f / (float)fps);
    return arm;
}

static void test_camera_shoulder(void)
{
    test_world o = {0};
    tw_init(&o);
    dvec3 head = dv3(0.5, GROUND + 1.62, 0.5);
    vec3 look = look_dir(0.8f, -0.3f);
    /* Over the shoulder: V swaps right and left, and the centre goes to the
     * right; 0.6 m to the side of the head, the arm behind that. */
    CHECK(camera_side_next(CAM_SIDE_RIGHT) == CAM_SIDE_LEFT && camera_side_next(CAM_SIDE_LEFT) == CAM_SIDE_RIGHT);
    CHECK(camera_side_next(CAM_SIDE_CENTRE) == CAM_SIDE_RIGHT);
    CHECK(camera_side_offset(CAM_SIDE_CENTRE) == 0.0f && camera_side_offset(CAM_SIDE_RIGHT) == 0.6f);
    CHECK(camera_side_offset(CAM_SIDE_LEFT) == -0.6f && camera_side_offset(7) == 0.0f);
    float sarm = 3.0f;
    vec3 sl = look_dir(0.0f, -0.2f);
    camera_view sv = camera_shoulder(&o.w, &sarm, head, 0.0f, -0.2f, 0.6f, 12.0f, 3.0f, 1.0f / 60.0f);
    CHECK(fabs(sv.eye.x - head.x - 0.6) < 0.01 && sv.eye.z > head.z + 2.5); /* yaw 0: right is +x */
    /* It turns in to look at what the player's own look hits, so the
     * crosshair marks it although the camera is off to one side. */
    dvec3 tgt = dv3(head.x + (double)sl.x * 12.0, head.y + (double)sl.y * 12.0, head.z + (double)sl.z * 12.0);
    vec3 sd = look_dir(sv.yaw, sv.pitch);
    double tl = cam_dist(tgt, sv.eye);
    CHECK(fabs((tgt.x - sv.eye.x) / tl - (double)sd.x) < 1e-3 && fabs((tgt.y - sv.eye.y) / tl - (double)sd.y) < 1e-3 &&
          fabs((tgt.z - sv.eye.z) / tl - (double)sd.z) < 1e-3);
    sv = camera_shoulder(&o.w, &sarm, head, 0.0f, -0.2f, -0.6f, 12.0f, 3.0f, 1.0f / 60.0f);
    CHECK(fabs(sv.eye.x - head.x + 0.6) < 0.01);
    /* Centred, it is the plain view from behind. */
    sv = camera_shoulder(&o.w, &sarm, head, 0.8f, -0.3f, 0.0f, 12.0f, 3.0f, 1.0f / 60.0f);
    CHECK(sv.yaw == 0.8f && sv.pitch == -0.3f && fabs(sv.eye.x - head.x + (double)(look.x * 3.0f)) < 0.05);
    /* A wall at the right shoulder pulls the camera in toward the head. */
    for (int y = GROUND; y < GROUND + 4; y++)
        for (int z = -4; z <= 6; z++) world_set(&o.w, 1, y, z, B_STONE, 0);
    sv = camera_shoulder(&o.w, &sarm, head, 0.0f, -0.2f, 0.6f, 12.0f, 3.0f, 1.0f / 60.0f);
    CHECK(sv.eye.x < 1.0 - 0.1 && cam_clear(&o.w, sv.eye, 0.1));
    tw_free(&o);
}

/* A head fallen against a step is watched from just out of it, on the
 * line from the body's middle; with a wall behind the head, the view
 * swings to a side with room, and keeps a side that has it. */
static void test_camera_down(void)
{
    test_world o = {0}, b = {0};
    tw_init(&o);
    tw_init(&b);
    world_set(&b.w, 0, GROUND, -1, B_STONE, 0);
    dvec3 hd = camera_toward(&b.w, dv3(0.5, GROUND + 0.5, 0.5), dv3(0.5, GROUND + 0.3, -0.4));
    CHECK(hd.z >= 0.0 && hd.z < 0.5 && !block_solid(world_get(&b.w, 0, (int)floor(hd.y), (int)floor(hd.z))));
    dvec3 open = dv3(0.5, GROUND + 0.5, 0.5);
    CHECK(camera_toward(&b.w, open, dv3(0.5, GROUND + 0.5, 1.5)).z == 1.5);
    for (int x = -1; x <= 1; x++)
        for (int y = 0; y < 3; y++) world_set(&b.w, x, GROUND + y, 1, B_STONE, 0); /* a wall at +z, behind yaw 0 */
    float turned = camera_roomiest(&b.w, open, 0.0f, -0.6f, 0, 4.0f);
    CHECK(fabsf(remainderf(turned, 0.5f * (float)HM_PI)) < 1e-5f &&
          fabsf(remainderf(turned, 2.0f * (float)HM_PI)) > 0.1f);
    float tarm = 0.0f;
    for (int i = 0; i < 120; i++) (void)camera_third(&b.w, &tarm, open, turned, -0.6f, 0, 4.0f, 1.0f / 60.0f);
    CHECK(tarm > 3.0f);
    CHECK(camera_roomiest(&b.w, open, turned, -0.6f, 0, 4.0f) == turned);
    CHECK(camera_roomiest(&o.w, open, 0.3f, -0.6f, 0, 4.0f) == 0.3f);
    /* From the front (given the pitch camera_third gets there) the arm
     * swings out before the face, away from the wall behind. */
    world_set(&b.w, 0, GROUND, -1, B_AIR, 0); /* the step out of the way */
    CHECK(camera_roomiest(&b.w, open, 0.0f, 0.6f, 1, 4.0f) == 0.0f);
    tw_free(&b);
    tw_free(&o);
}

static void test_camera_third(void)
{
    /* F5 cycles first person, behind and in front; the free camera only
     * joins the cycle while the debug view is on. */
    CHECK(camera_next(CAM_FIRST, 0) == CAM_BEHIND && camera_next(CAM_BEHIND, 0) == CAM_FRONT);
    CHECK(camera_next(CAM_FRONT, 0) == CAM_FIRST && camera_next(CAM_FRONT, 1) == CAM_FREE);
    CHECK(camera_next(CAM_FREE, 1) == CAM_FIRST && camera_next(CAM_FREE, 0) == CAM_FIRST);
    CHECK(camera_mode_parse("back") == CAM_BEHIND && camera_mode_parse("front") == CAM_FRONT);
    CHECK(camera_mode_parse("first") == CAM_FIRST && camera_mode_parse("free") == CAM_FREE);
    CHECK(camera_mode_parse("sideways") < 0 && camera_mode_parse("") < 0);

    test_world t = {0};
    tw_init(&t);
    dvec3 head = dv3(0.5, GROUND + 1.62, 0.5);
    /* Behind, in open air: the arm reaches its length, and the camera sits
     * on the line of the player's look, so the crosshair stays true. */
    float arm = 0.0f;
    camera_view v = {0};
    for (int i = 0; i < 120; i++) v = camera_third(&t.w, &arm, head, 0.8f, -0.3f, 0, 3.5f, 1.0f / 60.0f);
    vec3 look = look_dir(0.8f, -0.3f);
    CHECK(fabsf(arm - 3.5f) < 0.02f && fabs(cam_dist(v.eye, head) - 3.5) < 0.02);
    CHECK(fabs(v.eye.x + (double)(look.x * 3.5f) - head.x) < 0.03 &&
          fabs(v.eye.y + (double)(look.y * 3.5f) - head.y) < 0.03 &&
          fabs(v.eye.z + (double)(look.z * 3.5f) - head.z) < 0.03);
    CHECK(v.yaw == 0.8f && v.pitch == -0.3f);
    /* In front, it looks back at the face. */
    v = camera_third(&t.w, &arm, head, 0.8f, -0.3f, 1, 3.5f, 1.0f / 60.0f);
    vec3 back = look_dir(v.yaw, v.pitch);
    CHECK(fabs(v.eye.x - (double)(look.x * 3.5f) - head.x) < 0.03 &&
          fabs(v.eye.y - (double)(look.y * 3.5f) - head.y) < 0.03);
    CHECK(fabsf(back.x + look.x) < 0.01f && fabsf(back.y + look.y) < 0.01f && fabsf(back.z + look.z) < 0.01f);

    /* A wall 1.5 m behind: the arm is short at once, never through it. */
    for (int y = GROUND; y < GROUND + 4; y++)
        for (int x = -4; x <= 4; x++) world_set(&t.w, x, y, 2, B_STONE, 0); /* yaw 0 looks to -z, so +z is behind */
    arm = 3.5f;
    v = camera_third(&t.w, &arm, head, 0.0f, 0.0f, 0, 3.5f, 1.0f / 60.0f);
    CHECK(v.eye.z < 2.0 - 0.1 && cam_clear(&t.w, v.eye, 0.1));

    /* A small room with a low ceiling: from every direction, the camera
     * stays out of the blocks. */
    for (int y = GROUND; y < GROUND + 4; y++)
        for (int z = -3; z <= 3; z++)
            for (int x = -3; x <= 3; x++)
                if (abs(x) == 3 || abs(z) == 3 || y == GROUND + 2) world_set(&t.w, x, y, z, B_STONE, 0);
                else world_set(&t.w, x, y, z, B_AIR, 0);
    int clear = 1;
    uint32_t seed = 7;
    for (int i = 0; i < 400; i++) {
        seed = seed * 1664525u + 1013904223u;
        float yaw = (float)(seed >> 8) / 16777216.0f * 6.2831853f;
        seed = seed * 1664525u + 1013904223u;
        float pitch = ((float)(seed >> 8) / 16777216.0f - 0.5f) * 3.0f;
        dvec3 h = dv3(-1.5 + (double)(i % 4), GROUND + 1.62, -1.5 + (double)(i / 4 % 4));
        arm = 3.5f;
        v = camera_third(&t.w, &arm, h, yaw, pitch, i & 1, 3.5f, 1.0f / 60.0f);
        clear &= cam_clear(&t.w, v.eye, 0.1);
    }
    CHECK(clear);
    tw_free(&t);

    /* Once the way clears, the arm eases back out: not in one jump, and
     * the same at 30 and 144 frames a second. */
    test_world o = {0};
    tw_init(&o);
    float early = cam_ease(&o.w, head, 1.0f, 0.1f, 60);
    float a30 = cam_ease(&o.w, head, 1.0f, 0.5f, 30), a144 = cam_ease(&o.w, head, 1.0f, 0.5f, 144);
    CHECK(early > 1.05f && early < 3.0f);
    CHECK(fabsf(a30 - a144) < 0.02f && a30 > early);

    /* A body that is down is watched around its middle, 0.8 m ahead of the
     * feet along its facing; fallen against a step, the point pulls back
     * toward the feet, out of the block, so the arm has air to grow in. */
    test_world b = {0};
    tw_init(&b);
    dvec3 feet = dv3(0.5, GROUND, 0.5);
    dvec3 mid = camera_body_pivot(&b.w, feet, 0.0f);
    CHECK(fabs(mid.z - (0.5 - 0.8)) < 1e-6 && fabs(mid.y - (GROUND + 0.5)) < 1e-6 && fabs(mid.x - 0.5) < 1e-6);
    world_set(&b.w, 0, GROUND, -1, B_STONE, 0); /* yaw 0 faces -z */
    mid = camera_body_pivot(&b.w, feet, 0.0f);
    CHECK(!block_solid(world_get(&b.w, (int)floor(mid.x), (int)floor(mid.y), (int)floor(mid.z))));
    CHECK(mid.z >= 0.0 && mid.z <= 0.5);
    float barm = 0.0f;
    for (int i = 0; i < 120; i++) (void)camera_third(&b.w, &barm, mid, 0.0f, -0.6f, 0, 4.0f, 1.0f / 60.0f);
    CHECK(barm > 3.0f);

    tw_free(&b);

    /* In front, a wall before the face shortens the arm the same way; a
     * head boxed in on every side keeps the camera at the head, and a
     * zero-length arm never leaves it. */
    test_world f = {0};
    tw_init(&f);
    for (int y = GROUND; y < GROUND + 4; y++)
        for (int x = -4; x <= 4; x++) world_set(&f.w, x, y, -1, B_STONE, 0); /* yaw 0 faces -z */
    float farm = 3.5f;
    v = camera_third(&f.w, &farm, head, 0.0f, 0.0f, 1, 3.5f, 1.0f / 60.0f);
    CHECK(v.eye.z > -0.1 && farm < 1.0f && cam_clear(&f.w, v.eye, 0.1));
    static const int NB[6][3] = {{-1, 1, 0}, {1, 1, 0}, {0, 2, 0}, {0, 0, 0}, {0, 1, 1}, {0, 1, -1}};
    for (int i = 0; i < 6; i++) world_set(&f.w, NB[i][0], GROUND + NB[i][1], NB[i][2], B_STONE, 0);
    farm = 2.0f;
    v = camera_third(&f.w, &farm, head, 1.1f, 0.4f, 0, 3.5f, 1.0f / 60.0f);
    CHECK(farm < 0.3f && cam_dist(v.eye, head) < 0.3);
    farm = 0.0f;
    v = camera_third(&o.w, &farm, head, 1.1f, 0.4f, 0, 0.0f, 1.0f / 60.0f);
    CHECK(farm == 0.0f && cam_dist(v.eye, head) < 1e-9);
    tw_free(&f);

    /* The free camera flies where it looks, at the speed asked. */
    dvec3 at = camera_fly(dv3(0, 50, 0), 0.0f, 1.5707963f, 1.0f, 0.0f, 0.0f, 8.0f, 0.5f);
    CHECK(at.y > 53.99 && fabs(at.z) < 1e-3);
    tw_free(&o);
    at = camera_fly(dv3(0, 50, 0), 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 8.0f, 0.5f);
    CHECK(fabs(at.z + 4.0) < 1e-3 && fabs(at.x) < 1e-3 && fabs(at.y - 50.0) < 1e-3);
    at = camera_fly(dv3(0, 50, 0), 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 8.0f, 0.5f);
    CHECK(fabs(at.x - 4.0) < 1e-3 && fabs(at.y - 54.0) < 1e-3);
}

static void test_camera(void)
{
    camera_anim c = {0};
    camera_init(&c);
    player p = {0};
    memset(&p, 0, sizeof p);
    p.on_ground = 1;
    p.vel = dv3(0, 0, -WALK_SPEED);
    /* Walking: the head bobs, and more than standing still (zero). */
    float lo = 0.0f, hi = -1.0f;
    for (int i = 0; i < 240; i++) {
        camera_pose o = camera_update(&c, &p, 0.0f, 0.0f, 1, 1, 1.0f / 60.0f);
        if (i > 60) {
            lo = fminf(lo, o.dy);
            hi = fmaxf(hi, o.dy);
        }
        CHECK(o.fov_scale == 1.0f || i < 1);
    }
    CHECK(lo < -0.02f && hi > -0.005f);
    /* Bobbing off: no offset at all. */
    camera_pose off = camera_update(&c, &p, 0.0f, 0.0f, 0, 1, 1.0f / 60.0f);
    CHECK(off.dx == 0.0f && off.dy == 0.0f && off.roll == 0.0f);
    /* Sprinting widens the view by up to 12%. */
    p.sprinting = 1;
    p.vel = dv3(0, 0, -SPRINT_SPEED);
    camera_pose o = {0};
    for (int i = 0; i < 120; i++) o = camera_update(&c, &p, 0.0f, 0.0f, 1, 1, 1.0f / 60.0f);
    CHECK(o.fov_scale > 1.11f && o.fov_scale <= 1.12f);
    o = camera_update(&c, &p, 0.0f, 0.0f, 1, 0, 1.0f / 60.0f);
    CHECK(o.fov_scale == 1.0f);
    /* A hard landing dips the head, which comes back within half a second. */
    camera_init(&c);
    memset(&p, 0, sizeof p);
    p.on_ground = 1;
    float deepest = 0.0f;
    for (int i = 0; i < 60; i++) {
        o = camera_update(&c, &p, i == 0 ? 10.0f : 0.0f, 0.0f, 1, 1, 1.0f / 60.0f);
        deepest = fminf(deepest, o.dy);
    }
    CHECK(deepest < -0.1f && fabsf(o.dy) < 0.02f);
    /* A crouch lowers the eyes as far as the posture says, even with
     * bobbing off, and sitting lowers them further. */
    p.posture.crouch = 1.0f;
    for (int i = 0; i < 60; i++) o = camera_update(&c, &p, 0.0f, 0.0f, 0, 0, 1.0f / 60.0f);
    CHECK(fabsf(o.dy - (posture_eye(&p.posture) - (float)PLAYER_EYE)) < 0.01f && o.dy < -0.25f);
    p.posture = (posture){.kind = POSTURE_SIT, .from = POSTURE_SIT};
    for (int i = 0; i < 60; i++) o = camera_update(&c, &p, 0.0f, 0.0f, 0, 0, 1.0f / 60.0f);
    CHECK(fabsf(o.dy - (posture_eye(&p.posture) - (float)PLAYER_EYE)) < 0.01f);
}

static double slide_distance(uint8_t floor_block)
{
    test_world t = {0};
    tw_init(&t);
    for (int z = -30; z <= 30; z++)
        for (int x = -2; x <= 2; x++) world_set(&t.w, x, GROUND - 1, z, floor_block, 0);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 20.5);
    p.vel = dv3(0, 0, -4.0);
    player_input idle = {0};
    double z0 = p.pos.z;
    run_steps(&t, &p, &idle, 600);
    double d = z0 - p.pos.z;
    tw_free(&t);
    return d;
}

static void test_friction(void)
{
    double stone = slide_distance(B_STONE), ice = slide_distance(B_ICE);
    /* v^2 / (2 a), with feet braking at twice the sliding friction up to
     * the legs' 1.2 g: stone ~0.68 m, ice ~14 m. */
    CHECK(stone > 0.6 && stone < 0.75);
    CHECK(ice > 10.0 * stone);
}

static void test_structure(void)
{
    test_world t = {0};
    tw_init(&t);
    physics *ph = &t.ph;

    /* Stone cantilever: 7 blocks out from a pillar holds, the 8th breaks. */
    int x0 = 0, z0 = 0, top = GROUND + 5;
    for (int y = GROUND; y <= top; y++) world_set(&t.w, x0, y, z0, B_STONE, 0);
    for (int i = 1; i <= 7; i++) world_set(&t.w, x0 + i, top, z0, B_STONE, 0);
    CHECK(physics_check_structure(ph, x0 + 7, top, z0) == 0);
    world_set(&t.w, x0 + 8, top, z0, B_STONE, 0);
    CHECK(physics_check_structure(ph, x0 + 8, top, z0) == 1);
    CHECK(world_get(&t.w, x0 + 8, top, z0) == B_AIR);
    CHECK(ph->body_count == 1);

    /* Knock out the pillar: the whole arm comes down. */
    ph->body_count = 0;
    world_set(&t.w, x0, GROUND + 2, z0, B_AIR, 0);
    int fell = physics_check_structure(ph, x0, GROUND + 2, z0);
    CHECK(fell == 3 + 7); /* pillar above the gap plus the arm */

    /* The bodies fall, land and re-solidify. */
    player p = {0};
    player_spawn(&p, &t.w, 10.5, 10.5);
    player_input idle = {0};
    run_steps(&t, &p, &idle, 240);
    CHECK(ph->body_count == 0);
    CHECK(world_get(&t.w, x0 + 3, GROUND, z0) == B_STONE);

    /* Sand stuck to a wall falls; sand on the ground stays. */
    world_set(&t.w, 5, GROUND, 5, B_STONE, 0);
    world_set(&t.w, 5, GROUND + 1, 5, B_STONE, 0);
    world_set(&t.w, 6, GROUND + 1, 5, B_SAND, 0);
    CHECK(physics_check_structure(ph, 6, GROUND + 1, 5) == 1);
    ph->body_count = 0;

    /* Timber: cut a tree's trunk and the tree comes down. */
    int tx = -8, tz = -8;
    for (int y = GROUND; y < GROUND + 5; y++) world_set(&t.w, tx, y, tz, B_LOG, 0);
    for (int dz = -1; dz <= 1; dz++)
        for (int dx = -1; dx <= 1; dx++)
            if (dx || dz) world_set(&t.w, tx + dx, GROUND + 4, tz + dz, B_LEAVES, 0);
    ph->struct_count = 0;
    world_set(&t.w, tx, GROUND, tz, B_AIR, 0);
    CHECK(physics_check_structure(ph, tx, GROUND, tz) == 4 + 8);
    tw_free(&t);
}

/* Queued checks run under a work budget, not a time budget: how many a step
 * gets through must not depend on how fast the machine is. */
static void test_structure_budget(void)
{
    test_world t = {0};
    tw_init(&t);
    physics *ph = &t.ph;
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    player_input idle = {0};

    /* Cheap checks in empty sky: several fit in a step, the same number
     * every step. */
    ph->struct_head = ph->struct_count = 0;
    for (int i = 0; i < 20; i++) ph->struct_queue[i] = (ipos){i, WORLD_H - 1, 0};
    ph->struct_count = 20;
    for (int s = 0; s < 4; s++) {
        int before = ph->struct_count;
        physics_step(ph, &p, &idle);
        CHECK(before - ph->struct_count == 5);
    }

    /* Checks through solid ground cost more: one per step. */
    ph->struct_head = ph->struct_count = 0;
    for (int i = 0; i < 3; i++) ph->struct_queue[i] = (ipos){i, GROUND, 8};
    ph->struct_count = 3;
    for (int s = 0; s < 3; s++) {
        physics_step(ph, &p, &idle);
        CHECK(ph->struct_count == 2 - s);
    }
    tw_free(&t);
}

static void test_buoyancy(void)
{
    test_world t = {0};
    tw_init(&t);
    /* A 6-deep pool. */
    for (int y = GROUND - 6; y < GROUND; y++)
        for (int z = -3; z <= 3; z++)
            for (int x = -3; x <= 3; x++) world_set(&t.w, x, y, z, B_WATER, 0);
    fluid_forget(&t.ph.fl); /* level pool: nothing to simulate */

    t.ph.bodies[0] = (body){.pos = dv3(0, GROUND - 5, 0), .prev_pos = dv3(0, GROUND - 5, 0), .block = B_LOG};
    t.ph.bodies[1] = (body){.pos = dv3(2, GROUND - 1, 2), .prev_pos = dv3(2, GROUND - 1, 2), .block = B_STONE};
    t.ph.body_count = 2;
    player p = {0};
    player_spawn(&p, &t.w, 20.5, 20.5);
    player_input idle = {0};
    double max_log_y = 0;
    for (int i = 0; i < 400 && t.ph.body_count; i++) {
        physics_step(&t.ph, &p, &idle);
        for (int b = 0; b < t.ph.body_count; b++)
            if (t.ph.bodies[b].block == B_LOG && t.ph.bodies[b].pos.y > max_log_y) max_log_y = t.ph.bodies[b].pos.y;
    }
    /* The log (600 kg/m^3) rose towards the surface; the stone sank to the
     * pool floor and set there. */
    CHECK(max_log_y > GROUND - 2.0);
    CHECK(world_get(&t.w, 2, GROUND - 6, 2) == B_STONE);
    tw_free(&t);
}

/* A swimmer pressing toward the bank with jump held, in a pool whose
 * banks rise `bank` blocks above the water (0: level with it). Returns the
 * player once they stand on dry ground, or after `seconds`. */
static player swim_to_bank(int bank, float forward, double seconds)
{
    test_world t = {0};
    tw_init(&t);
    for (int y = GROUND - 6; y < GROUND; y++)
        for (int z = -3; z <= 3; z++)
            for (int x = -3; x <= 3; x++) world_set(&t.w, x, y, z, B_WATER, 0);
    for (int y = GROUND; y < GROUND + bank; y++)
        for (int z = -4; z <= 4; z++) world_set(&t.w, 4, y, z, B_STONE, 0);
    fluid_forget(&t.ph.fl);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    p.pos = dv3(1.5, GROUND - 2.0, 0.5);
    p.prev_pos = p.pos;
    p.on_ground = 0;
    p.yaw = 1.5707963f; /* facing +x, the bank at x = 4 */
    player_input in = {0};
    in.forward = forward;
    in.jump = 1;
    for (int i = 0; i < (int)(seconds * 60.0) && !(p.on_ground && p.submerged == 0.0); i++)
        physics_step(&t.ph, &p, &in);
    tw_free(&t);
    return p;
}

static void test_swim_out(void)
{
    /* A swimmer gets out the way people do: hands on the edge, then press
     * up and over. Onto a bank level with the water, and onto one a block
     * above it, the swimmer ends up standing on top, out of the water. */
    player p = swim_to_bank(0, 1.0f, 10.0);
    CHECK(p.pos.x + PLAYER_HALF_W > 4.0 && fabs(p.pos.y - GROUND) < 0.01 && p.on_ground && p.submerged == 0.0);
    p = swim_to_bank(1, 1.0f, 10.0);
    CHECK(p.pos.x + PLAYER_HALF_W > 4.0 && fabs(p.pos.y - (GROUND + 1)) < 0.01 && p.on_ground);
    /* A wall two blocks above the water is out of reach. */
    p = swim_to_bank(2, 1.0f, 10.0);
    CHECK(p.pos.x < 4.0 && p.pos.y < GROUND);
    /* Treading water lifts the head out, not the whole body. */
    p = swim_to_bank(0, 0.0f, 10.0);
    CHECK(p.pos.y < GROUND && p.pos.x < 4.0);

    /* On dry land a wall two blocks high can't be climbed this way. */
    test_world t = {0};
    tw_init(&t);
    for (int y = GROUND; y < GROUND + 2; y++)
        for (int z = -4; z <= 4; z++) world_set(&t.w, 4, y, z, B_STONE, 0);
    player q = {0};
    player_spawn(&q, &t.w, 2.5, 0.5);
    q.yaw = 1.5707963f;
    player_input in = {0};
    in.forward = 1.0f;
    in.jump = 1;
    for (int i = 0; i < 180; i++) physics_step(&t.ph, &q, &in);
    CHECK(q.pos.x < 4.0 && q.pos.y < GROUND + 1.0);
    tw_free(&t);
}

static void test_settle(void)
{
    test_world t = {0};
    tw_init(&t);
    /* Falling bodies are put back into the world before a save. */
    t.ph.bodies[0] = (body){.pos = dv3(2, GROUND + 6.3, 2), .block = B_SAND};
    t.ph.bodies[1] = (body){.pos = dv3(40, GROUND + 3, 2), .block = B_STONE}; /* another column */
    t.ph.body_count = 2;
    physics_settle_bodies(&t.ph, world_column(&t.w, 0, 0));
    CHECK(t.ph.body_count == 1 && t.ph.bodies[0].block == B_STONE);
    CHECK(world_get(&t.w, 2, GROUND, 2) == B_SAND); /* dropped onto the ground */
    physics_settle_bodies(&t.ph, NULL);
    CHECK(t.ph.body_count == 0 && world_get(&t.w, 40, GROUND, 2) == B_STONE);
    tw_free(&t);
}

static long total_water(const world *w, int r)
{
    long v = 0;
    for (int y = 1; y < 40; y++)
        for (int z = -r; z <= r; z++)
            for (int x = -r; x <= r; x++) v += world_water_level(w, x, y, z);
    return v;
}

static void test_fluid(void)
{
    test_world t = {0};
    tw_init(&t);
    /* Pour 5 full blocks of water from above onto flat ground. */
    for (int y = GROUND + 3; y < GROUND + 8; y++) world_set(&t.w, 0, y, 0, B_WATER, 0);
    long before = total_water(&t.w, 20);
    CHECK(before == 5 * FLUID_FULL);
    int ticks = 0;
    while (fluid_pending(&t.ph.fl) && ticks < 500) {
        physics_fluid_tick(&t.ph);
        ticks++;
    }
    CHECK(ticks < 500);                       /* it settles */
    CHECK(total_water(&t.w, 20) == before);   /* and conserves volume */
    CHECK(world_get(&t.w, 0, GROUND + 3, 0) == B_AIR); /* nothing left hanging */
    CHECK(world_water_level(&t.w, 0, GROUND, 0) > 0);
    tw_free(&t);
}

static void test_raycast(void)
{
    test_world t = {0};
    tw_init(&t);
    ray_hit h = physics_raycast(&t.w, dv3(0.5, GROUND + 1.6, 0.5), v3(0, -1, 0), 5.0);
    CHECK(h.hit && h.block.y == GROUND - 1 && h.before.y == GROUND && h.id == B_GRASS);
    h = physics_raycast(&t.w, dv3(0.5, GROUND + 1.6, 0.5), v3(0, 1, 0), 5.0);
    CHECK(!h.hit);
    tw_free(&t);
}

/* ---------------------------------------------------------------- health */

static float wave_span(const float *w)
{
    float lo = w[0], hi = w[0];
    for (int i = 1; i < HEALTH_WAVE_LEN; i++) {
        if (w[i] < lo) lo = w[i];
        if (w[i] > hi) hi = w[i];
    }
    return hi - lo;
}

/* A healthy adult at rest reads like one, and the monitor traces move. */
static void test_health_rest(void)
{
    health *h = new_body(1);
    health_env e = calm_env();
    live(h, &e, 120.0);
    CHECK(!h->dead && h->conscious == CONS_ALERT);
    CHECK(h->hr > 55.0f && h->hr < 90.0f);
    CHECK(h->map > 80.0f && h->map < 105.0f);
    CHECK(h->sbp > h->dbp && h->sbp < 140.0f);
    CHECK(health_spo2_reading(h) >= 95);
    CHECK(h->rr > 10.0f && h->rr < 20.0f);
    CHECK(fabsf(h->temp - 37.0f) < 0.3f);
    CHECK(wave_span(h->ecg) > 0.8f);   /* QRS complexes */
    CHECK(wave_span(h->art) > 25.0f);  /* pulse pressure */
    CHECK(wave_span(h->capno) > 25.0f); /* breaths */
    char buf[96] = {0};
    for (int p = 0; p < BP_COUNT; p++) {
        CHECK(health_part_status(h, p, buf, sizeof buf) == 0);
        CHECK(!strcmp(buf, "OK"));
    }
    mem_free(h);
}

/* Sprinting drives the heart and lungs up and spends the anaerobic
 * reserve; rest brings them back. */
static void test_health_exercise(void)
{
    health *h = new_body(2);
    health_env e = calm_env();
    live(h, &e, 30.0);
    float hr0 = h->hr;
    e.speed = 6.5;
    float sbp_max = 0.0f; /* the systolic peaks within the first minute */
    for (int i = 0; i < 60; i++) {
        live(h, &e, 1.0);
        sbp_max = fmaxf(sbp_max, h->sbp);
    }
    CHECK(h->hr > 150.0f && sbp_max > 150.0f && h->rr > 25.0f);
    CHECK(health_stamina(h) < 0.5f);
    CHECK(h->lactate > 4.0f);
    health_limits l = health_get_limits(h);
    CHECK(l.move_scale <= 1.0f);
    e.speed = 0.0;
    live(h, &e, 240.0);
    CHECK(h->hr < hr0 + 30.0f);
    CHECK(health_stamina(h) > 0.6f);
    mem_free(h);
}

/* A cut artery drains blood fast, the heart races to hold pressure, and a
 * pressure dressing applied early stops most of it. */
static void test_health_bleeding(void)
{
    health *a = new_body(3), *b = new_body(3);
    health_env e = calm_env();
    health_cut(a, BP_LLEG, 0.8f, 1, 0.2f);
    health_cut(b, BP_LLEG, 0.8f, 1, 0.2f);
    inventory ia = {0}, ib = {0};
    inv_init(&ia);
    inv_init(&ib);
    inv_add(&ib, I_BANDAGE, 1);
    char msg[128] = {0};
    CHECK(health_treat(b, &ib, BP_LLEG, TREAT_BANDAGE, 0, msg, sizeof msg) == 1);
    CHECK(inv_count(&ib, I_BANDAGE) == 0);
    live(a, &e, 60.0);
    live(b, &e, 60.0);
    CHECK(a->bleed_ext > 200.0f);
    CHECK(b->bleed_ext < 0.5f * a->bleed_ext);
    CHECK(a->blood < BLOOD_NORMAL - 0.4f);
    CHECK(a->hr > b->hr);
    live(a, &e, 240.0);
    live(b, &e, 240.0);
    CHECK(a->conscious != CONS_ALERT); /* class IV haemorrhage */
    CHECK(health_spo2_reading(a) < 0 || a->down > 0.0f); /* no pulse at the finger, or fainted */
    CHECK(b->conscious == CONS_ALERT && b->blood > a->blood + 0.5f);
    /* A second dressing needs supplies: two plant fibres make one. */
    CHECK(health_treat(a, &ia, BP_LLEG, TREAT_BANDAGE, 0, msg, sizeof msg) == 0); /* none left */
    inv_add(&ia, I_FIBRE, 2);
    CHECK(health_treat(a, &ia, BP_LLEG, TREAT_BANDAGE, 0, msg, sizeof msg) == (health_awake(a)));
    CHECK(health_treat(b, &ib, BP_HEAD, TREAT_BANDAGE, 0, msg, sizeof msg) == 0); /* no wound there */
    mem_free(a);
    mem_free(b);
}

/* Holding breath under water: oxygen falls, then consciousness, then the
 * heart stops. Surfacing in time recovers. */
static void test_health_drowning(void)
{
    health *h = new_body(4);
    health_env e = calm_env();
    e.airway = AIRWAY_WATER;
    e.submerged = 1.0;
    live(h, &e, 45.0);
    CHECK(!h->breathing && h->conscious == CONS_ALERT);
    float sat = h->sao2;
    health *s = new_body(4);
    *s = *h;
    health_env air = calm_env();
    air.submerged = 0.8;
    live(s, &air, 30.0);
    CHECK(!s->dead && s->breathing && s->sao2 > 0.93f && s->lung_water < 0.01f);
    /* Past the breaking point the body gasps and inhales water. */
    live(h, &e, 60.0);
    CHECK(h->sao2 < sat - 0.2f);
    CHECK(h->hr < 70.0f); /* diving reflex */
    CHECK(h->lung_water > 0.05f);
    char buf[64] = {0};
    CHECK(health_organ_status(h, ORG_LUNGS, buf, sizeof buf) >= 2);
    for (int i = 0; i < 1800 && !h->dead; i++) live(h, &e, 1.0); /* the cold water slows the brain's end */
    CHECK(h->dead && h->cause == DEATH_DROWNING);
    mem_free(h);
    mem_free(s);
}

/* Falls: a short drop is harmless, a high one breaks legs, and a broken
 * leg stops sprinting and jumping until it is splinted and healed. */
static void test_health_fractures(void)
{
    health *h = new_body(5);
    inventory inv = {0};
    inv_init(&inv);
    health_env e = calm_env();
    health_fall(h, sqrt(2.0 * 9.81 * 1.2), 1.0); /* jumping off a block */
    live(h, &e, 5.0);
    int broken = 0;
    for (int p = 0; p < BP_COUNT; p++) broken += h->part[p].fracture != FX_NONE;
    CHECK(broken == 0);
    health_limits l = health_get_limits(h);
    CHECK(l.can_jump && l.can_sprint && l.move_scale > 0.99f);

    health_break_bone(h, BP_RLEG, 0);
    live(h, &e, 5.0);
    CHECK(h->part[BP_RLEG].fracture == FX_CLOSED);
    l = health_get_limits(h);
    CHECK(!l.can_sprint && !l.can_jump && l.move_scale < 0.6f);
    char msg[128] = {0}, buf[96] = {0};
    CHECK(health_part_status(h, BP_RLEG, buf, sizeof buf) >= 2);
    CHECK(strstr(buf, "closed fracture") != NULL);
    float pain = h->part[BP_RLEG].pain;
    CHECK(health_treat(h, &inv, BP_RLEG, TREAT_SPLINT, 0, msg, sizeof msg) == 0); /* nothing to splint with */
    inv_add(&inv, I_STICK, 2);
    inv_add(&inv, I_FIBRE, 1);
    CHECK(health_treat(h, &inv, BP_RLEG, TREAT_SPLINT, 0, msg, sizeof msg) == 1);
    CHECK(h->part[BP_RLEG].splinted && inv_count(&inv, I_STICK) == 0 && inv_count(&inv, I_FIBRE) == 0);
    live(h, &e, 5.0);
    CHECK(h->part[BP_RLEG].pain < pain);
    CHECK(health_treat(h, &inv, BP_HEAD, TREAT_SPLINT, 0, msg, sizeof msg) == 0);

    /* 20 m onto stone: at best both legs broken. */
    health *f = new_body(6);
    health_fall(f, sqrt(2.0 * 9.81 * 20.0), 1.0);
    live(f, &e, 10.0);
    CHECK(f->dead || f->part[BP_LLEG].fracture || f->part[BP_RLEG].fracture);
    mem_free(h);
    mem_free(f);
}

/* A dirty wound left alone gets infected, then septic with a fever; the
 * same wound cleaned and treated with antibiotics does not. */
static void test_health_infection(void)
{
    health *a = new_body(7), *b = new_body(7);
    health_env e = calm_env();
    e.speed = 0.0;
    health_cut(a, BP_RARM, 0.6f, 0, 0.5f);
    health_cut(b, BP_RARM, 0.6f, 0, 0.5f);
    char msg[128] = {0};
    inventory inv = {0};
    inv_init(&inv);
    inv_add(&inv, I_ANTISEPTIC, 1);
    inv_add(&inv, I_ANTIBIOTIC, 1);
    inv_add(&inv, I_BANDAGE, 1);
    CHECK(health_treat(b, &inv, BP_RARM, TREAT_DISINFECT, 0, msg, sizeof msg) == 1);
    CHECK(health_treat(b, &inv, BP_RARM, TREAT_BANDAGE, 0, msg, sizeof msg) == 1);
    CHECK(health_treat(b, &inv, BP_RARM, TREAT_ANTIBIOTIC, 0, msg, sizeof msg) == 1);
    CHECK(inv_count(&inv, I_ANTISEPTIC) + inv_count(&inv, I_ANTIBIOTIC) + inv_count(&inv, I_BANDAGE) == 0);
    /* 36 hours on the game clock. Food and water keep both bodies from
     * starving meanwhile. */
    for (int m = 0; m < 30; m++) {
        a->stomach_water = b->stomach_water = 0.3f;
        a->stomach_kcal = b->stomach_kcal = 300.0f;
        live(a, &e, 1.2 * GAME_H);
        live(b, &e, 1.2 * GAME_H);
    }
    float inf_a = a->wound_count ? a->wounds[0].infection : 0.0f;
    float inf_b = b->wound_count ? b->wounds[0].infection : 0.0f;
    CHECK(inf_a > 0.6f);
    CHECK(a->sepsis > 0.3f && a->temp > 38.0f && a->hr > 90.0f);
    CHECK(inf_b < 0.2f && b->sepsis < 0.05f);
    char buf[96] = {0};
    CHECK(health_part_status(a, BP_RARM, buf, sizeof buf) == 3);
    CHECK(strstr(buf, "infection") != NULL);
    mem_free(a);
    mem_free(b);
}

/* Thirst and hunger build on the game clock; drinking and eating fix
 * them, and breaking leaves finds food. */
static void test_health_needs(void)
{
    health *h = new_body(8);
    inventory inv = {0};
    inv_init(&inv);
    health_env e = calm_env();
    live(h, &e, 12.0 * GAME_H); /* half a game day */
    float hyd = health_hydration(h), hun = health_hunger(h);
    CHECK(hyd < 0.9f && hun > 0.2f);
    char msg[128] = {0};
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DRINK, 0, msg, sizeof msg) == 0); /* no water in reach */
    for (int i = 0; i < 4; i++) {
        CHECK(health_treat(h, &inv, BP_CHEST, TREAT_DRINK, 1, msg, sizeof msg) == 1);
        live(h, &e, 30.0);
    }
    CHECK(health_hydration(h) > hyd);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_EAT, 0, msg, sizeof msg) == 0); /* no food */
    uint32_t rng = 99;
    item_stack drops[3] = {0};
    CHECK(item_drops(B_LOG, &rng, drops) == 1 && drops[0].id == B_LOG);
    for (int i = 0; i < 60; i++) {
        int n = item_drops(B_LEAVES, &rng, drops);
        for (int k = 0; k < n; k++) inv_add(&inv, drops[k].id, drops[k].count);
    }
    CHECK(inv_count(&inv, I_FIBRE) > 10 && inv_count(&inv, I_APPLE) > 0);
    int apples = inv_count(&inv, I_APPLE);
    CHECK(health_treat(h, &inv, BP_CHEST, TREAT_EAT, 0, msg, sizeof msg) == 1);
    CHECK(inv_count(&inv, I_APPLE) == apples - 1);
    mem_free(h);
}

/* The game side: landings from the player physics become injuries, and a
 * broken leg slows the player's input. */
static void test_survival(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_input idle = {0};
    health *h = new_body(9);

    /* Stepping off one block: no injury. */
    player_spawn(&p, &t.w, 4.5, 4.5);
    p.pos.y = GROUND + 1.0;
    for (int i = 0; i < 120; i++) {
        survival_before b = survival_capture(&p);
        physics_step(&t.ph, &p, &idle);
        survival_impacts(h, &t.w, &t.ph.contact[0], &p, &b);
    }
    CHECK(p.on_ground && h->wound_count == 0 && !h->part[BP_LLEG].fracture && !h->part[BP_RLEG].fracture);

    /* 12 m onto grass: the legs take it. */
    p.pos.y = GROUND + 12.0;
    p.vel = dv3(0, 0, 0);
    p.on_ground = 0;
    float before = h->part[BP_LLEG].integrity + h->part[BP_RLEG].integrity;
    for (int i = 0; i < 240; i++) {
        survival_before b = survival_capture(&p);
        physics_step(&t.ph, &p, &idle);
        survival_impacts(h, &t.w, &t.ph.contact[0], &p, &b);
    }
    CHECK(p.on_ground);
    CHECK(h->part[BP_LLEG].integrity + h->part[BP_RLEG].integrity < before - 0.2f);

    /* Environment: air at the eyes on dry land, water when submerged. */
    health_env e = {0};
    survival_before b = survival_capture(&p);
    survival_env(&t.w, &p, &b, 0, &e);
    CHECK(e.airway == AIRWAY_AIR && e.on_ground);
    for (int y = GROUND; y < GROUND + 3; y++) world_set(&t.w, 4, y, 4, B_WATER, 0);
    survival_env(&t.w, &p, &b, 0, &e);
    CHECK(e.airway == AIRWAY_WATER);

    /* Input limits follow the body; flying ignores them. */
    health *k = new_body(10);
    health_break_bone(k, BP_LLEG, 0);
    player_input in = {.forward = 1.0f, .jump = 1, .sprint = 1};
    p.submerged = 0.0;
    survival_limit_input(k, &p, &in);
    CHECK(in.forward < 0.6f && !in.jump && !in.sprint);
    /* Walking diagonally is no faster than straight on when hurt. */
    player_input diag = {.forward = 1.0f, .right = 1.0f};
    survival_limit_input(k, &p, &diag);
    CHECK(fabsf(hypotf(diag.forward, diag.right) - in.forward) < 1e-5f);
    player_input fly = {.forward = 1.0f, .jump = 1, .sprint = 1};
    p.flying = 1;
    survival_limit_input(k, &p, &fly);
    CHECK(fly.forward == 1.0f && fly.jump && fly.sprint);

    /* Breaking glass by hand cuts the arm. */
    health *g = new_body(11);
    for (int i = 0; i < 3; i++) survival_on_break(g, B_GLASS);
    CHECK(g->wound_count == 3 && g->wounds[0].part == BP_RARM);

    mem_free(h);
    mem_free(k);
    mem_free(g);
    tw_free(&t);
}

/* The UI batch: text metrics, wrapping, clipping to the buffer, and whole
 * HUD/panel/death screens fitting in it. */
static void test_ui(void)
{
    CHECK(ui_text_width("", 1) == 0.0f);
    CHECK(ui_text_width("abc", 1) == 17.0f); /* 3 x 6 px advance, no trailing gap */
    CHECK(ui_text_width("abc", 2) == 34.0f);
    CHECK(ui_text_width("ab\nabcd", 1) == 23.0f);
    CHECK(ui_scale_for(1280, 720) == 2 && ui_scale_for(640, 360) == 1 && ui_scale_for(320, 200) == 1);

    enum { MAXQ = 8192 };
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * MAXQ);
    ui u = {0};
    ui_begin(&u, mem, MAXQ, 1280, 720);
    CHECK(u.w == 640.0f && u.h == 360.0f);
    CHECK(ui_text(&u, 0, 0, 1, 0xffffffffu, "a b") == 17.0f);
    CHECK(u.quads == 2); /* spaces draw nothing */
    int lines = ui_text_wrap(&u, 0, 0, 59, 5, 1, 0xffffffffu, "one two three four five six");
    CHECK(lines == 3); /* 10 columns: "one two", "three four", "five six" */
    CHECK(ui_text_wrap(&u, 0, 0, 59, 2, 1, 0xffffffffu, "one two three four five six") == 2);
    CHECK(ui_text_wrap(&u, 0, 0, 29, 3, 1, 0xffffffffu, "unbreakableword") == 3); /* hard breaks */

    /* A full buffer drops quads instead of writing past it. */
    ui small = {0};
    ui_begin(&small, mem, 3, 640, 360);
    ui_text(&small, 0, 0, 1, 0xffffffffu, "abcdef");
    CHECK(small.quads == 3 && small.overflow == 3);
    ui none = {0};
    ui_begin(&none, NULL, MAXQ, 640, 360);
    ui_rect(&none, 0, 0, 10, 10, 0xffffffffu);
    CHECK(none.quads == 0);

    /* Real screens, badly hurt, fit the renderer's buffer. */
    health *h = new_body(12);
    health_env e = calm_env();
    health_cut(h, BP_LLEG, 0.8f, 1, 0.3f);
    health_cut(h, BP_LARM, 0.4f, 0, 0.3f);
    health_break_bone(h, BP_RARM, 0);
    health_break_bone(h, BP_RLEG, 1);
    live(h, &e, 30.0);
    hud_state s = {0};
    s.held = "stone";
    ui_begin(&u, mem, MAXQ, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(u.overflow == 0 && u.quads > 200);
    s.panel = 1;
    for (s.sel = 0; s.sel < BP_COUNT; s.sel++) {
        ui_begin(&u, mem, MAXQ, 1280, 720);
        hud_draw(&u, h, &s);
        CHECK(u.overflow == 0 && u.quads > 600); /* no vest: no monitor */
    }
    health_env drown = calm_env();
    drown.airway = AIRWAY_WATER;
    drown.submerged = 1.0;
    live(h, &drown, 600.0);
    CHECK(h->dead);
    ui_begin(&u, mem, MAXQ, 1280, 720);
    hud_draw(&u, h, &s);
    CHECK(u.overflow == 0 && u.quads > 20);
    mem_free(h);
    mem_free(mem);
}

static int test_accept(void *user, item_stack s) { return s.count - inv_add(user, s.id, s.count); }

/* Field by field: the struct has padding, so memcmp is not a comparison. */
static int inv_equal(const inventory *a, const inventory *b)
{
    if (a->selected != b->selected || a->cursor.id != b->cursor.id || a->cursor.count != b->cursor.count) return 0;
    for (int i = 0; i < INV_SLOTS; i++)
        if (a->slot[i].id != b->slot[i].id || a->slot[i].count != b->slot[i].count) return 0;
    return 1;
}

/* The first slot holding id, or -1. */
static int slot_of(const inventory *inv, item_id id)
{
    for (int i = 0; i < INV_SLOTS; i++)
        if (inv->slot[i].id == id) return i;
    return -1;
}

static void test_player_record(const inventory *kept);

static void test_inventory(void)
{
    inventory inv = {0};
    inv_init(&inv);
    /* Stacks fill up to their size, the hotbar first; the rest overflows. */
    CHECK(inv_add(&inv, B_STONE, 100) == 0);
    CHECK(inv.slot[0].id == B_STONE && inv.slot[0].count == 64 && inv.slot[1].count == 36);
    CHECK(inv_add(&inv, I_BUCKET, 3) == 0 && inv.slot[2].count == 1 && inv.slot[4].id == I_BUCKET);
    CHECK(inv_add(&inv, B_WATER, 1) == 1 && inv_add(&inv, B_BEDROCK, 2) == 2); /* not items */
    CHECK(inv_count(&inv, B_STONE) == 100);
    inventory full = {0};
    inv_init(&full);
    CHECK(inv_add(&full, B_DIRT, 64 * INV_SLOTS + 5) == 5);
    /* Taking empties the backpack end first. */
    CHECK(inv_take(&inv, B_STONE, 40) == 40 && inv.slot[0].count == 60 && inv.slot[1].count == 0 &&
          inv.slot[1].id == 0);
    CHECK(inv_take(&inv, B_STONE, 1000) == 60 && inv_count(&inv, B_STONE) == 0);

    /* Clicks: pick up, split, place one, merge, swap, shift-move. */
    inv_init(&inv);
    inv_add(&inv, B_SAND, 10);
    inv_click(&inv, 0, 1, 0); /* right on 10: take 5 */
    CHECK(inv.cursor.count == 5 && inv.slot[0].count == 5);
    inv_click(&inv, 9, 1, 0); /* right on empty: place one */
    CHECK(inv.slot[9].id == B_SAND && inv.slot[9].count == 1 && inv.cursor.count == 4);
    inv_click(&inv, 0, 0, 0); /* left on same: merge */
    CHECK(inv.slot[0].count == 9 && inv.cursor.count == 0 && inv.cursor.id == 0);
    inv_add(&inv, B_LOG, 3); /* goes to slot 1 */
    inv_click(&inv, 1, 0, 0);
    CHECK(inv.cursor.id == B_LOG && inv.slot[1].count == 0);
    inv_click(&inv, 0, 0, 0); /* swap with the sand */
    CHECK(inv.slot[0].id == B_LOG && inv.cursor.id == B_SAND && inv.cursor.count == 9);
    item_stack left = inv_return_cursor(&inv);
    CHECK(left.count == 0 && inv_count(&inv, B_SAND) == 10);
    inv_click(&inv, 0, 0, 1); /* shift: hotbar to backpack */
    CHECK(inv.slot[0].count == 0 && inv_count(&inv, B_LOG) == 3);
    for (int i = 0; i < INV_HOTBAR; i++) CHECK(inv.slot[i].id != B_LOG);

    /* Crafting: needs the inputs, fire where it says so, and room. */
    inv_init(&inv);
    inv_add(&inv, B_LOG, 1);
    CHECK(inv_craft(&inv, 0, 0) && inv_count(&inv, B_PLANKS) == 4 && inv_count(&inv, B_LOG) == 0);
    CHECK(!inv_craft(&inv, 0, 0));
    int glass = -1;
    for (int r = 0; r < g_recipe_count; r++)
        if (g_recipes[r].out.id == B_GLASS) glass = r;
    CHECK(glass >= 0);
    inv_add(&inv, B_SAND, 2);
    CHECK(!inv_can_craft(&inv, glass, 0) && inv_can_craft(&inv, glass, 1));
    CHECK(inv_craft(&inv, glass, 1) && inv_count(&inv, B_GLASS) == 1 && inv_count(&inv, B_SAND) == 0);

    /* The kit: supplies in the backpack, an empty hand. */
    inv_starting_kit(&inv);
    CHECK(inv_count(&inv, I_BANDAGE) == 3 && inv_count(&inv, I_APPLE) == 3 && inv.slot[0].count == 0);

    /* Encoding round-trips; corrupt bytes are rejected untouched. */
    inv.selected = 4;
    inv.cursor = (item_stack){I_STICK, 7, 0};
    uint8_t buf[INV_ENCODED_SIZE] = {0};
    CHECK(inv_encode(&inv, buf, sizeof buf) == INV_ENCODED_SIZE);
    inventory back = {0};
    CHECK(inv_decode(&back, buf, sizeof buf) == 0 && inv_equal(&back, &inv));
    /* Slots are 6 bytes: u32 id little-endian, count, wear. */
    buf[8] = B_BEDROCK;
    buf[8 + 4] = 1;
    CHECK(inv_decode(&back, buf, sizeof buf) == -1);
    inv_encode(&inv, buf, sizeof buf);
    int band = slot_of(&inv, I_BANDAGE);
    CHECK(band >= 0);
    buf[8 + 6 * band + 4] = 200; /* 200 bandages in a stack of 16 */
    CHECK(inv_decode(&back, buf, sizeof buf) == -1);
    CHECK(inv_decode(&back, buf, sizeof buf - 1) == -1);
    /* Reserved bytes are zero in every INV3 written, so anything else
     * is a layout this build does not know. */
    for (int k = 5; k <= 7; k++) {
        inv_encode(&inv, buf, sizeof buf);
        buf[k] = 1;
        CHECK(inv_decode(&back, buf, sizeof buf) == -1);
    }

    test_player_record(&inv);
}

/* The player record around a given inventory. */
static void test_player_record(const inventory *kept)
{
    inventory inv = *kept;
    player p = {0};
    memset(&p, 0, sizeof p);
    p.pos = dv3(-123.25, 70.5, 9999.75);
    p.yaw = 1.25f;
    p.pitch = -0.5f;
    p.flying = 1;
    uint8_t pf[4096] = {0};
    size_t n = survival_encode_player(&p, &inv, NULL, pf, sizeof pf);
    CHECK(n > 4 && memcmp(pf, "HMPR", 4) == 0);
    player q = {0};
    inventory qi = {0};
    CHECK(survival_decode_player(&q, &qi, NULL, pf, n) == 0);
    CHECK(q.pos.x == p.pos.x && q.pos.y == p.pos.y && q.pos.z == p.pos.z && q.yaw == p.yaw && q.flying == 1);
    CHECK(inv_equal(&qi, &inv));
    /* Refused, leaving the destination alone: another magic, a cut
     * record, a position outside the world, a value that is not finite,
     * and an inventory that could not exist. */
    q.yaw = 9.0f;
    pf[3] = 'X';
    CHECK(survival_decode_player(&q, &qi, NULL, pf, n) == -1 && q.yaw == 9.0f);
    pf[3] = 'R';
    CHECK(survival_decode_player(&q, &qi, NULL, pf, n - 1) == -1 && q.yaw == 9.0f);
    player far = p;
    far.pos.y = 1e6;
    size_t fn = survival_encode_player(&far, &inv, NULL, pf, sizeof pf);
    CHECK(fn && survival_decode_player(&q, &qi, NULL, pf, fn) == -1 && q.yaw == 9.0f);
    far = p;
    far.yaw = NAN;
    fn = survival_encode_player(&far, &inv, NULL, pf, sizeof pf);
    CHECK(fn && survival_decode_player(&q, &qi, NULL, pf, fn) == -1 && q.yaw == 9.0f);
    inventory odd = inv;
    odd.slot[0] = (item_stack){I_APPLE, 255, 0};
    fn = survival_encode_player(&p, &odd, NULL, pf, sizeof pf);
    CHECK(fn && survival_decode_player(&q, &qi, NULL, pf, fn) == -1 && q.yaw == 9.0f && inv_equal(&qi, &inv));
}

static void test_items_physics(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    t.ph.pls[0] = &p;
    t.ph.pl_count = 1;
    /* Dropped from 3 m, an item falls, bounces a little and comes to rest
     * on the ground. */
    CHECK(physics_drop_item(&t.ph, dv3(8.5, GROUND + 3.0, 8.5), dv3(0, 0, 0), B_STONE, 1, 0.0f));
    player_input idle = {0};
    double peak_after = 0.0;
    int landed = 0;
    for (int i = 0; i < 180; i++) {
        physics_step(&t.ph, &p, &idle);
        const item_ent *it = &t.ph.items[0];
        if (it->on_ground) landed = 1;
        else if (landed && it->pos.y > peak_after) peak_after = it->pos.y;
    }
    CHECK(t.ph.item_count == 1 && fabs(t.ph.items[0].pos.y - (GROUND + ITEM_HALF)) < 0.01);
    CHECK(peak_after > GROUND + ITEM_HALF + 0.01); /* it bounced */
    /* Two identical stacks lying together merge. */
    CHECK(physics_drop_item(&t.ph, dv3(8.7, GROUND + 0.5, 8.5), dv3(0, 0, 0), B_STONE, 2, 0.0f));
    run_steps(&t, &p, &idle, 60);
    CHECK(t.ph.item_count == 1 && t.ph.items[0].count == 3);
    /* A log floats, a stone sinks. */
    for (int x = 20; x < 23; x++)
        for (int z = 20; z < 23; z++)
            for (int y = GROUND - 3; y < GROUND; y++) world_set(&t.w, x, y, z, B_WATER, 0);
    t.ph.item_count = 0;
    physics_drop_item(&t.ph, dv3(21.5, GROUND + 0.5, 21.5), dv3(0, 0, 0), B_LOG, 1, 0.0f);
    physics_drop_item(&t.ph, dv3(21.2, GROUND + 0.5, 20.7), dv3(0, 0, 0), B_STONE, 1, 0.0f);
    run_steps(&t, &p, &idle, 400);
    CHECK(t.ph.item_count == 2);
    for (int i = 0; i < t.ph.item_count; i++) {
        const item_ent *it = &t.ph.items[i];
        if (it->id == B_LOG) CHECK(it->pos.y > GROUND - 0.5);
        else CHECK(it->pos.y < GROUND - 2.5);
    }
    /* The magnet pulls a nearby item in, and pickup hands it over. */
    t.ph.item_count = 0;
    p.pos = dv3(5.5, GROUND, 5.5);
    physics_drop_item(&t.ph, dv3(6.7, GROUND + 0.2, 5.5), dv3(0, 0, 0), I_APPLE, 2, 0.1f);
    t.ph.contact[0].magnet = 1;
    inventory inv = {0};
    inv_init(&inv);
    int got = 0;
    for (int i = 0; i < 120 && !got; i++) {
        physics_step(&t.ph, &p, &idle);
        got = physics_pickup(&t.ph, 0, test_accept, &inv);
    }
    CHECK(got == 1 && inv_count(&inv, I_APPLE) == 2 && t.ph.item_count == 0);
    /* A full inventory leaves the item on the ground. */
    inventory full = {0};
    inv_init(&full);
    inv_add(&full, B_DIRT, 64 * INV_SLOTS);
    physics_drop_item(&t.ph, dv3(5.5, GROUND + 0.9, 5.5), dv3(0, 0, 0), I_APPLE, 1, 0.0f);
    run_steps(&t, &p, &idle, 10);
    CHECK(physics_pickup(&t.ph, 0, test_accept, &full) == 0 && t.ph.item_count == 1);
    tw_free(&t);
}

static void test_interact(void)
{
    test_world t = {0};
    tw_init(&t);
    fx_state *fx = mem_alloc(sizeof *fx);
    fx_init(fx, 5);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    p.pitch = -1.2f;
    t.ph.pls[0] = &p;
    t.ph.pl_count = 1;
    inventory inv = {0};
    inv_init(&inv);
    interact s = {0};
    interact_init(&s, 3);
    dvec3 eye = dv3(p.pos.x, p.pos.y + PLAYER_EYE, p.pos.z);
    vec3 dir = look_dir(p.yaw, p.pitch);
    /* Holding the button on grass (0.9 s) breaks it after about that long,
     * and drops dirt. */
    interact_input hold = {.attack = 1, .can_act = 1, .speed = 1.0f, .dt = 1.0f / 60.0f};
    float held = 0.0f;
    int broke = 0;
    for (int i = 0; i < 200 && !broke; i++) {
        ray_hit hit = physics_raycast(&t.w, eye, dir, 5.0);
        interact_out o = interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, eye, dir, hit, &hold);
        held += hold.dt;
        broke = o.broke;
        if (o.broke) CHECK(o.broken_id == B_GRASS);
    }
    CHECK(broke && held > 0.85f && held < 0.95f);
    CHECK(t.ph.item_count == 1 && t.ph.items[0].id == B_DIRT && fx->count >= 12);
    /* Letting go resets the progress. */
    ray_hit hit = physics_raycast(&t.w, eye, dir, 5.0);
    for (int i = 0; i < 20; i++) interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, eye, dir, hit, &hold);
    CHECK(s.progress > 0.0f);
    interact_input none = {.can_act = 1, .dt = 1.0f / 60.0f};
    interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, eye, dir, hit, &none);
    CHECK(s.progress == 0.0f);
    /* Placing uses up the held block; with nothing to place nothing happens. */
    inv_add(&inv, B_PLANKS, 2);
    interact_input use = {.use_click = 1, .can_act = 1, .speed = 1.0f, .dt = 1.0f / 60.0f};
    hit = physics_raycast(&t.w, eye, dir, 5.0);
    interact_out o = interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, eye, dir, hit, &use);
    CHECK(o.actions == 1 && inv_count(&inv, B_PLANKS) == 1 &&
          world_get(&t.w, hit.before.x, hit.before.y, hit.before.z) == B_PLANKS);
    /* Buckets carry a whole cell of water: scooping and pouring conserve it. */
    for (int x = 6; x <= 8; x++)
        for (int z = -4; z <= -2; z++) world_set(&t.w, x, GROUND - 1, z, B_WATER, 0);
    physics_fluid_tick(&t.ph);
    inv_init(&inv);
    inv_add(&inv, I_BUCKET, 1);
    p.pos = dv3(7.5, GROUND, 0.5);
    eye = dv3(p.pos.x, p.pos.y + PLAYER_EYE, p.pos.z);
    p.pitch = -0.55f;
    dir = look_dir(p.yaw, p.pitch);
    hit = physics_raycast(&t.w, eye, dir, 5.0);
    interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, eye, dir, hit, &use);
    CHECK(inv_held(&inv)->id == I_WATER_BUCKET);
    int water = 0;
    for (int x = 6; x <= 8; x++)
        for (int z = -4; z <= -2; z++) water += world_water_level(&t.w, x, GROUND - 1, z);
    CHECK(water == 8 * 8); /* exactly one cell's worth left the pool */
    p.pitch = -1.0f; /* the dry grass in front of the pool */
    dir = look_dir(p.yaw, p.pitch);
    hit = physics_raycast(&t.w, eye, dir, 5.0);
    interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, eye, dir, hit, &use); /* pour it back out */
    CHECK(inv_held(&inv)->id == I_BUCKET && hit.hit &&
          world_get(&t.w, hit.before.x, hit.before.y, hit.before.z) == B_WATER);
    inv_set_held(&inv, I_WATER_BUCKET, 1);
    /* Dropping throws the held stack forward as an item. */
    int before = t.ph.item_count;
    interact_input drop = {.drop = 2, .can_act = 1, .dt = 1.0f / 60.0f};
    interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, eye, dir, hit, &drop);
    CHECK(t.ph.item_count == before + 1 && inv_held(&inv)->count == 0);
    /* The entity list: items and particles, opaque first. */
    entity_instance *ents = mem_alloc(sizeof(entity_instance) * 2048);
    int no = 0, nt = 0;
    fx_crack cr = {1, 0, GROUND - 1, 0, 0.6f};
    fx_build_entities(fx, &t.ph, &cr, eye, 0.5, 1.0f, 0.5f, NULL, ents, 2048, &no, &nt);
    CHECK(no > 0 && nt >= 2); /* the bucket card and the crack overlay */
    CHECK(ents[no + nt - 1].tex == (uint32_t)(T_CRACK0 + 2) * 0x010101u);
    /* Under the open sky (the test world is not lit) things take daylight;
     * the crack on the ground takes the air above it, not the dirt. */
    CHECK(ents[no + nt - 1].light == 0.5f);
    CHECK(ents[0].light > 0.0f && ents[0].light <= 0.5f * 1.1f);
    fx_step(fx, &t.w, 5.0); /* everything has expired */
    CHECK(fx->count == 0);
    mem_free(ents);
    mem_free(fx);
    tw_free(&t);
}

/* Regressions from the review: items in unloaded columns survive, building
 * into water keeps the water, a falling campfire keeps its fuel, and the
 * crack overlay is never crowded out of the entity list. */
static void test_review_fixes(void)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    t.ph.pls[0] = &p;
    t.ph.pl_count = 1;
    player_input idle = {0};

    /* 1 km away nothing is loaded: the item waits instead of vanishing. */
    CHECK(physics_drop_item(&t.ph, dv3(1000.5, 40.0, 1000.5), dv3(0, 0, 0), B_STONE, 3, 0.0f));
    run_steps(&t, &p, &idle, 120);
    CHECK(t.ph.item_count == 1 && t.ph.items[0].count == 3 && t.ph.items[0].pos.y == 40.0);
    t.ph.item_count = 0;

    /* Planks placed into a full water cell push the water up a block. */
    world_set(&t.w, 6, GROUND - 1, 6, B_STONE, 0);
    world_set(&t.w, 6, GROUND, 6, B_WATER, 0);
    for (int x = 5; x <= 7; x++)
        for (int z = 5; z <= 7; z++)
            if (x != 6 || z != 6)
                for (int y = GROUND; y <= GROUND + 2; y++) world_set(&t.w, x, y, z, B_GLASS, 0); /* a well */
    inventory inv = {0};
    inv_init(&inv);
    inv_add(&inv, B_PLANKS, 1);
    interact s = {0};
    interact_init(&s, 9);
    fx_state *fx = mem_alloc(sizeof *fx);
    fx_init(fx, 9);
    ray_hit hit = {1, {6, GROUND - 1, 6}, {6, GROUND, 6}, B_STONE};
    interact_input use = {.use_click = 1, .can_act = 1, .speed = 1.0f, .dt = 1.0f / 60.0f};
    p.flying = 1; /* out of the way of the cell */
    interact_frame(&s, &t.w, &t.ph, NULL, &p, &inv, fx, dv3(6.5, GROUND + 3.0, 6.5), v3(0, -1, 0), hit, &use);
    CHECK(world_get(&t.w, 6, GROUND, 6) == B_PLANKS && world_water_level(&t.w, 6, GROUND + 1, 6) == FLUID_FULL);
    p.flying = 0;

    /* A campfire with 3 units of fuel knocked off its pillar lands with 3. */
    for (int y = GROUND; y < GROUND + 3; y++) world_set(&t.w, -6, y, -6, B_STONE, 0);
    world_set(&t.w, -6, GROUND + 3, -6, B_CAMPFIRE, 3);
    world_set(&t.w, -6, GROUND + 2, -6, B_AIR, 0);
    run_steps(&t, &p, &idle, 240);
    CHECK(world_get(&t.w, -6, GROUND + 2, -6) == B_CAMPFIRE && world_get_meta(&t.w, -6, GROUND + 2, -6) == 3);

    /* 600 translucent cards and a crack in a list of 300: the crack is in. */
    for (int i = 0; i < 300; i++) {
        int col = i % 10, row = i / 10; /* a 10-wide grid of drops */
        physics_drop_item(&t.ph, dv3(2.5 + col * 0.3, GROUND + 0.2, 2.5 + row * 0.3), dv3(0, 0, 0), I_APPLE, 2, 0.0f);
    }
    entity_instance *ents = mem_alloc(sizeof(entity_instance) * 300);
    fx_crack cr = {1, 1, GROUND - 1, 1, 0.9f};
    int no = 0, nt = 0;
    fx_build_entities(fx, &t.ph, &cr, dv3(0, 20, 0), 0.0, 0.0f, 1.0f, NULL, ents, 300, &no, &nt);
    CHECK(no + nt == 300);
    int crack_found = 0;
    for (int i = no; i < no + nt; i++) crack_found |= ents[i].tex == (uint32_t)(T_CRACK0 + 3) * 0x010101u;
    CHECK(crack_found);
    mem_free(ents);
    mem_free(fx);
    tw_free(&t);
}

static void test_mem(void)
{
    /* The version goes into the F3 screen and crash reports; 3.x and 2.x
     * encode it differently (mem.c), so a wrong decode shows up here. */
    char v[64] = {0};
    mem_version_string(v, sizeof v);
    if (strcmp(v, "libc") != 0) {
        CHECK(strncmp(v, "mimalloc ", 9) == 0);
        char *end = v + 9;
        unsigned long major = strtoul(end, &end, 10);
        CHECK(*end == '.');
        unsigned long minor = strtoul(end + 1, &end, 10);
        CHECK(*end == '.');
        unsigned long patch = strtoul(end + 1, &end, 10);
        CHECK(*end == '\0' && major >= 2 && major <= 9 && minor <= 99 && patch <= 99);
    }
    /* One value from each encoding mimalloc has used; 3208 came out as
     * "32.0.8" when only two were known. */
    static const struct {
        int v;
        const char *s;
    } KNOWN[] = {{224, "mimalloc 2.2.4"},
                 {3208, "mimalloc 3.2.8"},
                 {3115, "mimalloc 3.1.15"},
                 {30601, "mimalloc 3.6.1"},
                 {30512, "mimalloc 3.5.12"}};
    for (size_t i = 0; i < sizeof KNOWN / sizeof KNOWN[0]; i++) {
        char s[64] = {0};
        mem_format_mimalloc_version(KNOWN[i].v, s, sizeof s);
        CHECK(strcmp(s, KNOWN[i].s) == 0);
    }
#ifndef HM_MEM_LIBC
    /* 3.6 stopped over-allocating naturally aligned blocks; they must still
     * come back aligned, and keep their contents through a realloc. */
    for (size_t align = 16; align <= 4096; align *= 4) {
        unsigned char *p = mem_alloc_aligned(align, align);
        CHECK(((uintptr_t)p & (align - 1)) == 0);
        memset(p, 0x5A, align);
        p = mem_realloc_aligned(p, align * 3, align);
        CHECK(((uintptr_t)p & (align - 1)) == 0 && p[0] == 0x5A && p[align - 1] == 0x5A);
        mem_free(p);
    }
#endif
}

static void test_sysinfo(void)
{
    /* Detection reads something on any machine the tests run on. */
    sys_info si = {0};
    sys_detect(&si);
    CHECK(si.cores >= 1 && si.ram > 0);

    sys_budget b = {0};
    /* A Raspberry Pi 4 (4 GB, 4 cores, 3 GB free): three workers, the old
     * defaults. */
    sys_info pi = {.ram = 4ull * 1024ull * 1024ull * 1024ull,
                   .ram_avail = 3ull * 1024ull * 1024ull * 1024ull,
                   .cores = 4};
    sys_plan(&pi, &b);
    CHECK(b.workers == 3 && b.render_distance == 8 && b.arena_mb == 64);
    /* A desktop (32 GB, 16 cores, 24 GB free): every core but the main
     * thread's, a longer view, a bigger page cache and reservation step. */
    sys_info desk = {.ram = 32ull * 1024ull * 1024ull * 1024ull,
                     .ram_avail = 24ull * 1024ull * 1024ull * 1024ull,
                     .cores = 16};
    sys_plan(&desk, &b);
    CHECK(b.workers == 15 && b.render_distance == 16 && b.arena_mb == 256);
    CHECK(b.sqlite_cache_kb == 49152);
    /* The mixer's voices follow the cores; the order stays third, since
     * a lower one blurs the image and saves little on headphones. */
    CHECK(b.audio_order == 3 && b.audio_voices == 64);
    sys_info mid = desk, small = desk;
    mid.cores = 6;
    small.cores = 2;
    sys_plan(&mid, &b);
    CHECK(b.audio_order == 3 && b.audio_voices == 48);
    sys_plan(&small, &b);
    CHECK(b.audio_order == 3 && b.audio_voices == 32);
    /* Little free memory caps the workers even with many cores. */
    sys_info tight = {.ram = 2ull * 1024ull * 1024ull * 1024ull, .ram_avail = 256ull * 1024ull * 1024ull, .cores = 32};
    sys_plan(&tight, &b);
    CHECK(b.workers == 2 && b.render_distance == 6 && b.sqlite_cache_kb == 2048);
    /* Nothing known: a safe small plan, never zero workers. */
    sys_info none = {0};
    memset(&none, 0, sizeof none);
    sys_plan(&none, &b);
    CHECK(b.workers >= 1 && b.render_distance >= 6 && b.sqlite_cache_kb >= 2048 && b.arena_mb == 64);
}

static void test_settings(void)
{
    settings s = {0}, t = {0};
    settings_default(&s);
    CHECK(s.fov == 70 && s.sensitivity == 100 && s.vsync == 1 && s.gui_scale == 0);
    char buf[1024] = {0};
    s.fov = 95;
    s.sprint_toggle = 1;
    s.gui_scale = 3;
    s.fullscreen = 1;
    s.max_fps = 144;
    s.brightness = 35;
    s.volume_ui = 20;
    s.volume_body = 0;
    s.mute_unfocused = 0;
    s.smooth_light = 0;
    s.bloom = BLOOM_ON;
    s.shadows = SHADOW_OFF;
    s.camera_distance = 6;
    s.collapse_camera = COLLAPSE_LOOK;
    s.camera_side = CAM_SIDE_LEFT;
    s.audio_output = AMBI_OUT_71;
    s.gpu = 2;
    int n = settings_format(&s, buf, (int)sizeof buf);
    CHECK(n > 0 && n < (int)sizeof buf);
    CHECK(strstr(buf, "smooth_light 0\n") != NULL); /* saved under its key */
    settings_default(&t);
    CHECK(settings_parse(&t, buf) == (int)(sizeof(settings) / sizeof(int))); /* every field, round-tripped */
    CHECK(memcmp(&s, &t, sizeof s) == 0);
    /* Out of range, junk and unknown keys are ignored; the rest applies. */
    settings_default(&t);
    CHECK(settings_parse(&t, "fov 500\nfov 12x\nbogus 3\n# fov 80\nsensitivity 250\r\nvsync -1\n fov 60\n") == 1);
    CHECK(t.fov == 70 && t.sensitivity == 250 && t.vsync == 1);
    /* The third-person arm is 2 to 8 m, 4 by default; the camera stays in
     * the head on collapse unless the player asks for it to leave. */
    settings_default(&t);
    CHECK(t.camera_distance == 4 && t.collapse_camera == COLLAPSE_OFF && t.camera_side == CAM_SIDE_RIGHT);
    CHECK(settings_parse(&t, "camera_side 3\n") == 0 && settings_parse(&t, "camera_side 2\n") == 1);
    CHECK(t.camera_side == CAM_SIDE_LEFT);
    /* Headphones unless chosen; AmbiX is a file format, not a device. */
    CHECK(t.audio_output == AMBI_OUT_HEADPHONES);
    CHECK(settings_parse(&t, "audio_output 4\n") == 0 && settings_parse(&t, "audio_output 2\n") == 1);
    CHECK(t.audio_output == AMBI_OUT_51);
    /* The fastest GPU unless one is chosen, numbered as --gpu plus one. */
    CHECK(t.gpu == 0);
    CHECK(settings_parse(&t, "gpu 66\ngpu -1\n") == 0 && settings_parse(&t, "gpu 65\n") == 1 && t.gpu == 65);
    CHECK(settings_parse(&t, "camera_distance 1\ncamera_distance 9\ncollapse_camera 3\n") == 0);
    CHECK(settings_parse(&t, "camera_distance 8\ncollapse_camera 1\n") == 2);
    CHECK(t.camera_distance == 8 && t.collapse_camera == COLLAPSE_BEHIND);
    /* Smooth lighting is on unless a file turns it off; a file from before
     * the setting keeps it on. */
    settings_default(&t);
    CHECK(t.smooth_light == 1);
    CHECK(settings_parse(&t, "smooth_light 0\n") == 1 && t.smooth_light == 0);
    CHECK(settings_parse(&t, "smooth_light 2\n") == 0 && t.smooth_light == 0);
    settings_default(&t);
    CHECK(settings_parse(&t, "fov 80\nbrightness 10\n") == 2 && t.smooth_light == 1);
    /* Bloom starts on Auto and takes Off, On and Auto only. */
    CHECK(t.bloom == BLOOM_AUTO);
    CHECK(settings_parse(&t, "bloom 0\n") == 1 && t.bloom == BLOOM_OFF);
    CHECK(settings_parse(&t, "bloom 1\n") == 1 && t.bloom == BLOOM_ON);
    CHECK(settings_parse(&t, "bloom 3\nbloom -1\n") == 0 && t.bloom == BLOOM_ON);
    /* So do shadows, and a file from before them leaves them on Auto. */
    CHECK(t.shadows == SHADOW_AUTO);
    CHECK(settings_parse(&t, "shadows 0\n") == 1 && t.shadows == SHADOW_OFF);
    CHECK(settings_parse(&t, "shadows 1\n") == 1 && t.shadows == SHADOW_ON);
    CHECK(settings_parse(&t, "shadows 3\n") == 0 && t.shadows == SHADOW_ON);
    /* Leaves and plants sway unless told to stand still, and the choice
     * is written back. */
    CHECK(t.sway == 1);
    CHECK(settings_parse(&t, "sway 0\n") == 1 && t.sway == 0);
    CHECK(settings_parse(&t, "sway 2\n") == 0 && t.sway == 0);
    char sw[4096] = {0};
    CHECK(settings_format(&t, sw, (int)sizeof sw) > 0 && strstr(sw, "sway 0") != NULL);
    settings back = {0};
    settings_default(&back);
    CHECK(back.sway == 1 && settings_parse(&back, sw) > 0 && back.sway == 0);
    /* A tiny buffer truncates instead of overflowing. */
    char tiny[8] = {0};
    CHECK(settings_format(&s, tiny, (int)sizeof tiny) == 7 && tiny[7] == '\0');
}

/* A settings file is used or left alone, never taken for a missing one
 * and saved over with the defaults: a valid file well past the old 4 KB
 * cap loads, and a symlink, a directory, a file too big or one with no
 * setting in it is reported unusable. */
static void test_settings_file(void)
{
    char dir[256] = {0}, p[300] = {0}, q[300] = {0};
    int made = tmp_dir_make(dir, sizeof dir, "hm_cfg_");
    CHECK(made);
    if (!made) return;
    size_t cap = SETTINGS_MAX_FILE + 2, len = 0;
    char *text = mem_alloc(cap);
    while (len < 8000) len += (size_t)snprintf(text + len, cap - len, "# a note the player keeps\n");
    len += (size_t)snprintf(text + len, cap - len, "fov 90\n");
    snprintf(p, sizeof p, "%s/big.cfg", dir);
    CHECK(save_write_file(p, text, len) == 0);
    settings s = {0};
    settings_default(&s);
    CHECK(settings_load(&s, p) == 1 && s.fov == 90);

    snprintf(q, sizeof q, "%s/missing.cfg", dir);
    CHECK(settings_load(&s, q) == SETTINGS_MISSING);
    snprintf(q, sizeof q, "%s/empty.cfg", dir);
    CHECK(save_write_file(q, "", 0) == 0 && settings_load(&s, q) == 0);
    tmp_remove(q);
    snprintf(q, sizeof q, "%s/notes.cfg", dir);
    CHECK(save_write_file(q, "eggs, milk\n", 11) == 0 && settings_load(&s, q) == SETTINGS_UNUSABLE);
    tmp_remove(q);
    memset(text, '#', cap);
    CHECK(save_write_file(q, text, SETTINGS_MAX_FILE + 1) == 0 && settings_load(&s, q) == SETTINGS_UNUSABLE);
    tmp_remove(q);
    snprintf(q, sizeof q, "%s/link.cfg", dir);
    int linked = tmp_symlink(p, q); /* a dotfiles repository's link, say */
    CHECK(linked != 0);
    if (linked == 1) CHECK(settings_load(&s, q) == SETTINGS_UNUSABLE);
    tmp_remove(q);
    CHECK(os_mkdir(q, 0700) == 0 && settings_load(&s, q) == SETTINGS_UNUSABLE);
    tmp_remove(q);
    CHECK(s.fov == 90); /* none of them changed anything */
    tmp_remove(p);
    tmp_remove(dir);
    mem_free(text);
}

/* Drives a menu with scripted input: n frames of dt, optional click at (x, y). */
/* Clicks down the settings panel until a click changes the GPU setting;
 * returns whether one did. */
static int click_gpu_row(menu *m, ui *u, ui_vertex *mem, settings *s)
{
    menu_input idle = {.mx = -1, .my = -1, .dt = 1.0f / 60.0f};
    for (int y = 40; y < 400; y += 2) {
        const menu mb = *m; /* a miss may hit a tab or Done: undo it */
        const settings sb = *s;
        menu_input c = idle;
        c.mx = 180;
        c.my = (float)y;
        c.click = c.mouse_down = 1;
        ui_begin(u, mem, 8192, 1280, 720);
        menu_frame(m, u, &c, s);
        c.click = c.mouse_down = 0;
        ui_begin(u, mem, 8192, 1280, 720);
        menu_frame(m, u, &c, s);
        if (s->gpu != sb.gpu) return 1;
        *m = mb;
        *s = sb;
    }
    return 0;
}

static menu_action menu_run(menu *m, ui *u, ui_vertex *mem, settings *s, const menu_input *in0, int frames)
{
    menu_action last = MENU_NONE;
    for (int i = 0; i < frames; i++) {
        menu_input in = *in0;
        if (i) in.click = in.up = in.down = in.left = in.right = in.enter = in.back = in.text_len = in.backspace = 0;
        ui_begin(u, mem, 8192, 1280, 720);
        menu_action a = menu_frame(m, u, &in, s);
        CHECK(u->overflow == 0);
        if (a != MENU_NONE) last = a;
    }
    return last;
}

/* The backups screen: opened from the world list, Enter restores the
 * focused copy, the list scrolls, an empty list restores nothing, and
 * Escape goes back to the worlds. */
static void test_menu_backups(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 8192);
    ui u = {0};
    settings s = {0};
    settings_default(&s);
    menu m = {0};
    menu_init(&m);
    menu_world worlds[1] = {{.name = "Home", .detail = "seed 1", .playable = 1}};
    menu_world list[9] = {0};
    for (int i = 0; i < 9; i++) {
        snprintf(list[i].name, sizeof list[i].name, "2026-11-%02d 12:00:00", 18 - i);
        snprintf(list[i].detail, sizeof list[i].detail, "%d days ago", i);
        list[i].playable = 1;
    }
    m.worlds = worlds;
    m.world_count = 1;
    menu_open(&m, SCREEN_WORLDS);
    menu_input idle = {.mx = -1, .my = -1, .dt = 1.0f / 60.0f};
    menu_input down = idle, enter = idle, esc = idle;
    down.down = 1;
    enter.enter = 1;
    esc.back = 1;
    menu_run(&m, &u, mem, &s, &idle, 20);
    /* The row, then Play, Create, Rename and Backups. */
    for (int i = 0; i < 4; i++) menu_run(&m, &u, mem, &s, &down, 1);
    m.backup_sel = 5;
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLD_BACKUPS);
    CHECK(m.screen == SCREEN_BACKUPS && m.backup_sel == 0 && m.backup_scroll == 0);

    /* No copies yet: Enter on Restore asks for nothing. */
    m.backups = list;
    m.backup_count = 0;
    menu_run(&m, &u, mem, &s, &idle, 20);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_NONE && m.screen == SCREEN_BACKUPS);

    m.backup_count = 9;
    menu_open(&m, SCREEN_BACKUPS);
    menu_run(&m, &u, mem, &s, &idle, 20);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLD_RESTORE && m.backup_sel == 0);
    menu_run(&m, &u, mem, &s, &down, 1);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLD_RESTORE && m.backup_sel == 1);
    /* Down past the seventh row scrolls the copies. */
    for (int i = 0; i < 7; i++) menu_run(&m, &u, mem, &s, &down, 1);
    menu_run(&m, &u, mem, &s, &idle, 1);
    CHECK(m.backup_sel == 8 && m.backup_scroll == 2);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLD_RESTORE && m.backup_sel == 8);
    menu_run(&m, &u, mem, &s, &esc, 1);
    CHECK(m.screen == SCREEN_WORLDS);
    mem_free(mem);
}

/* The world screens: choosing, scrolling, typing a name and confirming a
 * delete, all from the keyboard. */
/* WCAG 2.2 relative luminance of a packed colour, its alpha ignored. */
static double luminance(uint32_t c)
{
    double l = 0.0;
    static const double W[3] = {0.2126, 0.7152, 0.0722};
    for (int i = 0; i < 3; i++) {
        double v = (double)((c >> (8 * i)) & 255u) / 255.0;
        l += W[i] * (v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4));
    }
    return l;
}

static double contrast(uint32_t a, uint32_t b)
{
    double la = luminance(a), lb = luminance(b);
    return (fmax(la, lb) + 0.05) / (fmin(la, lb) + 0.05);
}

/* The quads drawn in colour c, whatever their alpha. */
static int quads_rgb(const ui *u, uint32_t c)
{
    int n = 0;
    for (int q = 0; q < u->quads; q++) n += ((u->v[(size_t)q * 4].rgba ^ c) & 0xFFFFFFu) == 0;
    return n;
}

/* The red and grey palette: every colour text is drawn in reads at WCAG
 * AA (4.5:1) on the panels and fills it sits on, and the title's logo is
 * HEMA in the accent red and LITH in stone grey, split where the name is:
 * hema, blood; lith, stone. */
static void test_menu_palette(void)
{
    const uint32_t text[4] = {C_TEXT, C_DIM, C_ACCENT, C_STONE};
    const uint32_t under[4] = {C_PANEL, C_FILL, C_FILL_HOT, C_FILL_RED};
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) CHECK(contrast(text[i], under[j]) >= 4.5);
    CHECK(contrast(C_ACCENT, C_ART) < 1.5); /* the accent is a red, a shade off the alarm red */

    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 8192);
    ui u = {0};
    settings s = {0};
    settings_default(&s);
    menu m = {0};
    menu_init(&m);
    menu_open(&m, SCREEN_TITLE);
    menu_input idle = {.mx = -1, .my = -1, .dt = 1.0f / 60.0f};
    menu_run(&m, &u, mem, &s, &idle, 120);
    int red = 0, stone = 0;
    float red_right = 0.0f, stone_left = 1e9f;
    for (int q = 0; q < u.quads; q++) {
        const ui_vertex *v = u.v + (size_t)q * 4;
        if (v[0].u == v[1].u || v[2].y - v[0].y < 30.0f) continue; /* not a logo-sized glyph */
        if (v[0].rgba == C_ACCENT) {
            red++;
            red_right = fmaxf(red_right, v[0].x);
        } else if (v[0].rgba == C_STONE) {
            stone++;
            stone_left = fminf(stone_left, v[0].x);
        }
    }
    CHECK(red == 4 && stone == 4 && red_right < stone_left); /* HEMA, then LITH */

    /* Red marks what is under the mouse or selected, and nothing on the
     * title is drawn in the monitor green the interface used before. */
    CHECK(quads_rgb(&u, C_ECG) == 0 && quads_rgb(&u, C_ACCENT) > 4);
    menu_input over = idle;
    over.mx = 80.0f; /* over the first button, Play */
    for (int y = 0; y < 720 && quads_rgb(&u, C_FILL_RED) == 0; y += 4) {
        over.my = (float)y / 2.0f;
        menu_run(&m, &u, mem, &s, &over, 40);
    }
    CHECK(quads_rgb(&u, C_FILL_RED) > 0);
    menu_open(&m, SCREEN_SETTINGS);
    menu_run(&m, &u, mem, &s, &idle, 40);
    CHECK(quads_rgb(&u, C_FILL_RED) > 0 && quads_rgb(&u, C_ECG) == 0);
    /* The key caps on the controls screen and the focused field on the
     * Multiplayer screen are red too. */
    static const int SCREENS[2] = {SCREEN_CONTROLS, SCREEN_MULTIPLAYER};
    for (int i = 0; i < 2; i++) {
        menu_open(&m, SCREENS[i]);
        menu_run(&m, &u, mem, &s, &idle, 40);
        CHECK(quads_rgb(&u, C_ACCENT) > 0 && quads_rgb(&u, C_ECG) == 0);
    }
    mem_free(mem);
}

static void test_menu_worlds(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 8192);
    ui u = {0};
    settings s = {0};
    settings_default(&s);
    menu m = {0};
    menu_init(&m);
    menu_world list[10] = {0};
    for (int i = 0; i < 10; i++) {
        snprintf(list[i].name, sizeof list[i].name, "World %d", i);
        snprintf(list[i].detail, sizeof list[i].detail, "seed %d", i);
        list[i].playable = i != 2;
    }
    m.worlds = list;
    m.world_count = 10;
    menu_open(&m, SCREEN_WORLDS);
    menu_input idle = {.mx = -1, .my = -1, .dt = 1.0f / 60.0f};
    menu_input down = idle, up = idle, enter = idle, esc = idle;
    down.down = 1;
    up.up = 1;
    enter.enter = 1;
    esc.back = 1;
    menu_run(&m, &u, mem, &s, &idle, 20);
    /* Enter plays the focused row; a row that cannot be played does not. */
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLD_PLAY && m.world_sel == 0);
    menu_run(&m, &u, mem, &s, &down, 1);
    menu_run(&m, &u, mem, &s, &down, 1);
    CHECK(m.world_sel == 2 && menu_run(&m, &u, mem, &s, &enter, 1) == MENU_NONE);
    /* Down past the seventh row scrolls; up at the top scrolls back. */
    for (int i = 0; i < 7; i++) menu_run(&m, &u, mem, &s, &down, 1);
    menu_run(&m, &u, mem, &s, &idle, 1);
    CHECK(m.world_sel == 9 && m.world_scroll == 3);
    for (int i = 0; i < 9; i++) menu_run(&m, &u, mem, &s, &up, 1);
    menu_run(&m, &u, mem, &s, &idle, 1);
    CHECK(m.world_sel == 0 && m.world_scroll == 0);

    /* Create: typing goes into the name, and W/S/D do not move the focus
     * there; Enter asks for the world. */
    menu_open(&m, SCREEN_CREATE_WORLD);
    m.text_name[0] = m.text_seed[0] = '\0';
    menu_run(&m, &u, mem, &s, &idle, 20);
    menu_input type = idle;
    snprintf(type.text, sizeof type.text, "sword");
    type.text_len = 5;
    type.letter_nav = 1;
    type.down = 1; /* the S as a navigation key */
    menu_run(&m, &u, mem, &s, &type, 1);
    CHECK(strcmp(m.text_name, "sword") == 0 && m.focus == 0);
    menu_input bs = idle;
    bs.backspace = 1;
    menu_run(&m, &u, mem, &s, &bs, 1);
    CHECK(strcmp(m.text_name, "swor") == 0);
    menu_input bad = idle;
    bad.text[0] = '\t';
    bad.text[1] = (char)0xc3;
    bad.text_len = 2;
    menu_run(&m, &u, mem, &s, &bad, 1);
    CHECK(strcmp(m.text_name, "swor") == 0); /* nothing the font cannot draw */
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLD_CREATE);
    menu_run(&m, &u, mem, &s, &esc, 1);
    CHECK(m.screen == SCREEN_WORLDS);

    /* Delete: the focus starts on Cancel, so Enter keeps the world. */
    m.world_sel = 3;
    menu_open(&m, SCREEN_DELETE_WORLD);
    menu_run(&m, &u, mem, &s, &idle, 20);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_NONE && m.screen == SCREEN_WORLDS);
    menu_open(&m, SCREEN_DELETE_WORLD);
    menu_run(&m, &u, mem, &s, &idle, 20);
    menu_run(&m, &u, mem, &s, &up, 1);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLD_DELETE && m.world_sel == 3);

    /* Multiplayer: the address is typed in its own field and Enter there
     * joins; "Host a world" opens the list for hosting, and backing out
     * of it returns here. */
    menu_open(&m, SCREEN_MULTIPLAYER);
    m.text_player[0] = m.text_addr[0] = '\0';
    menu_run(&m, &u, mem, &s, &idle, 20);
    menu_run(&m, &u, mem, &s, &down, 1);
    snprintf(type.text, sizeof type.text, "10.0.0.2:5");
    type.text_len = 10;
    type.down = 0;
    menu_run(&m, &u, mem, &s, &type, 1);
    CHECK(strcmp(m.text_addr, "10.0.0.2:5") == 0 && m.text_player[0] == '\0');
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_MP_JOIN);
    menu_run(&m, &u, mem, &s, &down, 1);
    menu_input right = idle;
    right.right = 1;
    menu_run(&m, &u, mem, &s, &right, 1);
    CHECK(m.client_server == 1);
    menu_run(&m, &u, mem, &s, &down, 1);
    menu_run(&m, &u, mem, &s, &down, 1);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLDS && m.screen == SCREEN_WORLDS && m.host_pick);
    menu_run(&m, &u, mem, &s, &esc, 1);
    CHECK(m.screen == SCREEN_MULTIPLAYER);
    menu_run(&m, &u, mem, &s, &esc, 1);
    CHECK(m.screen == SCREEN_TITLE);
    /* The pause menu offers to open the world only when main.c allows it. */
    menu_open(&m, SCREEN_PAUSE);
    m.can_open = 1;
    menu_run(&m, &u, mem, &s, &idle, 20);
    menu_run(&m, &u, mem, &s, &down, 1);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_MP_OPEN);
    m.can_open = 0;
    menu_run(&m, &u, mem, &s, &idle, 2);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) != MENU_MP_OPEN);
    mem_free(mem);
}

static void test_menu(void)
{
    ui_vertex *mem = mem_alloc(sizeof(ui_vertex) * 4 * 8192);
    ui u = {0};
    settings s = {0};
    settings_default(&s);
    menu m = {0};
    menu_init(&m);
    menu_input idle = {.mx = -1, .my = -1, .dt = 1.0f / 60.0f};

    /* Title: the first button is Play and has the focus; Enter opens the
     * world list, and Esc comes back. */
    CHECK(menu_run(&m, &u, mem, &s, &idle, 30) == MENU_NONE);
    menu_input enter = idle;
    enter.enter = 1;
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_WORLDS && m.screen == SCREEN_WORLDS);
    menu_input esc = idle;
    esc.back = 1;
    menu_run(&m, &u, mem, &s, &esc, 1);
    CHECK(m.screen == SCREEN_TITLE);
    menu_run(&m, &u, mem, &s, &idle, 30);
    /* Down twice (past Multiplayer), Enter: Settings. Esc goes back to the
     * title. */
    menu_input down = idle;
    down.down = 1;
    menu_run(&m, &u, mem, &s, &down, 1);
    menu_run(&m, &u, mem, &s, &down, 1);
    CHECK(menu_run(&m, &u, mem, &s, &enter, 1) == MENU_NONE && m.screen == SCREEN_SETTINGS);
    menu_run(&m, &u, mem, &s, &idle, 30);
    /* The first row is the FOV slider: Right raises it and reports a change. */
    menu_input right = idle;
    right.right = 1;
    CHECK(menu_run(&m, &u, mem, &s, &right, 1) == MENU_SETTINGS && s.fov == 71);
    /* Pressing a slider row at its left edge drags it to the minimum; scan
     * down the panel for the FOV row. */
    int found = 0;
    for (int y = 40; y < 200 && !found; y += 2) {
        settings before = s;
        menu_input c = idle;
        c.mx = 180;
        c.my = (float)y;
        c.click = c.mouse_down = 1;
        ui_begin(&u, mem, 8192, 1280, 720);
        menu_frame(&m, &u, &c, &s);
        if (s.fov == SETTINGS_FOV_MIN) found = 1;
        else s = before;
        c.click = c.mouse_down = 0;
        ui_begin(&u, mem, 8192, 1280, 720);
        menu_frame(&m, &u, &c, &s); /* release */
    }
    CHECK(found);
    menu_input back = idle;
    back.back = 1;
    menu_run(&m, &u, mem, &s, &back, 1);
    CHECK(m.screen == SCREEN_TITLE);

    /* Display tab: with two GPUs, Auto then each by name; a click steps
     * through them and back to Auto (0). One GPU leaves nothing to pick. */
    m.gpu_names[0] = "Integrated";
    m.gpu_names[1] = "Software";
    m.gpu_values[0] = 1;
    m.gpu_values[1] = 3;
    m.gpu_count = 1;
    menu_open(&m, SCREEN_SETTINGS);
    m.tab = 1;
    menu_run(&m, &u, mem, &s, &idle, 30);
    CHECK(!click_gpu_row(&m, &u, mem, &s) && s.gpu == 0);
    m.gpu_count = 2;
    CHECK(click_gpu_row(&m, &u, mem, &s) && s.gpu == 1);
    CHECK(click_gpu_row(&m, &u, mem, &s) && s.gpu == 3);
    CHECK(click_gpu_row(&m, &u, mem, &s) && s.gpu == 0);
    /* A GPU that is gone shows as Auto: the next click picks the first. */
    s.gpu = 9;
    CHECK(click_gpu_row(&m, &u, mem, &s) && s.gpu == 1);
    s.gpu = 0;
    m.tab = 0;
    menu_run(&m, &u, mem, &s, &back, 1);

    /* Pause: Esc resumes; the controls screen returns to pause. */
    menu_open(&m, SCREEN_PAUSE);
    CHECK(menu_run(&m, &u, mem, &s, &back, 1) == MENU_RESUME);
    menu_open(&m, SCREEN_CONTROLS);
    menu_run(&m, &u, mem, &s, &idle, 20);
    menu_run(&m, &u, mem, &s, &back, 1);
    CHECK(m.screen == SCREEN_PAUSE);
    /* Clicking the last pause button quits. */
    menu_run(&m, &u, mem, &s, &idle, 30);
    menu_action got = MENU_NONE;
    for (int y = 150; y < 300 && got == MENU_NONE; y += 4) {
        menu_input c = idle;
        c.mx = 320;
        c.my = (float)y;
        c.click = 1;
        got = menu_run(&m, &u, mem, &s, &c, 1);
        if ((got != MENU_NONE && got != MENU_QUIT) || m.screen != SCREEN_PAUSE) {
            menu_open(&m, SCREEN_PAUSE);
            menu_run(&m, &u, mem, &s, &idle, 30);
            got = MENU_NONE;
        }
    }
    CHECK(got == MENU_QUIT);

    /* The F3 overlay fits the buffer. */
    debug_frames f = {0};
    memset(&f, 0, sizeof f);
    for (int i = 0; i < 500; i++) debug_frames_push(&f, 10.0f + (float)(i % 7));
    CHECK(f.fps > 70.0f && f.fps < 100.0f);
    debug_info d = {0};
    memset(&d, 0, sizeof d);
    d.frames = &f;
    d.has_target = 1;
    d.target_id = B_WATER;
    d.target_level = 5;
    ui_begin(&u, mem, 8192, 1280, 720);
    debug_draw(&u, &d);
    CHECK(u.overflow == 0 && u.quads > 300);
    CHECK(!strcmp(debug_facing(0.0f), "north") && !strcmp(debug_facing((float)HM_PI * 0.5f), "east") &&
          !strcmp(debug_facing(-(float)HM_PI * 0.75f), "south-west"));
    mem_free(mem);
}

/* A worker thread holds a frame near the -Wframe-larger-than limit: the
 * stack os_thread_start gives is not the platform's default (musl's is
 * 128 KB, macOS's 512 KB). */
static void big_frame(void *arg)
{
    volatile unsigned char buf[192 * 1024] = {0};
    for (size_t i = 0; i < sizeof buf; i += 4096) buf[i] = (unsigned char)i;
    *(int *)arg = buf[sizeof buf - 4096] == (unsigned char)(sizeof buf - 4096);
}

static void test_thread_stack(void)
{
    CHECK(OS_THREAD_STACK >= 8u * 1024u * 1024u);
    int ok = 0;
    os_thread t = {0};
    CHECK(os_thread_start(&t, big_frame, &ok) == 0);
    os_thread_join(t);
    CHECK(ok == 1);
}

/* Leaves garbage where the next call's frame will be, so a stack buffer
 * read before it is written shows up as a difference. */
static void dirty_stack(void)
{
    volatile unsigned char junk[200 * 1024];
    for (size_t i = 0; i < sizeof junk; i++) junk[i] = (unsigned char)(i * 131u + 7u);
}

/* The scratch buffers kept on the stack: caves and strata (worldgen),
 * the decoded blocks (save) and the column a host generates for a
 * client (world) give the same result over a dirty stack. */
static void test_stack_scratch(void)
{
    column *a = column_alloc(3, -2), *b = column_alloc(3, -2);
    worldgen_column(1337, a);
    dirty_stack();
    worldgen_column(1337, b);
    CHECK(memcmp(a->blocks, b->blocks, COL_VOL) == 0);

    /* A column stored to 128 layers decodes with air above them. */
    column *low = column_alloc(3, -2);
    memset(low->blocks, B_AIR, COL_VOL);
    memset(low->blocks, B_STONE, 128 * COL_AREA);
    uint8_t *buf = mem_alloc(SAVE_MAX_FILE);
    size_t n = save_encode_column(low, buf, SAVE_MAX_FILE);
    memset(b->blocks, B_STONE, COL_VOL);
    dirty_stack();
    CHECK(n > 0 && save_decode_column(b, buf, n) == 0);
    CHECK(memcmp(low->blocks, b->blocks, COL_VOL) == 0);

    /* A column never loaded is generated for the encode. */
    jobs *js = jobs_create(0);
    world w = {0};
    world_init(&w, 1337, 2, js, NULL);
    dirty_stack();
    n = world_column_encode(&w, 3, -2, buf, SAVE_MAX_FILE);
    CHECK(n > 0 && save_decode_column(b, buf, n) == 0);
    CHECK(memcmp(a->blocks, b->blocks, COL_VOL) == 0);
    world_destroy(&w);
    jobs_destroy(js);
    mem_free(buf);
    column_free(a);
    column_free(b);
    column_free(low);
}

/* Every suite. They start in this order, so the longest come first: a
 * long one started last would leave the other cores idle at the end. */
#define SUITE(f) {#f, f, 1}
#define SPLIT(f, n) {#f, f, n}
static const test_suite SUITES[] = {
    SPLIT(test_cardio_all, 6),
    SPLIT(test_posture_all, 5),
    SPLIT(test_npc_all, 4),
    SPLIT(test_muscle_all, 5),
    SUITE(test_muscle_view_all),
    SPLIT(test_audition_all, 10),
    SPLIT(test_health2_all, 15),
    SPLIT(test_circulation_all, 27),
    SPLIT(test_defib_all, 8),
    SPLIT(test_cpr_all, 8),
    SPLIT(test_death_all, 8),
    SPLIT(test_save_body_all, 13),
    SPLIT(test_save_writer_all, 11),
    SUITE(test_health_infection),
    SPLIT(test_fear_all, 8),
    SPLIT(test_conscious_all, 9),
    SUITE(test_drugs_all),
    SPLIT(test_worldgen_all, 32),
    SUITE(test_thermo_all),
    SUITE(test_thread_stack),
    SUITE(test_gpupool),
    SUITE(test_gpupool_shrink),
    SUITE(test_save_roundtrip),
    SUITE(test_save_heights),
    SUITE(test_stack_scratch),
    SUITE(test_save_reject_untouched),
    SUITE(test_save_files),
    SUITE(test_mesher),
    SUITE(test_world_basics),
    SUITE(test_world_retry),
    SUITE(test_world_anchors),
    SUITE(test_world_radius),
    SUITE(test_player_physics),
    SUITE(test_friction),
    SUITE(test_sprint_sneak),
    SUITE(test_camera),
    SUITE(test_camera_third),
    SUITE(test_camera_down),
    SUITE(test_camera_shoulder),
    SUITE(test_structure),
    SUITE(test_structure_budget),
    SUITE(test_buoyancy),
    SUITE(test_swim_out),
    SUITE(test_settle),
    SUITE(test_fluid),
    SUITE(test_raycast),
    SUITE(test_health_rest),
    SUITE(test_health_exercise),
    SUITE(test_health_bleeding),
    SUITE(test_health_drowning),
    SUITE(test_health_fractures),
    SUITE(test_health_needs),
    SUITE(test_survival),
    SUITE(test_ui),
    SUITE(test_settings),
    SUITE(test_menu_palette),
    SUITE(test_menu_worlds),
    SUITE(test_menu_backups),
    SUITE(test_mem),
    SUITE(test_sysinfo),
    SUITE(test_settings_file),
    SUITE(test_menu),
    SUITE(test_inventory),
    SUITE(test_items_physics),
    SUITE(test_interact),
    SUITE(test_review_fixes),
    SUITE(test_bodies_all),
    SUITE(test_visual_all),
    SUITE(test_sound_all),
    SUITE(test_ambi_all),
    SUITE(test_gpucaps_all),
    SUITE(test_occlusion_all),
    SUITE(test_itemmodel_all),
    SUITE(test_light_all),
    SUITE(test_lightfx_all),
    SUITE(test_bloom_all),
    SUITE(test_png_all),
    SUITE(test_health_debug_all),
    SUITE(test_paths_all),
    SUITE(test_options_all),
    SUITE(test_cli_all),
    SUITE(test_save_db_all),
    SUITE(test_worlds_all),
    SUITE(test_backups_all),
    SUITE(test_hud_all),
    SUITE(test_discord_all),
    SUITE(test_netcrypto_all),
    SUITE(test_wire_all),
    SUITE(test_tagged_all),
    SUITE(test_net_all),
    SUITE(test_mp_all),
    SUITE(test_noise_all),
    SUITE(test_trees_all),
    SUITE(test_treetex_all),
    SUITE(test_edge_all),
    SUITE(test_tools_all),
    SUITE(test_combat_all),
    SUITE(test_ballistics_all),
    SUITE(test_muzzle_all),
    SUITE(test_recoil_all),
    SUITE(test_gamemode_all),
    SUITE(test_plants_all),
    SUITE(test_invui_all),
    SUITE(test_body_risks_all),
    SUITE(test_thoughts_all),
    SUITE(test_materials_all),
    SUITE(test_strata_all),
    SUITE(test_fluid_all),
    SUITE(test_liquids_all),
    SUITE(test_faint_all),
    SUITE(test_impair_all),
    SUITE(test_dark_all),
    SUITE(test_lamps_all),
    SUITE(test_shadow_all),
    SUITE(test_mobmodel_all),
    SUITE(test_avatar_all),
    SUITE(test_skeleton_all),
    SUITE(test_ragdoll_all),
    SUITE(test_limp_all),
    SUITE(test_blood_all),
    SUITE(test_conduction_all),
    SUITE(test_autonomic_all),
};

int main(int argc, char **argv)
{
    mem_init(64);
    mesher_init();
    return test_run(SUITES, (int)(sizeof SUITES / sizeof SUITES[0]), argc, argv);
}
