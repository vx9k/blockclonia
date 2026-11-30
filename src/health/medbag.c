#include "medbag.h"

int medbag_take(medbag *b, int what)
{
    if (what < 0 || what >= MB_COUNT) return 0;
    if (b->used[what] < UINT32_MAX) b->used[what]++;
    return 1;
}
