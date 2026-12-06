#include "muscle_view.h"

#include <math.h>
#include <string.h>

#include "block.h"
#include "mem.h"
#include "ragdoll.h"

uint32_t muscle_view_colour(float v)
{
    float t = v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
    /* Red up to yellow over the bottom half, yellow to green over the top. */
    float r = t < 0.5f ? 1.0f : 2.0f * (1.0f - t), g = t < 0.5f ? 2.0f * t : 1.0f;
    uint32_t ri = (uint32_t)(40.0f + 200.0f * r + 0.5f), gi = (uint32_t)(40.0f + 180.0f * g + 0.5f);
    return ri << 16 | gi << 8 | 40u;
}

void muscle_view_values(muscle_view_mode mode, const muscles *mu, const muscle_cmd *cmd, float *out)
{
    for (int m = 0; m < MU_COUNT; m++) {
        if (mode == MV_EFFORT) {
            out[m] = mu ? 1.0f - mu->a[m] : 1.0f;
        } else {
            float s = cmd ? cmd->strength[m] : 1.0f;
            out[m] = mu ? s * (1.0f - mu->mf[m]) : s;
        }
    }
}

/* A box's thickness for a muscle of peak force f: as the root of its
 * cross-section, from 6 mm for the weakest to 3 cm for the strongest. */
static float thickness(float f)
{
    float w = 0.0008f * sqrtf(f);
    return w < 0.006f ? 0.006f : (w > 0.03f ? 0.03f : w);
}

void muscle_view_ghost(entity_instance *e, int n)
{
    for (int i = 0; i < n; i++) {
        e[i].tex = entity_tex(T_GHOST, T_GHOST, T_GHOST, 0);
        e[i].tint = entity_tint(MUSCLE_VIEW_GHOST);
        e[i].light = 1.0f;
    }
}

int muscle_view_build(const avatar_pose *pose, const float feet[3], const float *value, entity_instance *out, int max)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    float rot[SK_BONES][4] = {{0}};
    for (int b = 0; b < SK_BONES; b++) {
        rot[b][0] = pose->q[b].x;
        rot[b][1] = pose->q[b].y;
        rot[b][2] = pose->q[b].z;
        rot[b][3] = pose->q[b].w;
    }
    const double root[3] = {(double)pose->at[SK_PELVIS][0], (double)pose->at[SK_PELVIS][1],
                            (double)pose->at[SK_PELVIS][2]};
    const float still[3] = {0};
    ragdoll_start(r, root, rot, still);
    double p[MU_PATH][3] = {{0}};
    int bone[MU_PATH] = {0}, n = 0;
    for (int m = 0; m < MU_COUNT && n < max; m++) {
        int k = muscle_path(r, m, p, bone);
        const uint32_t tint = entity_tint(muscle_view_colour(value[m])) | ENTITY_GLOWS;
        const float w = thickness(MUSCLE_DEFS[m % MU_SIDE].fmax);
        for (int i = 0; i + 1 < k && n < max; i++) {
            float d[3] = {0}, len = 0.0f;
            for (int c = 0; c < 3; c++) {
                d[c] = (float)(p[i + 1][c] - p[i][c]);
                len += d[c] * d[c];
            }
            len = sqrtf(len);
            if (len < 1e-4f) continue;
            entity_instance *e = &out[n++];
            memset(e, 0, sizeof *e);
            for (int c = 0; c < 3; c++) e->pos[c] = feet[c] + (float)(0.5 * (p[i][c] + p[i + 1][c]));
            /* The box's z axis turned onto the piece. */
            float cz = d[2] / len;
            entity_set_rot(e, quat_axis(-d[1] / len, d[0] / len, 0.0f,
                                        acosf(cz < -1.0f ? -1.0f : (cz > 1.0f ? 1.0f : cz))));
            e->scale[0] = w;
            e->scale[1] = w;
            e->scale[2] = len;
            e->tex = entity_tex(T_MAT_PLAIN, T_MAT_PLAIN, T_MAT_PLAIN, 0);
            e->light = 1.0f;
            e->tint = tint;
        }
    }
    mem_free(r);
    return n;
}
