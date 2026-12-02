#include "limp.h"

#include <math.h>
#include <string.h>

#include "avatar.h"
#include "gamemode.h"
#include "mem.h"

#define PI_F 3.14159265358979323846f

void limp_free(limp *l)
{
    mem_free(l->cmd);
    mem_free(l->mu);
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

/* The bone a blow on body part `part` lands on. */
static int bone_of(int part)
{
    switch (part) {
    case BP_HEAD: return SK_HEAD;
    case BP_CHEST: return SK_CHEST;
    case BP_ABDOMEN: return SK_ABDOMEN;
    case BP_RARM: return SK_SHOULDER_R;
    case BP_LARM: return SK_SHOULDER_L;
    case BP_RLEG: return SK_HIP_R;
    case BP_LLEG: return SK_HIP_L;
    default: return SK_PELVIS;
    }
}

void limp_push(limp *l, int part, const float impulse[3])
{
    for (int k = 0; k < 3; k++) l->push[k] += impulse[k];
    l->push_part = part;
}

/* a then b, and v turned by q (quaternions x, y, z, w). */
static void qmul(const float a[4], const float b[4], float out[4])
{
    float o[4] = {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
                  a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
                  a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
                  a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    memcpy(out, o, sizeof o);
}

static void qturn(const float q[4], const float v[3], float out[3])
{
    const float p[4] = {v[0], v[1], v[2], 0.0f}, c[4] = {-q[0], -q[1], -q[2], q[3]};
    float t[4] = {0};
    qmul(q, p, t);
    qmul(t, c, t);
    memcpy(out, t, sizeof(float[3]));
}

void limp_rhythm(float rot[SK_BONES][4])
{
    const int girdle[2] = {SK_SCAPULA_R, SK_SCAPULA_L}, arm[2] = {SK_SHOULDER_R, SK_SHOULDER_L};
    const float down[3] = {0.0f, -1.0f, 0.0f};
    for (int s = 0; s < 2; s++) {
        /* The upper arm's long axis in the chest's frame: its angle from
         * hanging is the arm's elevation. */
        const float *c = rot[SK_CHEST];
        const float ci[4] = {-c[0], -c[1], -c[2], c[3]};
        float rel[4] = {0}, d[3] = {0};
        qmul(ci, rot[arm[s]], rel);
        qturn(rel, down, d);
        float elev = acosf(fmaxf(-1.0f, fminf(1.0f, -d[1])));
        float share = fmaxf(0.0f, elev - 30.0f * PI_F / 180.0f) / 3.0f;
        float lo[3] = {0}, hi[3] = {0};
        skel_limits(girdle[s], lo, hi);
        /* Up about the body's z: + for the right girdle, - for the left. */
        float z = s == 0 ? fminf(share, hi[2] * PI_F / 180.0f) : -fminf(share, -lo[2] * PI_F / 180.0f);
        const float up[4] = {0.0f, 0.0f, sinf(0.5f * z), cosf(0.5f * z)};
        qmul(c, up, rot[girdle[s]]);
    }
}

/* The figure as avatar.c poses a body in its posture, every bone's turn in
 * the world, and the pelvis joint's place from the feet. */
static void posed(const player *p, float rot[SK_BONES][4], float pelvis[3])
{
    avatar_anim a = {0};
    posture_shape sh = posture_get_shape(&p->posture);
    avatar_anim_hold(&a, &sh);
    float yaw = sh.lie > 0.0f || sh.roll != 0.0f ? p->posture.facing : p->yaw;
    avatar_pose pose = {0};
    avatar_pose_get(&a, yaw, p->pitch * (1.0f - sh.lie), 0, &pose);
    for (int b = 0; b < SK_BONES; b++) {
        rot[b][0] = pose.q[b].x;
        rot[b][1] = pose.q[b].y;
        rot[b][2] = pose.q[b].z;
        rot[b][3] = pose.q[b].w;
    }
    for (int k = 0; k < 3; k++) pelvis[k] = pose.at[SK_PELVIS][k];
}

/* Takes the body as its posture holds it, standing on its lowest point at
 * the feet, moving as the player moves. */
static void start(limp *l, const player *p, const health *h)
{
    if (!l->rd) {
        l->rd = mem_alloc(sizeof *l->rd);
        l->mu = mem_alloc(sizeof *l->mu);
        l->cmd = mem_alloc(sizeof *l->cmd);
    }
    float rot[SK_BONES][4] = {{0}}, pelvis[3] = {0};
    posed(p, rot, pelvis);
    const double root[3] = {p->pos.x + (double)pelvis[0], p->pos.y + (double)pelvis[1], p->pos.z + (double)pelvis[2]};
    const float vel[3] = {(float)p->vel.x, (float)p->vel.y, (float)p->vel.z};
    ragdoll_init(l->rd, h->base.mass > 0.0f ? h->base.mass : 75.0f);
    ragdoll_start(l->rd, root, rot, vel);
    muscle_init(l->mu);
    muscle_cmd_init(l->cmd);
    l->on = 1;
}

/* Pin stiffness for a reacting body: the pelvis follows the player within
 * a few cm at 4 Hz, and turns back toward the pose within a few degrees. */
#define REACT_HZ 4.0
#define REACT_TURN 2000.0 /* N m/rad */

/* Lets the ragdoll go: no muscle drive, no pins. Slack muscles pull only
 * as stretched tissue, which the ragdoll's joints already hold. */
static void slack(ragdoll *r)
{
    r->pin_k = r->pin_kr = 0.0;
    memset(r->kp, 0, sizeof r->kp);
    memset(r->kd, 0, sizeof r->kd);
    memset(r->tau, 0, sizeof r->tau);
}

/* The muscles for this step of an awake reacting body: they hold the
 * posture's pose, its pelvis on the player. */
static void drive(limp *l, const player *p)
{
    ragdoll *r = l->rd;
    muscle_cmd *c = l->cmd;
    double aim[RAG_LINKS] = {0};
    {
        float rot[SK_BONES][4] = {{0}}, pelvis[3] = {0};
        posed(p, rot, pelvis);
        limp_rhythm(rot);
        ragdoll_angles(r, rot, aim);
        const double om = 2.0 * (double)PI_F * REACT_HZ;
        r->pin[0] = p->pos.x + (double)pelvis[0];
        r->pin[1] = p->pos.y + (double)pelvis[1];
        r->pin[2] = p->pos.z + (double)pelvis[2];
        r->pin_k = (double)r->kg * om * om;
        for (int k = 0; k < 4; k++) r->pin_rot[k] = (double)rot[SK_PELVIS][k];
        r->pin_kr = REACT_TURN;
        c->drive = 1.0f;
        c->aim = aim;
    }
    c->tone = 0.0f;
    muscle_step(l->mu, r, c, PHYS_DT);
}

int limp_step(limp *l, player *p, health *h, const world *w)
{
    int want = limp_wanted(p, h);
    int blow = l->push[0] != 0.0f || l->push[1] != 0.0f || l->push[2] != 0.0f;
    if (blow && mode_body(p->mode) && !p->flying && !h->dead) l->react = LIMP_REACT_S;
    if (l->react > 0.0f && !want) {
        /* Awake and struck: the ragdoll takes the figure, not the body. */
        if (!l->on) start(l, p, h);
        ragdoll *r = l->rd;
        for (int k = 0; k < 3; k++) r->push[bone_of(l->push_part)][k] = (double)l->push[k] / PHYS_DT;
        memset(l->push, 0, sizeof l->push);
        drive(l, p);
        ragdoll_step(r, w, PHYS_DT);
        double at[SK_BONES][3] = {{0}};
        ragdoll_bones(r, at, l->rot);
        l->react -= (float)PHYS_DT;
        if (l->react <= 0.0f || !mode_body(p->mode) || p->flying) {
            l->react = 0.0f;
            l->on = 0;
        }
        return 0;
    }
    l->react = 0.0f;
    if (l->on) {
        /* Respawned or carried off: the body is no longer where the
         * ragdoll lies, so it lets go without touching the posture. */
        double dx = p->pos.x - l->rd->root[0], dz = p->pos.z - l->rd->root[2];
        if (!mode_body(p->mode) || p->flying || hypot(dx, dz) > LIMP_TELEPORT) l->on = 0;
    }
    if (!l->on) {
        /* Already lying still, the body has nowhere to fall. */
        if (!want || (posture_lying(p->posture.kind) && posture_settled(&p->posture))) {
            memset(l->push, 0, sizeof l->push);
            return 0;
        }
        start(l, p, h);
    }
    ragdoll *r = l->rd;
    if (blow) {
        for (int k = 0; k < 3; k++) r->push[bone_of(l->push_part)][k] = (double)l->push[k] / PHYS_DT;
        memset(l->push, 0, sizeof l->push);
    }
    slack(r);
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
