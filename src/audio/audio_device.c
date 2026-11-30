/* The audio output device through SDL3's audio streams.
 *
 * Only playback, in float, in the mixer's own format: SDL converts to
 * whatever the platform's device wants (and picks the driver at run time:
 * PipeWire, PulseAudio, ALSA, CoreAudio, AAudio), and moves the stream to
 * the new default device when one is plugged in. The period is ~10 ms, a
 * latency the ear does not notice for effects while leaving the mixer
 * long buffers. SDL's channel orders for 5.1 and 7.1 are the ones the
 * decoders write. SDL opens at most 8 channels, so 16-channel AmbiX only
 * goes to files (--sound-render). */
#include "audio_device.h"
#include "log.h"
#include "mem.h"

#include <SDL3/SDL.h>

#include <stdio.h>
#include <string.h>

/* Frames rendered per call of the mixer. The callback asks for bytes, not
 * a fixed period, so it renders in blocks into a buffer made at open time:
 * nothing is allocated on the device's thread. */
#define AUDIO_BLOCK 1024
#define AUDIO_MAX_CHANNELS 8

struct audio_device {
    SDL_AudioStream *stream;
    audio_render_fn render;
    void *user;
    int channels;
    float *buf; /* AUDIO_BLOCK frames */
    char name[300]; /* driver name + a device name of up to 255 chars */
};

/* SDL's callback type fixes the signature, so stream can't be const. */
/* cppcheck-suppress constParameterCallback */
static void SDLCALL data_cb(void *user, SDL_AudioStream *stream, int additional, int total)
{
    (void)total;
    audio_device *d = user;
    int frame_bytes = (int)sizeof(float) * d->channels;
    int frames = (additional + frame_bytes - 1) / frame_bytes;
    while (frames > 0) {
        int n = frames < AUDIO_BLOCK ? frames : AUDIO_BLOCK;
        d->render(d->user, d->buf, (uint32_t)n);
        SDL_PutAudioStreamData(stream, d->buf, n * frame_bytes);
        frames -= n;
    }
}

audio_device *audio_device_open(audio_render_fn render, void *user, uint32_t rate, int channels)
{
    if (channels < 1 || channels > AUDIO_MAX_CHANNELS) {
        log_warn("sound: %d channels is more than an output device takes", channels);
        return NULL;
    }
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        log_warn("sound: no audio (%s)", SDL_GetError());
        return NULL;
    }
    char period[16] = {0};
    snprintf(period, sizeof period, "%u", rate / 100); /* 10 ms; the environment can still override it */
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, period);
    audio_device *d = mem_calloc(1, sizeof *d);
    d->render = render;
    d->user = user;
    d->channels = channels;
    d->buf = mem_alloc(mem_array_size(AUDIO_BLOCK * (size_t)channels, sizeof *d->buf));
    SDL_AudioSpec spec = {SDL_AUDIO_F32, channels, (int)rate};
    d->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, data_cb, d);
    if (!d->stream) {
        log_warn("sound: no output device (%s)", SDL_GetError());
        audio_device_close(d);
        return NULL;
    }
    const char *dev = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(d->stream));
    snprintf(d->name, sizeof d->name, "%s: %s", SDL_GetCurrentAudioDriver(), dev ? dev : "default");
    if (!SDL_ResumeAudioStreamDevice(d->stream)) { /* opened paused */
        log_warn("sound: could not start %s (%s)", d->name, SDL_GetError());
        audio_device_close(d);
        return NULL;
    }
    return d;
}

void audio_device_close(audio_device *d)
{
    if (!d) return;
    /* Takes the stream's lock, so the callback is not running when it returns. */
    if (d->stream) SDL_DestroyAudioStream(d->stream);
    mem_free(d->buf);
    mem_free(d);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

const char *audio_device_name(const audio_device *d) { return d ? d->name : "none"; }
