/* The listening tool (audition.c) and the exact takes it plays through the
 * mixer (sound_play_take): WAV encoding, the measurements, and renders
 * into temporary directories. */
#include "ambi_decode.h"
#include "audition.h"
#include "mem.h"
#include "save.h"
#include "sound.h"
#include "sound_synth.h"
#include "test_util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t le16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }

static int16_t sample_at(const uint8_t *wav, uint32_t i)
{
    return (int16_t)(uint16_t)(wav[44 + 2 * i] | wav[45 + 2 * i] << 8);
}

static sound *mixer(uint32_t seed, int output)
{
    sound_config cfg = {SOUND_RATE, output, 3, 48};
    return sound_create(seed, &cfg);
}

static void test_wav(void)
{
    const float in[6] = {0.0f, 1.0f, -1.0f, 0.5f, 3.0f, -7.0f};
    uint8_t *w = NULL;
    size_t len = audition_wav(in, 2, 3, 48000, 0, &w);
    CHECK(len == 44 + 12);
    CHECK(memcmp(w, "RIFF", 4) == 0 && memcmp(w + 8, "WAVEfmt ", 8) == 0 && memcmp(w + 36, "data", 4) == 0);
    CHECK(le32(w + 4) == len - 8);
    CHECK(le32(w + 16) == 16 && (le32(w + 20) & 0xffffu) == 1 && le32(w + 20) >> 16 == 2); /* PCM, stereo */
    CHECK(le32(w + 24) == 48000 && le32(w + 28) == 48000 * 4);
    CHECK((le32(w + 32) & 0xffffu) == 4 && le32(w + 32) >> 16 == 16); /* 4-byte frames of 16 bits */
    CHECK(le32(w + 40) == 12);
    CHECK(sample_at(w, 0) == 0 && sample_at(w, 1) == 32767 && sample_at(w, 2) == -32767);
    CHECK(sample_at(w, 3) == 16384 || sample_at(w, 3) == 16383);
    CHECK(sample_at(w, 4) == 32767 && sample_at(w, 5) == -32767); /* out of range clamps */
    mem_free(w);
    /* Mono: one 2-byte sample a frame. */
    len = audition_wav(in, 1, 6, 24000, 0, &w);
    CHECK(len == 44 + 12 && le16(w + 22) == 1 && le32(w + 28) == 24000 * 2 && le16(w + 32) == 2);
    mem_free(w);
}

/* AmbiX: WAVE_FORMAT_EXTENSIBLE with IEEE float samples, unclamped. */
static void test_wav_float(void)
{
    float in[32] = {0};
    for (int i = 0; i < 32; i++) in[i] = (float)i * 0.25f - 2.0f;
    uint8_t *w = NULL;
    size_t len = audition_wav(in, 16, 2, 48000, 1, &w);
    CHECK(len == 80 + 128);
    CHECK(memcmp(w, "RIFF", 4) == 0 && le32(w + 4) == len - 8 && memcmp(w + 8, "WAVEfmt ", 8) == 0);
    CHECK(le32(w + 16) == 40 && le16(w + 20) == 0xFFFE && le16(w + 22) == 16);
    CHECK(le32(w + 24) == 48000 && le32(w + 28) == 48000 * 64 && le16(w + 32) == 64 && le16(w + 34) == 32);
    CHECK(le16(w + 36) == 22 && le16(w + 38) == 32 && le32(w + 40) == 0); /* valid bits, no speaker mask */
    CHECK(le16(w + 44) == 3);                                             /* KSDATAFORMAT_SUBTYPE_IEEE_FLOAT */
    CHECK(memcmp(w + 60, "fact", 4) == 0 && le32(w + 64) == 4 && le32(w + 68) == 2);
    CHECK(memcmp(w + 72, "data", 4) == 0 && le32(w + 76) == 128);
    float back[32] = {0};
    memcpy(back, w + 80, sizeof back);
    int same = 1;
    for (int i = 0; i < 32; i++) same &= back[i] == in[i];
    CHECK(same);
    mem_free(w);
}

static void test_measure(void)
{
    enum { N = 48000 };
    float *buf = mem_alloc(sizeof(float) * 2 * N);
    for (int i = 0; i < N; i++) buf[2 * i] = buf[2 * i + 1] = 0.5f * sinf(6.2831853f * 1000.0f * (float)i / 48000.0f);
    audition_stats st = {0};
    audition_measure(buf, 2, N, 48000, &st);
    CHECK(fabsf(st.seconds - 1.0f) < 1e-6f);
    CHECK(fabsf(st.peak_db - -6.02f) < 0.1f);
    CHECK(fabsf(st.rms_db - -9.03f) < 0.1f); /* a sine's RMS is 3 dB under its peak */
    CHECK(fabsf(st.centroid_hz - 1000.0f) < 50.0f);
    /* BS.1770 sums the two channels' power: a 1 kHz sine at -9.03 dB RMS
     * in each reads -9.03 + 3.01 - 0.69 + ~0.69 (K-weighting at 1 kHz). */
    CHECK(fabsf(st.lufs - -6.02f) < 0.3f && fabsf(st.ild_db) < 0.01f);
    for (int i = 0; i < N; i++) buf[2 * i] = buf[2 * i + 1] = 0.5f * sinf(6.2831853f * 4000.0f * (float)i / 48000.0f);
    audition_measure(buf, 2, N, 48000, &st);
    CHECK(fabsf(st.centroid_hz - 4000.0f) < 100.0f);
    memset(buf, 0, sizeof(float) * 2 * N);
    audition_measure(buf, 2, N, 48000, &st);
    CHECK(st.peak_db == AUDITION_SILENT_DB && st.rms_db == AUDITION_SILENT_DB && st.centroid_hz == 0.0f);
    CHECK(st.lufs == AUDITION_SILENT_DB && st.ild_db == 0.0f);
    audition_measure(buf, 2, 0, 48000, &st); /* empty: no crash, all silent */
    CHECK(st.seconds == 0.0f && st.rms_db == AUDITION_SILENT_DB);

    /* One channel only: the peak is that channel's, the RMS is of the
     * mono mix (half the amplitude, 6 dB down), and the level difference
     * is as large as it reports. */
    for (int i = 0; i < N; i++) buf[2 * i] = 0.5f * sinf(6.2831853f * 1000.0f * (float)i / 48000.0f);
    audition_measure(buf, 2, N, 48000, &st);
    CHECK(fabsf(st.peak_db - -6.02f) < 0.1f);
    CHECK(fabsf(st.rms_db - -15.05f) < 0.1f);
    CHECK(fabsf(st.centroid_hz - 1000.0f) < 50.0f);
    CHECK(st.ild_db >= 60.0f);
    for (int i = 0; i < N; i++) buf[2 * i + 1] = 0.25f * sinf(6.2831853f * 1000.0f * (float)i / 48000.0f);
    audition_measure(buf, 2, N, 48000, &st);
    CHECK(fabsf(st.ild_db - 6.02f) < 0.05f); /* left twice the right's amplitude */

    /* Shorter than one analysis block: zero-padded, still measured. */
    audition_measure(buf, 2, 300, 48000, &st);
    CHECK(fabsf(st.seconds - 0.00625f) < 1e-6f);
    CHECK(st.centroid_hz > 500.0f && st.centroid_hz < 2500.0f);

    /* Two tones of equal power: the centroid sits between them. */
    for (int i = 0; i < N; i++) {
        const float t = (float)i / 48000.0f;
        buf[2 * i] = buf[2 * i + 1] = 0.25f * (sinf(6.2831853f * 500.0f * t) + sinf(6.2831853f * 3500.0f * t));
    }
    audition_measure(buf, 2, N, 48000, &st);
    CHECK(fabsf(st.centroid_hz - 2000.0f) < 100.0f);

    /* Another rate, and mono: the same tone measures the same frequency. */
    for (int i = 0; i < N; i++) buf[i] = 0.5f * sinf(6.2831853f * 1000.0f * (float)i / 24000.0f);
    audition_measure(buf, 1, N, 24000, &st);
    CHECK(fabsf(st.seconds - 2.0f) < 1e-6f && fabsf(st.rms_db - -9.03f) < 0.1f);
    CHECK(fabsf(st.centroid_hz - 1000.0f) < 50.0f);
    mem_free(buf);

    /* AmbiX: W (the first channel) stands for the whole field. */
    float *amb = mem_alloc(sizeof(float) * 16 * 4800);
    memset(amb, 0, sizeof(float) * 16 * 4800);
    for (int i = 0; i < 4800; i++) {
        amb[16 * i] = 0.5f * sinf(6.2831853f * 1000.0f * (float)i / 48000.0f);
        amb[16 * i + 1] = 0.9f; /* a directional channel, ignored by the level */
    }
    audition_measure(amb, 16, 4800, 48000, &st);
    CHECK(fabsf(st.rms_db - -9.03f) < 0.1f && fabsf(st.peak_db - -0.92f) < 0.1f && st.ild_db == 0.0f);
    mem_free(amb);
}

static void test_take_len(void)
{
    sound *s = mixer(7, AMBI_OUT_STEREO);
    CHECK(sound_take_len(s, SND_STEP, MAT_STONE, 0) > 0);
    CHECK(sound_take_len(s, SND_STEP, MAT_STONE, 2) > 0); /* steps have three takes */
    CHECK(sound_take_len(s, SND_UI_CLICK, MAT_GENERIC, 0) > 0);
    CHECK(sound_take_len(s, SND_UI_CLICK, MAT_GENERIC, 1) == 0); /* one take only */
    CHECK(sound_take_len(s, -1, MAT_STONE, 0) == 0 && sound_take_len(s, SND_COUNT, MAT_STONE, 0) == 0);
    CHECK(sound_take_len(s, SND_STEP, -1, 0) == 0 && sound_take_len(s, SND_STEP, MAT_COUNT, 0) == 0);
    CHECK(sound_take_len(s, SND_STEP, MAT_STONE, -1) == 0 &&
          sound_take_len(s, SND_STEP, MAT_STONE, SYNTH_VARIANTS) == 0);
    sound_destroy(s);
}

static int same_samples(const float *a, const float *b, int n)
{
    for (int i = 0; i < n; i++)
        if (a[i] != b[i]) return 0;
    return 1;
}

/* One take through a fresh stereo mixer: its stats, and the samples in buf. */
static void play_one(int id, int mat, int var, const dvec3 *pos, int underwater, float *buf, int frames,
                     audition_stats *st)
{
    sound *s = mixer(7, AMBI_OUT_STEREO);
    sound_listener(s, (dvec3){0.0, 0.0, 0.0}, 0.0f, 0.0f, underwater);
    sound_update(s, 0.0f);
    sound_render(s, buf, 9600); /* the underwater blend settles */
    sound_play_take(s, id, pos, mat, var, 1.0f);
    sound_render(s, buf, (uint32_t)frames);
    audition_measure(buf, 2, (uint32_t)frames, SOUND_RATE, st);
    sound_destroy(s);
}

static void test_play_take(void)
{
    enum { N = 24000 };
    float *a = mem_alloc(sizeof(float) * 2 * N), *b = mem_alloc(sizeof(float) * 2 * N);
    audition_stats near = {0}, far = {0}, under = {0}, again = {0};
    const dvec3 at2 = {0.0, 0.0, -2.0}, at16 = {0.0, 0.0, -16.0};
    play_one(SND_BREAK, MAT_STONE, 0, &at2, 0, a, N, &near);
    play_one(SND_BREAK, MAT_STONE, 0, &at2, 0, b, N, &again);
    CHECK(near.rms_db > -40.0f);
    CHECK(same_samples(a, b, 2 * N)); /* the same take, sample for sample */
    play_one(SND_BREAK, MAT_STONE, 0, &at16, 0, b, N, &far);
    CHECK(far.rms_db < near.rms_db - 6.0f);
    play_one(SND_BREAK, MAT_STONE, 0, &at2, 1, b, N, &under);
    CHECK(under.centroid_hz < near.centroid_hz * 0.8f);
    /* A take with no clip of its own plays nothing, where sound_play
     * would fall back to another one. */
    audition_stats none = {0};
    play_one(SND_UI_CLICK, MAT_GENERIC, 1, NULL, 0, b, N, &none);
    CHECK(none.peak_db == AUDITION_SILENT_DB);
    play_one(SND_COUNT, MAT_GENERIC, 0, NULL, 0, b, N, &none);
    CHECK(none.peak_db == AUDITION_SILENT_DB);

    /* At the head (no position) it is centred: both channels the same. */
    audition_stats head = {0};
    play_one(SND_UI_CLICK, MAT_GENERIC, 0, NULL, 0, a, N, &head);
    CHECK(head.rms_db > -60.0f);
    int same = 1;
    for (int i = 0; i < N; i++) same &= a[2 * i] == a[2 * i + 1];
    CHECK(same);

    /* Intensity scales the take, and stops at 2 as in sound_play. */
    audition_stats loud = {0}, louder = {0};
    sound *s = mixer(7, AMBI_OUT_STEREO);
    sound_play_take(s, SND_BREAK, &at16, MAT_STONE, 0, 0.0f); /* nothing to play */
    sound_render(s, a, 4800);
    audition_measure(a, 2, 4800, SOUND_RATE, &none);
    CHECK(none.peak_db == AUDITION_SILENT_DB);
    sound_play_take(s, SND_BREAK, &at16, MAT_STONE, 0, 2.0f);
    sound_render(s, a, N);
    audition_measure(a, 2, N, SOUND_RATE, &loud);
    sound_destroy(s);
    s = mixer(7, AMBI_OUT_STEREO);
    sound_play_take(s, SND_BREAK, &at16, MAT_STONE, 0, 50.0f);
    sound_render(s, b, N);
    audition_measure(b, 2, N, SOUND_RATE, &louder);
    sound_destroy(s);
    CHECK(loud.rms_db > far.rms_db + 5.0f);
    CHECK(same_samples(a, b, 2 * N));
    mem_free(a);
    mem_free(b);
}

/* ---------------------------------------------------------- renders */

static const char *const OUTPUTS[] = {"binaural", "stereo", "ambix"};
static const char *const SCENES[] = {"dry", "front", "left", "behind", "above", "far", "distant", "underwater"};
#define NSCENES 8

/* One line of index.csv. */
typedef struct {
    char output[16], scene[16], take[64];
    audition_stats st;
} index_row;

#define MAX_ROWS 1024
static index_row g_rows[MAX_ROWS];

/* Reads a comma-ended field into out; returns the text after the comma,
 * or NULL. */
static const char *field(const char *p, char *out, size_t cap)
{
    const char *comma = p ? strchr(p, ',') : NULL;
    if (!comma || (size_t)(comma - p) >= cap) return NULL;
    memcpy(out, p, (size_t)(comma - p));
    out[comma - p] = '\0';
    return comma + 1;
}

/* Parses the five numbers after the names; returns 1 if all are there. */
static int numbers(const char *p, audition_stats *st)
{
    float *dst[5] = {&st->seconds, &st->peak_db, &st->lufs, &st->centroid_hz, &st->ild_db};
    for (int i = 0; i < 5; i++) {
        char *end = NULL;
        *dst[i] = strtof(p, &end);
        if (end == p || *end != (i < 4 ? ',' : '\n')) return 0;
        p = end + 1;
    }
    return 1;
}

#define INDEX_HEADER "output,scene,take,seconds,peak_db,lufs,centroid_hz,ild_db\n"

/* Reads index.csv into g_rows: the number of takes, or -1 if malformed. */
static int read_index(const char *dir)
{
    char path[512] = {0};
    snprintf(path, sizeof path, "%s/index.csv", dir);
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    char line[256] = {0};
    int n = 0;
    if (!fgets(line, sizeof line, f) || strcmp(line, INDEX_HEADER) != 0) n = -1;
    while (n >= 0 && n < MAX_ROWS && fgets(line, sizeof line, f)) {
        index_row *r = &g_rows[n];
        const char *rest = field(field(field(line, r->output, sizeof r->output), r->scene, sizeof r->scene), r->take,
                                 sizeof r->take);
        if (!rest || !numbers(rest, &r->st)) {
            n = -1;
            break;
        }
        n++;
    }
    if (fclose(f) != 0) n = -1;
    return n;
}

static const index_row *find_row(int n, const char *output, const char *scene, const char *take)
{
    for (int i = 0; i < n; i++)
        if (!strcmp(g_rows[i].output, output) && !strcmp(g_rows[i].scene, scene) && !strcmp(g_rows[i].take, take))
            return &g_rows[i];
    return NULL;
}

#define WAV_CAP (32u << 20)

/* A written file into buf; its length, or -1. */
static long read_take(const char *dir, const char *output, const char *scene, const char *take, uint8_t *buf)
{
    char path[512] = {0};
    snprintf(path, sizeof path, "%s/%s/%s/%s.wav", dir, output, scene, take);
    return save_read_file(path, buf, WAV_CAP);
}

/* Left and right energy of a written 16-bit stereo WAV. Returns 0 if
 * unreadable. */
static int wav_energy(const char *dir, const char *scene, const char *take, double *el, double *er)
{
    uint8_t *w = mem_alloc(WAV_CAP);
    long len = read_take(dir, "stereo", scene, take, w);
    *el = *er = 0.0;
    int ok = len > 44 && le32(w + 40) == (uint32_t)len - 44u;
    for (uint32_t i = 0; ok && i < le32(w + 40) / 4u; i++) {
        double l = (double)sample_at(w, 2 * i), r = (double)sample_at(w, 2 * i + 1);
        *el += l * l;
        *er += r * r;
    }
    mem_free(w);
    return ok;
}

static void remove_render(const char *dir, int n)
{
    char path[512] = {0};
    for (int i = 0; i < n; i++) {
        snprintf(path, sizeof path, "%s/%s/%s/%s.wav", dir, g_rows[i].output, g_rows[i].scene, g_rows[i].take);
        tmp_remove(path);
    }
    for (int o = 0; o < 3; o++) {
        for (int s = 0; s < NSCENES; s++) {
            snprintf(path, sizeof path, "%s/%s/%s", dir, OUTPUTS[o], SCENES[s]);
            tmp_remove(path);
        }
        snprintf(path, sizeof path, "%s/%s", dir, OUTPUTS[o]);
        tmp_remove(path);
    }
    snprintf(path, sizeof path, "%s/index.csv", dir);
    tmp_remove(path);
    tmp_remove(dir);
}

static const audition_opts QUICK = {AUDITION_ALL, 1};

/* The quick render writes the stone step and the fire loop in every scene
 * of every output, AmbiX all but dry (no head, no dry sound), and one
 * index row for each file. */
static void test_audition_layout(void)
{
    char a[256] = {0};
    if (!tmp_dir_make(a, sizeof a, "mc_audition_")) {
        CHECK(0);
        return;
    }
    const int want = 2 * (NSCENES + NSCENES + NSCENES - 1);
    CHECK(audition_render_some(a, 1337, &QUICK) == want);
    int n = read_index(a);
    CHECK(n == want);
    uint8_t *w = mem_alloc(WAV_CAP);
    int found = 0;
    for (int o = 0; o < 3; o++)
        for (int s = 0; s < NSCENES; s++) {
            const char *const takes[] = {"step-stone-1", "loop-fire"};
            for (int t = 0; t < 2; t++) {
                long len = read_take(a, OUTPUTS[o], SCENES[s], takes[t], w);
                int listed = find_row(n, OUTPUTS[o], SCENES[s], takes[t]) != NULL;
                if (o == 2 && s == 0) CHECK(len < 0 && !listed);
                else found += len > 44 && listed;
            }
        }
    CHECK(found == want);
    mem_free(w);
    remove_render(a, n);
}

/* AmbiX files are 16 channels of 32-bit float in WAVE_FORMAT_EXTENSIBLE. */
static void test_audition_ambix_header(void)
{
    char a[256] = {0};
    if (!tmp_dir_make(a, sizeof a, "mc_audition_")) {
        CHECK(0);
        return;
    }
    audition_opts o = {AUDITION_AMBIX, 1};
    CHECK(audition_render_some(a, 1337, &o) == 2 * (NSCENES - 1));
    int n = read_index(a);
    uint8_t *w = mem_alloc(WAV_CAP);
    long len = read_take(a, "ambix", "front", "step-stone-1", w);
    CHECK(len > 80 && le16(w + 20) == 0xFFFE && le16(w + 22) == 16 && le16(w + 34) == 32 && le16(w + 44) == 3);
    CHECK(le32(w + 76) == (uint32_t)len - 80u && le32(w + 68) * 64u == le32(w + 76));
    mem_free(w);
    remove_render(a, n);
}

/* Heard binaurally from 90 degrees left, the stone step is louder in the
 * left ear. */
static void test_audition_left_scene(void)
{
    char a[256] = {0};
    if (!tmp_dir_make(a, sizeof a, "mc_audition_")) {
        CHECK(0);
        return;
    }
    audition_opts o = {AUDITION_BINAURAL, 1};
    CHECK(audition_render_some(a, 1337, &o) == 2 * NSCENES);
    int n = read_index(a);
    const index_row *left = find_row(n, "binaural", "left", "step-stone-1");
    const index_row *front = find_row(n, "binaural", "front", "step-stone-1");
    CHECK(left && left->st.ild_db > 3.0f);
    CHECK(front && fabsf(front->st.ild_db) < 1.0f);
    remove_render(a, n);
}

/* Two renders with one seed are the same, byte for byte. */
static void test_audition_deterministic(void)
{
    char a[256] = {0}, b[256] = {0};
    if (!tmp_dir_make(a, sizeof a, "mc_audition_") || !tmp_dir_make(b, sizeof b, "mc_audition_")) {
        CHECK(0);
        return;
    }
    CHECK(audition_render_some(a, 99, &QUICK) > 0);
    CHECK(audition_render_some(b, 99, &QUICK) > 0);
    int n = read_index(a);
    uint8_t *wa = mem_alloc(WAV_CAP), *wb = mem_alloc(WAV_CAP);
    int same = n > 0;
    for (int i = 0; i < n; i++) {
        long la = read_take(a, g_rows[i].output, g_rows[i].scene, g_rows[i].take, wa);
        long lb = read_take(b, g_rows[i].output, g_rows[i].scene, g_rows[i].take, wb);
        same &= la > 0 && la == lb && memcmp(wa, wb, (size_t)la) == 0;
    }
    CHECK(same);
    char pa[300] = {0}, pb[300] = {0};
    snprintf(pa, sizeof pa, "%s/index.csv", a);
    snprintf(pb, sizeof pb, "%s/index.csv", b);
    long la = save_read_file(pa, wa, WAV_CAP), lb = save_read_file(pb, wb, WAV_CAP);
    CHECK(la > 0 && la == lb && memcmp(wa, wb, (size_t)la) == 0);
    mem_free(wa);
    mem_free(wb);
    remove_render(a, n);
    remove_render(b, n);
}

/* index.csv is written like the takes: a symlink planted where it goes is
 * replaced, not followed, and the file is never left writable by others,
 * whatever the umask. */
static void test_audition_index_safe(void)
{
    char a[256] = {0}, victim[300] = {0}, idx[300] = {0};
    if (!tmp_dir_make(a, sizeof a, "mc_audition_")) {
        CHECK(0);
        return;
    }
    snprintf(victim, sizeof victim, "%s/victim", a);
    snprintf(idx, sizeof idx, "%s/index.csv", a);
    CHECK(save_write_file(victim, "keep", 4) == 0);
    CHECK(tmp_symlink(victim, idx) == 1);
    const mode_t was = umask(0);
    const int n = audition_render_some(a, 7, &QUICK);
    umask(was);
    CHECK(n > 0);
    char buf[8] = {0};
    CHECK(save_read_file(victim, buf, sizeof buf) == 4 && memcmp(buf, "keep", 4) == 0);
    struct stat st = {0};
    CHECK(lstat(idx, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & (S_IWGRP | S_IWOTH)) == 0);
    CHECK(read_index(a) == n);
    tmp_remove(victim);
    remove_render(a, n);
}

/* The takes a full stereo render writes: every take dry, plus one take a
 * sound and the three loops in each of the other seven scenes. */
static int expected_stereo(void)
{
    sound *s = mixer(1337, AMBI_OUT_STEREO);
    int all = 0;
    for (int id = 0; id < SND_COUNT; id++)
        for (int mat = 0; mat < MAT_COUNT; mat++)
            for (int var = 0; var < SYNTH_VARIANTS; var++) all += sound_take_len(s, id, mat, var) > 0;
    sound_destroy(s);
    return all + (int)LOOP_COUNT + (NSCENES - 1) * ((int)SND_COUNT + (int)LOOP_COUNT);
}

/* What each scene does to the sounds, read back from index.csv and the
 * WAVs themselves. */
static void check_scenes(const char *dir, int n)
{
    int silent = 0, pairs = 0, quieter = 0, duller = 0, left = 0, positional = 0;
    for (int i = 0; i < n; i++) {
        const index_row *r = &g_rows[i];
        /* 50 m is past every sound's range until propagation (S2). The
         * peak, not the loudness: a faint take (a hover far off) falls
         * under BS.1770's -70 LUFS gate and reads as silence there. The
         * mixer skips a voice whose peak would be under -54 dBFS, so at
         * 16 m (-14.5 dB from 2 m) a take that peaks under -39.5 dBFS in
         * front is skipped too: the interface's hover. */
        const index_row *fr = find_row(n, "stereo", "front", r->take);
        int faint = !strcmp(r->scene, "far") && fr && fr->st.peak_db < -39.5f;
        if (strcmp(r->scene, "distant") != 0 && !faint && (r->st.peak_db <= -90.0f || !(r->st.seconds > 0.0f)))
            silent++;
        if (strcmp(r->scene, "front") != 0 || strncmp(r->take, "loop-", 5) == 0) continue;
        const index_row *far = find_row(n, "stereo", "far", r->take);
        const index_row *under = find_row(n, "stereo", "underwater", r->take);
        if (!far || !under) continue;
        pairs++;
        quieter += far->st.lufs < r->st.lufs - 3.0f;
        duller += under->st.centroid_hz < r->st.centroid_hz;
        double el = 0.0, er = 0.0;
        if (wav_energy(dir, "left", r->take, &el, &er)) {
            positional++;
            left += el > 2.0 * er;
        }
    }
    CHECK(silent == 0); /* every take, in every scene in range, can be heard */
    CHECK(pairs == SND_COUNT);
    CHECK(quieter == pairs);         /* 16 m away is quieter than 2 m for every sound */
    CHECK(duller >= pairs * 9 / 10); /* under water muffles nearly everything */
    CHECK(positional == SND_COUNT && left == positional); /* "left" is heard on the left */

    /* The dry set has every material of a material sound, the others one. */
    static const char *const MATS[] = {"generic", "grass", "dirt",   "stone", "wood", "sand",
                                       "gravel",  "snow",  "leaves", "glass", "water"};
    char take[64] = {0};
    for (int m = 0; m < MAT_COUNT; m++) {
        snprintf(take, sizeof take, "step-%s-3", MATS[m]);
        CHECK(find_row(n, "stereo", "dry", take) != NULL);
        CHECK(!find_row(n, "stereo", "front", take));
    }
    CHECK(find_row(n, "stereo", "front", "step-stone-1") && find_row(n, "stereo", "dry", "ui-click-1"));
    CHECK(!find_row(n, "stereo", "dry", "ui-click-2"));
    /* The loops: four seconds each, in every scene. */
    static const char *const LOOPS[] = {"loop-wind", "loop-water", "loop-fire"};
    for (int s = 0; s < NSCENES; s++)
        for (int l = 0; l < 3; l++) {
            const index_row *r = find_row(n, "stereo", SCENES[s], LOOPS[l]);
            CHECK(r && fabsf(r->st.seconds - 4.0f) < 0.01f && r->st.peak_db <= 0.0f);
        }
    /* Wind is all around: as loud far as near. A fire is a place. */
    const index_row *wn = find_row(n, "stereo", "front", "loop-wind"), *wf = find_row(n, "stereo", "far", "loop-wind");
    const index_row *fn = find_row(n, "stereo", "front", "loop-fire"), *ff = find_row(n, "stereo", "far", "loop-fire");
    CHECK(wn && wf && fabsf(wn->st.lufs - wf->st.lufs) < 1.0f);
    CHECK(fn && ff && ff->st.lufs < fn->st.lufs - 6.0f);
}

static void test_render_stereo(void)
{
    char a[256] = {0};
    if (!tmp_dir_make(a, sizeof a, "mc_audition_")) {
        CHECK(0);
        return;
    }
    const int want = expected_stereo();
    audition_opts o = {AUDITION_STEREO, 0};
    CHECK(audition_render_some(a, 1337, &o) == want);
    int n = read_index(a);
    CHECK(n == want && n < MAX_ROWS);
    check_scenes(a, n);
    remove_render(a, n);

    /* A directory that can't be made fails cleanly. */
    if (tmp_dir_make(a, sizeof a, "mc_audition_")) {
        char pa[300] = {0}, blocked[300] = {0};
        snprintf(pa, sizeof pa, "%s/file", a);
        CHECK(save_write_file(pa, (const uint8_t *)"x", 1) == 0);
        snprintf(blocked, sizeof blocked, "%s/file/sub", a);
        CHECK(audition_render(blocked, 1) == -1);
        tmp_remove(pa);
        tmp_remove(a);
    }
}

void test_audition_all(void)
{
    TEST_PART(test_wav);
    TEST_PART(test_wav_float);
    TEST_PART(test_measure);
    TEST_PART(test_take_len);
    TEST_PART(test_play_take);
    TEST_PART(test_audition_layout);
    TEST_PART(test_audition_ambix_header);
    TEST_PART(test_audition_left_scene);
    TEST_PART(test_audition_deterministic);
    TEST_PART(test_audition_index_safe);
    TEST_PART(test_render_stereo);
}
