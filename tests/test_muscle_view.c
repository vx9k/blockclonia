/* The F4 muscle view: its colours, the values it shows and the boxes it
 * lays along every muscle's path. */
#include <math.h>
#include <string.h>

#include "block.h"
#include "mem.h"
#include "muscle_view.h"
#include "ragdoll.h"
#include "test_util.h"

static uint32_t channel(uint32_t rgb, int shift) { return (rgb >> shift) & 255u; }

/* Green at full, red at nothing, yellow between, never past either. */
static void test_view_colour(void)
{
    uint32_t full = muscle_view_colour(1.0f), none = muscle_view_colour(0.0f), half = muscle_view_colour(0.5f);
    CHECK(channel(full, 8) > 2 * channel(full, 16) && channel(full, 8) > 150);
    CHECK(channel(none, 16) > 2 * channel(none, 8) && channel(none, 16) > 150);
    CHECK(channel(half, 16) > 150 && channel(half, 8) > 150 && channel(half, 0) < 100);
    CHECK(muscle_view_colour(2.0f) == full && muscle_view_colour(-1.0f) == none);
    /* Redder all the way down. */
    for (int i = 1; i <= 10; i++) {
        uint32_t a = muscle_view_colour(0.1f * (float)(i - 1)), b = muscle_view_colour(0.1f * (float)i);
        CHECK(channel(a, 16) >= channel(b, 16) && channel(a, 8) <= channel(b, 8));
    }
}

/* Strength left is the command's strength less what has tired; effort is
 * the activation, shown as what is left of it. A body that never went
 * physical shows every muscle fresh and at rest. */
static void test_view_values(void)
{
    float *v = mem_alloc(sizeof(float[MU_COUNT]));
    muscles *mu = mem_alloc(sizeof *mu);
    muscle_cmd *c = mem_alloc(sizeof *c);
    muscle_view_values(MV_STRENGTH, NULL, NULL, v);
    for (int m = 0; m < MU_COUNT; m++) CHECK(v[m] == 1.0f);
    muscle_view_values(MV_EFFORT, NULL, NULL, v);
    for (int m = 0; m < MU_COUNT; m++) CHECK(v[m] == 1.0f);
    muscle_init(mu);
    muscle_cmd_init(c);
    mu->mf[3] = 0.25f;
    c->strength[3] = 0.5f;
    c->strength[MU_SIDE] = 0.0f;
    mu->a[7] = 0.75f;
    muscle_view_values(MV_STRENGTH, mu, c, v);
    CHECK(fabsf(v[3] - 0.375f) < 1e-6f && v[MU_SIDE] == 0.0f && v[7] == 1.0f && v[0] == 1.0f);
    muscle_view_values(MV_EFFORT, mu, c, v);
    CHECK(fabsf(v[7] - 0.25f) < 1e-6f && v[3] == 1.0f && v[MU_SIDE] == 1.0f);
    mem_free(c);
    mem_free(mu);
    mem_free(v);
}

/* Every box spans one straight piece of a muscle's path, as the ragdoll
 * posed the same way gives it, moved to the feet; and takes the muscle's
 * colour, glowing. */
static void test_view_build(void)
{
    avatar_pose pose = {0};
    for (int b = 0; b < SK_BONES; b++) pose.q[b] = quat_identity();
    skel_rest(SK_PELVIS, pose.at[SK_PELVIS]);
    float *v = mem_alloc(sizeof(float[MU_COUNT]));
    for (int m = 0; m < MU_COUNT; m++) v[m] = (float)(m % 11) / 10.0f;
    const int max = 4096;
    entity_instance *e = mem_alloc(sizeof *e * (size_t)max);
    const float feet[3] = {3.0f, -1.5f, 7.0f};
    int n = muscle_view_build(&pose, feet, v, e, max);
    CHECK(n > MU_COUNT && n < max);

    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    float rot[SK_BONES][4] = {{0}};
    for (int b = 0; b < SK_BONES; b++) rot[b][3] = 1.0f;
    const double root[3] = {(double)pose.at[SK_PELVIS][0], (double)pose.at[SK_PELVIS][1],
                            (double)pose.at[SK_PELVIS][2]};
    const float still[3] = {0};
    ragdoll_start(r, root, rot, still);
    double p[MU_PATH][3] = {{0}};
    int bone[MU_PATH] = {0}, i = 0, bad = 0;
    for (int m = 0; m < MU_COUNT; m++) {
        int k = muscle_path(r, m, p, bone);
        uint32_t tint = entity_tint(muscle_view_colour(v[m])) | ENTITY_GLOWS;
        for (int s = 0; s + 1 < k; s++) {
            const double d[3] = {p[s + 1][0] - p[s][0], p[s + 1][1] - p[s][1], p[s + 1][2] - p[s][2]};
            double len = sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (len < 1e-4) continue;
            if (i >= n) {
                bad++;
                continue;
            }
            const entity_instance *x = &e[i++];
            const float z[3] = {0.0f, 0.0f, 1.0f};
            float ax[3] = {0};
            quat q = {x->rot[0], x->rot[1], x->rot[2], x->rot[3]};
            quat_apply(q, z, ax);
            /* The box's ends are the piece's, one way round or the other
             * (a box is the same either way), the same way for every axis. */
            int fwd = 1, back = 1;
            for (int c = 0; c < 3; c++) {
                double a = (double)x->pos[c] - (double)feet[c] - 0.5 * (double)x->scale[2] * (double)ax[c];
                double b = (double)x->pos[c] - (double)feet[c] + 0.5 * (double)x->scale[2] * (double)ax[c];
                fwd = fwd && fabs(a - p[s][c]) < 1e-4 && fabs(b - p[s + 1][c]) < 1e-4;
                back = back && fabs(b - p[s][c]) < 1e-4 && fabs(a - p[s + 1][c]) < 1e-4;
            }
            if (!fwd && !back) bad++;
            if (fabs((double)x->scale[2] - len) > 1e-4 || x->tint != tint || x->scale[0] < 0.006f ||
                x->scale[0] > 0.03f || x->scale[0] != x->scale[1])
                bad++;
        }
    }
    CHECK(bad == 0 && i == n);

    /* Never more than it has room for. */
    CHECK(muscle_view_build(&pose, feet, v, e, 10) == 10);
    CHECK(muscle_view_build(&pose, feet, v, e, 0) == 0);
    mem_free(r);
    mem_free(e);
    mem_free(v);
}

/* The outline drawn over the muscles is the figure itself, every box
 * where avatar_build put it, in the faint ghost layer on every face and
 * lit, not glowing, so it stays faint. */
static void test_view_ghost(void)
{
    avatar_anim a = {0};
    entity_instance flesh[AVATAR_BOXES], ghost[AVATAR_BOXES];
    const float feet[3] = {1.0f, 2.0f, 3.0f};
    int n = avatar_build(&a, feet, 0.4f, 0.0f, 0, 0.7f, flesh, AVATAR_BOXES);
    CHECK(n > 10);
    memcpy(ghost, flesh, sizeof flesh);
    muscle_view_ghost(ghost, n);
    const uint32_t layers = entity_tex(T_GHOST, T_GHOST, T_GHOST, 0);
    for (int i = 0; i < n; i++) {
        for (int c = 0; c < 3; c++) CHECK(ghost[i].pos[c] == flesh[i].pos[c] && ghost[i].scale[c] == flesh[i].scale[c]);
        for (int c = 0; c < 4; c++) CHECK(ghost[i].rot[c] == flesh[i].rot[c]);
        CHECK(ghost[i].tex == layers && !(ghost[i].tex & ENTITY_TEX_METRIC));
        CHECK(ghost[i].tint == entity_tint(MUSCLE_VIEW_GHOST) && !(ghost[i].tint & ENTITY_GLOWS));
        CHECK(ghost[i].light == 1.0f);
    }
}

void test_muscle_view_all(void)
{
    TEST_PART(test_view_ghost);
    TEST_PART(test_view_colour);
    TEST_PART(test_view_values);
    TEST_PART(test_view_build);
}
