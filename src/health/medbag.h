/* The medical bag: the gear and supplies a player reaches for in the
 * health panel and the arrest view, kept apart from the inventory and its
 * slots. Unlimited for now (resuscitation.md): it only counts what was
 * taken, for the crafting that will one day stock it. It knows nothing of
 * bodies; health.c takes from it. */
#ifndef MC_MEDBAG_H
#define MC_MEDBAG_H

#include <stdint.h>

enum { MB_VEST, MB_COMPRESSOR, MB_COUNT };

typedef struct {
    uint32_t used[MB_COUNT]; /* times each was taken */
} medbag;

/* Takes one of `what` (MB_*): 1, or 0 for an unknown kind. */
int medbag_take(medbag *b, int what);

#endif
