#include "occlusion.h"

#include "block.h"
#include "mem.h"

#include <string.h>

uint16_t occ_pair(int a, int b)
{
    if (a > b) {
        int t = a;
        a = b;
        b = t;
    }
    /* Pairs in order (0,1) (0,2) ... (4,5): 15 of them. */
    static const int FIRST[6] = {0, 5, 9, 12, 14, 15};
    return (uint16_t)(1u << (FIRST[a] + b - a - 1));
}

/* Whether a cell hides what is behind it, as the mesher's opaque class:
 * leaves are cut out, and plants, torches and fluids are seen past. */
static int blocks_sight(uint8_t id)
{
    return block_opaque(id) && !block_leaves(id) && !block_plant(id) && !block_fluid(id) && id != B_TORCH;
}

/* The faces of the section a cell lies on. */
static unsigned cell_faces(int x, int y, int z)
{
    return (x == 15 ? 1u << OCC_PX : 0) | (x == 0 ? 1u << OCC_NX : 0) | (y == 15 ? 1u << OCC_PY : 0) |
           (y == 0 ? 1u << OCC_NY : 0) | (z == 15 ? 1u << OCC_PZ : 0) | (z == 0 ? 1u << OCC_NZ : 0);
}

uint16_t occ_section_closed(const mesh_input *in)
{
    /* Flood each region of cells that are not opaque and note the faces
     * it touches; every pair of those faces is connected. */
    uint8_t seen[16 * 16 * 16] = {0};
    uint16_t stack[16 * 16 * 16] = {0};
    uint16_t open = 0;
    for (int i = 0; i < 16 * 16 * 16; i++) {
        int x = i & 15, z = i >> 4 & 15, y = i >> 8;
        if (seen[i] || blocks_sight(in->blocks[mesh_pidx(x, y, z)])) continue;
        unsigned faces = 0;
        int n = 0;
        stack[n++] = (uint16_t)i;
        seen[i] = 1;
        while (n) {
            int c = stack[--n];
            int cx = c & 15, cz = c >> 4 & 15, cy = c >> 8;
            faces |= cell_faces(cx, cy, cz);
            static const int D[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
            for (int d = 0; d < 6; d++) {
                int nx = cx + D[d][0], ny = cy + D[d][1], nz = cz + D[d][2];
                if ((unsigned)nx > 15 || (unsigned)ny > 15 || (unsigned)nz > 15) continue;
                int j = nx | nz << 4 | ny << 8;
                if (seen[j] || blocks_sight(in->blocks[mesh_pidx(nx, ny, nz)])) continue;
                seen[j] = 1;
                stack[n++] = (uint16_t)j;
            }
        }
        for (int a = 0; a < 6; a++)
            for (int b = a + 1; b < 6; b++)
                if ((faces >> a & 1) && (faces >> b & 1)) open |= occ_pair(a, b);
        if (open == OCC_ALL_CLOSED) break;
    }
    return (uint16_t)(OCC_ALL_CLOSED & ~(unsigned)open);
}

typedef struct {
    int16_t dx, dz;
    int8_t sy, from; /* from: the face it was entered through, -1 at the start */
    uint8_t dirs;    /* the directions stepped so far, which it never reverses */
} occ_node;

static size_t occ_index(const occ_search *s, int dx, int dz, int sy)
{
    return ((size_t)(dz + s->radius) * (size_t)s->side + (size_t)(dx + s->radius)) * (size_t)s->sections + (size_t)sy;
}

void occ_run(occ_search *s, int radius, int sections, int sy0, occ_closed_fn closed, occ_inside_fn inside,
             const void *user)
{
    int side = 2 * radius + 1, cap = side * side * sections;
    if (cap > s->cap || s->radius != radius || s->sections != sections) {
        mem_free(s->mark);
        mem_free(s->queue);
        s->mark = mem_calloc((size_t)cap, sizeof *s->mark);
        s->queue = mem_alloc(mem_array_size((size_t)cap, sizeof(occ_node)));
        s->cap = cap;
        s->stamp = 0;
    }
    s->radius = radius;
    s->side = side;
    s->sections = sections;
    if (++s->stamp == 0) { /* wrapped: old marks could match again */
        memset(s->mark, 0, sizeof *s->mark * (size_t)cap);
        s->stamp = 1;
    }
    if (sy0 < 0) sy0 = 0;
    if (sy0 >= sections) sy0 = sections - 1;
    static const int D[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    occ_node *q = s->queue;
    int head = 0, tail = 0;
    q[tail++] = (occ_node){0, 0, (int8_t)sy0, -1, 0};
    s->mark[occ_index(s, 0, 0, sy0)] = s->stamp;
    while (head < tail) {
        occ_node n = q[head++];
        uint16_t shut = n.from < 0 ? 0 : closed(user, n.dx, n.dz, n.sy);
        for (int f = 0; f < 6; f++) {
            if (n.dirs >> (f ^ 1) & 1) continue; /* back toward the camera */
            if (n.from >= 0 && (f == n.from || (shut & occ_pair(n.from, f)))) continue;
            int dx = n.dx + D[f][0], sy = n.sy + D[f][1], dz = n.dz + D[f][2];
            if (sy < 0 || sy >= sections || dx * dx + dz * dz > radius * radius) continue;
            size_t k = occ_index(s, dx, dz, sy);
            if (s->mark[k] == s->stamp || !inside(user, dx, dz, sy)) continue;
            s->mark[k] = s->stamp;
            q[tail++] = (occ_node){(int16_t)dx, (int16_t)dz, (int8_t)sy, (int8_t)(f ^ 1), (uint8_t)(n.dirs | 1u << f)};
        }
    }
}

int occ_reached(const occ_search *s, int dx, int dz, int sy)
{
    if (!s->mark || dx < -s->radius || dx > s->radius || dz < -s->radius || dz > s->radius || sy < 0 ||
        sy >= s->sections)
        return 0;
    return s->mark[occ_index(s, dx, dz, sy)] == s->stamp;
}

void occ_free(occ_search *s)
{
    mem_free(s->mark);
    mem_free(s->queue);
    memset(s, 0, sizeof *s);
}
