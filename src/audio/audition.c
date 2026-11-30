#include "audition.h"
#include "ambi.h"
#include "ambi_decode.h"
#include "log.h"
#include "loudness.h"
#include "mem.h"
#include "save.h"
#include "sound.h"
#include "sound_synth.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Names in file names and index.csv, in sound_id and synth_material order. */
static const char *const SOUND_NAMES[SND_COUNT] = {
    "step",      "land",   "dig",      "break",    "place",   "shatter",     "thud",        "splash",    "swim",
    "pickup",    "drop",   "hurt",     "eat",      "drink",   "bucket-fill", "bucket-pour", "fire-feed", "fire-out",
    "heartbeat", "breath", "ui-click", "ui-hover", "ui-open", "ui-close",    "craft",       "shot",      "hit",
};
static const char *const MATERIAL_NAMES[MAT_COUNT] = {"generic", "grass", "dirt",   "stone", "wood", "sand",
                                                      "gravel",  "snow",  "leaves", "glass", "water"};
static const char *const LOOP_NAMES[LOOP_COUNT] = {"loop-wind", "loop-water", "loop-fire"};

/* Where the source is, with the listener at the origin facing -z (yaw 0).
 * Azimuth counts counter-clockwise from straight ahead (90: the left), as
 * in ambi.h. Up to 16 m every sound is inside its range today (18 m for
 * the shortest); "distant" is past nearly all of them, silent until
 * propagation (S2) carries sound that far. */
typedef struct {
    const char *name;
    float dist, az, el; /* m, degrees */
    int at_head;        /* the body's own sounds: no position at all */
    int underwater;     /* the listener's head under water */
    int every_take;     /* every material and variant, not one take a sound */
} scene;

static const scene SCENES[] = {
    {"dry", 0.0f, 0.0f, 0.0f, 1, 0, 1},         /* as synthesized, inside the head */
    {"front", 2.0f, 0.0f, 0.0f, 0, 0, 0},       /* an arm's length ahead */
    {"left", 8.0f, 90.0f, 0.0f, 0, 0, 0},       /* square to the left ear */
    {"behind", 4.0f, 180.0f, 0.0f, 0, 0, 0},    /* the front/back cue */
    {"above", 4.0f, 0.0f, 60.0f, 0, 0, 0},      /* the elevation cue */
    {"far", 16.0f, 0.0f, 0.0f, 0, 0, 0},        /* across a clearing */
    {"distant", 50.0f, 0.0f, 0.0f, 0, 0, 0},    /* past the ranges today */
    {"underwater", 3.0f, 0.0f, 0.0f, 0, 1, 0},  /* close, heard with the head under */
};
#define SCENE_COUNT (int)(sizeof SCENES / sizeof SCENES[0])

static const struct {
    const char *name;
    int output;
    unsigned bit;
} OUTPUTS[] = {
    {"binaural", AMBI_OUT_HEADPHONES, AUDITION_BINAURAL},
    {"stereo", AMBI_OUT_STEREO, AUDITION_STEREO},
    {"ambix", AMBI_OUT_AMBIX, AUDITION_AMBIX},
};
#define OUTPUT_COUNT (int)(sizeof OUTPUTS / sizeof OUTPUTS[0])

/* The one take each sound plays in the scenes that don't play them all:
 * stone, the material most of the world is made of. */
#define ONE_MATERIAL MAT_STONE

#define LOOP_SECONDS 4.0f
#define MAX_TAKE_SECONDS 8.0f
#define SETTLE_SECONDS 0.6f /* the limiter, ambience and underwater blend come to rest */
#define TAIL_SECONDS 0.25f
#define BLOCK 1024u

static void put32(uint8_t *p, uint32_t v)
{
    for (int b = 0; b < 4; b++) p[b] = (uint8_t)(v >> (8 * b));
}

static void put16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
}

/* A chunk's four-letter tag, without its terminating zero. */
static void put_tag(uint8_t *p, const char *tag)
{
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)tag[i];
}

size_t audition_wav(const float *x, int channels, uint32_t frames, uint32_t rate, int float32, uint8_t **out)
{
    const uint32_t ch = (uint32_t)channels, bytes = float32 ? 4u : 2u;
    const uint32_t data = frames * ch * bytes;
    /* RIFF + fmt (16, or 40 for the extensible form) + fact (float only) + data. */
    const uint32_t head = float32 ? 80u : 44u, size = head + data;
    uint8_t *w = mem_calloc(size, 1);
    put_tag(w, "RIFF");
    put32(w + 4, size - 8u);
    put_tag(w + 8, "WAVE");
    put_tag(w + 12, "fmt ");
    put32(w + 16, float32 ? 40u : 16u);
    put16(w + 20, float32 ? 0xFFFEu : 1u); /* WAVE_FORMAT_EXTENSIBLE, or PCM */
    put16(w + 22, ch);
    put32(w + 24, rate);
    put32(w + 28, rate * ch * bytes);
    put16(w + 32, ch * bytes);
    put16(w + 34, bytes * 8u);
    if (float32) {
        static const uint8_t IEEE_FLOAT[16] = {0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x00,
                                               0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71};
        put16(w + 36, 22u);  /* the extension's size */
        put16(w + 38, 32u);  /* valid bits */
        put32(w + 40, 0u);   /* no speaker mask: ambisonic channels are not speakers */
        memcpy(w + 44, IEEE_FLOAT, 16);
        put_tag(w + 60, "fact"); /* frames, required beside a non-PCM format */
        put32(w + 64, 4u);
        put32(w + 68, frames);
    }
    put_tag(w + head - 8u, "data");
    put32(w + head - 4u, data);
    for (uint32_t i = 0; i < frames * ch; i++) {
        if (float32) {
            uint32_t bits = 0;
            memcpy(&bits, &x[i], sizeof bits);
            put32(w + head + 4u * i, bits);
        } else {
            float v = x[i] > 1.0f ? 1.0f : (x[i] < -1.0f ? -1.0f : x[i]);
            put16(w + head + 2u * i, (uint16_t)(int16_t)lrintf(v * 32767.0f));
        }
    }
    *out = w;
    return size;
}

/* In-place radix-2 FFT of n (a power of two) complex values. */
static void fft(float *re, float *im, uint32_t n)
{
    for (uint32_t i = 1, j = 0; i < n; i++) {
        uint32_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float t = re[i];
            re[i] = re[j];
            re[j] = t;
            t = im[i];
            im[i] = im[j];
            im[j] = t;
        }
    }
    for (uint32_t len = 2; len <= n; len <<= 1) {
        const double ang = -6.283185307179586 / (double)len;
        for (uint32_t i = 0; i < n; i += len)
            for (uint32_t k = 0; k < len / 2; k++) {
                const float wr = (float)cos(ang * (double)k), wi = (float)sin(ang * (double)k);
                const uint32_t a = i + k, b = a + len / 2;
                const float xr = re[b] * wr - im[b] * wi, xi = re[b] * wi + im[b] * wr;
                re[b] = re[a] - xr;
                im[b] = im[a] - xi;
                re[a] += xr;
                im[a] += xi;
            }
    }
}

/* CI's cppcheck passes a zero peak to log10 without seeing the guard. */
/* cppcheck-suppress invalidFunctionArg */
static float to_db(double x) { return x > 1e-6 ? (float)(20.0 * log10(x)) : AUDITION_SILENT_DB; }

void audition_measure(const float *x, int channels, uint32_t frames, uint32_t rate, audition_stats *st)
{
    const size_t ch = (size_t)(channels < 1 ? 1 : channels);
    /* The signal the level and spectrum are of: the mono mix of one or
     * two channels, or W. */
    float *mono = mem_alloc(mem_array_size((size_t)frames + 1u, sizeof *mono));
    double peak = 0.0, sum = 0.0, el = 0.0, er = 0.0;
    for (uint32_t i = 0; i < frames; i++) {
        const float *f = x + (size_t)i * ch;
        for (size_t c = 0; c < ch; c++) peak = fmax(peak, fabs((double)f[c]));
        mono[i] = ch == 2 ? 0.5f * (f[0] + f[1]) : f[0];
        sum += (double)mono[i] * (double)mono[i];
        if (ch == 2) {
            el += (double)f[0] * (double)f[0];
            er += (double)f[1] * (double)f[1];
        }
    }
    st->seconds = (float)frames / (float)rate;
    st->peak_db = to_db(peak);
    st->rms_db = frames ? to_db(sqrt(sum / (double)frames)) : AUDITION_SILENT_DB;
    st->lufs = ch <= 2 ? loudness_lufs(x, (int)ch, frames, rate) : loudness_lufs(mono, 1, frames, rate);
    if (st->lufs < AUDITION_SILENT_DB) st->lufs = AUDITION_SILENT_DB;
    /* A silent ear reads 60 dB down, not infinitely. */
    st->ild_db = el + er > 1e-12 ? (float)(10.0 * log10((el + 1e-6 * er + 1e-30) / (er + 1e-6 * el + 1e-30))) : 0.0f;

    /* The centroid of the summed power spectrum of Hann-windowed blocks,
     * half overlapping; a clip shorter than a block is zero-padded. */
    float re[BLOCK] = {0}, im[BLOCK] = {0};
    double weighted = 0.0, total = 0.0;
    for (uint32_t at = 0; at < frames || at == 0; at += BLOCK / 2) {
        for (uint32_t i = 0; i < BLOCK; i++) {
            const uint32_t f = at + i;
            const double hann = 0.5 - 0.5 * cos(6.283185307179586 * (double)i / (double)BLOCK);
            re[i] = f < frames ? (float)(hann * (double)mono[f]) : 0.0f;
            im[i] = 0.0f;
        }
        fft(re, im, BLOCK);
        for (uint32_t k = 1; k < BLOCK / 2; k++) {
            const double p = (double)re[k] * (double)re[k] + (double)im[k] * (double)im[k];
            weighted += p * (double)k * (double)rate / (double)BLOCK;
            total += p;
        }
        if (at + BLOCK >= frames) break;
    }
    st->centroid_hz = total > 1e-12 ? (float)(weighted / total) : 0.0f;
    mem_free(mono);
}

/* A growing buffer of rendered frames. */
typedef struct {
    float *f;
    uint32_t frames, cap;
    int ch;
} take_buf;

static void render_into(sound *s, take_buf *t, uint32_t frames)
{
    if (t->frames + frames > t->cap) {
        t->cap = (t->frames + frames) * 2u;
        t->f = mem_realloc(t->f, mem_array_size(t->cap, (size_t)t->ch * sizeof(float)));
    }
    sound_render(s, t->f + (size_t)t->frames * (size_t)t->ch, frames);
    t->frames += frames;
}

/* Puts the listener in a scene with nothing playing, then lets the
 * mixer's state come to rest so one take never colours the next. */
static void settle(sound *s, const scene *sc, take_buf *scratch)
{
    sound_listener(s, (dvec3){0.0, 0.0, 0.0}, 0.0f, 0.0f, sc->underwater);
    sound_ambience(s, 0.0f, 0.0f);
    sound_fires(s, NULL, 0);
    sound_update(s, 0.0f);
    scratch->frames = 0;
    render_into(s, scratch, (uint32_t)(SETTLE_SECONDS * (float)SOUND_RATE));
}

static dvec3 source_of(const scene *sc)
{
    const double az = (double)sc->az * 3.141592653589793 / 180.0, el = (double)sc->el * 3.141592653589793 / 180.0;
    const double d = (double)sc->dist, h = d * cos(el);
    /* Ahead is -z and the left -x at yaw 0. */
    return (dvec3){-h * sin(az), d * sin(el), -h * cos(az)};
}

/* index.csv, built in memory so it can be written like the takes: through
 * save_write_file, which never follows a symlink or leaves the file
 * writable by others. */
typedef struct {
    char *p;
    size_t len, cap;
} text_buf;

__attribute__((format(printf, 2, 3))) static void text_add(text_buf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (b->len + (size_t)n + 1 > b->cap) {
        b->cap = (b->len + (size_t)n + 1) * 2;
        b->p = mem_realloc(b->p, b->cap);
    }
    va_start(ap, fmt);
    vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);
    va_end(ap);
    b->len += (size_t)n;
}

/* Writes one take and adds its line to the index. Returns 0, or -1. */
static int write_take(const char *dir, const char *output, const scene *sc, const char *name, const take_buf *t,
                      text_buf *index)
{
    char path[1024] = {0};
    if (snprintf(path, sizeof path, "%s/%s/%s/%s.wav", dir, output, sc->name, name) >= (int)sizeof path) return -1;
    uint8_t *wav = NULL;
    size_t len = audition_wav(t->f, t->ch, t->frames, SOUND_RATE, t->ch > 2, &wav);
    int r = save_write_file(path, wav, len);
    mem_free(wav);
    if (r != 0) return -1;
    audition_stats m = {0};
    audition_measure(t->f, t->ch, t->frames, SOUND_RATE, &m);
    text_add(index, "%s,%s,%s,%.3f,%.1f,%.1f,%.0f,%.1f\n", output, sc->name, name, (double)m.seconds, (double)m.peak_db,
             (double)m.lufs, (double)m.centroid_hz, (double)m.ild_db);
    return 0;
}

/* Plays one take and renders until it has finished, plus a short tail. */
static void render_take(sound *s, const scene *sc, int id, int mat, int var, take_buf *t)
{
    const dvec3 at = source_of(sc);
    sound_play_take(s, id, sc->at_head ? NULL : &at, mat, var, 1.0f);
    t->frames = 0;
    const uint32_t most = (uint32_t)(MAX_TAKE_SECONDS * (float)SOUND_RATE);
    int voices = 1, order = 0;
    float load = 0.0f;
    while (voices > 0 && t->frames < most) {
        render_into(s, t, BLOCK);
        sound_stats(s, &voices, &load, &order);
    }
    render_into(s, t, (uint32_t)(TAIL_SECONDS * (float)SOUND_RATE));
}

/* The ambience loops: wind and water all around, a fire at the source. */
static void render_loop(sound *s, const scene *sc, int which, take_buf *t)
{
    const dvec3 at = source_of(sc);
    sound_ambience(s, which == LOOP_WIND ? 1.0f : 0.0f, which == LOOP_WATER ? 1.0f : 0.0f);
    sound_fires(s, &at, which == LOOP_FIRE ? 1 : 0);
    sound_update(s, 0.0f);
    t->frames = 0;
    render_into(s, t, (uint32_t)(LOOP_SECONDS * (float)SOUND_RATE));
}

/* AmbiX has no head, so no dry scene: what plays inside the head is W. */
static int has_scene(int output, int si) { return !(OUTPUTS[output].output == AMBI_OUT_AMBIX && SCENES[si].at_head); }

static int ensure_dirs(const char *dir, unsigned outputs)
{
    if (save_ensure_dir(dir) != 0) return -1;
    char sub[1024] = {0};
    for (int o = 0; o < OUTPUT_COUNT; o++) {
        if (!(outputs & OUTPUTS[o].bit)) continue;
        if (snprintf(sub, sizeof sub, "%s/%s", dir, OUTPUTS[o].name) >= (int)sizeof sub) return -1;
        if (save_ensure_dir(sub) != 0) return -1;
        for (int i = 0; i < SCENE_COUNT; i++) {
            if (!has_scene(o, i)) continue;
            if (snprintf(sub, sizeof sub, "%s/%s/%s", dir, OUTPUTS[o].name, SCENES[i].name) >= (int)sizeof sub)
                return -1;
            if (save_ensure_dir(sub) != 0) return -1;
        }
    }
    return 0;
}

/* Whether a scene plays this take: every take in the dry scene, one a
 * sound elsewhere, only the stone step in a quick render. */
static int plays(const sound *s, const scene *sc, int quick, int id, int mat, int var)
{
    if (!sound_take_len(s, id, mat, var)) return 0;
    if (quick) return id == SND_STEP && mat == ONE_MATERIAL && var == 0;
    if (sc->every_take) return 1;
    return var == 0 && (!synth_has_materials(id) || mat == ONE_MATERIAL);
}

/* One output's scenes. Returns the files written, or -1. */
static int render_output(const char *dir, uint32_t seed, int o, int quick, text_buf *index)
{
    sound_config cfg = {SOUND_RATE, OUTPUTS[o].output, AMBI_MAX_ORDER, 48};
    sound *s = sound_create(seed, &cfg);
    sound_set_volumes(s, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f);
    /* Offline, the wall clock says nothing about real time: hold the load
     * at zero so a slow or busy machine never sheds voices or order and
     * every render of a seed is the same. */
    sound_debug_load(s, 0.0f);
    take_buf t = {0}, scratch = {0};
    t.ch = scratch.ch = sound_channels(s);
    int written = 0, failed = 0;
    for (int si = 0; si < SCENE_COUNT && !failed; si++) {
        const scene *sc = &SCENES[si];
        if (!has_scene(o, si)) continue;
        for (int id = 0; id < SND_COUNT && !failed; id++)
            for (int mat = 0; mat < MAT_COUNT && !failed; mat++)
                for (int var = 0; var < SYNTH_VARIANTS && !failed; var++) {
                    if (!plays(s, sc, quick, id, mat, var)) continue;
                    char name[96] = {0};
                    if (synth_has_materials(id))
                        snprintf(name, sizeof name, "%s-%s-%d", SOUND_NAMES[id], MATERIAL_NAMES[mat], var + 1);
                    else snprintf(name, sizeof name, "%s-%d", SOUND_NAMES[id], var + 1);
                    settle(s, sc, &scratch);
                    render_take(s, sc, id, mat, var, &t);
                    if (write_take(dir, OUTPUTS[o].name, sc, name, &t, index) != 0) failed = 1;
                    else written++;
                }
        for (int l = 0; l < LOOP_COUNT && !failed; l++) {
            if (quick && l != LOOP_FIRE) continue;
            settle(s, sc, &scratch);
            render_loop(s, sc, l, &t);
            if (write_take(dir, OUTPUTS[o].name, sc, LOOP_NAMES[l], &t, index) != 0) failed = 1;
            else written++;
        }
    }
    sound_destroy(s);
    mem_free(t.f);
    mem_free(scratch.f);
    return failed ? -1 : written;
}

int audition_render_some(const char *dir, uint32_t seed, const audition_opts *o)
{
    if (ensure_dirs(dir, o->outputs) != 0) {
        log_error("sound render: cannot make the folders in %s", dir);
        return -1;
    }
    char index_path[1024] = {0};
    if (snprintf(index_path, sizeof index_path, "%s/index.csv", dir) >= (int)sizeof index_path) return -1;
    text_buf index = {0};
    text_add(&index, "output,scene,take,seconds,peak_db,lufs,centroid_hz,ild_db\n");
    int written = 0, failed = 0;
    for (int out = 0; out < OUTPUT_COUNT && !failed; out++) {
        if (!(o->outputs & OUTPUTS[out].bit)) continue;
        int n = render_output(dir, seed, out, o->quick, &index);
        if (n < 0) failed = 1;
        else written += n;
    }
    if (!failed && save_write_file(index_path, index.p, index.len) != 0) failed = 1;
    mem_free(index.p);
    if (failed) {
        log_error("sound render: cannot write into %s", dir);
        return -1;
    }
    log_info("sound render: %d takes in %s (index.csv lists them)", written, dir);
    return written;
}

int audition_render(const char *dir, uint32_t seed)
{
    const audition_opts all = {AUDITION_ALL, 0};
    return audition_render_some(dir, seed, &all);
}
