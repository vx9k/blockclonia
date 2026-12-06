/* Sound: procedural effects mixed in software.
 *
 * Every sound is synthesized at start-up from noise, oscillators and
 * envelopes shaped for its material and event (no audio files, like the
 * textures), then played by a fixed pool of voices with distance
 * attenuation and a low-pass that muffles everything under water. Each
 * voice is encoded into a third-order ambisonic bus at its direction
 * from the listener, and one decoder (ambi_decode.h) turns the bus into
 * headphones, speakers or AmbiX. The game thread only posts commands
 * into a lock-free queue; the audio thread mixes in its callback without
 * locks or allocation.
 *
 * The output device is separate (audio_device.h), so this module runs in
 * the unit tests, which mix into a buffer. */
#ifndef HM_SOUND_H
#define HM_SOUND_H

#include "mathlib.h"
#include <stdint.h>

#define SOUND_RATE 48000
#define SOUND_MAX_FIRES 8
#define SOUND_MAX_VOICES 96

/* One-shot events. Material variants come from the block id passed with
 * the event (grass, stone, wood, sand, gravel, snow, glass, leaves, ...). */
typedef enum {
    SND_STEP,        /* a footstep on a material */
    SND_LAND,        /* landing; intensity ~ impact speed / 10 m/s */
    SND_DIG,         /* hitting a block while breaking it */
    SND_BREAK,       /* a block broken */
    SND_PLACE,       /* a block placed */
    SND_SHATTER,     /* glass or ice shattering */
    SND_THUD,        /* a falling block hitting the ground; intensity ~ speed / 10 m/s */
    SND_SPLASH,      /* something entering water; intensity ~ speed / 10 m/s */
    SND_SWIM,        /* a swim stroke */
    SND_PICKUP,      /* an item picked up */
    SND_DROP,        /* an item thrown */
    SND_HURT,        /* the body hurt; intensity = how badly */
    SND_EAT,
    SND_DRINK,
    SND_BUCKET_FILL,
    SND_BUCKET_POUR,
    SND_FIRE_FEED,   /* fuel added to a fire */
    SND_FIRE_OUT,    /* a fire going out */
    SND_HEARTBEAT,   /* one lub-dub; intensity = how hard it is felt */
    SND_BREATH,      /* one laboured breath; intensity = effort */
    SND_UI_CLICK,
    SND_UI_HOVER,
    SND_UI_OPEN,
    SND_UI_CLOSE,
    SND_CRAFT,
    SND_SHOT,        /* a rifle firing */
    SND_HIT,         /* a blow landing on a body */
    SND_COUNT
} sound_id;

typedef struct sound sound;

typedef struct {
    uint32_t rate; /* output rate in Hz; 0: SOUND_RATE */
    int output;    /* an ambi_out (ambi_decode.h): headphones, stereo, 5.1, 7.1, AmbiX */
    int order;     /* ambisonic order 1..3 (sys_plan's audio_order) */
    int voices;    /* one-shot voices 16..SOUND_MAX_VOICES (sys_plan's audio_voices) */
} sound_config;

/* The device opens at cfg->rate with sound_channels() channels. Never
 * fails: without a device the game just renders nothing. */
sound *sound_create(uint32_t seed, const sound_config *cfg);
void sound_destroy(sound *s);

/* Output channels: 2, 6, 8 or 16, interleaved in SDL3's (and WAVE's) order. */
int sound_channels(const sound *s);

/* Switches the output (an ambi_out). Rebuilds the decoder on the calling
 * thread, so only while no device renders: close it, switch, reopen with
 * the new sound_channels(). What is playing keeps playing. */
void sound_set_output(sound *s, int output);

/* 0..1 each; effective volume is master * effects (or * ambient). The
 * interface (SND_UI_*) and body (heartbeat, breathing) sounds are effects
 * scaled once more by ui or body, so each can be turned down alone. */
void sound_set_volumes(sound *s, float master, float effects, float ambient, float ui, float body);

/* Where the ears are. yaw/pitch as the camera; underwater muffles. */
void sound_listener(sound *s, dvec3 pos, float yaw, float pitch, int underwater);

/* Plays a one-shot at a world position, or at the listener when pos is
 * NULL (UI, the body's own sounds). material is a block id or 0. */
void sound_play(sound *s, int id, const dvec3 *pos, uint8_t material, float intensity);

/* One exact take for the listening tool (audition.h) and the tests:
 * material is a synth_material class (not a block id), variant
 * 0..SYNTH_VARIANTS-1, at its own pitch rather than a random one. Plays
 * nothing for a take that has no clip of its own. */
void sound_play_take(sound *s, int id, const dvec3 *pos, int material, int variant, float intensity);
/* That take's length in synth samples, 0 if it has no clip of its own
 * (sound_play would fall back to another material or variant). */
uint32_t sound_take_len(const sound *s, int id, int material, int variant);

/* Continuous ambience, set every frame (0 silences): wind strength 0..1,
 * nearby water 0..1. Burning campfires as positions (crackle loops). */
void sound_ambience(sound *s, float wind, float water);
void sound_fires(sound *s, const dvec3 *pos, int n);

/* Once per frame on the game thread: sends the listener, ambience and
 * fires to the mixer. */
void sound_update(sound *s, float dt);

/* The audio callback: mixes `frames` interleaved frames into out. Called
 * on the audio thread (or by tests); lock-free, allocation-free. */
void sound_render(void *user, float *out, uint32_t frames);

/* For the F3 overlay: voices playing, the mixer's share of real time and
 * the ambisonic order it runs at. */
void sound_stats(const sound *s, int *voices, float *load, int *order);

/* tests: pretend the mixer costs this share of real time (negative: measure
 * it again), to drive the degradation without a slow machine. */
void sound_debug_load(sound *s, float load);

#endif
