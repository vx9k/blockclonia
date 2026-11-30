#include "sound.h"
#include "ambi.h"
#include "ambi_decode.h"
#include "mem.h"
#include "os.h"
#include "sound_synth.h"

#include <math.h>
#include <stdatomic.h>
#include <string.h>

/* The mixer.
 *
 * Two threads share this object. The game thread calls sound_play,
 * sound_listener and friends; they turn into fixed-size commands pushed
 * into a single-producer single-consumer ring (release on the head,
 * acquire on the read). The audio thread drains the ring at the start of
 * every sound_render and owns everything else: voices, the bus, the
 * decoder, the limiter. Nothing on the audio path locks, allocates or
 * makes a syscall except one monotonic clock read for the load figure.
 *
 * Per voice: a mono 16-bit clip read at a fractional position (32.32 fixed
 * point) with linear interpolation, which also varies the pitch of each
 * play. Its gains are recomputed every block from the listener (inverse
 * distance beyond a per-sound reference, faded out towards a maximum
 * range) and the source's direction from the head, as ambisonic gains,
 * ramped across the block so moving sounds never click. Sounds without a
 * position (the interface, the body's own) go to a head-locked stereo
 * pair instead, added after decoding, so they sit in the middle of the
 * head on every output. Loops are live voices: their level is a smoothed
 * parameter the game sets, eased on this thread. Under water everything
 * passes through a one-pole low pass. The decoded output has a peak
 * limiter (instant attack per block, 300 ms release) and a soft clip
 * above 0.9, so it never leaves [-1, 1]. */

#define RING 1024 /* commands; a frame posts ~15 */
#define BLOCK 128 /* frames mixed at a time: 2.7 ms at 48 kHz */
#define FIXED_ONE 4294967296.0
#define NEAR_HEAD 0.5f /* m: a source closer than this loses its direction, smoothly */
#define CENTRE 0.70710678f /* equal power on both sides */
#define MIN_VOICES 16

/* Load shedding. Above SHED_LOAD of real time for SHED_S the mixer cuts
 * its voice cap by a quarter (down to MIN_VOICES), then drops the order
 * one step; below RESTORE_LOAD for RESTORE_S it gives one step back,
 * order first. A step changes the cost by a quarter or more, so the gap
 * between the two thresholds, and the ten times longer wait to restore,
 * keep a load that hovers near one threshold from stepping back and
 * forth: a dropout every few seconds is worse than a steady lower order. */
#define SHED_LOAD 0.5f
#define RESTORE_LOAD 0.25f
#define SHED_S 1.0f
#define RESTORE_S 10.0f

typedef enum { CMD_PLAY, CMD_LISTENER, CMD_AMBIENCE, CMD_FIRE, CMD_FIRE_COUNT, CMD_VOLUMES } cmd_type;

typedef struct {
    uint8_t type, id, material, positional;
    /* pad fills the header to 8 bytes before the floats. */
    /* cppcheck-suppress unusedStructMember */
    uint8_t variant, index, underwater, pad;
    float a, b, c;          /* intensity/pitch, yaw/pitch, wind/water, volumes */
    double x, y, z;         /* world position */
} cmd;

typedef struct {
    const synth_clip *clip;  /* NULL: free */
    uint64_t pos, step;      /* 32.32 fixed point, in clip samples */
    float gain;              /* clip gain x intensity */
    float amp;               /* distance attenuation x gain, last block: for stealing */
    float g[AMBI_MAX_CH];    /* bus gains at the end of the last block; [0] for a head-locked voice */
    float ref, range;        /* m: full level within ref, silent beyond range */
    int positional;
    double x, y, z;
} voice;

typedef struct {
    const synth_clip *clip;
    uint64_t pos, step;
    float level, target;     /* 0..1, eased */
    float g[AMBI_MAX_CH];
    double x, y, z;          /* fires only */
} loop_voice;

struct sound {
    synth_bank bank;
    uint32_t rate;
    double step_base;       /* clip samples per output frame at pitch 1 */
    int max_order, nvoices; /* as configured */

    /* The command ring. */
    cmd ring[RING];
    _Atomic uint32_t head, tail;
    _Atomic uint32_t dropped;

    /* Game thread only. */
    uint32_t rng;
    double lx, ly, lz;
    float yaw, pitch;
    int underwater;
    float wind, water;
    dvec3 fires[SOUND_MAX_FIRES];
    int fire_count;
    float vol[3];           /* master, effects, ambient */
    float vol_ui, vol_body; /* applied to intensity in sound_play */
    int vol_dirty;

    /* Audio thread only (and sound_set_output while no device runs). */
    ambi_decoder *dec;
    int output, channels, order;
    int cap;                /* voices in use now, MIN_VOICES..nvoices */
    float load_s;           /* smoothed load */
    float over_s, under_s;  /* seconds above SHED_LOAD, below RESTORE_LOAD */
    voice v[SOUND_MAX_VOICES];
    loop_voice wind_v, water_v, fire_v[SOUND_MAX_FIRES];
    int fires_on;
    double alx, aly, alz;
    float ayaw, apitch;
    int aunder;
    float under;            /* 0..1 eased underwater blend */
    float avol[3];
    float lp[AMBI_MAX_CH + 2]; /* one-pole state: the bus, then the head-locked pair */
    float lp_coef;
    float limit;            /* limiter gain */
    float bus[AMBI_MAX_CH][BLOCK];
    float hl[2 * BLOCK];    /* head-locked left, right interleaved */
    float mono[BLOCK];
    float out[AMBI_MAX_CH * BLOCK];

    /* Published by the audio thread. */
    _Atomic int stat_voices, stat_order;
    _Atomic uint32_t stat_load; /* float bits */
    _Atomic uint32_t forced;    /* float bits from sound_debug_load; negative: measure */
};

/* ---------------------------------------------------------- game side */

static uint32_t next_rand(sound *s)
{
    s->rng ^= s->rng << 13;
    s->rng ^= s->rng >> 17;
    s->rng ^= s->rng << 5;
    return s->rng;
}

static void post(sound *s, const cmd *c)
{
    uint32_t head = atomic_load_explicit(&s->head, memory_order_relaxed);
    uint32_t tail = atomic_load_explicit(&s->tail, memory_order_acquire);
    if (head - tail >= RING) {
        atomic_fetch_add_explicit(&s->dropped, 1u, memory_order_relaxed);
        return; /* full: the newest command is dropped */
    }
    s->ring[head % RING] = *c;
    atomic_store_explicit(&s->head, head + 1u, memory_order_release);
}

sound *sound_create(uint32_t seed, const sound_config *cfg)
{
    sound *s = mem_calloc(1, sizeof *s);
    s->rate = cfg->rate ? cfg->rate : SOUND_RATE;
    s->max_order = cfg->order < 1 ? AMBI_MAX_ORDER : cfg->order > AMBI_MAX_ORDER ? AMBI_MAX_ORDER : cfg->order;
    s->order = s->max_order;
    s->nvoices = cfg->voices < 16                 ? (cfg->voices <= 0 ? 48 : 16)
                 : cfg->voices > SOUND_MAX_VOICES ? SOUND_MAX_VOICES
                                                  : cfg->voices;
    s->cap = s->nvoices;
    s->step_base = (double)SYNTH_RATE / (double)s->rate;
    sound_debug_load(s, -1.0f);
    s->rng = seed ? seed : 0x5A17u;
    synth_build(&s->bank, seed);
    s->vol[0] = s->vol[1] = s->vol[2] = 1.0f;
    s->vol_ui = s->vol_body = 1.0f;
    s->avol[0] = s->avol[1] = s->avol[2] = 1.0f;
    s->limit = 1.0f;
    s->lp_coef = 1.0f - expf(-6.2831853f * 700.0f / (float)s->rate); /* muffled below ~700 Hz */
    uint64_t step = (uint64_t)(s->step_base * FIXED_ONE);
    s->wind_v.clip = &s->bank.loop[LOOP_WIND];
    s->wind_v.step = step;
    s->water_v.clip = &s->bank.loop[LOOP_WATER];
    s->water_v.step = step;
    for (int i = 0; i < SOUND_MAX_FIRES; i++) {
        /* Different starting points so several fires do not crackle in step. */
        s->fire_v[i].clip = &s->bank.loop[LOOP_FIRE];
        s->fire_v[i].pos = ((uint64_t)s->bank.loop[LOOP_FIRE].len * (uint64_t)i / SOUND_MAX_FIRES) << 32;
        s->fire_v[i].step = step;
    }
    s->output = -1;
    sound_set_output(s, cfg->output);
    return s;
}

void sound_destroy(sound *s)
{
    if (!s) return;
    ambi_decoder_destroy(s->dec);
    synth_free(&s->bank);
    mem_free(s);
}

int sound_channels(const sound *s) { return s->channels; }

void sound_set_output(sound *s, int output)
{
    if (output < 0 || output >= AMBI_OUT_COUNT) output = AMBI_OUT_HEADPHONES;
    if (output == s->output) return;
    ambi_decoder_destroy(s->dec);
    s->dec = ambi_decoder_create((ambi_out)output, s->max_order, s->rate);
    ambi_decoder_set_order(s->dec, s->order);
    s->output = output;
    s->channels = ambi_decoder_channels(s->dec);
}

void sound_set_volumes(sound *s, float master, float effects, float ambient, float ui, float body)
{
    s->vol[0] = master;
    s->vol[1] = effects;
    s->vol[2] = ambient;
    s->vol_ui = ui;
    s->vol_body = body;
    s->vol_dirty = 1;
}

void sound_listener(sound *s, dvec3 pos, float yaw, float pitch, int underwater)
{
    s->lx = pos.x;
    s->ly = pos.y;
    s->lz = pos.z;
    s->yaw = yaw;
    s->pitch = pitch;
    s->underwater = underwater;
}

static void post_play(sound *s, int id, const dvec3 *pos, int material, int variant, float intensity, float pitch)
{
    cmd c = {0};
    memset(&c, 0, sizeof c);
    c.type = CMD_PLAY;
    c.id = (uint8_t)id;
    c.material = (uint8_t)material;
    c.variant = (uint8_t)variant;
    c.a = intensity > 2.0f ? 2.0f : intensity;
    c.b = pitch;
    if (pos) {
        c.positional = 1;
        c.x = pos->x;
        c.y = pos->y;
        c.z = pos->z;
    }
    post(s, &c);
}

void sound_play(sound *s, int id, const dvec3 *pos, uint8_t material, float intensity)
{
    /* Scaled here, on the game thread, so the mixer needs no new bus. */
    if (id >= SND_UI_CLICK && id <= SND_UI_CLOSE) intensity *= s->vol_ui;
    else if (id == SND_HEARTBEAT || id == SND_BREATH) intensity *= s->vol_body;
    if (id < 0 || id >= SND_COUNT || !(intensity > 0.0f)) return;
    uint32_t r = next_rand(s);
    float a = intensity > 2.0f ? 2.0f : intensity;
    /* +-6% pitch so repeats never sound identical; heavier hits lower. */
    float pitch = (0.94f + 0.12f * (float)((r >> 8) & 1023u) / 1023.0f) * (1.0f - 0.08f * (a > 1.0f ? a - 1.0f : 0.0f));
    post_play(s, id, pos, (int)synth_material_of(material), (int)(r % 3u), a, pitch);
}

void sound_play_take(sound *s, int id, const dvec3 *pos, int material, int variant, float intensity)
{
    if (!sound_take_len(s, id, material, variant) || !(intensity > 0.0f)) return;
    post_play(s, id, pos, material, variant, intensity, 1.0f);
}

uint32_t sound_take_len(const sound *s, int id, int material, int variant)
{
    if (id < 0 || id >= SND_COUNT || material < 0 || material >= MAT_COUNT || variant < 0 || variant >= SYNTH_VARIANTS)
        return 0;
    return s->bank.clip[id][material][variant].len;
}

void sound_ambience(sound *s, float wind, float water)
{
    s->wind = wind;
    s->water = water;
}

void sound_fires(sound *s, const dvec3 *pos, int n)
{
    n = n < 0 ? 0 : (n > SOUND_MAX_FIRES ? SOUND_MAX_FIRES : n);
    for (int i = 0; i < n; i++) s->fires[i] = pos[i];
    s->fire_count = n;
}

void sound_update(sound *s, float dt)
{
    (void)dt;
    cmd c = {0};
    memset(&c, 0, sizeof c);
    c.type = CMD_LISTENER;
    c.x = s->lx;
    c.y = s->ly;
    c.z = s->lz;
    c.a = s->yaw;
    c.b = s->pitch;
    c.underwater = (uint8_t)(s->underwater != 0);
    post(s, &c);
    c.type = CMD_AMBIENCE;
    c.a = s->wind;
    c.b = s->water;
    post(s, &c);
    for (int i = 0; i < s->fire_count; i++) {
        c.type = CMD_FIRE;
        c.index = (uint8_t)i;
        c.x = s->fires[i].x;
        c.y = s->fires[i].y;
        c.z = s->fires[i].z;
        post(s, &c);
    }
    c.type = CMD_FIRE_COUNT;
    c.index = (uint8_t)s->fire_count;
    post(s, &c);
    if (s->vol_dirty) {
        c.type = CMD_VOLUMES;
        c.a = s->vol[0];
        c.b = s->vol[1];
        c.c = s->vol[2];
        post(s, &c);
        s->vol_dirty = 0;
    }
}

void sound_stats(const sound *s, int *voices, float *load, int *order)
{
    *voices = atomic_load_explicit(&s->stat_voices, memory_order_relaxed);
    uint32_t bits = atomic_load_explicit(&s->stat_load, memory_order_relaxed);
    float f = 0.0f;
    memcpy(&f, &bits, sizeof f);
    *load = f;
    int o = atomic_load_explicit(&s->stat_order, memory_order_relaxed);
    *order = o ? o : s->order;
}

void sound_debug_load(sound *s, float load)
{
    uint32_t bits = 0;
    memcpy(&bits, &load, sizeof bits);
    atomic_store_explicit(&s->forced, bits, memory_order_relaxed);
}

/* ---------------------------------------------------------- audio side */

/* How far and loud each sound carries: full level within ref metres,
 * silent beyond range. Until propagation (S2) replaces it. */
static void reach_of(int id, float *ref, float *range)
{
    static const float REACH[SND_COUNT][2] = {
        [SND_STEP] = {1.5f, 18.0f},      [SND_SWIM] = {2.0f, 18.0f},        [SND_DIG] = {2.0f, 24.0f},
        [SND_PLACE] = {2.0f, 24.0f},     [SND_DROP] = {2.0f, 24.0f},        [SND_BREAK] = {3.0f, 32.0f},
        [SND_LAND] = {3.0f, 32.0f},      [SND_BUCKET_FILL] = {3.0f, 32.0f}, [SND_BUCKET_POUR] = {3.0f, 32.0f},
        [SND_FIRE_FEED] = {3.0f, 32.0f}, [SND_SHATTER] = {4.0f, 48.0f},     [SND_SPLASH] = {4.0f, 48.0f},
        [SND_THUD] = {6.0f, 72.0f},
    };
    const float *r = id >= 0 && id < SND_COUNT ? REACH[id] : NULL;
    *ref = r && r[1] > 0.0f ? r[0] : 3.0f;
    *range = r && r[1] > 0.0f ? r[1] : 32.0f;
}

/* Bus gains for a source at (x, y, z) heard by the current listener,
 * scaled by `level`; returns the distance attenuation. */
static float spatial(const sound *s, double x, double y, double z, float ref, float range, float level, float *g)
{
    float dx = (float)(x - s->alx), dy = (float)(y - s->aly), dz = (float)(z - s->alz);
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    float att = dist <= ref ? 1.0f : ref / dist;
    if (dist > range) att = 0.0f;
    else if (dist > 0.7f * range) att *= (range - dist) / (0.3f * range);
    /* Into the head's frame (ambi.h: +x ahead, +y left, +z up). Facing
     * yaw 0 is -Z with +X on the right, the camera's convention, and the
     * head tilts with the view's pitch. */
    float cy = cosf(s->ayaw), sy = sinf(s->ayaw), cp = cosf(s->apitch), sp = sinf(s->apitch);
    float ahead = dx * sy - dz * cy;
    float front = cp * ahead + sp * dy, up = cp * dy - sp * ahead, left = -(dx * cy + dz * sy);
    /* atan2 of two zeros is 0, so a source at the head stays finite. */
    ambi_encode(s->order, atan2f(left, front), atan2f(up, sqrtf(front * front + left * left)), g);
    /* Close to the head a source surrounds it rather than jumping from
     * side to side as it passes through. */
    float a = att * level, dir = a * dist / (dist + NEAR_HEAD);
    g[0] *= a;
    for (int c = 1; c < ambi_channels(s->order); c++) g[c] *= dir;
    return att;
}

/* Reads a mono clip, resampled, into out[0..frames). Returns 0 when a
 * one-shot ran out (the rest of out is then zero). */
static int read_clip(const synth_clip *clip, uint64_t *posp, uint64_t step, int loop, float *out, int frames)
{
    const int16_t *pcm = clip->pcm;
    const uint64_t len = clip->len;
    if (!pcm || len < 2) {
        memset(out, 0, sizeof(float) * (size_t)frames);
        return 0;
    }
    const float k = clip->gain / 32768.0f;
    uint64_t pos = *posp;
    int i = 0;
    while (i < frames) {
        /* Frames that can run without reaching the last sample: the hot
         * loop needs no bounds test. */
        uint64_t last = (len - 1u) << 32;
        int run = frames - i;
        if (pos < last) {
            /* pos + (can - 1) * step stays below last: idx + 1 < len. */
            uint64_t can = (last - pos - 1u) / step + 1u;
            if (can < (uint64_t)run) run = (int)can;
        } else {
            run = 0;
        }
        for (int j = 0; j < run; j++, i++) {
            uint32_t idx = (uint32_t)(pos >> 32);
            float frac = (float)(uint32_t)pos * (1.0f / 4294967296.0f);
            float a = (float)pcm[idx], b = (float)pcm[idx + 1];
            out[i] = (a + (b - a) * frac) * k;
            pos += step;
        }
        if (i >= frames) break;
        if (!loop) {
            memset(out + i, 0, sizeof(float) * (size_t)(frames - i));
            *posp = pos;
            return 0;
        }
        /* The last sample interpolates towards the first, then wraps. */
        uint32_t idx = (uint32_t)(pos >> 32);
        if (idx >= len) {
            pos -= len << 32;
            continue;
        }
        float frac = (float)(uint32_t)pos * (1.0f / 4294967296.0f);
        out[i] = ((float)pcm[idx] + ((float)pcm[0] - (float)pcm[idx]) * frac) * k;
        pos += step;
        i++;
        if ((pos >> 32) >= len) pos -= len << 32;
    }
    *posp = pos;
    return 1;
}

/* Adds x into the bus with gains ramping from g0 to g1 across the block. */
static void encode(sound *s, const float *x, int frames, const float *g0, const float *g1)
{
    const float inv = 1.0f / (float)frames;
    for (int c = 0; c < ambi_channels(s->order); c++) {
        float a = g0[c], d = (g1[c] - g0[c]) * inv;
        if (a == 0.0f && d == 0.0f) continue;
        float *b = s->bus[c];
        for (int i = 0; i < frames; i++) b[i] += x[i] * (a + d * (float)i);
    }
}

/* Adds x to the head-locked pair, its gain ramping from g0 to g1. */
static void centre(sound *s, const float *x, int frames, float g0, float g1)
{
    const float d = (g1 - g0) / (float)frames;
    for (int i = 0; i < frames; i++) {
        float y = x[i] * (g0 + d * (float)i) * CENTRE;
        s->hl[2 * i] += y;
        s->hl[2 * i + 1] += y;
    }
}

/* How loud a voice is now, to pick one to steal. */
static float loudness(const voice *v)
{
    float left = 1.0f - (float)(v->pos >> 32) / (float)(v->clip->len ? v->clip->len : 1u);
    return v->amp * (0.3f + 0.7f * left);
}

static void start_voice(sound *s, const cmd *c)
{
    float ref = 0.0f, range = 0.0f, audible = 1.0f, g[AMBI_MAX_CH] = {0};
    reach_of(c->id, &ref, &range);
    const float gain = c->a * s->avol[0] * s->avol[1];
    if (c->positional) audible = spatial(s, c->x, c->y, c->z, ref, range, gain, g);
    else g[0] = gain;
    const synth_clip *clip = synth_get(&s->bank, c->id, (synth_material)c->material, c->variant);
    if (!clip->len || audible * gain * clip->gain < 0.002f) return; /* too far to hear */
    voice *slot = NULL;
    float quietest = 1e9f;
    for (int i = 0; i < s->cap; i++) {
        voice *v = &s->v[i];
        if (!v->clip) {
            slot = v;
            break;
        }
        float l = loudness(v);
        if (l < quietest) {
            quietest = l;
            slot = v;
        }
    }
    /* All busy: take the quietest, but only for something louder. */
    if (!slot || (slot->clip && quietest >= audible * gain * 0.707f)) return;
    slot->clip = clip;
    slot->pos = 0;
    slot->step = (uint64_t)(s->step_base * (double)c->b * FIXED_ONE);
    slot->gain = c->a;
    slot->amp = audible * gain;
    slot->ref = ref;
    slot->range = range;
    slot->positional = c->positional;
    slot->x = c->x;
    slot->y = c->y;
    slot->z = c->z;
    /* Starts at its gains: the clip's own fade-in avoids a click. */
    memcpy(slot->g, g, sizeof g);
}

static void drain(sound *s)
{
    uint32_t tail = atomic_load_explicit(&s->tail, memory_order_relaxed);
    uint32_t head = atomic_load_explicit(&s->head, memory_order_acquire);
    for (; tail != head; tail++) {
        const cmd *c = &s->ring[tail % RING];
        switch (c->type) {
        case CMD_PLAY: start_voice(s, c); break;
        case CMD_LISTENER:
            s->alx = c->x;
            s->aly = c->y;
            s->alz = c->z;
            s->ayaw = c->a;
            s->apitch = c->b;
            s->aunder = c->underwater;
            break;
        case CMD_AMBIENCE:
            s->wind_v.target = c->a;
            s->water_v.target = c->b;
            break;
        case CMD_FIRE:
            if (c->index < SOUND_MAX_FIRES) {
                s->fire_v[c->index].x = c->x;
                s->fire_v[c->index].y = c->y;
                s->fire_v[c->index].z = c->z;
            }
            break;
        case CMD_FIRE_COUNT: s->fires_on = c->index; break;
        case CMD_VOLUMES:
            s->avol[0] = c->a;
            s->avol[1] = c->b;
            s->avol[2] = c->c;
            break;
        default: break;
        }
    }
    atomic_store_explicit(&s->tail, tail, memory_order_release);
}

/* One loop voice: its level eases to the target over ~0.3 s, and its
 * bus gains (at full level) are g. */
static void mix_loop(sound *s, loop_voice *lv, int frames, float block_s, const float *g)
{
    float from = lv->level, g1[AMBI_MAX_CH] = {0};
    lv->level += (lv->target - lv->level) * (1.0f - expf(-block_s / 0.3f));
    if (lv->target <= 0.0f && lv->level < 1e-6f) lv->level = 0.0f; /* faded out: exactly, no subnormals */
    for (int c = 0; c < AMBI_MAX_CH; c++) g1[c] = g[c] * lv->level;
    if (from < 1e-4f && lv->level < 1e-4f) {
        memcpy(lv->g, g1, sizeof g1);
        return; /* silent: skip the work */
    }
    read_clip(lv->clip, &lv->pos, lv->step, 1, s->mono, frames);
    encode(s, s->mono, frames, lv->g, g1);
    memcpy(lv->g, g1, sizeof g1);
}

static void mix_block(sound *s, float *out, int frames)
{
    memset(s->bus, 0, sizeof s->bus);
    memset(s->hl, 0, sizeof(float) * 2u * (size_t)frames);
    const float block_s = (float)frames / (float)s->rate;
    const float gfx = s->avol[0] * s->avol[1], gamb = s->avol[0] * s->avol[2];
    int active = 0;
    for (int i = 0; i < s->cap; i++) {
        voice *v = &s->v[i];
        if (!v->clip) continue;
        float g[AMBI_MAX_CH] = {0};
        int more = read_clip(v->clip, &v->pos, v->step, 0, s->mono, frames);
        if (v->positional) {
            v->amp = spatial(s, v->x, v->y, v->z, v->ref, v->range, v->gain * gfx, g) * v->gain * gfx;
            encode(s, s->mono, frames, v->g, g);
        } else {
            g[0] = v->gain * gfx;
            v->amp = g[0];
            centre(s, s->mono, frames, v->g[0], g[0]);
        }
        memcpy(v->g, g, sizeof g);
        if (!more) v->clip = NULL;
        else active++;
    }
    /* Ambience: wind and water all around (W alone), fires where they are. */
    const float omni[AMBI_MAX_CH] = {gamb};
    mix_loop(s, &s->wind_v, frames, block_s, omni);
    mix_loop(s, &s->water_v, frames, block_s, omni);
    for (int i = 0; i < SOUND_MAX_FIRES; i++) {
        loop_voice *f = &s->fire_v[i];
        float g[AMBI_MAX_CH] = {0};
        f->target = i < s->fires_on ? 1.0f : 0.0f;
        spatial(s, f->x, f->y, f->z, 1.5f, 20.0f, gamb, g);
        mix_loop(s, f, frames, block_s, g);
    }
    atomic_store_explicit(&s->stat_voices, active, memory_order_relaxed);

    /* Under water: everything through a low pass, blended in over 0.2 s. */
    s->under += ((float)s->aunder - s->under) * (1.0f - expf(-block_s / 0.2f));
    if (s->under < 1e-4f && !s->aunder) s->under = 0.0f;
    if (s->under > 0.0f) {
        const float a = s->lp_coef, wet = s->under, dry = 1.0f - wet;
        const int nc = ambi_channels(s->order);
        for (int c = 0; c < nc + 2; c++) {
            float *x = c < nc ? s->bus[c] : s->hl + (c - nc);
            int stride = c < nc ? 1 : 2;
            float *st = &s->lp[c < nc ? c : AMBI_MAX_CH + c - nc];
            for (int i = 0; i < frames; i++) {
                float v = x[i * stride];
                *st += a * (v - *st);
                x[i * stride] = dry * v + wet * *st;
            }
            if (fabsf(*st) < 1e-15f) *st = 0.0f; /* no denormals in a silent tail */
        }
    }

    float *bus[AMBI_MAX_CH] = {0};
    for (int c = 0; c < AMBI_MAX_CH; c++) bus[c] = s->bus[c];
    ambi_decode(s->dec, bus, frames, s->out);
    const int ch = s->channels;
    for (int i = 0; i < frames; i++) {
        if (s->output == AMBI_OUT_AMBIX) { /* no head in an AmbiX file: an omni source */
            s->out[i * ch] += (s->hl[2 * i] + s->hl[2 * i + 1]) * CENTRE;
        } else {
            s->out[i * ch] += s->hl[2 * i];
            s->out[i * ch + 1] += s->hl[2 * i + 1];
        }
    }
    float peak = 0.0f;
    for (int i = 0; i < frames * ch; i++) peak = fmaxf(peak, fabsf(s->out[i]));

    /* Limiter: drop at once to keep the peak under 0.95, recover slowly;
     * the gain ramps across the block, and a soft clip catches the rest. */
    float target = peak * s->limit > 0.95f ? 0.95f / peak
                                           : s->limit + (1.0f - s->limit) * (1.0f - expf(-block_s / 0.3f));
    float dg = (target - s->limit) / (float)frames;
    for (int i = 0; i < frames; i++) {
        float g = s->limit + dg * (float)i;
        for (int c = 0; c < ch; c++) {
            float x = s->out[i * ch + c] * g, m = fabsf(x);
            if (m > 0.9f) x = copysignf(0.9f + 0.1f * tanhf((m - 0.9f) / 0.1f), x);
            out[i * ch + c] = x;
        }
    }
    s->limit = target;
}

/* Cuts the voice cap to `cap`, silencing the quietest voices first, and
 * packs the survivors below it. */
static void shed_voices(sound *s, int cap)
{
    int busy = 0;
    for (int i = 0; i < s->cap; i++) busy += s->v[i].clip != NULL;
    for (; busy > cap; busy--) {
        voice *q = NULL;
        for (int i = 0; i < s->cap; i++)
            if (s->v[i].clip && (!q || loudness(&s->v[i]) < loudness(q))) q = &s->v[i];
        if (!q) break;
        q->clip = NULL;
    }
    int j = 0;
    for (int i = 0; i < s->cap; i++)
        if (s->v[i].clip) s->v[j++] = s->v[i];
    for (; j < s->cap; j++) s->v[j].clip = NULL;
    s->cap = cap;
}

static void set_order(sound *s, int order)
{
    /* Gains above the new order start from zero if it comes back. */
    for (int i = 0; i < SOUND_MAX_VOICES; i++)
        for (int c = ambi_channels(order); c < AMBI_MAX_CH; c++) s->v[i].g[c] = 0.0f;
    for (int i = 0; i < SOUND_MAX_FIRES; i++)
        for (int c = ambi_channels(order); c < AMBI_MAX_CH; c++) s->fire_v[i].g[c] = 0.0f;
    s->order = order;
    ambi_decoder_set_order(s->dec, order);
}

static void degrade(sound *s, float load, float seconds)
{
    if (load > SHED_LOAD) {
        s->under_s = 0.0f;
        s->over_s += seconds;
        if (s->over_s < SHED_S) return;
        s->over_s = 0.0f;
        if (s->cap > MIN_VOICES) shed_voices(s, s->cap * 3 / 4 < MIN_VOICES ? MIN_VOICES : s->cap * 3 / 4);
        else if (s->order > 1) set_order(s, s->order - 1);
    } else if (load < RESTORE_LOAD) {
        s->over_s = 0.0f;
        s->under_s += seconds;
        if (s->under_s < RESTORE_S) return;
        s->under_s = 0.0f;
        if (s->order < s->max_order) set_order(s, s->order + 1);
        else if (s->cap < s->nvoices) s->cap = s->cap * 4 / 3 + 1 > s->nvoices ? s->nvoices : s->cap * 4 / 3 + 1;
    } else {
        s->over_s = s->under_s = 0.0f;
    }
}

void sound_render(void *user, float *out, uint32_t frames)
{
    sound *s = user;
    double t0 = os_now();
    drain(s);
    int ch = s->channels;
    for (uint32_t done = 0; done < frames;) {
        int n = frames - done < BLOCK ? (int)(frames - done) : BLOCK;
        mix_block(s, out + (size_t)done * (size_t)ch, n);
        done += (uint32_t)n;
    }
    /* The mixer's share of real time, smoothed, unless a test sets it. */
    float load = frames ? (float)((os_now() - t0) * (double)s->rate / (double)frames) : 0.0f;
    uint32_t bits = atomic_load_explicit(&s->forced, memory_order_relaxed);
    float forced = 0.0f;
    memcpy(&forced, &bits, sizeof forced);
    s->load_s = forced >= 0.0f ? forced : s->load_s + (load - s->load_s) * 0.05f;
    degrade(s, s->load_s, (float)frames / (float)s->rate);
    memcpy(&bits, &s->load_s, sizeof bits);
    atomic_store_explicit(&s->stat_load, bits, memory_order_relaxed);
    atomic_store_explicit(&s->stat_order, s->order, memory_order_relaxed);
}
