#include "limp.h"

#include <math.h>
#include <string.h>

#include "avatar.h"
#include "gamemode.h"
#include "mem.h"

void limp_free(limp *l)
{
    mem_free(l->rd);
    memset(l, 0, sizeof *l);
}

int limp_wanted(const player *p, const health *h)
{
    return mode_body(p->mode) && !p->flying && (h->dead || !health_awake(h));
}

/* The part of the body a bone belongs to, for the injury model. */
static int part_of(int b)
{
    if (b >= SK_SHOULDER_R && b < SK_SHOULDER_R + SK_ARM_BONES) return BP_RARM;
    if (b >= SK_SHOULDER_L && b < SK_SHOULDER_L + SK_ARM_BONES) return BP_LARM;
    if (b >= SK_HIP_R && b < SK_HIP_R + SK_LEG_BONES) return BP_RLEG;
    if (b >= SK_HIP_L && b < SK_HIP_L + SK_LEG_BONES) return BP_LLEG;
    if (b == SK_NECK || b == SK_HEAD || b == SK_JAW) return BP_HEAD;
    if (b == SK_PELVIS || b == SK_ABDOMEN) return BP_ABDOMEN;
    return BP_CHEST; /* the chest and the shoulder girdle */
}

/* Takes the body as its posture holds it: the figure posed as avatar.c
 * poses a body in that posture, standing on its lowest point at the feet,
 * moving as the player moves. */
static void start(limp *l, const player *p, const health *h)
{
    if (!l->rd) l->rd = mem_alloc(sizeof *l->rd);
    avatar_anim a = {0};
    posture_shape sh = posture_get_shape(&p->posture);
    avatar_anim_hold(&a, &sh);
    float yaw = sh.lie > 0.0f || sh.roll != 0.0f ? p->posture.facing : p->yaw;
    avatar_pose pose = {0};
    avatar_pose_get(&a, yaw, p->pitch * (1.0f - sh.lie), 0, &pose);
    float rot[SK_BONES][4] = {{0}};
    for (int b = 0; b < SK_BONES; b++) {
        rot[b][0] = pose.q[b].x;
        rot[b][1] = pose.q[b].y;
        rot[b][2] = pose.q[b].z;
        rot[b][3] = pose.q[b].w;
    }
    const double root[3] = {p->pos.x + (double)pose.at[SK_PELVIS][0], p->pos.y + (double)pose.at[SK_PELVIS][1],
                            p->pos.z + (double)pose.at[SK_PELVIS][2]};
    const float vel[3] = {(float)p->vel.x, (float)p->vel.y, (float)p->vel.z};
    ragdoll_init(l->rd, h->base.mass > 0.0f ? h->base.mass : 75.0f);
    ragdoll_start(l->rd, root, rot, vel);
    l->on = 1;
}

int limp_step(limp *l, player *p, health *h, const world *w)
{
    int want = limp_wanted(p, h);
    if (l->on) {
        /* Respawned or carried off: the body is no longer where the
         * ragdoll lies, so it lets go without touching the posture. */
        double dx = p->pos.x - l->rd->root[0], dz = p->pos.z - l->rd->root[2];
        if (!mode_body(p->mode) || p->flying || hypot(dx, dz) > LIMP_TELEPORT) l->on = 0;
    }
    if (!l->on) {
        /* Already lying still, the body has nowhere to fall. */
        if (!want || (posture_lying(p->posture.kind) && posture_settled(&p->posture))) return 0;
        start(l, p, h);
    }
    ragdoll *r = l->rd;
    ragdoll_step(r, w, PHYS_DT);

    /* Each part hurt by its hardest-struck bone: the speed it hit a
     * block at, all of which the block takes out of it. */
    double dv[BP_COUNT] = {0};
    for (int b = 0; b < SK_BONES; b++) dv[part_of(b)] = fmax(dv[part_of(b)], (double)r->strike[b]);
    for (int k = 0; k < BP_COUNT; k++)
        if (dv[k] > LIMP_HURT_DV) health_blunt(h, k, dv[k]);

    double at[SK_BONES][3] = {{0}};
    ragdoll_bones(r, at, l->rot);
    p->prev_pos = p->pos;
    p->pos = dv3(at[SK_PELVIS][0], ragdoll_low(r), at[SK_PELVIS][2]);
    p->vel = dv3(r->v[0], r->v[1], r->v[2]);
    p->on_ground = r->touching > 0;

    /* Settled and alive, or come round: the posture takes the body back,
     * lying the way it landed. */
    if ((r->asleep && !h->dead) || !want) {
        float facing = 0.0f;
        int kind = ragdoll_lying(r, &facing);
        posture_land(&p->posture, kind, facing);
        /* The flesh rests a few mm into the block it lies on; the feet go
         * on its top, or physics would find the body in the air. */
        int ix = (int)floor(p->pos.x), iy = (int)floor(p->pos.y), iz = (int)floor(p->pos.z);
        if (block_solid(world_get(w, ix, iy, iz))) p->pos.y = (double)iy + 1.0;
        p->prev_pos = p->pos;
        l->on = 0;
    }
    return l->on;
}
