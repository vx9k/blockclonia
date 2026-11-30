/* The ambisonic bus pieces: spherical-harmonic encoding (ambi.c), the
 * head model (hrtf.c), the decoders (ambi_decode.c) and loudness
 * (loudness.c). All offline, no audio device. */
#include "ambi.h"
#include "ambi_decode.h"
#include "hrtf.h"
#include "loudness.h"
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
    double w = 2.0 * 3.14159265358979 * f0 / (double)rate, cw = cos(w), alpha = sin(w) / (2.0 * 0.7071);
    double b0 = high ? (1.0 + cw) / 2.0 : (1.0 - cw) / 2.0, b1 = high ? -(1.0 + cw) : 1.0 - cw, b2 = b0;
    double a0 = 1.0 + alpha, a1 = -2.0 * cw, a2 = 1.0 - alpha;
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
    hrtf_ear *left = mem_alloc(sizeof *left), *er = mem_alloc(sizeof *er);
    hrtf_design(left, az, el, 0, HRTF_HEAD_RADIUS, rate);
    hrtf_design(er, az, el, 1, HRTF_HEAD_RADIUS, rate);
    hrtf_clear(left);
    hrtf_clear(er);
    float *x = mem_alloc(mem_array_size((size_t)n, sizeof *x));
    noise_fill(x, n, 7u);
    for (int i = 0; i < n; i++) {
        l[i] = hrtf_process(left, x[i]);
        r[i] = hrtf_process(er, x[i]);
    }
    mem_free(x);
    mem_free(left);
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

/* The index where a click through the ear first reaches a fifth of its
 * peak: when the sound arrives. */
static int onset(hrtf_ear *e, float *y, int n)
{
    hrtf_clear(e);
    float peak = 0.0f;
    for (int i = 0; i < n; i++) {
        y[i] = hrtf_process(e, i == 0 ? 1.0f : 0.0f);
        peak = fmaxf(peak, fabsf(y[i]));
    }
    for (int i = 0; i < n; i++)
        if (fabsf(y[i]) >= 0.2f * peak) return i;
    return n;
}

/* An aligned far ear hears a click's edge at the common delay instead of
 * its own, keeps its own delay for the low band, and clears like any
 * other ear. */
static void test_hrtf_align(void)
{
    hrtf_ear *e = mem_alloc(sizeof *e);
    float y[256] = {0}, y2[256] = {0};
    hrtf_design(e, PI_F / 2.0f, 0.0f, 1, HRTF_HEAD_RADIUS, 48000);
    float own = e->delay;
    CHECK(e->hf_delay == own && onset(e, y, 256) >= (int)own);
    hrtf_align(e, 12.0f, 1500.0f, 48000);
    CHECK(e->delay == own && e->hf_delay == 12.0f);
    int at = onset(e, y, 256);
    CHECK(at >= 12 && at <= 14);
    int same = onset(e, y2, 256) == at; /* hrtf_clear resets the crossover */
    for (int i = 0; i < 256; i++) same &= y[i] == y2[i];
    CHECK(same);
    hrtf_align(e, 1e6f, 1500.0f, 48000);
    CHECK(e->hf_delay <= (float)(HRTF_RING - 2) / 2.0f); /* clamped into the ring */
    mem_free(e);
}

/* The time difference between the ears, in samples, that a steady tone
 * at `f` Hz keeps through a left/right pair: the phase lag of the right
 * ear behind the left, measured once the filters have settled. */
static double pair_itd(hrtf_ear *l, hrtf_ear *r, double f, uint32_t rate)
{
    hrtf_clear(l);
    hrtf_clear(r);
    double lc = 0.0, ls = 0.0, rc = 0.0, rs = 0.0;
    int n = (int)rate;
    for (int i = 0; i < n; i++) {
        double w = 2.0 * 3.14159265358979 * f * (double)i / (double)rate;
        float x = (float)sin(w);
        double left = (double)hrtf_process(l, x), right = (double)hrtf_process(r, x);
        if (i < n / 2) continue;
        lc += left * cos(w);
        ls += left * sin(w);
        rc += right * cos(w);
        rs += right * sin(w);
    }
    double d = atan2(ls, lc) - atan2(rs, rc);
    while (d > 3.14159265358979) d -= 2.0 * 3.14159265358979;
    while (d < -3.14159265358979) d += 2.0 * 3.14159265358979;
    return d / (2.0 * 3.14159265358979 * f) * (double)rate;
}

/* Below the crossover the aligned pair must keep the time difference
 * between the ears: it is the cue that places a sound left or right up to
 * about 1.5 kHz. Any phase the crossover adds is the same in both ears
 * and cancels here, as it does for every speaker of the decoder. */
static void test_hrtf_align_keeps_itd(void)
{
    hrtf_ear *e = mem_alloc(4 * sizeof *e);
    float az = PI_F / 6.0f, common = HRTF_HEAD_RADIUS / 343.0f * 48000.0f;
    int ok = 1;
    for (int k = 0; k < 4; k++) hrtf_design(&e[k], az, 0.0f, k & 1, HRTF_HEAD_RADIUS, 48000);
    hrtf_align(&e[2], common, 1000.0f, 48000);
    hrtf_align(&e[3], common, 1000.0f, 48000);
    /* A first-order split (hi + LP(lo - hi)) at 1.5 kHz lost a quarter
     * of it at 600 Hz; this one, at 1 kHz, keeps 96% at 500 Hz and 87%
     * at 700 Hz. */
    static const double FREQS[][2] = {{500.0, 0.1}, {700.0, 0.15}};
    for (int i = 0; i < 2; i++) {
        double plain = pair_itd(&e[0], &e[1], FREQS[i][0], 48000);
        double aligned = pair_itd(&e[2], &e[3], FREQS[i][0], 48000);
        ok &= fabs(plain) > 5.0 && fabs(aligned - plain) <= FREQS[i][1] * fabs(plain);
    }
    CHECK(ok);
    mem_free(e);
}

/* The pinna echoes are the only thing that tells front from back. */
static void test_hrtf_front_back(void)
{
    float *l = mem_alloc(HN * sizeof *l), *r = mem_alloc(HN * sizeof *r);
    float *l2 = mem_alloc(HN * sizeof *l2), *r2 = mem_alloc(HN * sizeof *r2);
    ears(0.0f, 0.0f, 48000, l, r, HN);
    ears(PI_F, 0.0f, 48000, l2, r2, HN);
    double most = 0.0;
    for (int b = 0; b < 6; b++) { /* 5 to 12 kHz in steps of 1.19 */
        double f = 5000.0 * pow(1.19, (double)b);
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

/* Decodes one frame of a plane wave from (az, el) and returns the
 * output's energy, filling out[]. */
static float decode_frame(ambi_decoder *d, float az, float el, float *out)
{
    float g[AMBI_MAX_CH] = {0}, *bus[AMBI_MAX_CH] = {0};
    ambi_encode(AMBI_MAX_ORDER, az, el, g);
    for (int c = 0; c < AMBI_MAX_CH; c++) bus[c] = &g[c];
    ambi_decode(d, bus, 1, out);
    float e = 0.0f;
    for (int c = 0; c < ambi_decoder_channels(d); c++) e += out[c] * out[c];
    return e;
}

static void test_decode_stereo_side(void)
{
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_STEREO, 3, 48000);
    float o[16] = {0};
    CHECK(ambi_decoder_channels(d) == 2);
    decode_frame(d, 30.0f * PI_F / 180.0f, 0.0f, o);
    CHECK(10.0f * log10f(o[0] * o[0] / fmaxf(o[1] * o[1], 1e-12f)) > 10.0f);
    decode_frame(d, 0.0f, 0.0f, o);
    CHECK(fabsf(10.0f * log10f(o[0] * o[0] / (o[1] * o[1]))) < 0.5f);
    ambi_decoder_destroy(d);
}

static void test_decode_51_rear(void)
{
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_51, 3, 48000);
    float o[16] = {0};
    CHECK(ambi_decoder_channels(d) == 6);
    float e = decode_frame(d, PI_F, 0.0f, o);
    CHECK(o[4] * o[4] + o[5] * o[5] >= 0.8f * e);
    CHECK(o[3] == 0.0f); /* the LFE takes nothing from the bus */
    ambi_decoder_destroy(d);
}

/* The loudest channel, skipping the LFE (channel 3) of 5.1 and 7.1. */
static int loudest(const float *o, int ch)
{
    int best = 0;
    for (int c = 1; c < ch; c++)
        if ((ch < 6 || c != 3) && fabsf(o[c]) > fabsf(o[best])) best = c;
    return best;
}

/* A source at each loudspeaker's direction comes out loudest on that
 * loudspeaker, at every order down to the lowest the mixer sheds to
 * that still separates them, and one straight ahead is centred. */
static void test_decode_speakers_point(void)
{
    static const float AZ_51[6] = {30.0f, -30.0f, 0.0f, 0.0f, 110.0f, -110.0f};
    static const float AZ_71[8] = {30.0f, -30.0f, 0.0f, 0.0f, 150.0f, -150.0f, 90.0f, -90.0f};
    const ambi_out outs[2] = {AMBI_OUT_51, AMBI_OUT_71};
    const float *az[2] = {AZ_51, AZ_71};
    int wrong = 0;
    for (int k = 0; k < 2; k++)
        for (int order = 2; order <= 3; order++) {
            ambi_decoder *d = ambi_decoder_create(outs[k], 3, 48000);
            ambi_decoder_set_order(d, order);
            int ch = ambi_decoder_channels(d);
            float o[16] = {0};
            for (int c = 0; c < ch; c++) {
                if (c == 3) continue;
                decode_frame(d, az[k][c] * PI_F / 180.0f, 0.0f, o);
                if (loudest(o, ch) != c) wrong++;
            }
            ambi_decoder_destroy(d);
        }
    CHECK(wrong == 0);
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_STEREO, 3, 48000);
    float o[16] = {0};
    decode_frame(d, 0.0f, 0.0f, o);
    CHECK(o[0] > 0.1f && fabsf(o[0] - o[1]) <= 1e-3f * o[0]);
    decode_frame(d, 30.0f * PI_F / 180.0f, 0.0f, o);
    /* +30 degrees is the left speaker; the bus's max-rE spread at third
     * order leaves about 11 dB, not silence, in the right one. */
    CHECK(o[0] > 3.0f * fabsf(o[1]));
    ambi_decoder_destroy(d);
}

/* A source anywhere on the sphere comes out at the same total energy. */
static void test_decode_energy_flat(void)
{
    const ambi_out outs[3] = {AMBI_OUT_STEREO, AMBI_OUT_51, AMBI_OUT_71};
    for (int k = 0; k < 3; k++) {
        ambi_decoder *d = ambi_decoder_create(outs[k], 3, 48000);
        float lo = 1e9f, hi = 0.0f, o[16] = {0};
        for (int i = 0; i < 200; i++) {
            float z = 1.0f - (2.0f * (float)i + 1.0f) / 200.0f;
            float az = fmodf((float)i * 2.3999632f, 2.0f * PI_F) - PI_F; /* the golden angle */
            float e = decode_frame(d, az, asinf(z), o);
            lo = fminf(lo, e);
            hi = fmaxf(hi, e);
        }
        CHECK(10.0f * log10f(hi / lo) <= 3.0f);
        ambi_decoder_destroy(d);
    }
}

/* Runs `n` frames of noise from (az, el) through a decoder. */
static void decode_noise(ambi_decoder *d, float az, float el, int n, float *out)
{
    float g[AMBI_MAX_CH] = {0}, *bus[AMBI_MAX_CH] = {0};
    float *x = mem_alloc(mem_array_size((size_t)n, sizeof *x));
    noise_fill(x, n, 11u);
    ambi_encode(AMBI_MAX_ORDER, az, el, g);
    for (int c = 0; c < AMBI_MAX_CH; c++) {
        bus[c] = mem_alloc(mem_array_size((size_t)n, sizeof *bus[c]));
        for (int i = 0; i < n; i++) bus[c][i] = g[c] * x[i];
    }
    ambi_decode(d, bus, n, out);
    for (int c = 0; c < AMBI_MAX_CH; c++) mem_free(bus[c]);
    mem_free(x);
}

static void test_decode_binaural_left(void)
{
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_HEADPHONES, 3, 48000);
    CHECK(ambi_decoder_channels(d) == 2);
    float *o = mem_alloc(2 * HN * sizeof *o), *l = mem_alloc(HN * sizeof *l), *r = mem_alloc(HN * sizeof *r);
    decode_noise(d, PI_F / 2.0f, 0.0f, HN, o);
    for (int i = 0; i < HN; i++) {
        l[i] = o[2 * i];
        r[i] = o[2 * i + 1];
    }
    CHECK(band_db(l, HN, 48000, 3000.0, 16000.0) - band_db(r, HN, 48000, 3000.0, 16000.0) >= 6.0);
    mem_free(o);
    mem_free(l);
    mem_free(r);
    ambi_decoder_destroy(d);
}

/* A source straight ahead keeps the head model's tone through the
 * virtual loudspeakers: the presence band (1.5-4 kHz) against the low
 * mids is within 3 dB of one ear pair aimed at it, and the 1-2 kHz band,
 * where the crossover itself sits, within 4.5. Without the high band's
 * common delay, the 26 speakers' interaural delays comb-filter them down
 * by about 10 dB and the front sounds dull; a crossover at 1.5 kHz left
 * most of that in the 1-2 kHz band. */
static void test_decode_binaural_front_tone(void)
{
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_HEADPHONES, 3, 48000);
    float *o = mem_alloc(2 * HN * sizeof *o), *l = mem_alloc(HN * sizeof *l), *r = mem_alloc(HN * sizeof *r);
    decode_noise(d, 0.0f, 0.0f, HN, o);
    for (int i = 0; i < HN; i++) l[i] = o[2 * i];
    double dec = band_db(l, HN, 48000, 1500.0, 4000.0) - band_db(l, HN, 48000, 200.0, 700.0);
    double dec2 = band_db(l, HN, 48000, 1000.0, 2000.0) - band_db(l, HN, 48000, 200.0, 700.0);
    ears(0.0f, 0.0f, 48000, l, r, HN);
    double direct = band_db(l, HN, 48000, 1500.0, 4000.0) - band_db(l, HN, 48000, 200.0, 700.0);
    double direct2 = band_db(l, HN, 48000, 1000.0, 2000.0) - band_db(l, HN, 48000, 200.0, 700.0);
    CHECK(fabs(dec - direct) <= 3.0 && fabs(dec2 - direct2) <= 4.5);
    mem_free(o);
    mem_free(l);
    mem_free(r);
    ambi_decoder_destroy(d);
}

static void test_decode_order_switch(void)
{
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_STEREO, 3, 48000);
    float g[AMBI_MAX_CH] = {0}, *bus[AMBI_MAX_CH] = {0}, o[16] = {0};
    ambi_decoder_set_order(d, 1);
    ambi_encode(1, PI_F / 2.0f, 0.0f, g);
    for (int c = 4; c < AMBI_MAX_CH; c++) g[c] = 1000.0f; /* must be ignored */
    for (int c = 0; c < AMBI_MAX_CH; c++) bus[c] = &g[c];
    ambi_decode(d, bus, 1, o);
    CHECK(o[0] > o[1] && o[0] < 2.0f);
    ambi_decoder_destroy(d);
}

static void test_decode_ambix_identity(void)
{
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_AMBIX, 3, 48000);
    float g[AMBI_MAX_CH] = {0}, o[16] = {0};
    CHECK(ambi_decoder_channels(d) == 16);
    decode_frame(d, 0.7f, 0.3f, o);
    ambi_encode(3, 0.7f, 0.3f, g);
    int same = 1;
    for (int c = 0; c < 16; c++)
        if (o[c] != g[c]) same = 0;
    CHECK(same);
    ambi_decoder_set_order(d, 2);
    decode_frame(d, 0.7f, 0.3f, o);
    CHECK(o[8] == g[8] && o[9] == 0.0f && o[15] == 0.0f);
    ambi_decoder_destroy(d);
}

/* After loud input stops, the head-model filters must reach exact zero
 * instead of decaying through subnormals. */
static void test_decoder_denormal_tail(void)
{
    ambi_decoder *d = ambi_decoder_create(AMBI_OUT_HEADPHONES, 3, 48000);
    const int loud = 24000, quiet = 96000;
    float *o = mem_alloc(2 * (size_t)(loud > quiet ? loud : quiet) * sizeof *o);
    decode_noise(d, 1.0f, 0.2f, loud, o);
    float *bus[AMBI_MAX_CH] = {0};
    float *zeros = mem_calloc((size_t)quiet, sizeof *zeros);
    for (int c = 0; c < AMBI_MAX_CH; c++) bus[c] = zeros;
    ambi_decode(d, bus, quiet, o);
    int clean = 1;
    for (int i = 2 * (quiet - 4800); i < 2 * quiet; i++)
        if (o[i] != 0.0f) clean = 0;
    CHECK(clean);
    mem_free(zeros);
    mem_free(o);
    ambi_decoder_destroy(d);
}

/* A stereo sine, `db` dBFS peak in both channels, for `sec` seconds. */
static float *sine_stereo(float hz, float db, float sec, uint32_t rate, uint32_t *frames)
{
    uint32_t n = (uint32_t)(sec * (float)rate);
    float *x = mem_alloc(mem_array_size(2 * (size_t)n, sizeof *x));
    float a = powf(10.0f, db / 20.0f);
    for (uint32_t i = 0; i < n; i++) {
        float v = a * sinf(2.0f * PI_F * hz * (float)i / (float)rate);
        x[2 * i] = v;
        x[2 * i + 1] = v;
    }
    *frames = n;
    return x;
}

/* EBU Tech 3341 case 1: a 1 kHz stereo sine at -23 dBFS reads -23 LUFS. */
static void test_lufs_tech3341(void)
{
    uint32_t n = 0;
    float *x = sine_stereo(1000.0f, -23.0f, 20.0f, 48000, &n);
    CHECK(fabsf(loudness_lufs(x, 2, n, 48000) + 23.0f) <= 0.1f);
    float *z = mem_calloc(1000, sizeof *z);
    CHECK(loudness_lufs(z, 2, 500, 48000) == -120.0f);
    mem_free(z);
    mem_free(x);
}

/* The relative gate drops the quiet half of a loud-then-quiet signal. */
static void test_lufs_gate(void)
{
    uint32_t n = 0, m = 0;
    float *a = sine_stereo(1000.0f, -23.0f, 10.0f, 48000, &n);
    float *b = sine_stereo(1000.0f, -60.0f, 10.0f, 48000, &m);
    float *x = mem_alloc(mem_array_size(2 * (size_t)(n + m), sizeof *x));
    for (uint32_t i = 0; i < 2 * n; i++) x[i] = a[i];
    for (uint32_t i = 0; i < 2 * m; i++) x[2 * n + i] = b[i];
    CHECK(fabsf(loudness_lufs(x, 2, n + m, 48000) + 23.0f) <= 0.3f);
    mem_free(x);
    mem_free(a);
    mem_free(b);
}

/* A clip shorter than one 400 ms block is still measured. */
static void test_lufs_short(void)
{
    uint32_t n = 0;
    float *x = sine_stereo(1000.0f, -23.0f, 0.2f, 48000, &n);
    float l = loudness_lufs(x, 2, n, 48000);
    CHECK(isfinite(l) && fabsf(l + 23.0f) <= 1.0f);
    mem_free(x);
}

static void test_lufs_rate_44k(void)
{
    uint32_t n = 0;
    float *x = sine_stereo(1000.0f, -23.0f, 20.0f, 44100, &n);
    CHECK(fabsf(loudness_lufs(x, 2, n, 44100) + 23.0f) <= 0.15f);
    mem_free(x);
}

void test_ambi_all(void)
{
    test_ambi_known_values();
    test_ambi_orthogonal();
    test_ambi_lebedev();
    test_ambi_max_re();
    test_hrtf_ild();
    test_hrtf_itd();
    test_hrtf_align();
    test_hrtf_align_keeps_itd();
    test_hrtf_front_back();
    test_hrtf_rate_44k();
    test_decode_stereo_side();
    test_decode_51_rear();
    test_decode_energy_flat();
    test_decode_speakers_point();
    test_decode_binaural_left();
    test_decode_binaural_front_tone();
    test_decode_order_switch();
    test_decode_ambix_identity();
    test_decoder_denormal_tail();
    test_lufs_tech3341();
    test_lufs_gate();
    test_lufs_short();
    test_lufs_rate_44k();
}
