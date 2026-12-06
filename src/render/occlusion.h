/* Occlusion culling by section connectivity: which faces of each 16^3
 * section see each other through cells that are not opaque, and a search
 * from the camera's section that only crosses faces that do, moving away
 * from the camera. Sections it never reaches are hidden behind terrain
 * (caves seen from the surface, the surface seen from a cave, the far side
 * of a hill) and are not drawn. Method: see CREDITS.md (Rendering).
 *
 * It is conservative where it must be: a section not meshed yet, or with
 * no blocks, is open on every side. It does not test depth: a section
 * whose faces connect is drawn even if hills in front hide it. */
#ifndef HM_OCCLUSION_H
#define HM_OCCLUSION_H

#include "mesher.h"

#include <stdint.h>

/* Faces as the mesher numbers them: +X -X +Y -Y +Z -Z. */
enum { OCC_PX, OCC_NX, OCC_PY, OCC_NY, OCC_PZ, OCC_NZ };
/* Every pair of the six faces cut off from each other. */
#define OCC_ALL_CLOSED 0x7fffu

/* The bit for the pair of faces a and b (a != b), within OCC_ALL_CLOSED. */
uint16_t occ_pair(int a, int b);

/* The pairs of faces of the section in `in` (its 16^3 cells, without the
 * border) that no path of cells that are not opaque connects. */
uint16_t occ_section_closed(const mesh_input *in);

/* A section's closed pairs, and whether it lies in the view, for the
 * section at column offset (dx, dz) from the camera's column, at height sy. */
typedef uint16_t (*occ_closed_fn)(const void *user, int dx, int dz, int sy);
typedef int (*occ_inside_fn)(const void *user, int dx, int dz, int sy);

typedef struct {
    int radius, side, sections;
    uint32_t stamp;  /* this search's mark */
    uint32_t *mark;  /* side * side * sections: the stamp of the search that reached it */
    void *queue;
    int cap;
} occ_search;

/* Searches from the camera's section (column offset 0, 0, height sy0)
 * within `radius` columns and `sections` heights. */
void occ_run(occ_search *s, int radius, int sections, int sy0, occ_closed_fn closed, occ_inside_fn inside,
             const void *user);
/* Whether the last search reached that section. */
int occ_reached(const occ_search *s, int dx, int dz, int sy);
void occ_free(occ_search *s);

#endif
