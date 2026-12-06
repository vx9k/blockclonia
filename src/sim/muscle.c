#include "muscle.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"

#define DEG_RAD (3.14159265358979323846 / 180.0)
/* Maximum shortening speed, optimal fibre lengths a second (De Groote et
 * al. 2016's default; CREDITS.md). */
#define VMAX 10.0
/* Activation and deactivation time constants (Thelen 2003; CREDITS.md). */
#define T_ACT 0.010
#define T_DEACT 0.040
/* The drive: stiff enough that a joint holding its subtree level against
 * gravity sags HOLD_SAG, damped over DRIVE_S of that stiffness, which is
 * near critical for a limb. */
#define HOLD_SAG (5.0 * DEG_RAD)
#define DRIVE_S 0.08
/* Sharing the aim: weight on activation against the aim's error, and how
 * many passes of coordinate descent a step. */
#define SHARE_REG 0.01
#define SHARE_SWEEPS 8
/* Muscle tissue: specific tension (Pa) and density (kg/m^3) for each
 * muscle's mass (Umberger et al. 2003). */
#define SIGMA 250000.0
#define RHO 1059.7
#define MUSCLE_SHARE 0.38
/* Three-compartment fatigue (Xia & Frey-Law 2008): how fast resting units
 * are recruited and active ones let go, per second; and each joint's
 * fatigue and recovery rates, per second (Frey-Law, Looft & Heitsman
 * 2012; CREDITS.md). */
#define FAT_L 10.0
static const double FAT_F[MU_CLASSES] = {0.00912, 0.00980, 0.01820, 0.00755, 0.01500, 0.00589, 0.00970};
static const double FAT_R[MU_CLASSES] = {0.00094, 0.00064, 0.00168, 0.00075, 0.00149, 0.00058, 0.00091};
/* Umberger et al. 2003's energy model: aerobic scale, and the slow and
 * fast fibres' top speeds (optimal lengths a second). */
#define EN_S 1.5
#define EN_VST 4.8
#define EN_VFT 12.0

/* ---- the table, mirrored and fitted */

/* The left side's bone for a right-side one. */
static int mirror_bone(int b)
{
    if (b >= SK_SCAPULA_R && b < SK_SCAPULA_L) return b + (SK_SCAPULA_L - SK_SCAPULA_R);
    if (b >= SK_HIP_R && b < SK_HIP_L) return b + (SK_HIP_L - SK_HIP_R);
    return b;
}

static const mu_def *def_of(int m) { return &MUSCLE_DEFS[m % MU_SIDE]; }

int muscle_point(int m, int i, double out[3])
{
    const mu_point *p = &MUSCLE_POINTS[def_of(m)->first + i];
    int left = m >= MU_SIDE;
    out[0] = left ? -(double)p->x : (double)p->x;
    out[1] = (double)p->y;
    out[2] = (double)p->z;
    return left ? mirror_bone(p->bone) : p->bone;
}

static mu_fit g_fit[MU_COUNT];
static unsigned char g_moves[RAG_LINKS][SK_BONES]; /* link j turns bone b */
#define MU_MAX_WRAPS 6
static int g_wraps[MU_SIDE][MU_MAX_WRAPS], g_nwraps[MU_SIDE];
static int g_fitted;

/* Every bone's frame for the pose r is in. */
typedef struct {
    double pivot[RAG_LINKS][3], axis[RAG_LINKS][3], rot[SK_BONES][3][3], at[SK_BONES][3];
} pose_frames;

static void to_world(const pose_frames *f, int b, const double l[3], double out[3])
{
    for (int k = 0; k < 3; k++)
        out[k] = f->at[b][k] + f->rot[b][k][0] * l[0] + f->rot[b][k][1] * l[1] + f->rot[b][k][2] * l[2];
}

/* Where wrap w bends the straight piece a-b, if the piece passes through
 * it: the piece's point nearest the centre (in the surface's scaled
 * frame), pushed out to the surface. A cylinder bends it radially. */
static int bend(const pose_frames *f, const mu_wrap *w, int left, const double a[3], const double b[3], double out[3],
                int *bone)
{
    int bn = left ? mirror_bone(w->bone) : w->bone;
    const double sx = left ? -1.0 : 1.0;
    const double cl[3] = {sx * (double)w->c[0], (double)w->c[1], (double)w->c[2]};
    double c[3] = {0}, ax[3][3] = {{0}}, la[3] = {0}, lb[3] = {0}, sc[3] = {0};
    to_world(f, bn, cl, c);
    for (int k = 0; k < 3; k++) {
        const double col[3] = {sx * (double)w->rot[k], (double)w->rot[3 + k], (double)w->rot[6 + k]};
        for (int i = 0; i < 3; i++)
            ax[k][i] = f->rot[bn][i][0] * col[0] + f->rot[bn][i][1] * col[1] + f->rot[bn][i][2] * col[2];
        for (int i = 0; i < 3; i++) {
            la[k] += ax[k][i] * (a[i] - c[i]);
            lb[k] += ax[k][i] * (b[i] - c[i]);
        }
        double rad = w->cylinder ? (double)w->r[0] : (double)w->r[k];
        sc[k] = w->cylinder && k == 2 ? 0.0 : 1.0 / rad;
    }
    double pa[3] = {0}, d[3] = {0}, dd = 0.0, ad = 0.0;
    for (int k = 0; k < 3; k++) {
        pa[k] = la[k] * sc[k];
        d[k] = (lb[k] - la[k]) * sc[k];
        dd += d[k] * d[k];
        ad += pa[k] * d[k];
    }
    if (dd < 1e-18) return 0;
    double t = -ad / dd, n = 0.0;
    if (t <= 0.0 || t >= 1.0) return 0;
    for (int k = 0; k < 3; k++) n += (pa[k] + t * d[k]) * (pa[k] + t * d[k]);
    n = sqrt(n);
    if (n >= 1.0 || n < 1e-9) return 0;
    double o[3] = {0};
    for (int k = 0; k < 3; k++) o[k] = la[k] + t * (lb[k] - la[k]);
    /* Bent to the side the source model gives, if it gives one. */
    if (w->side != 0) {
        int s = abs(w->side) - 1;
        if (o[s] * (double)w->side < 0.0) o[s] = -o[s];
    }
    if (w->cylinder) {
        double rad = sqrt(o[0] * o[0] + o[1] * o[1]);
        if (rad < 1e-12) return 0;
        o[0] *= (double)w->r[0] / rad;
        o[1] *= (double)w->r[0] / rad;
    } else {
        for (int k = 0; k < 3; k++) o[k] /= n;
    }
    for (int i = 0; i < 3; i++) out[i] = c[i] + ax[0][i] * o[0] + ax[1][i] * o[1] + ax[2][i] * o[2];
    *bone = bn;
    return 1;
}

/* Muscle m's path for frames f, bent over its surfaces; returns its length. */
static double path(const pose_frames *f, int m, double p[MU_PATH][3], int bone[MU_PATH], int *count)
{
    const mu_def *d = def_of(m);
    int n = d->n, left = m >= MU_SIDE;
    for (int i = 0; i < n; i++) {
        double l[3] = {0};
        bone[i] = muscle_point(m, i, l);
        to_world(f, bone[i], l, p[i]);
    }
    for (int k = 0; k < g_nwraps[m % MU_SIDE] && n < MU_PATH; k++) {
        const mu_wrap *w = &MUSCLE_WRAPS[g_wraps[m % MU_SIDE][k]];
        for (int i = w->from > 0 ? w->from : 0; i + 1 < n && i < w->to; i++) {
            double q[3] = {0};
            int qb = 0;
            if (!bend(f, w, left, p[i], p[i + 1], q, &qb)) continue;
            memmove(p[i + 2], p[i + 1], sizeof(double[3]) * (size_t)(n - i - 1));
            memmove(&bone[i + 2], &bone[i + 1], sizeof(int) * (size_t)(n - i - 1));
            memcpy(p[i + 1], q, sizeof q);
            bone[i + 1] = qb;
            n++;
            break;
        }
    }
    double len = 0.0;
    for (int i = 1; i < n; i++) {
        double s = 0.0;
        for (int k = 0; k < 3; k++) s += (p[i][k] - p[i - 1][k]) * (p[i][k] - p[i - 1][k]);
        len += sqrt(s);
    }
    *count = n;
    return len;
}

/* Whether bone a is b or one of its ancestors. */
static int above(int a, int b)
{
    for (; b >= 0; b = skel_bone(b)->parent)
        if (a == b) return 1;
    return 0;
}

static int cmp_double(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}

/* Path lengths over poses within the joints' normal ranges (each joint at
 * an end or anywhere between, drawn from a fixed sequence) set lopt and
 * lslack so the fibres span 0.75..1.05 of optimal between the 2nd and
 * 98th percentile lengths and standing at rest: MuJoCo's muscle length range (CREDITS.md). A
 * path whose range is too wide for that has no tendon, and its fibres are
 * 0.9 of optimal in the middle of the range, but never past 1.3 at its
 * longest, where their passive pull would hold the joint. */
#define FIT_POSES 1024
static void fit(void)
{
    ragdoll *r = mem_alloc(sizeof *r);
    pose_frames *f = mem_alloc(sizeof *f);
    double (*all)[FIT_POSES] = mem_alloc(sizeof(double[MU_COUNT][FIT_POSES]));
    ragdoll_init(r, 75.0f);
    double p[MU_PATH][3] = {{0}};
    int pb[MU_PATH] = {0}, n = 0;
    memset(g_nwraps, 0, sizeof g_nwraps);
    for (int k = 0; k < MU_WRAPS; k++) {
        int m = MUSCLE_WRAPS[k].m;
        if (g_nwraps[m] < MU_MAX_WRAPS) g_wraps[m][g_nwraps[m]++] = k;
    }
    for (int j = 0; j < r->links; j++)
        for (int b = 0; b < SK_BONES; b++) g_moves[j][b] = (unsigned char)above(r->bone[j], b);
    for (int m = 0; m < MU_COUNT; m++) {
        /* The links it crosses: those that move some of its points but not all. */
        const mu_def *d = def_of(m);
        mu_fit *t = &g_fit[m];
        t->links = 0;
        for (int j = 0; j < r->links && t->links < MU_LINKS; j++) {
            int moved = 0;
            for (int i = 0; i < d->n; i++) {
                double l[3] = {0};
                moved += g_moves[j][muscle_point(m, i, l)];
            }
            if (moved > 0 && moved < d->n) t->link[t->links++] = j;
        }
    }
    uint32_t seed = 12345u;
    for (int s = 0; s < FIT_POSES; s++) {
        for (int j = 0; j < r->links; j++) {
            seed = seed * 1664525u + 1013904223u;
            uint32_t pick = seed >> 30, frac = (seed >> 8) & 0x3fffffu;
            double t = pick == 0 ? 0.0 : pick == 1 ? 1.0 : (double)frac / (double)0x3fffff;
            r->q[j] = s == 0 ? 0.0 : r->lo[j] + (r->hi[j] - r->lo[j]) * t;
        }
        ragdoll_frames(r, f->pivot, f->axis, f->rot, f->at);
        for (int m = 0; m < MU_COUNT; m++) all[m][s] = path(f, m, p, pb, &n);
    }
    double total = 0.0;
    for (int m = 0; m < MU_COUNT; m++) {
        mu_fit *t = &g_fit[m];
        /* Standing at rest is always within it. */
        double rest = all[m][0];
        qsort(all[m], FIT_POSES, sizeof(double), cmp_double);
        double lo = fmin(all[m][FIT_POSES / 50], rest), hi = fmax(all[m][FIT_POSES - 1 - FIT_POSES / 50], rest);
        double lopt = (hi - lo) / 0.30, slack = lo - 0.75 * lopt;
        if (slack < 0.0) {
            slack = 0.0;
            lopt = fmax(sqrt(lo * hi) / 0.9, hi / 1.3);
        }
        t->lopt = (float)lopt;
        t->lslack = (float)slack;
        t->kg = (float)((double)def_of(m)->fmax / SIGMA * lopt * RHO);
        total += (double)t->kg;
    }
    /* Fibres fitted without a tendon run the whole path, which overstates
     * their volume: the masses share what an adult man's skeletal muscle
     * weighs, 38% of 75 kg (Janssen et al. 2000; CREDITS.md). */
    for (int m = 0; m < MU_COUNT; m++) g_fit[m].kg = (float)((double)g_fit[m].kg * MUSCLE_SHARE * 75.0 / total);
    mem_free(all);
    mem_free(f);
    mem_free(r);
    g_fitted = 1;
}

const mu_fit *muscle_fit(int m)
{
    if (!g_fitted) fit();
    return m >= 0 && m < MU_COUNT ? &g_fit[m] : NULL;
}

int muscle_path(const ragdoll *r, int m, double p[MU_PATH][3], int bone[MU_PATH])
{
    if (!g_fitted) fit();
    pose_frames *f = mem_alloc(sizeof *f);
    ragdoll_frames(r, f->pivot, f->axis, f->rot, f->at);
    int n = 0;
    path(f, m, p, bone, &n);
    mem_free(f);
    return n;
}

void muscle_paths(const ragdoll *r, double len[MU_COUNT], double arm[MU_COUNT][MU_LINKS])
{
    if (!g_fitted) fit();
    pose_frames *f = mem_alloc(sizeof *f);
    ragdoll_frames(r, f->pivot, f->axis, f->rot, f->at);
    double p[MU_PATH][3] = {{0}}, u[MU_PATH][3] = {{0}};
    int pb[MU_PATH] = {0}, n = 0;
    for (int m = 0; m < MU_COUNT; m++) {
        len[m] = path(f, m, p, pb, &n);
        /* Unit vectors along each piece; a point is pulled along the piece
         * after it and back along the one before. A bend's point slides on
         * its surface, which to first order changes no length. */
        for (int i = 0; i + 1 < n; i++) {
            double s = 0.0;
            for (int k = 0; k < 3; k++) {
                u[i][k] = p[i + 1][k] - p[i][k];
                s += u[i][k] * u[i][k];
            }
            s = s > 1e-18 ? 1.0 / sqrt(s) : 0.0;
            for (int k = 0; k < 3; k++) u[i][k] *= s;
        }
        const mu_fit *t = &g_fit[m];
        for (int k = 0; k < t->links; k++) {
            int j = t->link[k];
            const double *ax = f->axis[j], *o = f->pivot[j];
            double dl = 0.0;
            for (int i = 0; i < n; i++) {
                if (!g_moves[j][pb[i]]) continue;
                const double rr[3] = {p[i][0] - o[0], p[i][1] - o[1], p[i][2] - o[2]};
                const double v[3] = {ax[1] * rr[2] - ax[2] * rr[1], ax[2] * rr[0] - ax[0] * rr[2],
                                     ax[0] * rr[1] - ax[1] * rr[0]};
                for (int c = 0; c < 3; c++) dl += ((i > 0 ? u[i - 1][c] : 0.0) - (i + 1 < n ? u[i][c] : 0.0)) * v[c];
            }
            arm[m][k] = -dl;
        }
    }
    mem_free(f);
}

/* ---- curves (De Groote, Kinney, Rao & Fregly 2016; CREDITS.md) */

double muscle_fl(double l)
{
    static const double FL_B[3][4] = {{0.8150671134243542, 1.055033428970575, 0.162384573599574, 0.063303448465465},
                                      {0.433004984392647, 0.716775413397760, -0.029947116970696, 0.200356847296188},
                                      {0.1, 1.0, 0.353553390593274, 0.0}};
    double f = 0.0;
    for (int i = 0; i < 3; i++) {
        double w = FL_B[i][2] + FL_B[i][3] * l, d = l - FL_B[i][1];
        f += FL_B[i][0] * exp(-0.5 * d * d / (w * w));
    }
    return f;
}

double muscle_fv(double v)
{
    const double d1 = -0.3211346127989808, d2 = -8.149, d3 = -0.374, d4 = 0.8825327733249912;
    double x = d2 * fmax(-1.0, fmin(1.0, v)) + d3;
    return fmax(0.0, d1 * log(x + sqrt(x * x + 1.0)) + d4);
}

double muscle_fpe(double l)
{
    /* Capped at Fmax, at 1.6 optimal lengths: tissue torn past that pulls no harder. */
    const double k = 4.0, e0 = 0.6;
    return fmax(0.0, expm1(k * (fmin(l, 1.6) - 1.0) / e0) / expm1(k));
}

/* ---- the step */

void muscle_cmd_init(muscle_cmd *c)
{
    memset(c, 0, sizeof *c);
    for (int m = 0; m < MU_COUNT; m++) c->strength[m] = 1.0f;
}

void muscle_init(muscles *m)
{
    memset(m, 0, sizeof *m);
    if (!g_fitted) fit();
}

void muscle_capacity(const ragdoll *r, int j, double *pos, double *neg)
{
    double *len = mem_alloc(sizeof(double[MU_COUNT]));
    double (*arm)[MU_LINKS] = mem_alloc(sizeof(double[MU_COUNT][MU_LINKS]));
    muscle_paths(r, len, arm);
    *pos = *neg = 0.0;
    for (int m = 0; m < MU_COUNT; m++) {
        const mu_fit *t = &g_fit[m];
        double f = (double)def_of(m)->fmax * muscle_fl((len[m] - (double)t->lslack) / (double)t->lopt);
        for (int k = 0; k < t->links; k++)
            if (t->link[k] == j) {
                *pos += fmax(0.0, arm[m][k] * f);
                *neg += fmax(0.0, -arm[m][k] * f);
            }
    }
    mem_free(arm);
    mem_free(len);
}

/* Least activation that delivers the active moments want (N m a link),
 * weighted so every joint counts alike: coordinate descent from the last
 * step's answer, within lo..hi a muscle. */
static void share(const double arm[MU_COUNT][MU_LINKS], const double f0[MU_COUNT], const double want[RAG_LINKS],
                  const double weight[RAG_LINKS], const double lo[MU_COUNT], const double hi[MU_COUNT],
                  float u[MU_COUNT], int links)
{
    double err[RAG_LINKS] = {0};
    for (int j = 0; j < links; j++) err[j] = -want[j];
    for (int m = 0; m < MU_COUNT; m++) {
        u[m] = (float)fmax(lo[m], fmin(hi[m], (double)u[m]));
        const mu_fit *t = &g_fit[m];
        for (int k = 0; k < t->links; k++) err[t->link[k]] += arm[m][k] * f0[m] * (double)u[m];
    }
    for (int s = 0; s < SHARE_SWEEPS; s++)
        for (int m = 0; m < MU_COUNT; m++) {
            const mu_fit *t = &g_fit[m];
            double g = SHARE_REG * (double)u[m], hh = SHARE_REG;
            for (int k = 0; k < t->links; k++) {
                double c = arm[m][k] * f0[m] * weight[t->link[k]];
                g += c * err[t->link[k]];
                hh += c * arm[m][k] * f0[m];
            }
            double nu = fmax(lo[m], fmin(hi[m], (double)u[m] - g / hh)), du = nu - (double)u[m];
            if (du == 0.0) continue;
            for (int k = 0; k < t->links; k++) err[t->link[k]] += arm[m][k] * f0[m] * du;
            u[m] = (float)nu;
        }
}

double muscle_activate(double a, double u, double dt)
{
    double tc = u > a ? T_ACT * (0.5 + 1.5 * a) : T_DEACT / (0.5 + 1.5 * a);
    return a + (u - a) * (1.0 - exp(-dt / tc));
}

/* Xia & Frey-Law: units recruited toward the load asked, as far as resting
 * ones allow; active ones tire and tired ones recover. */
void muscle_fatigue(mu_class c, double u, double dt, float *ma, float *mf)
{
    double a = (double)*ma, f = (double)*mf, rest = 1.0 - a - f, cc = 0.0;
    if (a < u) cc = FAT_L * fmin(u - a, rest);
    else cc = FAT_L * (u - a);
    a += dt * (cc - FAT_F[c] * a);
    f += dt * (FAT_F[c] * a - FAT_R[c] * f);
    *ma = (float)fmax(0.0, fmin(1.0, a));
    *mf = (float)fmax(0.0, fmin(1.0 - (double)*ma, f));
}

typedef struct {
    double len[MU_COUNT], arm[MU_COUNT][MU_LINKS], f0[MU_COUNT], fp[MU_COUNT], ldot[MU_COUNT], lo[MU_COUNT],
        hi[MU_COUNT];
} step_work;

/* The moment gravity turns each link by, about its axis, in the pose r is
 * in: the weight of every bone it moves, at that bone's centre of mass. */
static void gravity(const ragdoll *r, double out[RAG_LINKS])
{
    if (!g_fitted) fit();
    pose_frames *f = mem_alloc(sizeof *f);
    ragdoll_frames(r, f->pivot, f->axis, f->rot, f->at);
    double c[SK_BONES][3] = {{0}};
    for (int b = 0; b < SK_BONES; b++) {
        const double com[3] = {(double)r->mass[b].com[0], (double)r->mass[b].com[1], (double)r->mass[b].com[2]};
        to_world(f, b, com, c[b]);
    }
    for (int j = 0; j < r->links; j++) {
        double t[3] = {0};
        for (int b = 0; b < SK_BONES; b++) {
            if (!g_moves[j][b]) continue;
            /* (c - pivot) x (0, -m g, 0) */
            double w = -(double)r->mass[b].mass * r->g, dx = c[b][0] - f->pivot[j][0], dz = c[b][2] - f->pivot[j][2];
            t[0] += -dz * w;
            t[2] += dx * w;
        }
        out[j] = t[0] * f->axis[j][0] + t[2] * f->axis[j][2];
    }
    mem_free(f);
}

void muscle_step(muscles *ms, ragdoll *r, const muscle_cmd *c, double dt)
{
    step_work *wk = mem_alloc(sizeof *wk);
    double *len = wk->len, *f0 = wk->f0, *fp = wk->fp, *ldot = wk->ldot, *lo = wk->lo, *hi = wk->hi;
    double (*arm)[MU_LINKS] = wk->arm;
    muscle_paths(r, len, arm);
    const int n = r->links;
    double passive[RAG_LINKS] = {0};
    for (int m = 0; m < MU_COUNT; m++) {
        const mu_fit *t = &g_fit[m];
        double peak = (double)def_of(m)->fmax, lopt = (double)t->lopt;
        ldot[m] = 0.0;
        for (int k = 0; k < t->links; k++) ldot[m] -= arm[m][k] * r->qd[t->link[k]];
        double l = (len[m] - (double)t->lslack) / lopt;
        ms->fibre[m] = (float)l;
        f0[m] = peak * muscle_fl(l) * muscle_fv(ldot[m] / (lopt * VMAX));
        fp[m] = peak * muscle_fpe(l);
        for (int k = 0; k < t->links; k++) passive[t->link[k]] += arm[m][k] * fp[m];
        /* What it can be driven to: the drive, its own strength and the
         * motor units not fatigued; never below the tone it has. */
        hi[m] = fmax(0.0, fmin(1.0, (double)c->drive * (double)c->strength[m] * (1.0 - (double)ms->mf[m])));
        lo[m] = fmin((double)c->tone * (double)c->strength[m], hi[m]);
        hi[m] = fmax(hi[m], lo[m]);
    }

    if (c->aim && c->drive > 0.0f) {
        double kp[RAG_LINKS] = {0}, kd[RAG_LINKS] = {0}, want[RAG_LINKS] = {0}, weight[RAG_LINKS] = {0};
        double weigh[RAG_LINKS] = {0};
        gravity(r, weigh);
        for (int j = 0; j < n; j++) {
            kp[j] = r->hold[j] / HOLD_SAG;
            kd[j] = DRIVE_S * kp[j];
            /* The weight the joint carries, held outright as standing muscles
             * hold it; the spring only answers what moves it off its aim. */
            want[j] = kp[j] * (c->aim[j] - r->q[j]) - kd[j] * r->qd[j] - passive[j] - weigh[j];
            /* Every joint alike, but a finger's no more than one holding 2 N m. */
            weight[j] = 1.0 / (fmax(r->hold[j], 2.0) * fmax(r->hold[j], 2.0));
        }
        /* Ask no joint for more than its muscles can give it that way. A
         * joint whose one side is spent would otherwise want a torque it
         * can never get, and the error it keeps would stop every muscle
         * that also pulls it the other way from working its own joint:
         * the fresh side's erectors from holding the back up because they
         * also bend it toward themselves. */
        double can_pos[RAG_LINKS] = {0}, can_neg[RAG_LINKS] = {0}, ask[RAG_LINKS] = {0};
        for (int m = 0; m < MU_COUNT; m++) {
            const mu_fit *t = &g_fit[m];
            for (int k = 0; k < t->links; k++) {
                double most = arm[m][k] * f0[m] * hi[m];
                if (most > 0.0) can_pos[t->link[k]] += most;
                else can_neg[t->link[k]] -= most;
            }
        }
        for (int j = 0; j < n; j++) ask[j] = fmax(-can_neg[j], fmin(can_pos[j], want[j]));
        share((const double (*)[MU_LINKS])arm, f0, ask, weight, lo, hi, ms->u, n);
        /* Each joint's drive scaled to what the muscles delivered of it. */
        double got[RAG_LINKS] = {0}, reach[RAG_LINKS] = {0};
        for (int m = 0; m < MU_COUNT; m++) {
            const mu_fit *t = &g_fit[m];
            for (int k = 0; k < t->links; k++) {
                got[t->link[k]] += arm[m][k] * f0[m] * (double)ms->u[m];
                reach[t->link[k]] = fmax(reach[t->link[k]], hi[m]);
            }
        }
        for (int j = 0; j < n; j++) {
            double g = fabs(want[j]) > 1e-3 * r->hold[j] ? got[j] * want[j] / (want[j] * want[j]) : reach[j];
            ms->gain[j] = fmax(0.0, fmin(1.0, g));
            r->aim[j] = c->aim[j];
            r->kp[j] = ms->gain[j] * kp[j];
            r->kd[j] = ms->gain[j] * kd[j];
            r->tau[j] = passive[j] - ms->gain[j] * weigh[j];
        }
    } else {
        for (int m = 0; m < MU_COUNT; m++) ms->u[m] = (float)lo[m];
        for (int j = 0; j < n; j++) {
            ms->gain[j] = 0.0;
            r->kp[j] = r->kd[j] = 0.0;
            r->tau[j] = passive[j];
        }
    }

    /* Activation, fatigue, force and energy. */
    double watts = 0.0, work = 0.0;
    for (int m = 0; m < MU_COUNT; m++) {
        const mu_fit *t = &g_fit[m];
        const mu_def *d = def_of(m);
        double u = (double)ms->u[m];
        double na = muscle_activate((double)ms->a[m], u, dt);
        ms->a[m] = (float)na;
        double force = na * f0[m] + fp[m];
        ms->force[m] = (float)force;
        if (!c->aim || c->drive <= 0.0f)
            for (int k = 0; k < t->links; k++) r->tau[t->link[k]] += arm[m][k] * na * f0[m];

        muscle_fatigue(d->cls, u, dt, &ms->ma[m], &ms->mf[m]);

        /* Umberger, Gerritsen & Martin 2003: activation and maintenance,
         * shortening or lengthening heat, and the work done. */
        double ft = 1.0 - (double)d->slow, aa = u > na ? u : 0.5 * (u + na);
        double v = ldot[m] / (double)t->lopt; /* optimal lengths a second, lengthening positive */
        double l = (double)ms->fibre[m], ham = 128.0 * ft + 25.0;
        double hdot = (l <= 1.0 ? ham : 0.4 * ham + 0.6 * ham * muscle_fl(l)) * pow(aa, 0.6) * EN_S;
        if (v <= 0.0) hdot += (-(100.0 / EN_VST) * v * (1.0 - ft) - (153.0 / EN_VFT) * v * ft) * aa * aa * EN_S;
        else hdot += 4.0 * (100.0 / EN_VST) * v * aa * EN_S;
        double w = -na * f0[m] * ldot[m];
        watts += fmax(0.0, hdot * (double)t->kg + w);
        work += w;
    }
    ms->watts = (float)watts;
    ms->work = (float)work;
    mem_free(wk);
}
