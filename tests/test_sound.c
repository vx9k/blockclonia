/* The mixer and the synthesized sound bank (sound.c, sound_synth.c),
 * rendered offline: no audio device. */
#include "ambi_decode.h"
#include "block.h"
#include "loudness.h"
#include "mem.h"
#include "os.h"
#include "sound.h"
#include "sound_synth.h"
#include "test_util.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FRAMES 48000 /* one second at SOUND_RATE */

static double now_ms(void) { return os_now() * 1e3; }

/* Renders `frames` in device-sized pieces; returns the peak and fills the
 * energy of each channel. */
static float render(sound *s, float *buf, int frames, double *el, double *er)
{
    float peak = 0.0f;
    *el = *er = 0.0;
    for (int done = 0; done < frames; done += 480) {
        int n = frames - done < 480 ? frames - done : 480;
        sound_render(s, buf + 2 * done, (uint32_t)n);
    }
    for (int i = 0; i < frames; i++) {
        float l = buf[2 * i], r = buf[2 * i + 1];
        peak = fmaxf(peak, fmaxf(fabsf(l), fabsf(r)));
        *el += (double)(l * l);
        *er += (double)(r * r);
    }
    return peak;
}

static int all_finite(const float *buf, int n)
{
    for (int i = 0; i < n; i++)
        if (!isfinite(buf[i])) return 0;
    return 1;
}

/* Energy above ~2 kHz: the difference between neighbours is a crude high pass. */
static double hf_energy(const float *buf, int frames)
{
    double e = 0.0;
    for (int i = 1; i < frames; i++) {
        double d = (double)(buf[2 * i] - buf[2 * i - 2]);
        e += d * d;
    }
    return e;
}

static sound *fresh_out(uint32_t seed, int output)
{
    sound_config cfg = {SOUND_RATE, output, 3, 48};
    sound *s = sound_create(seed, &cfg);
    sound_listener(s, dv3(0, 0, 0), 0.0f, 0.0f, 0);
    sound_ambience(s, 0.0f, 0.0f);
    sound_update(s, 0.016f);
    return s;
}

/* The older checks pan on stereo speakers, where left and right are
 * plain. */
static sound *fresh(uint32_t seed) { return fresh_out(seed, AMBI_OUT_STEREO); }

static void test_bank(void)
{
    synth_bank *bp = mem_alloc(sizeof *bp), *cp = mem_alloc(sizeof *cp); /* ~17 KB each */
    CHECK(synth_build(bp, 7) == 0);
    printf("  sound bank: %.1f ms to synthesise, %.2f MB of samples\n", bp->build_ms,
           (double)bp->used * 2.0 / 1048576.0);
    CHECK(bp->used * 2u < 6u * 1048576u);
    /* Every sound and material has a playable, non-silent clip. */
    for (int id = 0; id < SND_COUNT; id++)
        for (int m = 0; m < MAT_COUNT; m++)
            for (int v = 0; v < SYNTH_VARIANTS; v++) {
                const synth_clip *c = synth_get(bp, id, (synth_material)m, v);
                int loud = 0;
                for (uint32_t i = 0; i < c->len; i++) loud |= abs(c->pcm[i]) > 3000;
                CHECK(c->len > 100 && loud && c->gain > 0.0f);
            }
    /* Clips start and end at silence (no clicks). */
    const synth_clip *step = synth_get(bp, SND_STEP, MAT_STONE, 0);
    CHECK(abs(step->pcm[0]) < 200 && abs(step->pcm[step->len - 1]) < 200);
    /* Loops are seamless: the jump from the last sample to the first is an
     * ordinary step for that sound, not an outlier (at least 0.5% of the
     * steps inside the loop are as big; a click would be bigger than all). */
    for (int l = 0; l < LOOP_COUNT; l++) {
        const synth_clip *c = &bp->loop[l];
        CHECK(c->len > 0);
        int wrap = abs(c->pcm[0] - c->pcm[c->len - 1]);
        uint32_t as_big = 0;
        for (uint32_t i = 1; i < c->len; i++) as_big += abs(c->pcm[i] - c->pcm[i - 1]) >= wrap;
        CHECK(as_big * 200u >= c->len);
    }
    /* Materials map as expected. */
    CHECK(synth_material_of(B_PLANKS) == MAT_WOOD && synth_material_of(B_ICE) == MAT_GLASS &&
          synth_material_of(B_AIR) == MAT_GENERIC);
    /* Deterministic for a seed. */
    synth_build(cp, 7);
    CHECK(cp->used == bp->used && memcmp(bp->pcm, cp->pcm, (size_t)bp->used * 2u) == 0);
    synth_free(cp);
    synth_free(bp);
    mem_free(cp);
    mem_free(bp);
}

/* Every clip rings out before it ends: what its closing 6 ms fade
 * touches is already 50 dB under its peak, so the fade never cuts a sound
 * that is still ringing (footsteps were faded out 44-49 dB down). */
static void test_bank_tails(void)
{
    synth_bank *bp = mem_alloc(sizeof *bp);
    CHECK(synth_build(bp, 7) == 0);
    const uint32_t fade = SYNTH_RATE * 6u / 1000u;
    int cut = 0;
    for (int id = 0; id < SND_COUNT; id++)
        for (int m = 0; m < MAT_COUNT; m++)
            for (int v = 0; v < SYNTH_VARIANTS; v++) {
                const synth_clip *c = synth_get(bp, id, (synth_material)m, v);
                int peak = 1, end = 0;
                for (uint32_t i = 0; i < c->len; i++) peak = abs(c->pcm[i]) > peak ? abs(c->pcm[i]) : peak;
                for (uint32_t i = c->len > fade ? c->len - fade : 0; i < c->len; i++)
                    end = abs(c->pcm[i]) > end ? abs(c->pcm[i]) : end;
                if (end * 316 > peak) { /* -50 dB */
                    if (cut < 8) printf("  cut while ringing: sound %d material %d: %d of %d\n", id, m, end, peak);
                    cut++;
                }
            }
    CHECK(cut == 0);
    synth_free(bp);
    mem_free(bp);
}

/* A clip's level over `len` samples from `at`, in dB under its peak. */
static double clip_db(const synth_clip *c, uint32_t at, uint32_t len)
{
    double peak = 1.0, sum = 0.0;
    for (uint32_t i = 0; i < c->len; i++) peak = fmax(peak, fabs((double)c->pcm[i]));
    for (uint32_t i = at; i < at + len && i < c->len; i++) sum += (double)c->pcm[i] * c->pcm[i];
    return 10.0 * log10(sum / (double)len + 1e-9) - 20.0 * log10(peak);
}

/* No clip stops mid-ring: past its peak, while it is above -60 dB, no
 * 10 ms falls 30 dB under the 10 ms before it while that one was still at
 * full level in its last 2.5 ms (a taper is not a cut). The shot's late
 * rumble used to stop dead 0.85 s in, 47 dB down, and leave the clip
 * silent. Material sounds are left out: a crunch ends with its last
 * grain, as a real one does, and so does chewing between bites. */
static void test_bank_no_cliffs(void)
{
    synth_bank *bp = mem_alloc(sizeof *bp);
    CHECK(synth_build(bp, 7) == 0);
    const uint32_t block = SYNTH_RATE / 100u; /* 10 ms */
    int cliffs = 0;
    for (int id = 0; id < SND_COUNT; id++)
        for (int v = 0; v < SYNTH_VARIANTS && !synth_has_materials(id) && id != SND_EAT; v++) {
            const synth_clip *c = synth_get(bp, id, MAT_GENERIC, v);
            double prev = -200.0, top = -200.0;
            for (uint32_t at = 0; at + block <= c->len; at += block) {
                const double db = clip_db(c, at, block);
                if (top > db && prev > -60.0 && db < prev - 30.0 &&
                    clip_db(c, at - block / 4u, block / 4u) > prev - 6.0) {
                    if (cliffs < 8)
                        printf("  cliff: sound %d at %.2f s: %.1f -> %.1f dB\n", id, (double)at / SYNTH_RATE, prev, db);
                    cliffs++;
                }
                top = fmax(top, db);
                prev = db;
            }
        }
    CHECK(cliffs == 0);
    synth_free(bp);
    mem_free(bp);
}

/* The hurt grunt, which its recipe stops mid-voice, dies away over its
 * last 100 ms: every 25 ms is quieter than the one before, and the last
 * is 60 dB under the voice. */
static void test_bank_voice_fades(void)
{
    synth_bank *bp = mem_alloc(sizeof *bp);
    CHECK(synth_build(bp, 7) == 0);
    const uint32_t block = SYNTH_RATE / 40u; /* 25 ms */
    for (int v = 0; v < SYNTH_VARIANTS; v++) {
        const synth_clip *c = synth_get(bp, SND_HURT, MAT_GENERIC, v);
        CHECK(c->len > 4u * block);
        double prev = 0.0;
        for (uint32_t k = 4; k >= 1; k--) {
            const double db = clip_db(c, c->len - k * block, block);
            printf("  hurt %d: %.1f dB %u ms from the end\n", v, db, k * 25u);
            CHECK(db < prev);
            prev = db;
        }
        CHECK(prev < -60.0);
    }
    synth_free(bp);
    mem_free(bp);
}

/* Clips end where they fall silent, not after a stretch of silence: the
 * 24 ms before the closing fade still holds the last of the sound. A
 * clip padded with silence would cost memory and voices for nothing. */
static void test_bank_trimmed(void)
{
    synth_bank *bp = mem_alloc(sizeof *bp);
    CHECK(synth_build(bp, 7) == 0);
    const uint32_t fade = SYNTH_RATE * 6u / 1000u, win = SYNTH_RATE * 24u / 1000u;
    int padded = 0;
    for (int id = 0; id < SND_COUNT; id++)
        for (int m = 0; m < MAT_COUNT; m++)
            for (int v = 0; v < SYNTH_VARIANTS; v++) {
                const synth_clip *c = synth_get(bp, id, (synth_material)m, v);
                if (c->len < fade + win) continue;
                int last = 0;
                for (uint32_t i = c->len - fade - win; i < c->len - fade; i++)
                    last = abs(c->pcm[i]) > last ? abs(c->pcm[i]) : last;
                padded += last < 16; /* 32000 is the peak: -66 dB */
            }
    CHECK(padded == 0);
    synth_free(bp);
    mem_free(bp);
}

/* Banks baked on two threads at once match one baked alone: the reach
 * each bake keeps of its scratch buffer is its own. */
typedef struct {
    synth_bank *bank;
    uint32_t seed;
} bake_job;

static void bake_run(void *arg)
{
    bake_job *j = arg;
    synth_build(j->bank, j->seed);
}

static void test_bank_threads(void)
{
    synth_bank *alone = mem_alloc(sizeof *alone), *a = mem_alloc(sizeof *a), *b = mem_alloc(sizeof *b);
    CHECK(synth_build(alone, 7) == 0);
    bake_job ja = {a, 7}, jb = {b, 7};
    os_thread t = {0};
    CHECK(os_thread_start(&t, bake_run, &ja) == 0);
    bake_run(&jb);
    os_thread_join(t);
    CHECK(a->used == alone->used && b->used == alone->used);
    CHECK(memcmp(a->pcm, alone->pcm, (size_t)alone->used * 2u) == 0);
    CHECK(memcmp(b->pcm, alone->pcm, (size_t)alone->used * 2u) == 0);
    synth_free(alone);
    synth_free(a);
    synth_free(b);
    mem_free(alone);
    mem_free(a);
    mem_free(b);
}

static void test_mixing(void)
{
    float *buf = mem_alloc(sizeof(float) * FRAMES * 2);
    double el = 0.0, er = 0.0;

    /* Nothing playing: silence. */
    sound *s = fresh(1);
    CHECK(render(s, buf, FRAMES, &el, &er) == 0.0f);

    /* A footstep at the listener: audible, bounded. */
    sound_play(s, SND_STEP, NULL, B_STONE, 1.0f);
    float p = render(s, buf, FRAMES / 4, &el, &er);
    CHECK(p > 0.01f && p <= 1.0f && all_finite(buf, FRAMES / 2));

    /* Distance: 16 m is clearly quieter than 2 m (inverse distance). */
    sound *near = fresh(2), *far = fresh(2);
    dvec3 at2 = dv3(0, 0, -2), at16 = dv3(0, 0, -16);
    sound_play(near, SND_BREAK, &at2, B_STONE, 1.0f);
    sound_play(far, SND_BREAK, &at16, B_STONE, 1.0f);
    double en_l = 0.0, en_r = 0.0, ef_l = 0.0, ef_r = 0.0;
    render(near, buf, FRAMES / 2, &en_l, &en_r);
    render(far, buf, FRAMES / 2, &ef_l, &ef_r);
    CHECK(ef_l + ef_r < 0.2 * (en_l + en_r) && ef_l + ef_r > 0.0);

    /* Panning: facing north (-Z), a sound to the east (+X) is louder right. */
    sound *pan = fresh(3);
    dvec3 east = dv3(4, 0, 0);
    sound_play(pan, SND_DIG, &east, B_PLANKS, 1.0f);
    render(pan, buf, FRAMES / 4, &el, &er);
    CHECK(er > 4.0 * el);

    /* Under water: the same splash has much less high-frequency energy. */
    sound *dry = fresh(4), *wet = fresh(4);
    sound_listener(wet, dv3(0, 0, 0), 0.0f, 0.0f, 1);
    sound_update(wet, 0.016f);
    render(wet, buf, 9600, &el, &er); /* let the muffling fade in */
    render(dry, buf, 9600, &el, &er);
    sound_play(dry, SND_SHATTER, NULL, 0, 1.0f);
    sound_play(wet, SND_SHATTER, NULL, 0, 1.0f);
    render(dry, buf, FRAMES / 2, &el, &er);
    double hf_dry = hf_energy(buf, FRAMES / 2);
    render(wet, buf, FRAMES / 2, &el, &er);
    double hf_wet = hf_energy(buf, FRAMES / 2);
    CHECK(hf_wet < 0.3 * hf_dry);

    /* 500 sounds at once: at most 48 voices, no NaN, never beyond +-1. */
    sound *crowd = fresh(5);
    for (int i = 0; i < 500; i++) {
        int row = i / 20; /* a 20 x 25 grid of sources */
        dvec3 at = dv3((double)(i % 20) - 10.0, 0.0, (double)row - 12.0);
        sound_play(crowd, i % 2 ? SND_THUD : SND_SHATTER, &at, B_STONE, 2.0f);
    }
    p = render(crowd, buf, FRAMES / 2, &el, &er);
    int voices = 0;
    float load = 0.0f;
    int order = 0;
    sound_stats(crowd, &voices, &load, &order);
    CHECK(voices <= 48 && voices > 10 && p <= 1.0f && all_finite(buf, FRAMES));

    /* Ambience: wind and a fire loop keep playing; levels follow. */
    sound *amb = fresh(6);
    dvec3 fire = dv3(3, 0, 0);
    sound_ambience(amb, 1.0f, 0.5f);
    sound_fires(amb, &fire, 1);
    sound_update(amb, 0.016f);
    render(amb, buf, FRAMES, &el, &er);
    CHECK(el > 1.0 && er > el && all_finite(buf, FRAMES * 2)); /* the fire is to the right */

    /* The command ring: flooding it drops commands, never overruns. */
    sound *flood = fresh(7);
    for (int i = 0; i < 5000; i++) sound_play(flood, SND_UI_HOVER, NULL, 0, 0.1f);
    render(flood, buf, 480, &el, &er);
    sound_play(flood, SND_UI_CLICK, NULL, 0, 1.0f); /* works again once drained */
    CHECK(render(flood, buf, 4800, &el, &er) > 0.0f);

    /* Mixing cost: 48 busy voices, 10 ms of stereo. */
    sound *bench = fresh(8);
    for (int i = 0; i < 48; i++) {
        dvec3 at = dv3((double)i * 0.5, 0.0, -3.0);
        sound_play(bench, SND_THUD, &at, B_STONE, 1.0f);
    }
    double t0 = now_ms();
    for (int k = 0; k < 20; k++) sound_render(bench, buf, 480);
    double per = (now_ms() - t0) / 20.0;
    printf("  sound mixer: %.3f ms per 10 ms buffer with 48 voices\n", per);
    CHECK(per < 2.0 * MC_TEST_SLOWDOWN);

    /* Silence stays exact zero after everything finishes (no DC, no denormals). */
    sound *tail = fresh(9);
    sound_play(tail, SND_UI_CLICK, NULL, 0, 1.0f);
    render(tail, buf, FRAMES, &el, &er);
    render(tail, buf, 4800, &el, &er);
    CHECK(el + er < 1e-9);

    sound *list[] = {s, near, far, pan, dry, wet, crowd, amb, flood, bench, tail};
    for (size_t i = 0; i < sizeof list / sizeof list[0]; i++) sound_destroy(list[i]);
    mem_free(buf);
}

/* Energy above ~3 kHz in one channel of an interleaved buffer: a
 * second difference is a steep enough high pass for a comparison. */
static double hf_chan(const float *buf, int frames, int ch, int nch)
{
    double e = 0.0;
    for (int i = 2; i < frames; i++) {
        double d = (double)(buf[nch * i + ch] - 2.0f * buf[nch * (i - 1) + ch] + buf[nch * (i - 2) + ch]);
        e += d * d;
    }
    return e;
}

/* Headphones: a footstep 4 m to the left (facing -Z, so -X) is brighter
 * in the left ear, and turning round moves it to the right. */
static void test_mix_binaural_side(void)
{
    float *buf = mem_alloc(sizeof(float) * FRAMES * 2);
    double el = 0.0, er = 0.0;
    for (int turn = 0; turn < 2; turn++) {
        sound *s = fresh_out(21, AMBI_OUT_HEADPHONES);
        sound_listener(s, dv3(0, 0, 0), turn ? 3.14159265f : 0.0f, 0.0f, 0);
        sound_update(s, 0.016f);
        dvec3 left = dv3(-4, 0, 0);
        sound_play(s, SND_STEP, &left, B_STONE, 1.0f);
        render(s, buf, FRAMES / 4, &el, &er);
        double l = hf_chan(buf, FRAMES / 4, 0, 2), r = hf_chan(buf, FRAMES / 4, 1, 2);
        CHECK(turn ? r > 2.0 * l : l > 2.0 * r);
        sound_destroy(s);
    }
    mem_free(buf);
}

/* AmbiX: a source to the left, above or in front of the listener
 * (facing -Z) lands in the first-order channel for that axis (ACN 1 Y
 * left, 2 Z up, 3 X front) in phase with W, and turning round flips the
 * left one to the right. */
static void test_mix_ambix_direction(void)
{
    float *buf = mem_alloc(sizeof(float) * FRAMES / 4 * 16);
    const dvec3 at[4] = {dv3(-4, 0, 0), dv3(0, 4, 0), dv3(0, 0, -4), dv3(-4, 0, 0)};
    const int axis[4] = {1, 2, 3, 1}, sign[4] = {1, 1, 1, -1};
    int wrong = 0;
    for (int k = 0; k < 4; k++) {
        sound *s = fresh_out(26, AMBI_OUT_AMBIX);
        sound_listener(s, dv3(0, 0, 0), k == 3 ? 3.14159265f : 0.0f, 0.0f, 0);
        sound_update(s, 0.016f);
        sound_play(s, SND_STEP, &at[k], B_STONE, 1.0f);
        for (int done = 0; done < FRAMES / 4; done += 480) sound_render(s, buf + 16 * done, 480);
        double corr[4] = {0};
        for (int i = 0; i < FRAMES / 4; i++)
            for (int c = 1; c < 4; c++) corr[c] += (double)(buf[16 * i] * buf[16 * i + c]);
        int best = 1;
        for (int c = 2; c < 4; c++)
            if (fabs(corr[c]) > fabs(corr[best])) best = c;
        if (best != axis[k] || corr[best] * sign[k] <= 0.0) wrong++;
        sound_destroy(s);
    }
    CHECK(wrong == 0);
    mem_free(buf);
}

/* A source inside the head or straight above or below has no azimuth;
 * it must still play, finite and bounded. */
static void test_mix_source_at_head(void)
{
    float *buf = mem_alloc(sizeof(float) * FRAMES * 2);
    double el = 0.0, er = 0.0;
    const dvec3 at[3] = {dv3(0, 0, 0), dv3(0, 5, 0), dv3(0, -5, 0)};
    for (int k = 0; k < 3; k++) {
        sound *s = fresh_out(22, AMBI_OUT_HEADPHONES);
        sound_play(s, SND_BREAK, &at[k], B_STONE, 2.0f);
        float p = render(s, buf, FRAMES / 4, &el, &er);
        CHECK(all_finite(buf, FRAMES / 2) && p > 0.0f && p < 1.0f);
        sound_destroy(s);
    }
    mem_free(buf);
}

/* Renders into a buffer of `nch` channels and returns each one's energy. */
static void render_ch(sound *s, float *buf, int frames, int nch, double *e)
{
    for (int done = 0; done < frames; done += 480) {
        int n = frames - done < 480 ? frames - done : 480;
        sound_render(s, buf + nch * done, (uint32_t)n);
    }
    for (int c = 0; c < nch; c++) {
        e[c] = 0.0;
        for (int i = 0; i < frames; i++) e[c] += (double)(buf[nch * i + c] * buf[nch * i + c]);
    }
}

/* Sounds without a position (the interface, the body's own) sit in the
 * middle of the head at full level, whatever the output. */
static void test_mix_head_locked(void)
{
    float *buf = mem_alloc(sizeof(float) * FRAMES * 16);
    double e[16] = {0}, ref = 0.0;
    for (int o = 0; o < AMBI_OUT_COUNT; o++) {
        sound *s = fresh_out(23, o);
        sound_play(s, SND_UI_CLICK, NULL, 0, 1.0f);
        render_ch(s, buf, FRAMES / 8, sound_channels(s), e);
        if (o == AMBI_OUT_AMBIX) {
            CHECK(e[0] > 0.0 && e[1] < 1e-9 * e[0]); /* omni: W only */
        } else {
            CHECK(e[0] > 0.0 && fabs(e[0] - e[1]) <= 0.01 * e[0]);
            if (o == 0) ref = e[0];
            CHECK(fabs(e[0] - ref) <= 0.05 * ref); /* the same level on every output */
        }
        sound_destroy(s);
    }
    mem_free(buf);
}

/* Each output has its own channel count, and render writes exactly
 * that many. */
static void test_mix_channels(void)
{
    const int want[AMBI_OUT_COUNT] = {2, 2, 6, 8, 16};
    float *buf = mem_alloc(sizeof(float) * (480 * 16 + 64));
    for (int o = 0; o < AMBI_OUT_COUNT; o++) {
        sound *s = fresh_out(24, o);
        CHECK(sound_channels(s) == want[o]);
        for (int i = 0; i < 480 * 16 + 64; i++) buf[i] = 7.0f;
        sound_render(s, buf, 480);
        int ok = 1;
        for (int i = 0; i < 480 * want[o]; i++) ok &= buf[i] != 7.0f;
        for (int i = 480 * want[o]; i < 480 * 16 + 64; i++) ok &= buf[i] == 7.0f;
        CHECK(ok);
        sound_destroy(s);
    }
    mem_free(buf);
}

/* Switching the output keeps what is playing. */
static void test_mix_output_switch(void)
{
    float *buf = mem_alloc(sizeof(float) * FRAMES * 8);
    double e[8] = {0};
    sound *s = fresh(25);
    sound_ambience(s, 1.0f, 0.0f);
    sound_update(s, 0.016f);
    render_ch(s, buf, FRAMES / 2, 2, e);
    sound_set_output(s, AMBI_OUT_51);
    CHECK(sound_channels(s) == 6);
    render_ch(s, buf, FRAMES / 2, 6, e);
    CHECK(all_finite(buf, FRAMES / 2 * 6) && e[0] > 1e-3 && e[1] > 1e-3);
    sound_destroy(s);
    mem_free(buf);
}

/* Every clip plays at its family's loudness target at intensity 1. */
static void test_mix_levelled(void)
{
    synth_bank *b = mem_alloc(sizeof *b);
    synth_build(b, 7);
    float *x = mem_alloc(sizeof(float) * SYNTH_RATE * 4);
    int bad = 0;
    for (int id = 0; id < SND_COUNT; id++)
        for (int m = 0; m < MAT_COUNT; m++)
            for (int v = 0; v < SYNTH_VARIANTS; v++) {
                const synth_clip *c = &b->clip[id][m][v];
                if (!c->len) continue;
                uint32_t n = c->len < SYNTH_RATE * 4 ? c->len : SYNTH_RATE * 4;
                for (uint32_t i = 0; i < n; i++) x[i] = (float)c->pcm[i] / 32768.0f * c->gain;
                if (fabsf(loudness_lufs(x, 1, n, SYNTH_RATE) - synth_target_lufs(id)) > 1.0f) bad++;
            }
    for (int l = 0; l < LOOP_COUNT; l++) {
        const synth_clip *c = &b->loop[l];
        uint32_t n = c->len < SYNTH_RATE * 4 ? c->len : SYNTH_RATE * 4;
        for (uint32_t i = 0; i < n; i++) x[i] = (float)c->pcm[i] / 32768.0f * c->gain;
        if (fabsf(loudness_lufs(x, 1, n, SYNTH_RATE) - synth_loop_lufs(l)) > 1.0f) bad++;
    }
    CHECK(bad == 0);
    mem_free(x);
    synth_free(b);
    mem_free(b);
}

/* A take plays its own clip at its own pitch: it lasts exactly its length
 * (two output frames per synth sample), and a take with no clip is silent. */
static void test_mix_take(void)
{
    sound *s = fresh_out(25, AMBI_OUT_STEREO);
    CHECK(sound_take_len(s, SND_COUNT, 0, 0) == 0 && sound_take_len(s, SND_BREAK, -1, 0) == 0);
    CHECK(sound_take_len(s, SND_BREAK, 0, SYNTH_VARIANTS) == 0 && sound_take_len(s, SND_BREAK, MAT_COUNT, 0) == 0);
    int m = 0;
    while (m < MAT_COUNT && !sound_take_len(s, SND_BREAK, m, 1)) m++;
    CHECK(m < MAT_COUNT);
    uint32_t len = sound_take_len(s, SND_BREAK, m, 1);
    int end = (int)(len * (SOUND_RATE / SYNTH_RATE));
    CHECK(end > 0 && end < FRAMES - 4800);
    float *buf = mem_alloc(sizeof(float) * FRAMES * 2);
    double e[2] = {0};
    sound_play_take(s, SND_BREAK, NULL, m, SYNTH_VARIANTS, 1.0f); /* no such take */
    render_ch(s, buf, 4800, 2, e);
    CHECK(e[0] == 0.0 && e[1] == 0.0);
    sound_play_take(s, SND_BREAK, NULL, m, 1, 1.0f);
    render_ch(s, buf, end + 4800, 2, e);
    double during = 0.0, after = 0.0;
    for (int i = 0; i < end; i++) during += (double)(buf[2 * i] * buf[2 * i]);
    for (int i = end + 1; i < end + 4800; i++) after += (double)(buf[2 * i] * buf[2 * i]);
    CHECK(during > 0.0 && after == 0.0);
    mem_free(buf);
    sound_destroy(s);
}

/* A mixer at order 3 with 64 voices, all of them kept busy by thuds in
 * a ring 8 m away, rendered for `seconds` while it pretends to cost `load`. */
static sound *busy(void)
{
    sound_config cfg = {SOUND_RATE, AMBI_OUT_HEADPHONES, 3, 64};
    return sound_create(31, &cfg);
}

static void run_load(sound *s, float *buf, float load, double seconds, int play)
{
    for (int k = 0; k < (int)(seconds * 100.0); k++) {
        for (int j = 0; j < play; j++) {
            double a = (double)(k * play + j) * 0.7;
            dvec3 p = dv3(8.0 * cos(a), 0.0, 8.0 * sin(a));
            sound_play(s, SND_THUD, &p, B_STONE, 1.0f);
        }
        sound_update(s, 0.01f);
        sound_debug_load(s, load);
        sound_render(s, buf, 480);
    }
}

/* Under pressure the mixer sheds voices before it gives up any of the
 * field's resolution. */
static void test_mix_degrade_voices_first(void)
{
    float *buf = mem_alloc(sizeof(float) * 480 * 2);
    sound *s = busy();
    int voices = 0, order = 0;
    float load = 0.0f;
    run_load(s, buf, 0.1f, 0.5, 16);
    sound_stats(s, &voices, &load, &order);
    CHECK(voices > 48 && order == 3);
    run_load(s, buf, 0.8f, 1.2, 16);
    sound_stats(s, &voices, &load, &order);
    CHECK(voices > 0 && voices <= 48 && order == 3);
    sound_destroy(s);
    mem_free(buf);
}

/* Sustained overload walks the voices down to 16 and then the order down
 * to 1; long relief brings the order back first. */
static void test_mix_degrade_order(void)
{
    float *buf = mem_alloc(sizeof(float) * 480 * 2);
    sound *s = busy();
    int voices = 0, order = 0;
    float load = 0.0f;
    run_load(s, buf, 0.8f, 12.0, 0);
    sound_stats(s, &voices, &load, &order);
    CHECK(order == 1);
    run_load(s, buf, 0.1f, 10.5, 0);
    sound_stats(s, &voices, &load, &order);
    CHECK(order == 2);
    CHECK(all_finite(buf, 960));
    sound_destroy(s);
    mem_free(buf);
}

/* A load that swings across the thresholds does not make the mixer hunt. */
static void test_mix_degrade_hysteresis(void)
{
    float *buf = mem_alloc(sizeof(float) * 480 * 2);
    sound *s = busy();
    int voices = 0, order = 0, last_v = 64, last_o = 3, back_up = 0;
    float load = 0.0f;
    /* 2 s heavy, then 2 s in the band between the thresholds: long enough
     * to shed, too short to restore. The mix only ever steps down, and
     * ends at the floor. More sounds start than the cap allows, so the
     * voices playing show the cap. */
    for (int k = 0; k < 20; k++) {
        run_load(s, buf, k % 2 ? 0.3f : 0.6f, 2.0, 8);
        sound_stats(s, &voices, &load, &order);
        back_up += voices > last_v || order > last_o;
        last_v = voices;
        last_o = order;
    }
    CHECK(back_up == 0 && order == 1 && voices <= 16);
    sound_destroy(s);
    mem_free(buf);
}

void test_sound_all(void)
{
    test_mix_degrade_voices_first();
    test_mix_degrade_order();
    test_mix_degrade_hysteresis();
    test_mix_take();
    test_bank();
    test_bank_tails();
    test_bank_no_cliffs();
    test_bank_voice_fades();
    test_bank_trimmed();
    test_bank_threads();
    test_mixing();
    test_mix_binaural_side();
    test_mix_ambix_direction();
    test_mix_source_at_head();
    test_mix_head_locked();
    test_mix_channels();
    test_mix_output_switch();
    test_mix_levelled();
}
