#include "ragdoll.h"
#include "block.h"
#include "posture.h"

#include <math.h>
#include <string.h>

/* Spatial vectors are six doubles, angular part first: a motion is
 * (omega, v of the frame's origin), a force (moment about the origin,
 * force), each in a link's own frame (Featherstone, Rigid Body Dynamics
 * Algorithms, 2008; CREDITS.md). */
typedef double sv[6];
typedef double sm[6][6];

#define DEG_RAD (3.14159265358979323846 / 180.0)
#define G_EARTH 9.81
/* Soft tissue at a joint's end of range (after Riener & Edrich's double
 * exponential; CREDITS.md): the moment is `edge` at the limit and grows
 * e-fold every 3 degrees past it, so a limp body landing from standing
 * stops every joint within 10 degrees of its range. Its share of the
 * moment the joint holds against gravity, and the damping in seconds of
 * that moment per radian a second. */
#define EDGE_SHARE 0.2
#define EDGE_FOLD (1.0 / (3.0 * DEG_RAD))
#define EDGE_EXP_MAX 20.0 /* e^20: a joint forced half a turn out stays finite */
#define DRAG_S 0.03
#define ROTOR_SHARE 0.01 /* armature, of the inertia the joint swings */
/* Contact: soft tissue on a block, a spring at 50 Hz on the bone's own
 * mass, critically damped so a body lands without bouncing. */
#define CONTACT_HZ 50.0
/* Asleep once every point has moved slower than this for STILL_S. */
#define STILL_SPEED 0.03
#define STILL_S 0.5f

/* ---- 3-vectors and rotations */

static void cross(const double a[3], const double b[3], double out[3])
{
    double x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
    out[0] = x;
    out[1] = y;
    out[2] = z;
}

static double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

/* out = m v, and m^T v. */
static void mul3(const double m[3][3], const double v[3], double out[3])
{
    for (int i = 0; i < 3; i++) out[i] = m[i][0] * v[0] + m[i][1] * v[1] + m[i][2] * v[2];
}

static void mul3t(const double m[3][3], const double v[3], double out[3])
{
    for (int i = 0; i < 3; i++) out[i] = m[0][i] * v[0] + m[1][i] * v[1] + m[2][i] * v[2];
}

static void mat_mul(const double a[3][3], const double b[3][3], double out[3][3])
{
    double t[3][3] = {{0}};
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) t[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
    memcpy(out, t, sizeof t);
}

/* A turn of angle about axis 0 (x), 1 (y) or 2 (z). */
static void axis_rot(int axis, double angle, double out[3][3])
{
    double c = cos(angle), s = sin(angle);
    memset(out, 0, sizeof(double[3][3]));
    int a = (axis + 1) % 3, b = (axis + 2) % 3;
    out[axis][axis] = 1.0;
    out[a][a] = c;
    out[a][b] = -s;
    out[b][a] = s;
    out[b][b] = c;
}

static void quat_to_mat(const double q[4], double m[3][3])
{
    double x = q[0], y = q[1], z = q[2], w = q[3];
    m[0][0] = 1 - 2 * (y * y + z * z);
    m[0][1] = 2 * (x * y - z * w);
    m[0][2] = 2 * (x * z + y * w);
    m[1][0] = 2 * (x * y + z * w);
    m[1][1] = 1 - 2 * (x * x + z * z);
    m[1][2] = 2 * (y * z - x * w);
    m[2][0] = 2 * (x * z - y * w);
    m[2][1] = 2 * (y * z + x * w);
    m[2][2] = 1 - 2 * (x * x + y * y);
}

static void mat_to_quat(const double m[3][3], double q[4])
{
    double tr = m[0][0] + m[1][1] + m[2][2];
    if (tr > 0.0) {
        double s = 2.0 * sqrt(tr + 1.0);
        q[3] = 0.25 * s;
        q[0] = (m[2][1] - m[1][2]) / s;
        q[1] = (m[0][2] - m[2][0]) / s;
        q[2] = (m[1][0] - m[0][1]) / s;
    } else if (m[0][0] > m[1][1] && m[0][0] > m[2][2]) {
        double s = 2.0 * sqrt(1.0 + m[0][0] - m[1][1] - m[2][2]);
        q[3] = (m[2][1] - m[1][2]) / s;
        q[0] = 0.25 * s;
        q[1] = (m[0][1] + m[1][0]) / s;
        q[2] = (m[0][2] + m[2][0]) / s;
    } else if (m[1][1] > m[2][2]) {
        double s = 2.0 * sqrt(1.0 + m[1][1] - m[0][0] - m[2][2]);
        q[3] = (m[0][2] - m[2][0]) / s;
        q[0] = (m[0][1] + m[1][0]) / s;
        q[1] = 0.25 * s;
        q[2] = (m[1][2] + m[2][1]) / s;
    } else {
        double s = 2.0 * sqrt(1.0 + m[2][2] - m[0][0] - m[1][1]);
        q[3] = (m[1][0] - m[0][1]) / s;
        q[0] = (m[0][2] + m[2][0]) / s;
        q[1] = (m[1][2] + m[2][1]) / s;
        q[2] = 0.25 * s;
    }
}

/* ---- spatial algebra */

/* The link frame's spatial inertia about its origin, for mass m with its
 * centre at c and principal moments ic about it along the frame's axes. */
static void inertia(double m, const float cf[3], const float ic[3], sm out)
{
    const double c[3] = {(double)cf[0], (double)cf[1], (double)cf[2]};
    memset(out, 0, sizeof(sm));
    const double cx[3][3] = {{0, -c[2], c[1]}, {c[2], 0, -c[0]}, {-c[1], c[0], 0}};
    for (int i = 0; i < 3; i++) {
        out[i][i] = (double)ic[i];
        out[i + 3][i + 3] = m;
        for (int j = 0; j < 3; j++) {
            /* Ic + m cx cx^T, and m cx above m cx^T */
            double s = 0.0;
            for (int k = 0; k < 3; k++) s += cx[i][k] * cx[j][k];
            out[i][j] += m * s;
            out[i][j + 3] = m * cx[i][j];
            out[i + 3][j] = m * cx[j][i];
        }
    }
}

/* A motion from the parent's frame into the child's: e turns parent
 * coordinates into the child's, r is the child's origin in the parent's. */
static void motion_in(const double e[3][3], const double r[3], const sv m, sv out)
{
    double v[3] = {0}, wxr[3] = {0};
    cross(m, r, wxr);
    for (int i = 0; i < 3; i++) v[i] = m[3 + i] + wxr[i];
    mul3(e, m, out);
    mul3(e, v, out + 3);
}

/* A force from the child's frame out to the parent's. */
static void force_out(const double e[3][3], const double r[3], const sv f, sv out)
{
    double n[3] = {0}, fp[3] = {0}, rxf[3] = {0};
    mul3t(e, f, n);
    mul3t(e, f + 3, fp);
    cross(r, fp, rxf);
    for (int i = 0; i < 3; i++) {
        out[i] = n[i] + rxf[i];
        out[3 + i] = fp[i];
    }
}

/* out += X^T ia X for the child-to-parent transform (e, r). */
static void inertia_out(const double e[3][3], const double r[3], const sm ia, sm out)
{
    /* Column j of ia X is ia applied to X's column j: the child's motion
     * for a unit parent motion along j. */
    sm iax = {{0}};
    for (int j = 0; j < 6; j++) {
        sv unit = {0}, m = {0};
        unit[j] = 1.0;
        motion_in(e, r, unit, m);
        for (int i = 0; i < 6; i++) {
            double s = 0.0;
            for (int k = 0; k < 6; k++) s += ia[i][k] * m[k];
            iax[i][j] = s;
        }
    }
    /* Then X^T on each column: a force carried out to the parent. */
    for (int j = 0; j < 6; j++) {
        sv f = {0}, fp = {0};
        for (int i = 0; i < 6; i++) f[i] = iax[i][j];
        force_out(e, r, f, fp);
        for (int i = 0; i < 6; i++) out[i][j] += fp[i];
    }
}

/* Motion cross motion, and motion cross force. */
static void crm(const sv v, const sv m, sv out)
{
    double a[3] = {0}, b[3] = {0}, c[3] = {0};
    cross(v, m, a);
    cross(v, m + 3, b);
    cross(v + 3, m, c);
    for (int i = 0; i < 3; i++) {
        out[i] = a[i];
        out[3 + i] = b[i] + c[i];
    }
}

static void crf(const sv v, const sv f, sv out)
{
    double a[3] = {0}, b[3] = {0}, c[3] = {0};
    cross(v, f, a);
    cross(v + 3, f + 3, b);
    cross(v, f + 3, c);
    for (int i = 0; i < 3; i++) {
        out[i] = a[i] + b[i];
        out[3 + i] = c[i];
    }
}

static void smul(const sm m, const sv v, sv out)
{
    for (int i = 0; i < 6; i++) {
        double s = 0.0;
        for (int k = 0; k < 6; k++) s += m[i][k] * v[k];
        out[i] = s;
    }
}

/* Solves m x = b for the root's symmetric positive definite articulated
 * inertia (Cholesky). */
static void solve6(const sm m, const sv b, sv x)
{
    double l[6][6] = {{0}};
    for (int i = 0; i < 6; i++)
        for (int j = 0; j <= i; j++) {
            double s = m[i][j];
            for (int k = 0; k < j; k++) s -= l[i][k] * l[j][k];
            l[i][j] = i == j ? sqrt(fmax(s, 1e-12)) : s / l[j][j];
        }
    double y[6] = {0};
    for (int i = 0; i < 6; i++) {
        double s = b[i];
        for (int k = 0; k < i; k++) s -= l[i][k] * y[k];
        y[i] = s / l[i][i];
    }
    for (int i = 5; i >= 0; i--) {
        double s = y[i];
        for (int k = i + 1; k < 6; k++) s -= l[k][i] * x[k];
        x[i] = s / l[i][i];
    }
}

/* ---- the body */

/* Every link's frame in the world, and its rotation from the parent. */
typedef struct {
    double rw[RAG_LINKS + 1][3][3]; /* to the world; [0] is the pelvis, link i at i + 1 */
    double pw[RAG_LINKS + 1][3];
    double e[RAG_LINKS + 1][3][3]; /* parent coordinates into the link's */
} frames;

static void place(const ragdoll *r, frames *f)
{
    quat_to_mat(r->rot, f->rw[0]);
    memcpy(f->pw[0], r->root, sizeof f->pw[0]);
    for (int i = 0; i < r->links; i++) {
        int p = r->parent[i] + 1;
        double turn[3][3] = {{0}};
        axis_rot(r->axis[i], r->q[i], turn);
        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++) f->e[i + 1][a][b] = turn[b][a];
        mat_mul(f->rw[p], turn, f->rw[i + 1]);
        const double at[3] = {r->at[i][0], r->at[i][1], r->at[i][2]};
        double off[3] = {0};
        mul3(f->rw[p], at, off);
        for (int k = 0; k < 3; k++) f->pw[i + 1][k] = f->pw[p][k] + off[k];
    }
}

/* The frame a bone's mass and flesh ride on: its last link's. */
static int frame_of(const ragdoll *r, int b) { return b == SK_PELVIS ? 0 : r->last[b] + 1; }

void ragdoll_init(ragdoll *r, float kg)
{
    memset(r, 0, sizeof *r);
    r->kg = kg;
    r->g = G_EARTH;
    r->damp = 1.0;
    r->rot[3] = 1.0;
    float rest[SK_BONES][3] = {{0}};
    for (int b = 0; b < SK_BONES; b++) skel_rest(b, rest[b]);
    for (int k = 0; k < 3; k++) r->root[k] = (double)rest[SK_PELVIS][k];
    skel_masses(kg, r->mass);

    /* Each bone below its subtree: the mass it swings and how far out its
     * centre is, for the joint's tissue, damping and armature. */
    double sub_m[SK_BONES] = {0}, sub_c[SK_BONES][3] = {{0}};
    for (int b = SK_BONES - 1; b >= 0; b--) {
        sub_m[b] += (double)r->mass[b].mass;
        for (int k = 0; k < 3; k++) sub_c[b][k] += (double)r->mass[b].mass * (double)(rest[b][k] + r->mass[b].com[k]);
        int p = skel_bone(b)->parent;
        if (p < 0) continue;
        sub_m[p] += sub_m[b];
        for (int k = 0; k < 3; k++) sub_c[p][k] += sub_c[b][k];
    }

    r->last[SK_PELVIS] = -1;
    int n = 0;
    for (int b = 1; b < SK_BONES; b++) {
        const sk_bone *k = skel_bone(b);
        float lo[3] = {0}, hi[3] = {0};
        skel_limits(b, lo, hi);
        double reach = 0.0;
        for (int i = 0; i < 3; i++) {
            double d = sub_c[b][i] / sub_m[b] - (double)rest[b][i];
            reach += d * d;
        }
        reach = fmax(sqrt(reach), 0.02);
        double held = sub_m[b] * G_EARTH * reach; /* N m: the subtree held out level */
        int first = 1;
        for (int a = 0; a < 3; a++) {
            if (!(k->axes & (1 << a))) continue;
            r->bone[n] = b;
            r->parent[n] = first ? (k->parent == SK_PELVIS ? -1 : r->last[k->parent]) : n - 1;
            r->axis[n] = a;
            for (int i = 0; i < 3; i++) r->at[n][i] = first ? (double)k->at[i] : 0.0;
            r->lo[n] = (double)lo[a] * DEG_RAD;
            r->hi[n] = (double)hi[a] * DEG_RAD;
            r->hold[n] = held;
            r->edge[n] = EDGE_SHARE * held;
            r->drag[n] = DRAG_S * held;
            r->rotor[n] = ROTOR_SHARE * sub_m[b] * reach * reach + 1e-6;
            first = 0;
            n++;
        }
        r->last[b] = n - 1;
    }
    r->links = n;

    /* Contact points: every flesh box's corners, and along a long box the
     * middle of its four long edges. */
    int np = 0;
    for (int i = 0; i < SK_FLESH; i++) {
        const sk_box *x = skel_flesh(i);
        float y0 = fminf(x->y0, x->y1), y1 = fmaxf(x->y0, x->y1);
        int rows = y1 - y0 > 0.12f ? 3 : 2;
        for (int row = 0; row < rows; row++)
            for (int c = 0; c < 4 && np < RAG_POINTS; c++) {
                r->pt_bone[np] = x->bone;
                r->pt[np][0] = (double)(x->x + (c & 1 ? 0.5f : -0.5f) * x->w);
                r->pt[np][1] = (double)(y0 + (y1 - y0) * (float)row / (float)(rows - 1));
                r->pt[np][2] = (double)(x->z + (c & 2 ? 0.5f : -0.5f) * x->d);
                np++;
            }
    }
    r->points = np;
    int per[SK_BONES] = {0};
    for (int i = 0; i < np; i++) per[r->pt_bone[i]]++;
    const double om = 2.0 * 3.14159265358979323846 * CONTACT_HZ;
    for (int i = 0; i < np; i++) {
        r->pt_m[i] = (double)r->mass[r->pt_bone[i]].mass / (double)per[r->pt_bone[i]];
        r->pt_k[i] = r->pt_m[i] * om * om;
        r->pt_c[i] = 2.0 * r->pt_m[i] * om;
    }
}

void ragdoll_angles(const ragdoll *r, const float rot[SK_BONES][4], double q[RAG_LINKS])
{
    double m[SK_BONES][3][3] = {{{0}}};
    for (int b = 0; b < SK_BONES; b++) {
        const double qb[4] = {(double)rot[b][0], (double)rot[b][1], (double)rot[b][2], (double)rot[b][3]};
        quat_to_mat(qb, m[b]);
    }
    /* Each joint's turn from its parent, as angles about x, then y, then
     * z: R = Rx(a) Ry(b) Rz(c). */
    double angle[SK_BONES][3] = {{0}};
    for (int b = 1; b < SK_BONES; b++) {
        double loc[3][3] = {{0}}, pt[3][3] = {{0}};
        int p = skel_bone(b)->parent;
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) pt[i][j] = m[p][j][i];
        mat_mul(pt, m[b], loc);
        angle[b][1] = asin(fmax(-1.0, fmin(1.0, loc[0][2])));
        angle[b][0] = atan2(-loc[1][2], loc[2][2]);
        angle[b][2] = atan2(-loc[0][1], loc[0][0]);
    }
    for (int i = 0; i < r->links; i++) q[i] = angle[r->bone[i]][r->axis[i]];
}

void ragdoll_start(ragdoll *r, const double root[3], const float rot[SK_BONES][4], const float vel[3])
{
    const double q[4] = {(double)rot[SK_PELVIS][0], (double)rot[SK_PELVIS][1], (double)rot[SK_PELVIS][2],
                         (double)rot[SK_PELVIS][3]};
    double l = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int k = 0; k < 4; k++) r->rot[k] = l > 1e-9 ? q[k] / l : (k == 3 ? 1.0 : 0.0);
    ragdoll_angles(r, rot, r->q);
    memset(r->qd, 0, sizeof r->qd);
    for (int k = 0; k < 3; k++) {
        r->root[k] = root[k];
        r->v[k] = (double)vel[k];
        r->w[k] = 0.0;
    }
    r->still = 0.0f;
    r->asleep = 0;
}

/* The block at a world point. */
static uint8_t block_at(const world *w, const double p[3])
{
    return world_get(w, (int)floor(p[0]), (int)floor(p[1]), (int)floor(p[2]));
}

/* How deep p is in its solid block and the way out: toward the nearest
 * face whose neighbour is open, else up. */
static double depth_in(const world *w, const double p[3], double n[3])
{
    const int c[3] = {(int)floor(p[0]), (int)floor(p[1]), (int)floor(p[2])};
    double best = 2.0;
    n[0] = 0.0;
    n[1] = 1.0;
    n[2] = 0.0;
    for (int f = 0; f < 6; f++) {
        int a = f >> 1, up = f & 1;
        int nb[3] = {c[0], c[1], c[2]};
        nb[a] += up ? 1 : -1;
        if (block_solid(world_get(w, nb[0], nb[1], nb[2]))) continue;
        double d = up ? (double)c[a] + 1.0 - p[a] : p[a] - (double)c[a];
        if (d < best) {
            best = d;
            n[0] = n[1] = n[2] = 0.0;
            n[a] = up ? 1.0 : -1.0;
        }
    }
    return best < 2.0 ? best : (double)c[1] + 1.0 - p[1];
}

/* Points resting on a block: on one, or within 2 cm above. */
static int resting(const ragdoll *r, const world *w)
{
    frames f = {0};
    place(r, &f);
    int n = 0;
    for (int i = 0; i < r->points; i++) {
        int k = frame_of(r, r->pt_bone[i]);
        const double pl[3] = {r->pt[i][0], r->pt[i][1], r->pt[i][2]};
        double p[3] = {0};
        mul3(f.rw[k], pl, p);
        for (int j = 0; j < 3; j++) p[j] += f.pw[k][j];
        p[1] -= 0.02;
        if (block_solid(block_at(w, p))) n++;
    }
    return n;
}

/* One sub-step of h: the articulated-body algorithm's three passes
 * (Featherstone 2008, Table 7.1 with a floating base), then semi-implicit
 * Euler. Returns the fastest point's speed. */
static double substep(ragdoll *r, const world *w, double h)
{
    const int n = r->links;
    frames f = {0};
    place(r, &f);

    /* Velocities, link by link; the root's in its own frame. */
    sv v[RAG_LINKS + 1] = {{0}}, c[RAG_LINKS + 1] = {{0}};
    mul3t(f.rw[0], r->w, v[0]);
    mul3t(f.rw[0], r->v, v[0] + 3);
    for (int i = 0; i < n; i++) {
        int p = r->parent[i] + 1;
        const double at[3] = {r->at[i][0], r->at[i][1], r->at[i][2]};
        motion_in(f.e[i + 1], at, v[p], v[i + 1]);
        sv s = {0};
        s[r->axis[i]] = r->qd[i];
        v[i + 1][r->axis[i]] += r->qd[i];
        crm(v[i + 1], s, c[i + 1]);
    }

    /* Each link's own inertia and the forces on it: gravity, contacts. */
    sm ia[RAG_LINKS + 1] = {{{0}}};
    sv pa[RAG_LINKS + 1] = {{0}};
    for (int b = 0; b < SK_BONES; b++) {
        int k = frame_of(r, b);
        const sk_mass *m = &r->mass[b];
        inertia((double)m->mass, m->com, m->inertia, ia[k]);
        sv iv = {0}, bias = {0};
        smul(ia[k], v[k], iv);
        crf(v[k], iv, bias);
        const double gw[3] = {0.0, -r->g * (double)m->mass, 0.0};
        double gf[3] = {0}, cm[3] = {(double)m->com[0], (double)m->com[1], (double)m->com[2]}, mo[3] = {0};
        mul3t(f.rw[k], gw, gf);
        cross(cm, gf, mo);
        for (int j = 0; j < 3; j++) {
            pa[k][j] = bias[j] - mo[j];
            pa[k][3 + j] = bias[3 + j] - gf[j];
        }
    }
    double fastest = 0.0;
    r->touching = 0;
    for (int i = 0; i < r->points; i++) {
        int b = r->pt_bone[i], k = frame_of(r, b);
        const double pl[3] = {r->pt[i][0], r->pt[i][1], r->pt[i][2]};
        double p[3] = {0}, vl[3] = {0}, wxp[3] = {0}, vp[3] = {0};
        mul3(f.rw[k], pl, p);
        for (int j = 0; j < 3; j++) p[j] += f.pw[k][j];
        cross(v[k], pl, wxp);
        for (int j = 0; j < 3; j++) vl[j] = v[k][3 + j] + wxp[j];
        mul3(f.rw[k], vl, vp);
        fastest = fmax(fastest, sqrt(dot(vp, vp)));
        uint8_t id = block_at(w, p);
        int held = r->stuck[i];
        r->stuck[i] = 0;
        if (!block_solid(id)) continue;
        double nrm[3] = {0};
        double d = depth_in(w, p, nrm), vn = dot(vp, nrm);
        double fn = fmax(r->pt_k[i] * d - r->pt_c[i] * vn, 0.0);
        if (fn <= 0.0) continue;
        r->touching++;
        /* Friction: the point is held to where it first touched by a
         * spring as stiff as the contact's, and slides once that pulls
         * harder than Coulomb allows, dragging its anchor along. */
        double *an = r->anchor[i];
        if (!held) {
            memcpy(an, p, sizeof(double[3]));
            r->strike[r->pt_bone[i]] = fmaxf(r->strike[r->pt_bone[i]], (float)fmax(-vn, 0.0));
        }
        r->stuck[i] = 1;
        double off[3] = {0}, vt[3] = {0}, ft[3] = {0};
        for (int j = 0; j < 3; j++) off[j] = p[j] - an[j];
        double on = dot(off, nrm);
        for (int j = 0; j < 3; j++) {
            off[j] -= on * nrm[j];
            vt[j] = vp[j] - vn * nrm[j];
            ft[j] = -r->pt_k[i] * off[j] - r->pt_c[i] * vt[j];
        }
        double grip = (double)block_get(id)->friction * fn, pull = sqrt(dot(ft, ft));
        if (pull > grip) {
            for (int j = 0; j < 3; j++) {
                ft[j] *= grip / pull;
                an[j] = p[j] + ft[j] / r->pt_k[i] - on * nrm[j];
            }
        }
        double fw[3] = {0}, fl[3] = {0}, mo[3] = {0};
        for (int j = 0; j < 3; j++) fw[j] = fn * nrm[j] + ft[j];
        double mag = sqrt(dot(fw, fw));
        r->impulse[b] += (float)(mag * h);
        r->hit[b] = fmaxf(r->hit[b], (float)mag);
        mul3t(f.rw[k], fw, fl);
        cross(pl, fl, mo);
        for (int j = 0; j < 3; j++) {
            pa[k][j] -= mo[j];
            pa[k][3 + j] -= fl[j];
        }
    }

    /* The pin: a spring on the pelvis joint, the frame's origin, so it
     * pushes without turning. */
    if (r->pin_k > 0.0) {
        double cd = 2.0 * sqrt(r->pin_k * (double)r->kg), fw[3] = {0}, fl[3] = {0};
        for (int j = 0; j < 3; j++) fw[j] = -r->pin_k * (r->root[j] - r->pin[j]) - cd * r->v[j];
        mul3t(f.rw[0], fw, fl);
        for (int j = 0; j < 3; j++) pa[0][3 + j] -= fl[j];
    }
    if (r->pin_kr > 0.0) {
        /* The turn still to go, rot^-1 pin_rot, as a rotation vector in
         * the pelvis's frame, against the pelvis's spin; damped as a body
         * of the whole mass 0.3 m round. */
        const double *a = r->rot, *b = r->pin_rot;
        const double e[4] = {a[3] * b[0] - a[0] * b[3] - a[1] * b[2] + a[2] * b[1],
                             a[3] * b[1] + a[0] * b[2] - a[1] * b[3] - a[2] * b[0],
                             a[3] * b[2] - a[0] * b[1] + a[1] * b[0] - a[2] * b[3],
                             a[3] * b[3] + a[0] * b[0] + a[1] * b[1] + a[2] * b[2]};
        double sg = e[3] < 0.0 ? -2.0 : 2.0, cr = 2.0 * sqrt(r->pin_kr * (double)r->kg * 0.09);
        for (int j = 0; j < 3; j++) pa[0][j] -= r->pin_kr * sg * e[j] - cr * v[0][j];
    }
    for (int b = 0; b < SK_BONES; b++) {
        if (r->push[b][0] == 0.0 && r->push[b][1] == 0.0 && r->push[b][2] == 0.0) continue;
        int k = frame_of(r, b);
        const double cm[3] = {(double)r->mass[b].com[0], (double)r->mass[b].com[1], (double)r->mass[b].com[2]};
        double fl[3] = {0}, mo[3] = {0};
        mul3t(f.rw[k], r->push[b], fl);
        cross(cm, fl, mo);
        for (int j = 0; j < 3; j++) {
            pa[k][j] -= mo[j];
            pa[k][3 + j] -= fl[j];
        }
    }

    /* Inward: each link's articulated inertia and bias force, folded into
     * its parent's past the joint's axis. */
    double tau_u[RAG_LINKS] = {0}, d_ii[RAG_LINKS] = {0};
    sv ucol[RAG_LINKS] = {{0}};
    for (int i = n - 1; i >= 0; i--) {
        int k = i + 1, ax = r->axis[i], p = r->parent[i] + 1;
        double tau = -r->damp * r->drag[i] * r->qd[i], stiff = 0.0;
        if (!r->no_limits) {
            double below = fmin(EDGE_FOLD * (r->lo[i] - r->q[i]), EDGE_EXP_MAX);
            double above = fmin(EDGE_FOLD * (r->q[i] - r->hi[i]), EDGE_EXP_MAX);
            double eb = exp(below), eu = exp(above);
            tau += r->edge[i] * (eb - eu);
            stiff = r->edge[i] * EDGE_FOLD * (eb + eu);
        }
        /* The tissue's stiffness and the damping taken implicitly, on the
         * joint's own diagonal with the armature, as MuJoCo does
         * (CREDITS.md): stiff at the end of a range without shrinking the
         * step. */
        tau -= h * stiff * r->qd[i];
        /* The muscles' drive, its spring and damping implicit the same way. */
        tau += r->tau[i] + r->kp[i] * (r->aim[i] - r->q[i]) - (r->kd[i] + h * r->kp[i]) * r->qd[i];
        for (int j = 0; j < 6; j++) ucol[i][j] = ia[k][j][ax];
        d_ii[i] = ia[k][ax][ax] + r->rotor[i] + h * (r->damp * r->drag[i] + r->kd[i]) + h * h * (stiff + r->kp[i]);
        tau_u[i] = tau - pa[k][ax];
        sm a = {{0}};
        sv bias = {0}, ic = {0};
        for (int x = 0; x < 6; x++)
            for (int y = 0; y < 6; y++) a[x][y] = ia[k][x][y] - ucol[i][x] * ucol[i][y] / d_ii[i];
        smul(a, c[k], ic);
        for (int x = 0; x < 6; x++) bias[x] = pa[k][x] + ic[x] + ucol[i][x] * tau_u[i] / d_ii[i];
        const double at[3] = {r->at[i][0], r->at[i][1], r->at[i][2]};
        inertia_out(f.e[k], at, a, ia[p]);
        sv bp = {0};
        force_out(f.e[k], at, bias, bp);
        for (int x = 0; x < 6; x++) pa[p][x] += bp[x];
    }

    /* Outward: accelerations. */
    sv acc[RAG_LINKS + 1] = {{0}}, neg = {0};
    for (int x = 0; x < 6; x++) neg[x] = -pa[0][x];
    solve6(ia[0], neg, acc[0]);
    double qdd[RAG_LINKS] = {0};
    for (int i = 0; i < n; i++) {
        int k = i + 1, p = r->parent[i] + 1;
        const double at[3] = {r->at[i][0], r->at[i][1], r->at[i][2]};
        sv ap = {0};
        motion_in(f.e[k], at, acc[p], ap);
        for (int x = 0; x < 6; x++) ap[x] += c[k][x];
        double ua = 0.0;
        for (int x = 0; x < 6; x++) ua += ucol[i][x] * ap[x];
        qdd[i] = (tau_u[i] - ua) / d_ii[i];
        for (int x = 0; x < 6; x++) acc[k][x] = ap[x];
        acc[k][r->axis[i]] += qdd[i];
    }

    /* Semi-implicit Euler: velocities, then positions with them. The root's
     * spatial acceleration is in its own frame; its origin's acceleration
     * in the world adds omega x v, the frame turning under the velocity. */
    for (int i = 0; i < n; i++) {
        r->qd[i] += h * qdd[i];
        r->q[i] += h * r->qd[i];
    }
    double wb[3] = {0}, vb[3] = {0}, wxv[3] = {0};
    cross(v[0], v[0] + 3, wxv);
    for (int j = 0; j < 3; j++) {
        wb[j] = v[0][j] + h * acc[0][j];
        vb[j] = v[0][3 + j] + h * (acc[0][3 + j] + wxv[j]);
    }
    mul3(f.rw[0], wb, r->w);
    mul3(f.rw[0], vb, r->v);
    for (int j = 0; j < 3; j++) r->root[j] += h * r->v[j];
    /* Turn by the body-frame rate: rot = rot * exp(wb h). */
    double ang = sqrt(dot(wb, wb)) * h;
    if (ang > 1e-12) {
        double s = sin(0.5 * ang) / (ang / h);
        const double dq[4] = {wb[0] * s, wb[1] * s, wb[2] * s, cos(0.5 * ang)};
        const double *a = r->rot;
        const double o[4] = {a[3] * dq[0] + a[0] * dq[3] + a[1] * dq[2] - a[2] * dq[1],
                             a[3] * dq[1] - a[0] * dq[2] + a[1] * dq[3] + a[2] * dq[0],
                             a[3] * dq[2] + a[0] * dq[1] - a[1] * dq[0] + a[2] * dq[3],
                             a[3] * dq[3] - a[0] * dq[0] - a[1] * dq[1] - a[2] * dq[2]};
        double l = sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2] + o[3] * o[3]);
        for (int k = 0; k < 4; k++) r->rot[k] = o[k] / l;
    }
    return fastest;
}

void ragdoll_step(ragdoll *r, const world *w, double dt)
{
    memset(r->impulse, 0, sizeof r->impulse);
    memset(r->hit, 0, sizeof r->hit);
    memset(r->strike, 0, sizeof r->strike);
    /* A body its muscles hold, a pin or a push moves never sleeps; slack
     * muscles pull no more than tissue does, and a body they rest in may. */
    int driven = r->pin_k > 0.0 || r->pin_kr > 0.0;
    for (int b = 0; b < SK_BONES; b++) driven |= r->push[b][0] != 0.0 || r->push[b][1] != 0.0 || r->push[b][2] != 0.0;
    for (int i = 0; i < r->links; i++) driven |= r->kp[i] > 0.0;
    if (r->asleep) {
        /* A sleeping body wakes when what it rests on changes. */
        if (!driven && resting(r, w) == r->support) return;
        r->asleep = 0;
        r->still = 0.0f;
    }
    double h = dt / RAG_SUB, fastest = 0.0;
    for (int s = 0; s < RAG_SUB; s++) fastest = fmax(fastest, substep(r, w, h));
    memset(r->push, 0, sizeof r->push);
    r->still = fastest < STILL_SPEED && r->touching > 0 ? r->still + (float)dt : 0.0f;
    if (r->still >= STILL_S && !driven) {
        r->asleep = 1;
        r->support = resting(r, w);
        memset(r->qd, 0, sizeof r->qd);
        memset(r->v, 0, sizeof r->v);
        memset(r->w, 0, sizeof r->w);
    }
}

void ragdoll_bones(const ragdoll *r, double at[SK_BONES][3], float rot[SK_BONES][4])
{
    frames f = {0};
    place(r, &f);
    for (int b = 0; b < SK_BONES; b++) {
        int k = frame_of(r, b);
        /* A bone's joint is where its first link sits: the same point as
         * its last, since a joint's axes all pass through it. */
        double q[4] = {0};
        mat_to_quat(f.rw[k], q);
        for (int j = 0; j < 3; j++) at[b][j] = f.pw[k][j];
        for (int j = 0; j < 4; j++) rot[b][j] = (float)q[j];
    }
}

void ragdoll_frames(const ragdoll *r, double pivot[RAG_LINKS][3], double axis[RAG_LINKS][3], double rot[SK_BONES][3][3],
                    double at[SK_BONES][3])
{
    frames f = {0};
    place(r, &f);
    /* A turn about an axis leaves it where it was: the link's own frame
     * holds it as well as its parent's. */
    for (int i = 0; i < r->links; i++)
        for (int j = 0; j < 3; j++) {
            pivot[i][j] = f.pw[i + 1][j];
            axis[i][j] = f.rw[i + 1][j][r->axis[i]];
        }
    for (int b = 0; b < SK_BONES; b++) {
        int k = frame_of(r, b);
        memcpy(rot[b], f.rw[k], sizeof rot[b]);
        memcpy(at[b], f.pw[k], sizeof at[b]);
    }
}

/* Each bone's centre of mass and velocity there, in the world. */
static void bodies(const ragdoll *r, double c[SK_BONES][3], double vel[SK_BONES][3], double wv[SK_BONES][3])
{
    frames f = {0};
    place(r, &f);
    sv v[RAG_LINKS + 1] = {{0}};
    mul3t(f.rw[0], r->w, v[0]);
    mul3t(f.rw[0], r->v, v[0] + 3);
    for (int i = 0; i < r->links; i++) {
        const double at[3] = {r->at[i][0], r->at[i][1], r->at[i][2]};
        motion_in(f.e[i + 1], at, v[r->parent[i] + 1], v[i + 1]);
        v[i + 1][r->axis[i]] += r->qd[i];
    }
    for (int b = 0; b < SK_BONES; b++) {
        int k = frame_of(r, b);
        const double cl[3] = {(double)r->mass[b].com[0], (double)r->mass[b].com[1], (double)r->mass[b].com[2]};
        double wxc[3] = {0}, vl[3] = {0};
        mul3(f.rw[k], cl, c[b]);
        for (int j = 0; j < 3; j++) c[b][j] += f.pw[k][j];
        cross(v[k], cl, wxc);
        for (int j = 0; j < 3; j++) vl[j] = v[k][3 + j] + wxc[j];
        mul3(f.rw[k], vl, vel[b]);
        for (int j = 0; j < 3; j++) wv[b][j] = v[k][j]; /* in the bone's frame, for its principal moments */
    }
}

double ragdoll_energy(const ragdoll *r)
{
    double c[SK_BONES][3] = {{0}}, vel[SK_BONES][3] = {{0}}, wb[SK_BONES][3] = {{0}};
    bodies(r, c, vel, wb);
    double e = 0.0;
    for (int b = 0; b < SK_BONES; b++) {
        const sk_mass *m = &r->mass[b];
        e += 0.5 * (double)m->mass * dot(vel[b], vel[b]) + (double)m->mass * r->g * c[b][1];
        for (int j = 0; j < 3; j++) e += 0.5 * (double)m->inertia[j] * wb[b][j] * wb[b][j];
    }
    for (int i = 0; i < r->links; i++) e += 0.5 * r->rotor[i] * r->qd[i] * r->qd[i];
    return e;
}

void ragdoll_com(const ragdoll *r, double out[3])
{
    double c[SK_BONES][3] = {{0}}, vel[SK_BONES][3] = {{0}}, wb[SK_BONES][3] = {{0}};
    bodies(r, c, vel, wb);
    out[0] = out[1] = out[2] = 0.0;
    for (int b = 0; b < SK_BONES; b++)
        for (int j = 0; j < 3; j++) out[j] += (double)r->mass[b].mass * c[b][j] / (double)r->kg;
}

void ragdoll_momentum(const ragdoll *r, double out[3])
{
    double c[SK_BONES][3] = {{0}}, vel[SK_BONES][3] = {{0}}, wb[SK_BONES][3] = {{0}};
    bodies(r, c, vel, wb);
    out[0] = out[1] = out[2] = 0.0;
    for (int b = 0; b < SK_BONES; b++)
        for (int j = 0; j < 3; j++) out[j] += (double)r->mass[b].mass * vel[b][j];
}

double ragdoll_low(const ragdoll *r)
{
    frames f = {0};
    place(r, &f);
    double low = 1e300;
    for (int i = 0; i < r->points; i++) {
        int k = frame_of(r, r->pt_bone[i]);
        const double pl[3] = {r->pt[i][0], r->pt[i][1], r->pt[i][2]};
        double p[3] = {0};
        mul3(f.rw[k], pl, p);
        low = fmin(low, p[1] + f.pw[k][1]);
    }
    return low;
}

int ragdoll_lying(const ragdoll *r, float *facing)
{
    frames f = {0};
    place(r, &f);
    int k = frame_of(r, SK_CHEST);
    /* The chest's front (-z) and right (+x) in the world. */
    double front = -f.rw[k][1][2], right = f.rw[k][1][0];
    double head[3] = {0};
    int hk = frame_of(r, SK_HEAD);
    for (int j = 0; j < 3; j++) head[j] = f.pw[hk][j] - f.pw[0][j];
    if (facing) *facing = (float)atan2(head[0], -head[2]);
    if (front < -0.5) return POSTURE_LIE_FRONT;
    if (front > 0.5) return POSTURE_LIE_BACK;
    return right > 0.0 ? POSTURE_LIE_SIDE_L : POSTURE_LIE_SIDE_R;
}
