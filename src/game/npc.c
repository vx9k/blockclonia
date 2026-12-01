#include "npc.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "inventory.h"
#include "mem.h"

static const uint8_t NPCS_MAGIC[4] = {'N', 'P', 'C', '1'};

void npcs_init(npcs *s, uint32_t seed)
{
    memset(s, 0, sizeof *s);
    s->seed = seed;
}

void npcs_free(npcs *s)
{
    for (int i = 0; i < s->count; i++) {
        mem_free(s->n[i].hl);
        limp_free(&s->n[i].lp);
    }
    npcs_init(s, s->seed);
}

int npcs_add(npcs *s, const world *w, double x, double z, float yaw)
{
    if (s->count >= NPC_MAX) return -1;
    npc *n = &s->n[s->count];
    memset(n, 0, sizeof *n);
    player_spawn(&n->pl, w, x, z);
    n->pl.yaw = yaw;
    n->hl = mem_calloc(1, sizeof *n->hl);
    /* Not the player's constitution, nor the last NPC's: the world's seed
     * mixed with how many came before (a Weyl step, odd constant). */
    health_init_varied(n->hl, s->seed ^ (0x9e3779b9u * ++s->spawned));
    health_settle(n->hl);
    return s->count++;
}

int npcs_add_ahead(npcs *s, const world *w, const player *p, double ahead, double aside)
{
    /* Forward is (sin yaw, -cos yaw), as physics_move_player walks. */
    double sy = sin((double)p->yaw), cy = cos((double)p->yaw);
    double x = p->pos.x + sy * ahead + cy * aside, z = p->pos.z - cy * ahead + sy * aside;
    return npcs_add(s, w, x, z, (float)atan2(p->pos.x - x, -(p->pos.z - z)));
}

void npcs_remove(npcs *s, int i)
{
    if (i < 0 || i >= s->count) return;
    mem_free(s->n[i].hl);
    limp_free(&s->n[i].lp);
    s->n[i] = s->n[--s->count];
    s->n[s->count] = (npc){0};
}

int npcs_nearest(const npcs *s, dvec3 at, double range)
{
    int best = -1;
    double best_d = range * range;
    for (int i = 0; i < s->count; i++) {
        dvec3 p = s->n[i].pl.pos;
        double d = (p.x - at.x) * (p.x - at.x) + (p.y - at.y) * (p.y - at.y) + (p.z - at.z) * (p.z - at.z);
        if (d <= best_d) {
            best_d = d;
            best = i;
        }
    }
    return best;
}

int npcs_bodies(npcs *s, physics *ph, player **ps, player_input *ins, int n, int max)
{
    s->first = n;
    for (int i = 0; i < s->count && n < max; i++, n++) {
        npc *c = &s->n[i];
        player_input in = {0};
        survival_limit_input(c->hl, &c->pl, &in);
        in.limp = limp_step(&c->lp, &c->pl, c->hl, ph->w);
        s->sb[i] = survival_capture(&c->pl);
        ph->contact[n].magnet = 0; /* nobody's hands to pick things up with */
        ps[n] = &c->pl;
        ins[n] = in;
    }
    return n;
}

void npcs_live(npcs *s, const physics *ph, const world *w, const struct thermo *th, const mobs *m, float daylight)
{
    for (int i = 0; i < s->count && s->first + i < ph->pl_count; i++) {
        npc *c = &s->n[i];
        health_env env = {0};
        survival_env(w, &c->pl, &s->sb[i], 0, &env);
        if (th) survival_thermal(th, w, &c->pl, &env);
        if (m) env.fear = mobs_fear(m, &c->pl, daylight);
        survival_impacts(c->hl, w, &ph->contact[s->first + i], &c->pl, &s->sb[i]);
        health_step(c->hl, &env, PHYS_DT);
    }
}

static void record_name(int i, char *out, size_t cap) { snprintf(out, cap, "npc:%d", i); }

int npcs_save(const npcs *s, save_batch *b)
{
    uint8_t head[sizeof NPCS_MAGIC + 1] = {0};
    memcpy(head, NPCS_MAGIC, sizeof NPCS_MAGIC);
    head[sizeof NPCS_MAGIC] = (uint8_t)s->count;
    if (save_batch_blob(b, "npcs", head, sizeof head) != 0) return -1;
    inventory none = {0};
    inv_init(&none);
    uint8_t *buf = mem_alloc(PLAYER_RECORD_MAX);
    int r = 0;
    for (int i = 0; i < s->count && r == 0; i++) {
        char name[16] = {0};
        record_name(i, name, sizeof name);
        size_t len = survival_encode_player(&s->n[i].pl, &none, s->n[i].hl, buf, PLAYER_RECORD_MAX);
        r = len && save_batch_player(b, name, buf, len) == 0 ? 0 : -1;
    }
    mem_free(buf);
    return r;
}

int npcs_load(npcs *s, save_db *db)
{
    npcs_free(s);
    uint8_t head[sizeof NPCS_MAGIC + 2] = {0};
    long hn = save_db_get_blob(db, "npcs", head, sizeof head);
    if (hn == -2) return -1;
    int want = head[sizeof NPCS_MAGIC];
    if (hn != (long)sizeof NPCS_MAGIC + 1 || memcmp(head, NPCS_MAGIC, sizeof NPCS_MAGIC) != 0 || want > NPC_MAX)
        return 0;
    uint8_t *buf = mem_alloc(PLAYER_RECORD_MAX + 1);
    int r = 0;
    for (int i = 0; i < want; i++) {
        char name[16] = {0};
        record_name(i, name, sizeof name);
        long len = save_db_get_player(db, name, buf, PLAYER_RECORD_MAX + 1);
        if (len == -2) {
            r = -1;
            break;
        }
        if (len < 0) continue;
        npc *c = &s->n[s->count];
        memset(c, 0, sizeof *c);
        c->hl = mem_calloc(1, sizeof *c->hl);
        health_init_varied(c->hl, s->seed ^ (0x9e3779b9u * ++s->spawned));
        inventory none = {0};
        inv_init(&none);
        if (survival_decode_player(&c->pl, &none, c->hl, buf, (size_t)len) != 0) {
            mem_free(c->hl);
            *c = (npc){0};
            continue;
        }
        s->count++;
    }
    mem_free(buf);
    return r < 0 ? -1 : s->count;
}
