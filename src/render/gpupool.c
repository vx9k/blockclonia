#include "gpupool.h"
#include "log.h"
#include "mem.h"

#include <string.h>

void gpupool_init(gpupool *p, uint32_t total, uint32_t granule)
{
    memset(p, 0, sizeof *p);
    p->granule = granule ? granule : 1;
    p->total = total / p->granule * p->granule;
    p->cap = 64;
    p->free = mem_alloc(sizeof(gp_range) * (size_t)p->cap);
    p->free[0] = (gp_range){0, p->total};
    p->count = p->total ? 1 : 0;
}

void gpupool_destroy(gpupool *p)
{
    mem_free(p->free);
    memset(p, 0, sizeof *p);
}

uint32_t gpupool_alloc(gpupool *p, uint32_t len, uint32_t *got)
{
    if (len == 0 || len > p->total) return GPUPOOL_FAIL;
    uint32_t need = (len + p->granule - 1) / p->granule * p->granule;
    for (int i = 0; i < p->count; i++) {
        gp_range *r = &p->free[i];
        if (r->len < need) continue;
        uint32_t start = r->start;
        r->start += need;
        r->len -= need;
        if (r->len == 0) {
            memmove(r, r + 1, sizeof(gp_range) * (size_t)(p->count - i - 1));
            p->count--;
        }
        p->used += need;
        if (got) *got = need;
        return start;
    }
    return GPUPOOL_FAIL;
}

void gpupool_free(gpupool *p, uint32_t start, uint32_t len)
{
    if (len == 0) return;
    if (start > p->total || len > p->total - start) log_fatal("gpupool: bad free %u+%u", start, len);
    /* Find insertion point (first range starting after `start`). */
    int i = 0;
    while (i < p->count && p->free[i].start < start) i++;
    if ((i > 0 && p->free[i - 1].start + p->free[i - 1].len > start) ||
        (i < p->count && start + len > p->free[i].start))
        log_fatal("gpupool: double free or overlap at %u+%u", start, len);

    int merge_prev = i > 0 && p->free[i - 1].start + p->free[i - 1].len == start;
    int merge_next = i < p->count && start + len == p->free[i].start;
    if (merge_prev && merge_next) {
        p->free[i - 1].len += len + p->free[i].len;
        memmove(&p->free[i], &p->free[i + 1], sizeof(gp_range) * (size_t)(p->count - i - 1));
        p->count--;
    } else if (merge_prev) {
        p->free[i - 1].len += len;
    } else if (merge_next) {
        p->free[i].start = start;
        p->free[i].len += len;
    } else {
        if (p->count == p->cap) {
            p->cap *= 2;
            p->free = mem_realloc(p->free, sizeof(gp_range) * (size_t)p->cap);
        }
        memmove(&p->free[i + 1], &p->free[i], sizeof(gp_range) * (size_t)(p->count - i));
        p->free[i] = (gp_range){start, len};
        p->count++;
    }
    p->used -= len;
}

gpupool_plan gpupool_plan_shrink(const uint32_t *total, const uint32_t *used, int n, uint32_t keep)
{
    gpupool_plan plan = {-1, 0};
    uint64_t cap = 0, held = 0;
    for (int i = 0; i < n; i++) {
        cap += total[i];
        held += used[i];
    }
    uint64_t need = held + held / 4;
    if (need < keep) need = keep;
    if (cap <= 2 * need) return plan;
    /* The block that is cheapest to empty among those the rest can do
     * without; the larger one on a tie, since it gives back more. */
    for (int i = 0; i < n; i++) {
        if (!total[i] || cap - total[i] < need) continue;
        if (plan.evacuate < 0 || used[i] < used[plan.evacuate] ||
            (used[i] == used[plan.evacuate] && total[i] > total[plan.evacuate]))
            plan.evacuate = i;
    }
    if (plan.evacuate >= 0) return plan;
    /* Every block is needed, but the biggest is more than twice what the
     * pool should be (a render distance cut from far to near): move into a
     * new block of the right size and give the big one back. */
    for (int i = 0; i < n; i++)
        if (total[i] > 2 * need && (plan.evacuate < 0 || total[i] > total[plan.evacuate])) plan.evacuate = i;
    if (plan.evacuate >= 0) plan.add = (uint32_t)need;
    return plan;
}
