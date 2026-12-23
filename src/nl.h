/* natiflink - native Steam Remote Play client. Shared declarations. */
#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <SDL3/SDL.h>
#include <libavutil/frame.h>
#include "ihslib/client.h"
#include "ihslib/session.h"

enum { MOUSE_AUTO, MOUSE_ABSOLUTE, MOUSE_RELATIVE };
enum { CODEC_AUTO, CODEC_H264, CODEC_HEVC, CODEC_AV1 };

typedef struct Config {
    char host[64], device[64];
    int width, height, fps, kbps;   /* 0 = screen size / screen rate / library default */
    int codec, channels, mouse;
    bool software, hdr, fec, vsync, audio, desktop, fullscreen, stats, touch, verbose;
} Config;
extern Config cfg;
extern bool french;
#define T(en, fr) (french ? (fr) : (en)) /* interface language, from the locale */

/* SDL user events; the main thread owns the window, cursor and GL. */
extern Uint32 EV_FRAME, EV_CURSOR_IMAGE, EV_CURSOR_SET, EV_CURSOR_SHOW, EV_CURSOR_HIDE;
void PostEvent(Uint32 type, void *data);

/* host.c */
typedef struct HostList { SDL_Mutex *lock; IHS_HostInfo host[16]; int count; IHS_Client *client; } HostList;
typedef struct HostJob {
    IHS_Client *client;
    atomic_bool done, ok, pinShown;
    char pin[8];
    int result;
    IHS_SessionInfo info;
} HostJob;
extern IHS_ClientConfig clientConfig;
void LogPrint(IHS_LogLevel level, const char *tag, const char *message);
bool HostInit(void);
bool HostKnown(const IHS_HostInfo *host);
bool HostResolve(const char *name, char *out, size_t size);
void HostRemember(const IHS_HostInfo *host);
bool DiscoverStart(HostList *list, const char *address); /* "" = none */
int DiscoverSnapshot(HostList *list, IHS_HostInfo *out, int max);
void DiscoverStop(HostList *list);
bool PairStart(HostJob *job, const IHS_HostInfo *host);
bool StreamStart(HostJob *job, const IHS_HostInfo *host, int gamepads);
void JobEnd(HostJob *job, bool pairing);
const char *PairError(int result);
const char *StreamError(int result);

/* video.c */
typedef struct VideoCaps { bool h264, hevc, hevc10, av1; } VideoCaps;
typedef struct VideoStats { int frames, dropped, decodeUs; long bytes; } VideoStats;
extern const IHS_StreamVideoCallbacks videoCallbacks;
bool VideoInit(VideoCaps *caps);
void VideoQuit(void);
/* Newest undisplayed frame or NULL; the caller owns it. */
AVFrame *VideoTake(IHS_StreamColorspace *colorspace);
void VideoTakeStats(VideoStats *out);
const char *VideoDescribe(void);

/* render.c */
bool RenderInit(SDL_Window *window);
void RenderQuit(void);
bool RenderVideo(AVFrame *frame, IHS_StreamColorspace colorspace); /* takes ownership */
void RenderOverlay(const char *text, bool centered);                /* NULL hides it */
void RenderPresent(void);
bool RenderSave(const char *path, int w, int h);
bool RenderHasVideo(void);
SDL_FRect RenderVideoRect(void);   /* in window coordinates */

/* present.c */
typedef struct PresentStats { int shown, discarded, direct, repeats; /* repeats: refreshes without a new frame */ double waitMs, totalMs; } PresentStats;
void PresentInit(SDL_Window *window);
void PresentTrack(int64_t readyNs);
bool PresentBusy(void);
bool PresentHidden(void);
bool PresentShouldSkip(void);
int64_t PresentNow(void);
PresentStats PresentTakeStats(void);
void PresentQuit(void);

/* audio.c */
extern const IHS_StreamAudioCallbacks audioCallbacks;
int AudioQueuedMs(void);
void AudioQuit(void);

/* input.c */
extern const IHS_StreamInputCallbacks inputCallbacks;
void InputReset(SDL_Window *window);
void InputRelease(IHS_Session *session);
void InputEvent(IHS_Session *session, SDL_Window *window, const SDL_Event *event);
void InputToggleRelative(SDL_Window *window);
