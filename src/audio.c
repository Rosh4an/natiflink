/* Opus decoding with loss concealment, played through SDL. */
#include <stdio.h>
#include <opus_multistream.h>
#include "nl.h"

#define RATE 48000
#define MAX_SAMPLES 5760 /* 120 ms, Opus' longest packet */

static OpusMSDecoder *opus;
static SDL_AudioStream *stream;
static int channels;
static bool first;
static uint16_t next;
static float pcm[MAX_SAMPLES * 8];

int AudioQueuedMs(void) {
    SDL_AudioStream *s = stream;
    return s && channels ? SDL_GetAudioStreamQueued(s) / (channels * 4 * RATE / 1000) : 0;
}

static void AudioStop(IHS_Session *session, void *context) {
    (void)session; (void)context;
    if (opus) opus_multistream_decoder_destroy(opus);
    opus = NULL;
    SDL_AudioStream *s = stream;
    stream = NULL;
    SDL_DestroyAudioStream(s);
}
void AudioQuit(void) { AudioStop(NULL, NULL); }

static int AudioStart(IHS_Session *session, const IHS_StreamAudioConfig *config, void *context) {
    AudioStop(session, context);
    /* Output order is SDL's (FL FR FC LFE BL BR SL SR). Mono and stereo match the
     * official client; the 5.1/7.1 stream layout is the standard Opus family 1. */
    static const struct { int streams, coupled; unsigned char map[8]; } layout[9] = {
        [1] = {1, 0, {0}}, [2] = {1, 1, {0, 1}},
        [6] = {4, 2, {0, 1, 4, 5, 2, 3}},
        [8] = {5, 3, {0, 1, 6, 7, 4, 5, 2, 3}},
    };
    int n = (int)config->channels, error = 0;
    if (config->codec != IHS_StreamAudioCodecOpus || n < 1 || n > 8 || !layout[n].streams ||
        config->frequency != RATE) {
        fprintf(stderr, "audio: unsupported format (codec %d, %d channels, %u Hz)\n", config->codec, n, config->frequency);
        return -1;
    }
    opus = opus_multistream_decoder_create(RATE, n, layout[n].streams, layout[n].coupled, layout[n].map, &error);
    SDL_AudioSpec spec = {SDL_AUDIO_F32, n, RATE};
    SDL_AudioStream *s = opus ? SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, NULL, NULL) : NULL;
    if (!s) {
        fprintf(stderr, "audio: %s\n", opus ? SDL_GetError() : opus_strerror(error));
        AudioStop(session, context);
        return -1;
    }
    channels = n;
    first = true;
    stream = s;
    SDL_AudioSpec device;
    int frames = 0;
    SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(s), &device, &frames);
    SDL_ResumeAudioStreamDevice(s);
    fprintf(stderr, "audio: Opus, %d channels, %d sample buffer\n", n, frames);
    return 0;
}

static void Play(int samples) {
    if (samples > 0) SDL_PutAudioStreamData(stream, pcm, samples * channels * (int)sizeof(float));
}

static int AudioFrame(IHS_Session *session, const IHS_StreamAudioFrameInfo *info, IHS_Buffer *data, void *context) {
    (void)session; (void)context;
    if (!opus || !stream) return 0;
    if (first) { next = info->id; first = false; }
    if ((int16_t)(next - info->id) > 0) return 0; /* late duplicate */
    const unsigned char *payload = IHS_BufferPointer(data);
    /* A long gap is a pause: concealing it would only add delay. */
    if ((uint16_t)(info->id - next) > 20) next = info->id;
    /* Same recovery as the official client: conceal, then use the FEC copy
     * carried by the current packet for the frame right before it. */
    while (next != info->id) {
        bool last = (uint16_t)(next + 1) == info->id;
        Play(opus_multistream_decode_float(opus, last ? payload : NULL, last ? (int)data->size : 0, pcm, 480, last));
        next++;
    }
    next++;
    int queued = AudioQueuedMs();
    if (queued == 0) { /* underrun or start: 20 ms cushion against jitter */
        SDL_memset(pcm, 0, sizeof(float) * channels * RATE / 50);
        Play(RATE / 50);
    }
    if (queued > 200) SDL_ClearAudioStream(stream);
    /* The two sound clocks drift; +-0.5 % is inaudible and keeps the delay flat. */
    SDL_SetAudioStreamFrequencyRatio(stream, queued > 60 ? 1.005f : queued < 15 ? 0.995f : 1.0f);
    Play(opus_multistream_decode_float(opus, payload, (int)data->size, pcm, MAX_SAMPLES, 0));
    return 0;
}

const IHS_StreamAudioCallbacks audioCallbacks = {.start = AudioStart, .submitFrame = AudioFrame, .stop = AudioStop};
