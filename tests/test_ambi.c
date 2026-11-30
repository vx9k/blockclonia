/* The ambisonic bus pieces: spherical-harmonic encoding (ambi.c), the
 * head model (hrtf.c), the decoders (ambi_decode.c) and loudness
 * (loudness.c). All offline, no audio device. */
#include "ambi.h"
#include "hrtf.h"
#include "mem.h"
#include "test_util.h"

#include <math.h>
#include <stdint.h>

#define PI_F 3.14159265f

static int near(float a, float b, float tol) { return fabsf(a - b) <= tol; }

static void test_ambi_known_values(void)
{
    float g[AMBI_MAX_CH] = {0};
    CHECK(ambi_channels(1) == 4 && ambi_channels(2) == 9 && ambi_channels(3) == 16);
    ambi_encode(3, 0.0f, 0.0f, g);
    CHECK(near(g[0], 1.0f, 1e-5f) && near(g[1], 0.0f, 1e-5f) && near(g[2], 0.0f, 1e-5f) && near(g[3], 1.0f, 1e-5f));
    ambi_encode(3, PI_F / 2.0f, 0.0f, g);
    CHECK(near(g[1], 1.0f, 1e-5f) && near(g[3], 0.0f, 1e-5f));
    ambi_encode(3, 0.0f, PI_F / 2.0f, g);
    CHECK(near(g[2], 1.0f, 1e-5f) && near(g[6], 1.0f, 1e-5f) && near(g[12], 1.0f, 1e-5f));
}

/* SN3D harmonics are orthogonal with a mean square of 1/(2n+1); the
 * Lebedev rule integrates their products (degree <= 6) exactly. */
static void test_ambi_orthogonal(void)
{
    const ambi_point *p = NULL;
    int n = ambi_lebedev26(&p);
    double m[AMBI_MAX_CH][AMBI_MAX_CH] = {{0}};
    for (int k = 0; k < n; k++) {
        float g[AMBI_MAX_CH] = {0};
        float az = atan2f(p[k].y, p[k].x), el = asinf(p[k].z);
        ambi_encode(3, az, el, g);
        for (int i = 0; i < AMBI_MAX_CH; i++)
            for (int j = 0; j < AMBI_MAX_CH; j++) m[i][j] += (double)(p[k].w * g[i] * g[j]);
    }
    int bad = 0;
    for (int i = 0; i < AMBI_MAX_CH; i++)
        for (int j = 0; j < AMBI_MAX_CH; j++) {
            int deg = (int)sqrtf((float)i);
            double want = i == j ? 1.0 / (2.0 * deg + 1.0) : 0.0;
            if (fabs(m[i][j] - want) > 1e-4) bad++;
        }
    CHECK(bad == 0);
}

static void test_ambi_lebedev(void)
{
    const ambi_point *p = NULL;
    int n = ambi_lebedev26(&p);
    CHECK(n == 26);
    double sum = 0.0;
    int unit = 1;
    for (int k = 0; k < n; k++) {
        sum += (double)p[k].w;
        if (fabsf(p[k].x * p[k].x + p[k].y * p[k].y + p[k].z * p[k].z - 1.0f) > 1e-5f) unit = 0;
    }
    CHECK(unit);
    CHECK(fabs(sum - 1.0) < 1e-6);
}

static void test_ambi_max_re(void)
{
    float w[AMBI_MAX_ORDER + 1] = {0};
    ambi_max_re(3, w);
    CHECK(near(w[0], 1.0f, 1e-6f));
    CHECK(w[1] < w[0] && w[2] < w[1] && w[3] < w[2]);
    CHECK(near(w[1], 0.861f, 0.002f));
}

/* Deterministic white noise in [-1, 1). */
static void noise_fill(float *x, int n, uint32_t seed)
{
    for (int i = 0; i < n; i++) {
        seed = seed * 1664525u + 1013904223u;
        x[i] = (float)(seed >> 8) / 8388608.0f - 1.0f;
    }
}

/* One RBJ biquad section, run in place. */
static void biquad(float *x, int n, double f0, uint32_t rate, int high)
{
    double w = 2.0 * 3.14159265358979 * f0 / (double)rate, cw = cos(w), al = sin(w) / (2.0 * 0.7071);
    double b0 = high ? (1.0 + cw) / 2.0 : (1.0 - cw) / 2.0, b1 = high ? -(1.0 + cw) : 1.0 - cw, b2 = b0;
    double a0 = 1.0 + al, a1 = -2.0 * cw, a2 = 1.0 - al;
    double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
    for (int i = 0; i < n; i++) {
        double xi = (double)x[i];
        double y = (b0 * xi + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
        x2 = x1;
        x1 = xi;
        y2 = y1;
        y1 = y;
        x[i] = (float)y;
    }
}

/* Energy in dB between lo and hi Hz (two sections each side; lo = 0
 * means no high pass). */
static double band_db(const float *x, int n, uint32_t rate, double lo, double hi)
{
    float *t = mem_alloc(mem_array_size((size_t)n, sizeof *t));
    for (int i = 0; i < n; i++) t[i] = x[i];
    if (lo > 0.0) {
        biquad(t, n, lo, rate, 1);
        biquad(t, n, lo, rate, 1);
    }
    biquad(t, n, hi, rate, 0);
    biquad(t, n, hi, rate, 0);
    double e = 1e-30;
    for (int i = n / 10; i < n; i++) e += (double)(t[i] * t[i]);
    mem_free(t);
    return 10.0 * log10(e);
}

/* Runs noise from (az, el) through both ears. */
static void ears(float az, float el, uint32_t rate, float *l, float *r, int n)
{
    hrtf_ear *el_ = mem_alloc(sizeof *el_), *er = mem_alloc(sizeof *er);
    hrtf_design(el_, az, el, 0, HRTF_HEAD_RADIUS, rate);
    hrtf_design(er, az, el, 1, HRTF_HEAD_RADIUS, rate);
    hrtf_clear(el_);
    hrtf_clear(er);
    float *x = mem_alloc(mem_array_size((size_t)n, sizeof *x));
    noise_fill(x, n, 7u);
    for (int i = 0; i < n; i++) {
        l[i] = hrtf_process(el_, x[i]);
        r[i] = hrtf_process(er, x[i]);
    }
    mem_free(x);
    mem_free(el_);
    mem_free(er);
}

/* The lag (right behind left, in samples) that best lines the ears up,
 * after a low pass: the ITD lives below ~1.5 kHz. */
static int itd_lag(const float *l, const float *r, int n, uint32_t rate)
{
    float *a = mem_alloc(mem_array_size((size_t)n, sizeof *a)), *b = mem_alloc(mem_array_size((size_t)n, sizeof *b));
    for (int i = 0; i < n; i++) {
        a[i] = l[i];
        b[i] = r[i];
    }
    biquad(a, n, 1500.0, rate, 0);
    biquad(b, n, 1500.0, rate, 0);
    int best = 0;
    double bv = -1e30;
    for (int lag = -64; lag <= 64; lag++) {
        double c = 0.0;
        for (int i = 128; i < n - 128; i++) c += (double)(a[i] * b[i + lag]);
        if (c > bv) {
            bv = c;
            best = lag;
        }
    }
    mem_free(a);
    mem_free(b);
    return best;
}

#define HN 48000

static void test_hrtf_ild(void)
{
    float *l = mem_alloc(HN * sizeof *l), *r = mem_alloc(HN * sizeof *r);
    ears(PI_F / 2.0f, 0.0f, 48000, l, r, HN);
    double hi = band_db(l, HN, 48000, 4000.0, 8000.0) - band_db(r, HN, 48000, 4000.0, 8000.0);
    double lo = band_db(l, HN, 48000, 0.0, 300.0) - band_db(r, HN, 48000, 0.0, 300.0);
    CHECK(hi >= 6.0);
    CHECK(fabs(lo) <= 3.0);
    mem_free(l);
    mem_free(r);
}

static void test_hrtf_itd(void)
{
    float *l = mem_alloc(HN * sizeof *l), *r = mem_alloc(HN * sizeof *r);
    ears(PI_F / 2.0f, 0.0f, 48000, l, r, HN);
    /* The designed delays differ by (a/c)(1 + pi/2), 31.4 samples. Below
     * 1.5 kHz the head shadow adds group delay to the far ear, as a real
     * head does (the low-frequency ITD runs up to 1.5 times the
     * high-frequency one), so the measured lag may run up to 30% over. */
    hrtf_ear *a = mem_alloc(sizeof *a), *b = mem_alloc(sizeof *b);
    hrtf_design(a, PI_F / 2.0f, 0.0f, 0, HRTF_HEAD_RADIUS, 48000);
    hrtf_design(b, PI_F / 2.0f, 0.0f, 1, HRTF_HEAD_RADIUS, 48000);
    CHECK(near(b->delay - a->delay, 31.4f, 0.3f));
    mem_free(a);
    mem_free(b);
    int lag = itd_lag(l, r, HN, 48000);
    CHECK(lag >= 30 && lag <= 41);
    mem_free(l);
    mem_free(r);
}

/* The pinna echoes are the only thing that tells front from back. */
static void test_hrtf_front_back(void)
{
    float *l = mem_alloc(HN * sizeof *l), *r = mem_alloc(HN * sizeof *r);
    float *l2 = mem_alloc(HN * sizeof *l2), *r2 = mem_alloc(HN * sizeof *r2);
    ears(0.0f, 0.0f, 48000, l, r, HN);
    ears(PI_F, 0.0f, 48000, l2, r2, HN);
    double most = 0.0;
    for (double f = 5000.0; f < 12000.0; f *= 1.19) {
        double d = fabs(band_db(l, HN, 48000, f, f * 1.19) - band_db(l2, HN, 48000, f, f * 1.19));
        if (d > most) most = d;
    }
    CHECK(most > 3.0);
    mem_free(l);
    mem_free(r);
    mem_free(l2);
    mem_free(r2);
}

static void test_hrtf_rate_44k(void)
{
    const int n = 44100;
    float *l = mem_alloc((size_t)n * sizeof *l), *r = mem_alloc((size_t)n * sizeof *r);
    ears(PI_F / 2.0f, 0.0f, 44100, l, r, n);
    int fin = 1;
    for (int i = 0; i < n; i++)
        if (!isfinite(l[i]) || !isfinite(r[i])) fin = 0;
    CHECK(fin);
    int lag = itd_lag(l, r, n, 44100);
    CHECK(lag >= 28 && lag <= 38);
    mem_free(l);
    mem_free(r);
}

void test_ambi_all(void)
{
    test_ambi_known_values();
    test_ambi_orthogonal();
    test_ambi_lebedev();
    test_ambi_max_re();
    test_hrtf_ild();
    test_hrtf_itd();
    test_hrtf_front_back();
    test_hrtf_rate_44k();
}
