/* The listening tool behind --sound-render: every sound, take by take,
 * played through the real mixer in fixed scenes and written as WAV files
 * for each output (binaural, stereo, AmbiX), with a summary of each
 * (length, peak, loudness, brightness, level difference between the ears)
 * in index.csv. A change to a sound or to the mixer can then be heard and
 * measured before and after (docs/design/sound.md, S1).
 *
 * Headless: it mixes into memory and writes files, and never opens an
 * audio device. The scenes are the source's place relative to the
 * listener; rooms and caves join them once the mixer knows about the
 * world around the listener (S2). */
#ifndef HM_AUDITION_H
#define HM_AUDITION_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    float seconds;
    float peak_db;     /* dBFS of the loudest sample in any channel; AUDITION_SILENT_DB for silence */
    float rms_db;      /* dBFS of the whole clip's RMS (the mono mix, or W) */
    float lufs;        /* integrated loudness, ITU-R BS.1770 (loudness.h), of the channels or of W */
    float centroid_hz; /* spectral centroid: where the energy sits, a measure of brightness */
    float ild_db;      /* two channels: left over right energy in dB; 0 otherwise */
} audition_stats;

#define AUDITION_SILENT_DB (-120.0f)

/* Interleaved float frames as a WAV file in *out (mem_alloc'd, the caller
 * frees it): 16-bit PCM, clamped, or with float32 WAVE_FORMAT_EXTENSIBLE
 * IEEE float as written (AmbiX). Returns the file's size. */
size_t audition_wav(const float *x, int channels, uint32_t frames, uint32_t rate, int float32, uint8_t **out);

/* Measures interleaved float frames. One or two channels are the signal;
 * with more (AmbiX) the first, W, stands for the field. */
void audition_measure(const float *x, int channels, uint32_t frames, uint32_t rate, audition_stats *st);

enum { AUDITION_BINAURAL = 1, AUDITION_STEREO = 2, AUDITION_AMBIX = 4, AUDITION_ALL = 7 };

typedef struct {
    unsigned outputs; /* AUDITION_* bits */
    int quick;        /* only the stone step and the fire loop in each scene (the tests) */
} audition_opts;

/* Renders into dir (made if missing): dir/<output>/<scene>/<take>.wav and
 * dir/index.csv. Deterministic for a seed. Returns the number of WAV files
 * written, or -1 if dir or a file could not be written. */
int audition_render_some(const char *dir, uint32_t seed, const audition_opts *o);

/* Every take, every output. */
int audition_render(const char *dir, uint32_t seed);

#endif
