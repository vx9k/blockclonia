/* The decoders. Headphones sample the bus at 26 virtual loudspeakers
 * with max-rE weights and run each through a pair of Brown-Duda ears.
 * Speakers use AllRAD (Zotter and Frank 2012, CREDITS.md): decode to
 * the same virtual sphere, then pan every virtual speaker onto the real
 * layout with VBAP (Pulkki 1997). The layouts' gaps (above, below and,
 * for stereo, behind) are filled with imaginary speakers whose signal is
 * shared out to the real ones. */
#include "ambi_decode.h"

#include "ambi.h"
#include "hrtf.h"
#include "mem.h"

#include <math.h>
#include <string.h>

#define NPT 26     /* virtual loudspeakers: the Lebedev sphere */
#define MAX_RING 8 /* real speakers on the horizon, plus stereo's phantom back */
#define PI_F 3.14159265f
#define NO_SPK 1000.0f /* marks the LFE in a layout: it takes nothing */

struct ambi_decoder {
    ambi_out out;
    int ch, order, max_order;
    /* [order - 1][output channel or virtual speaker][ACN channel] */
    float mat[AMBI_MAX_ORDER][NPT][AMBI_MAX_CH];
    hrtf_ear *ears; /* headphones: left and right per virtual speaker */
};

/* Azimuths in degrees, miniaudio's default channel order (ITU-R BS.775
 * angles; 7.1 puts its back pair at 150 degrees). */
static const float LAYOUT_STEREO[] = {30.0f, -30.0f};
static const float LAYOUT_51[] = {30.0f, -30.0f, 0.0f, NO_SPK, 110.0f, -110.0f};
static const float LAYOUT_71[] = {30.0f, -30.0f, 0.0f, NO_SPK, 150.0f, -150.0f, 90.0f, -90.0f};

/* The SN3D sampling decoder: virtual speaker p's gain for ACN channel c,
 * w_p (2n + 1) maxre_n Y_c(p). For a plane wave the speakers' signals
 * then sum to exactly 1 (the addition theorem), whatever the order. */
static void sample_decoder(int order, float m[NPT][AMBI_MAX_CH])
{
    const ambi_point *p = NULL;
    int n = ambi_lebedev26(&p);
    float w[AMBI_MAX_ORDER + 1] = {0};
    ambi_max_re(order, w);
    for (int k = 0; k < n; k++) {
        float g[AMBI_MAX_CH] = {0};
        ambi_encode(order, atan2f(p[k].y, p[k].x), asinf(p[k].z), g);
        for (int c = 0; c < AMBI_MAX_CH; c++) {
            int deg = (int)sqrtf((float)c);
            m[k][c] = c < ambi_channels(order) ? p[k].w * (2.0f * (float)deg + 1.0f) * w[deg] * g[c] : 0.0f;
        }
    }
}

typedef struct {
    float x, y, z;
    int ch; /* output channel, or -1 for an imaginary speaker */
} spk;

/* VBAP gains of direction d on the triangle (a, b, c): d = g . [a; b; c],
 * solved by Cramer's rule. Returns 0 if d lies outside it. */
static int vbap3(const spk *a, const spk *b, const spk *c, const float *d, float *g)
{
    float det = a->x * (b->y * c->z - b->z * c->y) - a->y * (b->x * c->z - b->z * c->x) +
                a->z * (b->x * c->y - b->y * c->x);
    if (fabsf(det) < 1e-9f) return 0;
    /* Rows of the inverse's columns: g_i = d . (cofactor column i) / det. */
    g[0] = (d[0] * (b->y * c->z - b->z * c->y) - d[1] * (b->x * c->z - b->z * c->x) +
            d[2] * (b->x * c->y - b->y * c->x)) /
           det;
    g[1] = (a->x * (d[1] * c->z - d[2] * c->y) - a->y * (d[0] * c->z - d[2] * c->x) +
            a->z * (d[0] * c->y - d[1] * c->x)) /
           det;
    g[2] = (a->x * (b->y * d[2] - b->z * d[1]) - a->y * (b->x * d[2] - b->z * d[0]) +
            a->z * (b->x * d[1] - b->y * d[0])) /
           det;
    return g[0] >= -1e-4f && g[1] >= -1e-4f && g[2] >= -1e-4f;
}

static int by_azimuth(const spk *a, const spk *b) { return atan2f(a->y, a->x) < atan2f(b->y, b->x); }

/* Builds the AllRAD matrix for one order into d->mat[order - 1]. */
static void allrad(ambi_decoder *d, const float *layout, int nch, int order)
{
    spk ring[MAX_RING] = {{0}};
    int nr = 0, nreal = 0;
    for (int c = 0; c < nch; c++) {
        if (layout[c] == NO_SPK) continue;
        float a = layout[c] * PI_F / 180.0f;
        ring[nr++] = (spk){cosf(a), sinf(a), 0.0f, c};
        nreal++;
    }
    if (nch == 2) ring[nr++] = (spk){-1.0f, 0.0f, 0.0f, -1}; /* stereo's phantom behind */
    for (int i = 1; i < nr; i++) /* insertion sort round the circle */
        for (int j = i; j > 0 && by_azimuth(&ring[j], &ring[j - 1]); j--) {
            spk t = ring[j];
            ring[j] = ring[j - 1];
            ring[j - 1] = t;
        }
    const spk poles[2] = {{0.0f, 0.0f, 1.0f, -1}, {0.0f, 0.0f, -1.0f, -1}};

    /* G: each virtual speaker's gain on each output channel. */
    float gain[NPT][AMBI_MAX_CH] = {{0}};
    const ambi_point *p = NULL;
    int n = ambi_lebedev26(&p);
    for (int k = 0; k < n && nch == 2; k++) {
        /* Stereo has no speakers to hold height or the back, and sharing
         * imaginary ones out to both sides leaks every source into the far
         * channel. So each virtual speaker is panned by how far left it
         * lies, equal power, fully into one side from the speakers' 30
         * degrees outward: stereo's job is a left-right image. */
        float u = fmaxf(-1.0f, fminf(1.0f, p[k].y / sinf(LAYOUT_STEREO[0] * PI_F / 180.0f)));
        float a = (1.0f - u) * PI_F / 4.0f;
        gain[k][0] = cosf(a);
        gain[k][1] = sinf(a);
    }
    for (int k = 0; k < n && nch > 2; k++) {
        const float dir[3] = {p[k].x, p[k].y, p[k].z};
        float g[3] = {0}, norm = 0.0f;
        const spk *tri[3] = {NULL, NULL, NULL};
        for (int i = 0; i < nr && !tri[0]; i++)
            for (int h = 0; h < 2 && !tri[0]; h++)
                if (vbap3(&ring[i], &ring[(i + 1) % nr], &poles[h], dir, g)) {
                    tri[0] = &ring[i];
                    tri[1] = &ring[(i + 1) % nr];
                    tri[2] = &poles[h];
                }
        if (!tri[0]) continue; /* cannot happen: the triangles close the sphere */
        for (int j = 0; j < 3; j++) {
            g[j] = fmaxf(g[j], 0.0f);
            norm += g[j] * g[j];
        }
        norm = sqrtf(norm);
        for (int j = 0; j < 3; j++) {
            float v = g[j] / norm;
            if (tri[j]->ch >= 0) {
                gain[k][tri[j]->ch] += v;
            } else { /* an imaginary speaker shares its signal out evenly */
                for (int i = 0; i < nr; i++)
                    if (ring[i].ch >= 0) gain[k][ring[i].ch] += v / sqrtf((float)nreal);
            }
        }
    }

    float sm[NPT][AMBI_MAX_CH] = {{0}};
    sample_decoder(order, sm);
    float (*m)[AMBI_MAX_CH] = d->mat[order - 1];
    for (int s = 0; s < nch; s++)
        for (int c = 0; c < AMBI_MAX_CH; c++) {
            float v = 0.0f;
            for (int k = 0; k < n; k++) v += gain[k][s] * sm[k][c];
            m[s][c] = v;
        }

    /* Scale to unit mean energy over the sphere. */
    double sum = 0.0;
    const int probes = 200;
    for (int i = 0; i < probes; i++) {
        float z = 1.0f - (2.0f * (float)i + 1.0f) / (float)probes;
        float az = (float)i * 2.3999632f; /* the golden angle */
        float y[AMBI_MAX_CH] = {0};
        ambi_encode(order, az, asinf(z), y);
        for (int s = 0; s < nch; s++) {
            float o = 0.0f;
            for (int c = 0; c < AMBI_MAX_CH; c++) o += m[s][c] * y[c];
            sum += (double)(o * o);
        }
    }
    float scale = (float)(1.0 / sqrt(sum / probes));
    for (int s = 0; s < nch; s++)
        for (int c = 0; c < AMBI_MAX_CH; c++) m[s][c] *= scale;
}

ambi_decoder *ambi_decoder_create(ambi_out out, int max_order, uint32_t rate)
{
    ambi_decoder *d = mem_calloc(1, sizeof *d);
    d->out = out;
    d->max_order = max_order < 1 ? 1 : max_order > AMBI_MAX_ORDER ? AMBI_MAX_ORDER : max_order;
    d->order = d->max_order;
    const float *layout = NULL;
    switch (out) {
    case AMBI_OUT_HEADPHONES: d->ch = 2; break;
    case AMBI_OUT_STEREO:
        d->ch = 2;
        layout = LAYOUT_STEREO;
        break;
    case AMBI_OUT_51:
        d->ch = 6;
        layout = LAYOUT_51;
        break;
    case AMBI_OUT_71:
        d->ch = 8;
        layout = LAYOUT_71;
        break;
    case AMBI_OUT_AMBIX:
    case AMBI_OUT_COUNT: d->ch = AMBI_MAX_CH; break;
    }
    for (int o = 1; o <= d->max_order; o++) {
        if (out == AMBI_OUT_HEADPHONES) sample_decoder(o, d->mat[o - 1]);
        if (layout) allrad(d, layout, d->ch, o);
    }
    if (out == AMBI_OUT_HEADPHONES) {
        const ambi_point *p = NULL;
        int n = ambi_lebedev26(&p);
        d->ears = mem_calloc(2u * (size_t)n, sizeof *d->ears);
        /* Above 1.5 kHz every speaker's ears take the delay of a source
         * straight ahead (hrtf_align). */
        float common = HRTF_HEAD_RADIUS / 343.0f * (float)rate;
        for (int k = 0; k < n; k++) {
            float az = atan2f(p[k].y, p[k].x), el = asinf(p[k].z);
            for (int e = 0; e < 2; e++) {
                hrtf_design(&d->ears[2 * k + e], az, el, e, HRTF_HEAD_RADIUS, rate);
                hrtf_align(&d->ears[2 * k + e], common, 1500.0f, rate);
            }
        }
    }
    return d;
}

void ambi_decoder_destroy(ambi_decoder *d)
{
    if (!d) return;
    mem_free(d->ears);
    mem_free(d);
}

int ambi_decoder_channels(const ambi_decoder *d) { return d->ch; }

void ambi_decoder_set_order(ambi_decoder *d, int order)
{
    d->order = order < 1 ? 1 : order > d->max_order ? d->max_order : order;
}

/* The ears' DC gain is 1.5 (the direct sound plus the half-gain shoulder
 * echo); headphones divide it out so W alone plays at unity. */
#define EAR_GAIN (1.0f / 1.5f)

void ambi_decode(ambi_decoder *d, float *const *bus, int frames, float *out)
{
    int nc = ambi_channels(d->order);
    const float (*m)[AMBI_MAX_CH] = (const float (*)[AMBI_MAX_CH])d->mat[d->order - 1];
    if (d->out == AMBI_OUT_AMBIX || d->out == AMBI_OUT_COUNT) {
        for (int i = 0; i < frames; i++)
            for (int c = 0; c < AMBI_MAX_CH; c++) out[i * AMBI_MAX_CH + c] = c < nc ? bus[c][i] : 0.0f;
        return;
    }
    if (d->out == AMBI_OUT_HEADPHONES) {
        for (int i = 0; i < frames; i++) {
            float l = 0.0f, r = 0.0f;
            for (int k = 0; k < NPT; k++) {
                float s = 0.0f;
                for (int c = 0; c < nc; c++) s += m[k][c] * bus[c][i];
                l += hrtf_process(&d->ears[2 * k], s);
                r += hrtf_process(&d->ears[2 * k + 1], s);
            }
            out[2 * i] = l * EAR_GAIN;
            out[2 * i + 1] = r * EAR_GAIN;
        }
        return;
    }
    for (int i = 0; i < frames; i++)
        for (int s = 0; s < d->ch; s++) {
            float v = 0.0f;
            for (int c = 0; c < nc; c++) v += m[s][c] * bus[c][i];
            out[i * d->ch + s] = v;
        }
}
