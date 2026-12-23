/* Video decoding: VAAPI through FFmpeg, with a software fallback. */
#include <stdio.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/hwcontext_vaapi.h>
#include <libavutil/pixdesc.h>
#include <va/va.h>
#include "nl.h"

static AVBufferRef *device;
static VideoCaps hardware;
static AVCodecContext *decoder;
static AVPacket *packet;
static AVFrame *decoded;
static bool useHardware, hardwareBroken;
static int failures;
static IHS_StreamVideoConfig current;
static char description[96] = "-";

static SDL_Mutex *lock;
static AVFrame *pending;           /* mailbox: only the newest frame is worth showing */
static IHS_StreamColorspace pendingColorspace;
static VideoStats stats;

bool VideoInit(VideoCaps *caps) {
    lock = SDL_CreateMutex();
    packet = av_packet_alloc();
    decoded = av_frame_alloc();
    if (!lock || !packet || !decoded) return false;
    av_log_set_level(cfg.verbose ? AV_LOG_WARNING : AV_LOG_FATAL);
    if (!cfg.software && av_hwdevice_ctx_create(&device, AV_HWDEVICE_TYPE_VAAPI, NULL, NULL, 0) == 0) {
        VADisplay display = ((AVVAAPIDeviceContext *)((AVHWDeviceContext *)device->data)->hwctx)->display;
        int count = vaMaxNumProfiles(display);
        VAProfile *profiles = SDL_calloc(count, sizeof(*profiles));
        if (vaQueryConfigProfiles(display, profiles, &count) != VA_STATUS_SUCCESS) count = 0;
        for (int i = 0; i < count; i++) {
            VAEntrypoint entry[16];
            int entries = 0, max = vaMaxNumEntrypoints(display);
            if (max > (int)SDL_arraysize(entry) ||
                vaQueryConfigEntrypoints(display, profiles[i], entry, &entries) != VA_STATUS_SUCCESS) continue;
            bool decode = false;
            for (int e = 0; e < entries; e++) decode |= entry[e] == VAEntrypointVLD;
            if (!decode) continue;
            if (profiles[i] == VAProfileH264High) hardware.h264 = true;
            if (profiles[i] == VAProfileHEVCMain) hardware.hevc = true;
            if (profiles[i] == VAProfileHEVCMain10) hardware.hevc10 = true;
            if (profiles[i] == VAProfileAV1Profile0) hardware.av1 = true;
        }
        SDL_free(profiles);
    }
    if (caps) *caps = hardware;
    return true;
}

static enum AVPixelFormat PickFormat(AVCodecContext *context, const enum AVPixelFormat *formats) {
    (void)context;
    for (const enum AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; f++)
        if (useHardware && *f == AV_PIX_FMT_VAAPI) return *f;
    for (const enum AVPixelFormat *f = formats; *f != AV_PIX_FMT_NONE; f++) {
        const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(*f);
        if (d && !(d->flags & AV_PIX_FMT_FLAG_HWACCEL)) return *f;
    }
    return AV_PIX_FMT_NONE;
}

static bool OpenDecoder(void) {
    const AVCodec *codec = NULL;
    const char *name = "?";
    bool supported = false;
    switch (current.codec) {
        case IHS_StreamVideoCodecH264: codec = avcodec_find_decoder(AV_CODEC_ID_H264); name = "H.264"; supported = hardware.h264; break;
        case IHS_StreamVideoCodecHEVC: codec = avcodec_find_decoder(AV_CODEC_ID_HEVC); name = "HEVC"; supported = hardware.hevc; break;
        case IHS_StreamVideoCodecAV1:
            /* libdav1d is FFmpeg's default for AV1 but has no hardware path. */
            supported = hardware.av1;
            codec = supported && !hardwareBroken ? avcodec_find_decoder_by_name("av1") : avcodec_find_decoder(AV_CODEC_ID_AV1);
            name = "AV1";
            break;
        default: break;
    }
    if (!codec) return false;
    useHardware = device && supported && !hardwareBroken;
    avcodec_free_context(&decoder);
    decoder = avcodec_alloc_context3(codec);
    if (!decoder) return false;
    decoder->flags |= AV_CODEC_FLAG_LOW_DELAY;
    decoder->get_format = PickFormat;
    decoder->width = (int)current.width;
    decoder->height = (int)current.height;
    if (useHardware) {
        decoder->hw_device_ctx = av_buffer_ref(device);
        decoder->extra_hw_frames = 6; /* mailbox + on screen + being drawn */
        decoder->thread_count = 1;
    } else {
        /* Frame threading would add one frame of delay per thread. */
        decoder->thread_type = FF_THREAD_SLICE;
        decoder->thread_count = SDL_GetNumLogicalCPUCores();
    }
    AVDictionary *options = NULL;
    if (!strcmp(codec->name, "libdav1d")) av_dict_set(&options, "max_frame_delay", "1", 0);
    int err = avcodec_open2(decoder, codec, &options);
    av_dict_free(&options);
    if (err < 0) {
        avcodec_free_context(&decoder);
        return false;
    }
    snprintf(description, sizeof(description), "%s %ux%u %s", name, current.width, current.height,
             useHardware ? "VAAPI" : T("software", "logiciel"));
    fprintf(stderr, "video: %s, colorspace %d\n", description, current.colorspace);
    return true;
}

static int VideoStart(IHS_Session *session, const IHS_StreamVideoConfig *config, void *context) {
    (void)session; (void)context;
    current = *config;
    current.codecData = NULL; /* borrowed; the parameter sets are in-band */
    failures = 0;
    return OpenDecoder() ? 0 : -1;
}

static void Complete(IHS_Session *session, const AVFrame *frame, IHS_VideoFrameResult result) {
    if (session) IHS_SessionReportVideoFrameComplete(session, (uint16_t)frame->pts, result);
}

static bool Receive(IHS_Session *session) {
    bool any = false;
    while (avcodec_receive_frame(decoder, decoded) == 0) {
        any = true;
        AVFrame *fresh = av_frame_alloc();
        if (!fresh) { av_frame_unref(decoded); continue; }
        av_frame_move_ref(fresh, decoded);
        fresh->best_effort_timestamp = PresentNow(); /* reused: when it was decoded */
        SDL_LockMutex(lock);
        AVFrame *old = pending;
        pending = fresh;
        pendingColorspace = current.colorspace;
        stats.frames++;
        if (old) stats.dropped++;
        SDL_UnlockMutex(lock);
        if (old) {
            Complete(session, old, IHS_VideoFrameResultDroppedLate);
            av_frame_free(&old);
        } else PostEvent(EV_FRAME, NULL);
    }
    return any;
}

static IHS_StreamVideoSubmitResult VideoSubmit(IHS_Session *session, uint16_t id, IHS_Buffer *data,
                                               IHS_StreamVideoFrameFlag flags, void *context) {
    (void)flags; (void)context;
    if (!decoder || av_new_packet(packet, (int)data->size) < 0) return IHS_StreamVideoSubmitReportLost;
    memcpy(packet->data, IHS_BufferPointer(data), data->size); /* FFmpeg needs its padding */
    packet->pts = id;
    Uint64 begin = SDL_GetTicksNS();
    if (session) IHS_SessionReportVideoFrameStage(session, id, IHS_VideoFrameStageDecodeBegin, 0);
    int err = avcodec_send_packet(decoder, packet);
    if (err == AVERROR(EAGAIN)) {
        Receive(session);
        err = avcodec_send_packet(decoder, packet);
    }
    bool shown = err == 0 && Receive(session);
    if (session) IHS_SessionReportVideoFrameStage(session, id, IHS_VideoFrameStageDecodeEnd, 0);
    av_packet_unref(packet);
    SDL_LockMutex(lock);
    stats.bytes += (long)data->size;
    stats.decodeUs += (int)((SDL_GetTicksNS() - begin) / 1000);
    SDL_UnlockMutex(lock);
    if (shown) { failures = 0; return IHS_StreamVideoSubmitOK; }
    failures++;
    if (err == 0 && failures < 4) return IHS_StreamVideoSubmitOK; /* decoder priming */
    if (session) IHS_SessionReportVideoFrameComplete(session, id, IHS_VideoFrameResultDroppedDecodeCorrupt);
    if (useHardware && failures >= 4) {
        fprintf(stderr, "video: hardware decoding keeps failing, switching to software\n");
        hardwareBroken = true;
        failures = 0;
        OpenDecoder();
    } else avcodec_flush_buffers(decoder);
    return IHS_StreamVideoSubmitReportLost;
}

static void VideoStop(IHS_Session *session, void *context) {
    (void)session; (void)context;
    avcodec_free_context(&decoder);
    SDL_LockMutex(lock);
    av_frame_free(&pending);
    SDL_UnlockMutex(lock);
}

const IHS_StreamVideoCallbacks videoCallbacks = {.start = VideoStart, .submit = VideoSubmit, .stop = VideoStop};

AVFrame *VideoTake(IHS_StreamColorspace *colorspace) {
    SDL_LockMutex(lock);
    AVFrame *frame = pending;
    pending = NULL;
    *colorspace = pendingColorspace;
    SDL_UnlockMutex(lock);
    return frame;
}
void VideoTakeStats(VideoStats *out) {
    SDL_LockMutex(lock);
    *out = stats;
    stats = (VideoStats){0};
    SDL_UnlockMutex(lock);
}
const char *VideoDescribe(void) { return description; }
void VideoQuit(void) {
    avcodec_free_context(&decoder);
    av_frame_free(&pending);
    av_frame_free(&decoded);
    av_packet_free(&packet);
    av_buffer_unref(&device);
    SDL_DestroyMutex(lock);
}
