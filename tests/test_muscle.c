/* The muscles (muscle.c): exploratory numbers while R3 is built. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"
#include "muscle.h"
#include "physics.h"
#include "test_util.h"
#include "limp.h"
#include <time.h>

#define PI_D 3.14159265358979323846

static int link_of(const ragdoll *r, int bone, int axis)
{
    for (int i = 0; i < r->links; i++)
        if (r->bone[i] == bone && r->axis[i] == axis) return i;
    return -1;
}

static void test_muscle_explore(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    double lmin = 1e9, lmax = 0;
    for (int m = 0; m < MU_COUNT; m++) {
        const mu_fit *f = muscle_fit(m);
        lmin = fmin(lmin, f->lopt);
        lmax = fmax(lmax, f->lopt);
    }
    printf("lopt %.3f..%.3f\n", lmin, lmax);
    struct { const char *n; int b, a; double q; } J[] = {
        {"knee 60", SK_HIP_R + 1, 0, -60}, {"hip 0", SK_HIP_R, 0, 0}, {"ankle 0", SK_HIP_R + 2, 0, 0},
        {"elbow 90", SK_SHOULDER_R + 1, 0, 90}, {"shoulder fl", SK_SHOULDER_R, 0, 0}, {"shoulder 50", SK_SHOULDER_R, 0, 50}, {"shoulder 90", SK_SHOULDER_R, 0, 90}, {"sh 60+gird", SK_SHOULDER_R, 0, 60}, {"shoulder abd", SK_SHOULDER_R, 2, 0},
        {"wrist", SK_SHOULDER_R + 2, 2, 0}, {"trunk", SK_ABDOMEN, 0, 0}, {"neck", SK_NECK, 0, 0}, {"jaw", SK_JAW, 0, 0},
    };
    for (unsigned k = 0; k < sizeof J / sizeof J[0]; k++) {
        int j = link_of(r, J[k].b, J[k].a);
        memset(r->q, 0, sizeof r->q);
        r->q[j] = J[k].q * PI_D / 180.0;
        if (!strcmp(J[k].n, "sh 60+gird")) r->q[link_of(r, SK_SCAPULA_R, 2)] = 30.0 * PI_D / 180.0;
        double p = 0, n = 0;
        muscle_capacity(r, j, &p, &n);
        printf("%-12s link %2d  +%.0f  -%.0f N m  hold %.1f\n", J[k].n, j, p, n, r->hold[j]);
    }
    mem_free(r);
}

static void hold(float drive, float strength, int pin)
{
    test_world t = {0};
    tw_init(&t);
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    for (int k = 0; k < 3; k++) r->root[k] = k == 1 ? GROUND + (double)SK_HIP_Y + 0.005 : 0.5;
    muscles *ms = mem_alloc(sizeof *ms);
    muscle_init(ms);
    muscle_cmd *c = mem_alloc(sizeof *c);
    muscle_cmd_init(c);
    c->drive = drive;
    double aim[RAG_LINKS] = {0};
    int sh = link_of(r, SK_SHOULDER_R, 0), sl = link_of(r, SK_SHOULDER_L, 0);
    aim[sh] = 90.0 * PI_D / 180.0;
    c->aim = aim;
    for (int m = 0; m < MU_COUNT; m++) c->strength[m] = strength;
    if (pin) {
        memcpy(r->pin, r->root, sizeof r->pin);
        r->pin_k = 20000.0;
    }
    for (int i = 0; i < 180; i++) {
        muscle_step(ms, r, c, PHYS_DT);
        ragdoll_step(r, &t.w, PHYS_DT);
        if (i % 30 == 29)
            printf("drive %.1f str %.1f pin %d t %.1f: shoulder R %.1f L %.1f pelvis y %.3f watts %.0f gain %.2f\n", (double)drive, (double)strength, pin,
                   (i + 1) / 60.0, r->q[sh] * 180 / PI_D, r->q[sl] * 180 / PI_D, r->root[1] - GROUND, (double)ms->watts, ms->gain[sh]);
    }
    mem_free(c);
    mem_free(ms);
    mem_free(r);
    tw_free(&t);
}

static void probe(int j)
{
    ragdoll *r = mem_alloc(sizeof *r);
    ragdoll_init(r, 75.0f);
    static double len[MU_COUNT], arm[MU_COUNT][MU_LINKS];
    for (double deg = 0; deg <= 90; deg += 45) {
        memset(r->q, 0, sizeof r->q);
        r->q[j] = deg * PI_D / 180;
        muscle_paths(r, len, arm);
        printf("link %d at %g\n", j, deg);
        for (int m = 0; m < MU_SIDE; m++) {
            const mu_fit *f = muscle_fit(m);
            for (int k = 0; k < f->links; k++)
                if (f->link[k] == j && fabs(arm[m][k]) > 0.002 && MUSCLE_DEFS[m].fmax > 150)
                    printf("  %-12s len %.3f ls %.3f lopt %.3f arm %+.3f fl %.2f F %.0f\n", MUSCLE_DEFS[m].name, len[m], (double)f->lslack, (double)f->lopt, arm[m][k],
                           muscle_fl((len[m] - (double)f->lslack) / (double)f->lopt), (double)MUSCLE_DEFS[m].fmax);
        }
    }
    mem_free(r);
}

static void react(float ns)
{
    test_world t = {0};
    tw_init(&t);
    player p = {0};
    player_spawn(&p, &t.w, 0.5, 0.5);
    p.on_ground = 1;
    health *h = new_body(3);
    limp l = {0};
    for (int i = 0; i < 10; i++) {
        player_input in = {0};
        in.limp = limp_step(&l, &p, h, &t.w);
        run_steps(&t, &p, &in, 1);
    }
    const float j[3] = {0.0f, 0.0f, ns}; /* from the front, toward +z */
    limp_push(&l, BP_CHEST, j);
    muscle_fit(0);
    clock_t c0 = clock();
    int steps = 0;
    for (int i = 0; i < 60; i++) {
        player_input in = {0};
        in.limp = limp_step(&l, &p, h, &t.w);
        if (l.on) steps++;
        run_steps(&t, &p, &in, 1);
        if (l.on && i % 6 == 0) {
            double at[SK_BONES][3] = {{0}}; float rot[SK_BONES][4] = {{0}};
            ragdoll_bones(l.rd, at, rot);
            printf("t %.2f on %d react %.2f head dz %+.3f dy %+.3f pelvis dz %+.3f limp %d watts %.0f\n", i / 60.0, l.on, (double)l.react,
                   at[SK_HEAD][2] - p.pos.z - 0.0, at[SK_HEAD][1] - p.pos.y - 1.5225, at[SK_PELVIS][2] - p.pos.z, in.limp, (double)l.mu->watts);
        }
    }
    double kg = 0, am = 0, amax = 0; int big = 0;
    for (int m = 0; m < MU_COUNT; m++) { kg += (double)muscle_fit(m)->kg; am += (double)l.mu->a[m]; if (l.mu->a[m] > amax) { amax = (double)l.mu->a[m]; big = m; } }
    printf("muscle kg %.1f mean a %.3f max a %.2f (%s)\n", kg, am / MU_COUNT, amax, MUSCLE_DEFS[big % MU_SIDE].name);
    printf("muscle+ragdoll %.3f ms/step over %d steps\n", 1000.0 * (double)(clock() - c0) / CLOCKS_PER_SEC / steps, steps);
    limp_free(&l);
    mem_free(h);
    tw_free(&t);
}

void test_muscle_all(void) { if (getenv("REACT")) { react((float)atof(getenv("REACT"))); return; } if (getenv("PROBE")) { probe(atoi(getenv("PROBE"))); return; } test_muscle_explore(); hold(1, 1, 1); hold(1, 0.05f, 1); hold(1, 1, 0); hold(0, 1, 1); }
