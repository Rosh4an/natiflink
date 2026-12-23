/* natiflink: options, screens and the streaming loop. */
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ihslib/hid/sdl.h"
#include "nl.h"

bool french;
Config cfg = {.channels = 2, .audio = true, .fec = true, .vsync = true};
Uint32 EV_FRAME, EV_CURSOR_IMAGE, EV_CURSOR_SET, EV_CURSOR_SHOW, EV_CURSOR_HIDE;
static SDL_Window *window;
static VideoCaps caps;
static volatile sig_atomic_t interrupted;
static bool quit;
static char hostAddress[64]; /* cfg.host resolved, or empty */

void PostEvent(Uint32 type, void *data) {
    SDL_Event event = {.user = {.type = type, .data1 = data}};
    if (!SDL_PushEvent(&event)) SDL_free(data);
}
static void OnSignal(int sig) { (void)sig; interrupted = 1; }

/* ---- options: the same "key value" pairs in the file and on the command line ---- */
static const char usageEn[] =
    "natiflink - native Steam Remote Play client\n\n"
    "  natiflink [options]            choose a host and start streaming\n"
    "  natiflink list                 list the hosts on the network\n"
    "  natiflink pair                 pair with a host (shows the PIN)\n"
    "  natiflink probe                available hardware decoding\n\n"
    "Options (also in ~/.config/natiflink/config, without the dashes):\n"
    "  --host ADDRESS|NAME   host to use\n"
    "  --size WxH            requested resolution (default: the screen's)\n"
    "  --fps N               frames per second (default: the screen's)\n"
    "  --bitrate KBPS        maximum bitrate (default: automatic)\n"
    "  --codec auto|h264|hevc|av1\n"
    "  --hdr on|off          HDR10 converted for an SDR screen\n"
    "  --software on|off     force software decoding\n"
    "  --fec on|off          network loss correction (default: on)\n"
    "  --vsync on|off        smooth display (on, default) or lowest latency (off)\n"
    "  --desktop on|off      desktop (on) or Big Picture (off, default)\n"
    "  --audio on|off        --channels 2|6|8\n"
    "  --mouse auto|absolute|relative\n"
    "  --touch on|off        native multitouch (default: mouse)\n"
    "  --fullscreen on|off   --stats on|off   --verbose on|off\n"
    "  --name NAME           device name shown by Steam\n\n"
    "While streaming, Ctrl+Alt+Shift + : Q quit, F fullscreen, M relative mouse,\n"
    "S statistics, V paste the clipboard text.\n";
static const char usageFr[] =
    "natiflink - client Steam Remote Play natif\n\n"
    "  natiflink [options]            choisir un hote et lancer le flux\n"
    "  natiflink list                 lister les hotes du reseau\n"
    "  natiflink pair                 associer un hote (affiche le code PIN)\n"
    "  natiflink probe                decodage materiel disponible\n\n"
    "Options (aussi dans ~/.config/natiflink/config, sans les tirets) :\n"
    "  --host ADRESSE|NOM    hote a utiliser\n"
    "  --size LxH            resolution demandee (defaut : celle de l'ecran)\n"
    "  --fps N               images par seconde (defaut : celles de l'ecran)\n"
    "  --bitrate KBPS        debit maximal (defaut : automatique)\n"
    "  --codec auto|h264|hevc|av1\n"
    "  --hdr on|off          HDR10 converti pour un ecran SDR\n"
    "  --software on|off     forcer le decodage logiciel\n"
    "  --fec on|off          correction des pertes reseau (defaut : on)\n"
    "  --vsync on|off        affichage fluide (on, defaut) ou latence minimale (off)\n"
    "  --desktop on|off      bureau (on) ou Big Picture (off, defaut)\n"
    "  --audio on|off        --channels 2|6|8\n"
    "  --mouse auto|absolute|relative\n"
    "  --touch on|off        tactile multipoint natif (defaut : souris)\n"
    "  --fullscreen on|off   --stats on|off   --verbose on|off\n"
    "  --name NOM            nom de l'appareil montre par Steam\n\n"
    "Pendant le flux, Ctrl+Alt+Maj + : Q quitter, F plein ecran, M souris relative,\n"
    "S statistiques, V coller le texte du presse-papiers.\n";

static bool Choice(const char *value, int *out, const char *const *names) {
    for (int i = 0; names[i]; i++) if (!strcmp(value, names[i])) { *out = i; return true; }
    return false;
}
static bool Flag(const char *value, bool *out) {
    static const char *const names[] = {"off", "on", NULL};
    int i;
    if (!Choice(value, &i, names)) return false;
    *out = i;
    return true;
}
static bool Number(const char *value, int min, int max, int *out) {
    char *end;
    long n = strtol(value, &end, 10);
    if (*end || end == value || n < min || n > max) return false;
    *out = (int)n;
    return true;
}
static bool SetOption(const char *key, const char *value) {
    static const char *const codecs[] = {"auto", "h264", "hevc", "av1", NULL};
    static const char *const mice[] = {"auto", "absolute", "relative", NULL};
    const struct { const char *name; bool *flag; } flags[] = {
        {"hdr", &cfg.hdr}, {"software", &cfg.software}, {"fec", &cfg.fec}, {"vsync", &cfg.vsync}, {"desktop", &cfg.desktop},
        {"audio", &cfg.audio}, {"touch", &cfg.touch}, {"fullscreen", &cfg.fullscreen},
        {"stats", &cfg.stats}, {"verbose", &cfg.verbose}};
    for (size_t i = 0; i < SDL_arraysize(flags); i++)
        if (!strcmp(key, flags[i].name)) return Flag(value, flags[i].flag);
    if (!strcmp(key, "host")) return SDL_strlcpy(cfg.host, value, sizeof(cfg.host)) < sizeof(cfg.host);
    if (!strcmp(key, "name")) return SDL_strlcpy(cfg.device, value, sizeof(cfg.device)) < sizeof(cfg.device);
    if (!strcmp(key, "size")) {
        char rest;
        return sscanf(value, "%dx%d%c", &cfg.width, &cfg.height, &rest) == 2 && cfg.width >= 320 &&
               cfg.width <= 7680 && cfg.height >= 200 && cfg.height <= 4320;
    }
    if (!strcmp(key, "fps")) return Number(value, 10, 360, &cfg.fps);
    if (!strcmp(key, "bitrate")) return Number(value, 500, 1000000, &cfg.kbps);
    if (!strcmp(key, "channels"))
        return Number(value, 2, 8, &cfg.channels) && (cfg.channels == 2 || cfg.channels == 6 || cfg.channels == 8);
    if (!strcmp(key, "codec")) return Choice(value, &cfg.codec, codecs);
    if (!strcmp(key, "mouse")) return Choice(value, &cfg.mouse, mice);
    return false;
}
static bool LoadConfig(void) {
    const char *base = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    char path[1024], line[256], key[32], value[64];
    if (base && base[0]) snprintf(path, sizeof(path), "%s/natiflink/config", base);
    else snprintf(path, sizeof(path), "%s/.config/natiflink/config", home ? home : ".");
    FILE *file = fopen(path, "r");
    if (!file) return true;
    bool ok = true;
    for (int n = 1; fgets(line, sizeof(line), file); n++) {
        if (sscanf(line, "%31s %63s", key, value) != 2 || key[0] == '#') continue;
        if (!SetOption(key, value)) { fprintf(stderr, T("%s:%d: invalid option\n", "%s:%d: option invalide\n"), path, n); ok = false; }
    }
    fclose(file);
    return ok;
}

/* ---- screens ---- */
/* Commands (quit, back) shared by every screen; returns the pressed key. */
static SDL_Keycode ScreenKey(const SDL_Event *e) {
    if (e->type == SDL_EVENT_QUIT) quit = true;
    if (e->type == SDL_EVENT_KEY_DOWN && !e->key.repeat) return e->key.key;
    if (e->type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) switch (e->gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_UP: return SDLK_UP;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: return SDLK_DOWN;
        case SDL_GAMEPAD_BUTTON_SOUTH: return SDLK_RETURN;
        case SDL_GAMEPAD_BUTTON_EAST: return SDLK_ESCAPE;
        default: break;
    }
    if (e->type == SDL_EVENT_MOUSE_BUTTON_UP) return SDLK_RETURN;
    return 0;
}
static SDL_PRINTF_VARARG_FUNC(1) void Screen(const char *format, ...) {
    static char last[2048];
    char text[2048];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (strcmp(text, last)) { strcpy(last, text); RenderOverlay(text, true); }
    RenderPresent();
}
/* Waits for a key; false when the user wants out. */
static bool Pause(const char *message) {
    fprintf(stderr, "%s\n", message);
    while (!quit && !interrupted) {
        Screen(T("%s\n\nEnter: retry    Esc: quit", "%s\n\nEntree : reessayer    Echap : quitter"), message);
        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, 100)) continue;
        SDL_Keycode key = ScreenKey(&e);
        if (key == SDLK_RETURN) return true;
        if (key == SDLK_ESCAPE) return false;
    }
    return false;
}
static bool HostMatches(const IHS_HostInfo *host) {
    if (!cfg.host[0]) return true;
    char *ip = IHS_IPAddressToString(&host->address.ip);
    bool match = (ip && !strcmp(ip, hostAddress)) || !SDL_strcasecmp(host->hostname, cfg.host);
    free(ip);
    return match;
}
/* A single host answering within 2 s is taken without asking. */
static bool PickHost(IHS_HostInfo *out) {
    HostList list;
    IHS_HostInfo hosts[16];
    int selected = 0;
    bool found = false;
    if (!DiscoverStart(&list, hostAddress)) { DiscoverStop(&list); return false; }
    Uint64 start = SDL_GetTicks();
    while (!quit && !interrupted && !found) {
        int all = DiscoverSnapshot(&list, hosts, 16), n = 0;
        for (int i = 0; i < all; i++) if (HostMatches(&hosts[i])) hosts[n++] = hosts[i];
        bool settled = SDL_GetTicks() - start > 2000;
        if (n && ((cfg.host[0]) || (n == 1 && settled))) { *out = hosts[0]; found = true; break; }
        selected = SDL_clamp(selected, 0, SDL_max(n - 1, 0));
        char text[1500];
        int used = snprintf(text, sizeof(text), "NATIFLINK\n\n%s\n", n ? T("Choose a host:", "Choisir un hote :") :
            settled ? T("No host. Is Steam open, with\nRemote Play enabled?", "Aucun hote. Steam est-il ouvert, avec\nla lecture a distance activee ?")
                    : T("Looking for hosts...", "Recherche des hotes..."));
        for (int i = 0; i < n; i++)
            used += snprintf(text + used, sizeof(text) - used, "\n%c %s", i == selected ? '>' : ' ', hosts[i].hostname);
        Screen(T("%s\n\nEsc: quit", "%s\n\nEchap : quitter"), text);
        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, 100)) continue;
        SDL_Keycode key = ScreenKey(&e);
        if (key == SDLK_UP) selected--;
        if (key == SDLK_DOWN) selected++;
        if (key == SDLK_ESCAPE) break;
        if (key == SDLK_RETURN && n) { *out = hosts[SDL_clamp(selected, 0, n - 1)]; found = true; }
    }
    DiscoverStop(&list);
    return found;
}
static bool WaitJob(HostJob *job, const IHS_HostInfo *host, bool pairing) {
    Uint64 start = SDL_GetTicks();
    bool announced = false;
    while (!job->done && !quit && !interrupted) {
        if (job->pinShown) {
            if (!announced) { printf("PIN: %s\n", job->pin); fflush(stdout); announced = true; }
            Screen(T("On %s, Steam is asking for a code.\nEnter:\n\n        %s\n\nEsc: cancel",
                     "Sur %s, Steam demande un code.\nSaisir :\n\n        %s\n\nEchap : annuler"), host->hostname, job->pin);
        } else {
            Screen(T("Connecting to %s...\n\nEsc: cancel", "Connexion a %s...\n\nEchap : annuler"), host->hostname);
            if (SDL_GetTicks() - start > 45000) break;
        }
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 100) && ScreenKey(&e) == SDLK_ESCAPE) break;
    }
    if (!job->done) job->result = pairing ? (int)IHS_AuthorizationCanceled : (int)IHS_StreamingTimeout;
    JobEnd(job, pairing);
    return job->ok;
}
static bool Pair(const IHS_HostInfo *host) {
    HostJob job;
    bool ok = PairStart(&job, host) && WaitJob(&job, host, true);
    if (!ok) JobEnd(&job, true);
    if (!ok) fprintf(stderr, T("pairing: %s\n", "association : %s\n"), PairError(job.result));
    else { HostRemember(host); printf(T("paired with %s\n", "associe a %s\n"), host->hostname); }
    return ok;
}

/* ---- streaming ---- */
static atomic_bool connected, disconnected;
static atomic_uint_fast32_t hostKbps;

static void OnConfiguring(IHS_Session *session, IHS_SessionConfig *config, void *context) {
    (void)session; (void)context;
    bool automatic = cfg.codec == CODEC_AUTO;
    config->enableAudio = cfg.audio;
    config->enableHevc = cfg.codec == CODEC_HEVC || (automatic && caps.hevc);
    config->enableAv1 = cfg.codec == CODEC_AV1;
    config->hdrMode = cfg.hdr ? IHS_StreamHDROn : IHS_StreamHDROff;
    config->maxWidth = cfg.width;
    config->maxHeight = cfg.height;
    config->maxFps = cfg.fps;
    config->maxBitrateKbps = cfg.kbps ? (uint32_t)cfg.kbps : UINT32_MAX; /* -1 on the wire: automatic */
    config->enableUnreliableFec = cfg.fec;
}
static void OnConnected(IHS_Session *session, void *context) {
    (void)context;
    connected = true;
    IHS_SessionHIDNotifyDeviceChange(session); /* pads plugged in before the session */
}
static void OnDisconnected(IHS_Session *session, void *context) {
    (void)session; (void)context;
    disconnected = true;
}
static const IHS_StreamSessionCallbacks sessionCallbacks = {
    .configuring = OnConfiguring, .connected = OnConnected, .disconnected = OnDisconnected};

static void OnBitrate(IHS_Session *session, int32_t bitrate, void *context) {
    (void)session; (void)context;
    hostKbps = bitrate > 0 ? (uint32_t)bitrate / 1000 : 0;
}

static void ShowStats(IHS_Session *session, float seconds) {
    VideoStats v;
    IHS_SessionMediaNetworkStats net = {0};
    VideoTakeStats(&v);
    PresentStats p = PresentTakeStats();
    if (!cfg.stats && !cfg.verbose) return;
    IHS_SessionGetMediaNetworkStats(session, &net);
    char text[512];
    snprintf(text, sizeof(text), T("%s\n%.0f fps  %.1f Mbit/s (target %.1f)\ndecode %.1f ms  dropped %d\n"
             "loss %.1f %%  network %.1f ms (+-%.1f)\n"
             "screen %.1f ms after decode  repeated %d  discarded %d\naudio queued %d ms",
             "%s\n%.0f i/s  %.1f Mbit/s (cible %.1f)\ndecodage %.1f ms  sautees %d\n"
             "pertes %.1f %%  reseau %.1f ms (+-%.1f)\n"
             "ecran %.1f ms apres decodage  images repetees %d  jetees %d\nson en attente %d ms"),
             VideoDescribe(), (float)v.frames / seconds, (float)v.bytes * 8e-6f / seconds, (float)hostKbps / 1000,
             v.frames ? (float)v.decodeUs / 1000 / (float)v.frames : 0, v.dropped, net.windowLossPercent,
             net.windowMeanNetworkMs, net.windowDeviationMs, p.shown ? p.totalMs / p.shown : 0, p.repeats, p.discarded,
             AudioQueuedMs());
    if (cfg.stats) RenderOverlay(text, false);
    if (cfg.verbose) {
        char clock[16];
        time_t t = time(NULL);
        strftime(clock, sizeof(clock), "%H:%M:%S", localtime(&t));
        fprintf(stderr, "%s\n%s\n", clock, text);
    }
}

/* Shows the newest decoded frame, one per refresh. Sending two would lose the first
 * (a visible stutter), so a frame that comes early waits for the compositor. */
typedef enum { SHOWN_NOTHING, SHOWN_FRAME, SHOWN_SKIPPED } Shown;
static Shown ShowNewest(IHS_Session *session) {
    static int64_t stale; /* imported but not drawn: show it from then on if nothing newer comes */
    bool hidden = PresentHidden();
    if (cfg.vsync && PresentBusy() && !hidden) return SHOWN_NOTHING;
    IHS_StreamColorspace colorspace;
    AVFrame *frame = VideoTake(&colorspace);
    if (!frame) {
        if (!stale || hidden || PresentNow() < stale) return SHOWN_NOTHING;
        stale = 0;
        PresentTrack(0);
        RenderPresent();
        return SHOWN_FRAME;
    }
    uint16_t id = (uint16_t)frame->pts;
    int64_t ready = frame->best_effort_timestamp;
    bool skip = cfg.vsync && !hidden && PresentShouldSkip();
    if (session) IHS_SessionReportVideoFrameStage(session, id, IHS_VideoFrameStageUploadBegin, 0);
    bool ok = RenderVideo(frame, colorspace);
    if (session) IHS_SessionReportVideoFrameStage(session, id, IHS_VideoFrameStageUploadEnd, 0);
    stale = hidden ? 1 : skip ? PresentNow() + 30000000 : 0;
    if (!stale && ok) { /* a failed import keeps the previous picture instead of flashing black */
        PresentTrack(ready);
        RenderPresent();
    }
    if (session) IHS_SessionReportVideoFrameComplete(session, id, ok ? IHS_VideoFrameResultDisplayed
                                                                    : IHS_VideoFrameResultDroppedDecodeCorrupt);
    return stale ? SHOWN_SKIPPED : SHOWN_FRAME;
}

typedef enum { STREAM_USER_QUIT, STREAM_HOST_ENDED, STREAM_LOST } StreamEnd;

static bool Shortcut(IHS_Session *session, const SDL_Event *e, bool *leave) {
    if (e->type != SDL_EVENT_KEY_DOWN || !(e->key.mod & SDL_KMOD_CTRL) || !(e->key.mod & SDL_KMOD_ALT) ||
        !(e->key.mod & SDL_KMOD_SHIFT)) return false;
    switch (SDL_GetKeyFromScancode(e->key.scancode, SDL_KMOD_NONE, false)) {
        case SDLK_Q: *leave = true; break;
        case SDLK_F: SDL_SetWindowFullscreen(window, cfg.fullscreen = !cfg.fullscreen); break;
        case SDLK_M: InputToggleRelative(window); break;
        case SDLK_S: cfg.stats = !cfg.stats; if (!cfg.stats) RenderOverlay(NULL, false); break;
        case SDLK_V: {
            char *text = SDL_GetClipboardText();
            InputRelease(session); /* or the text would arrive as Ctrl+Alt+... */
            if (text && text[0]) IHS_SessionSendText(session, text);
            SDL_free(text);
            break;
        }
        default: return false;
    }
    InputRelease(session);
    return true;
}

static StreamEnd RunSession(const IHS_SessionInfo *info) {
    static IHS_StreamVideoCallbacks video;
    video = videoCallbacks;
    video.setTargetBitrate = OnBitrate;
    connected = disconnected = false;
    IHS_Session *session = IHS_SessionCreate(&clientConfig, info);
    if (!session) return STREAM_LOST;
    IHS_HIDProvider *hid = IHS_HIDProviderSDLCreateManaged();
    IHS_StreamClientCapabilities capabilities = {
        .decoderInfo = "FFmpeg VAAPI", .formFactor = IHS_StreamDeviceFormFactorComputer,
        .hasVideoDecoderCapabilities = true,
        .supportsVideoHevc = caps.hevc || cfg.codec == CODEC_HEVC,
        .supportsVideoAv1 = cfg.codec == CODEC_AV1,
        .supportsHdr10 = cfg.hdr,
    };
    IHS_SessionSetLogFunction(session, LogPrint);
    IHS_SessionSetClientCapabilities(session, &capabilities);
    IHS_SessionSetSessionCallbacks(session, &sessionCallbacks, NULL);
    IHS_SessionSetVideoCallbacks(session, &video, NULL);
    IHS_SessionSetAudioCallbacks(session, &audioCallbacks, NULL);
    IHS_SessionSetInputCallbacks(session, &inputCallbacks, NULL);
    if (hid) IHS_SessionHIDAddProvider(session, hid);
    InputReset(window);
    if (cfg.mouse == MOUSE_RELATIVE) { cfg.mouse = MOUSE_AUTO; InputToggleRelative(window); }

    bool leave = false, redraw = true, started = false, padsDirty = false;
    Uint64 begin = SDL_GetTicks(), statsAt = begin, padsAt = 0, frameAt = 0;
    if (IHS_SessionConnect(session)) while (!disconnected && !leave && !quit && !interrupted) {
        SDL_Event e;
        bool any = SDL_WaitEventTimeout(&e, padsDirty ? 4 : 20);
        while (any) {
            if (e.type == SDL_EVENT_QUIT) quit = true;
            else if (e.type == SDL_EVENT_WINDOW_EXPOSED || e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) redraw = true;
            else if (e.type >= SDL_EVENT_JOYSTICK_AXIS_MOTION && e.type < SDL_EVENT_FINGER_DOWN)
                padsDirty |= IHS_HIDHandleSDLEvent(session, &e);
            else if (!Shortcut(session, &e, &leave)) InputEvent(connected ? session : NULL, window, &e);
            else redraw = true;
            any = SDL_PollEvent(&e);
        }
        Uint64 now = SDL_GetTicks();
        IHS_HIDSDLApplyPendingWrites(session);
        if (padsDirty && now - padsAt >= 8) { /* at most 125 reports/s per pad */
            IHS_HIDFlushSDLGameControllers(session);
            IHS_SessionHIDSendReport(session);
            padsAt = now;
            padsDirty = false;
        }
        Shown shown = ShowNewest(session);
        if (shown != SHOWN_NOTHING) {
            if (!started) { started = true; RenderOverlay(NULL, false); }
            if (shown == SHOWN_FRAME) redraw = false;
            frameAt = now;
        } else if (!started) {
            Screen(connected ? T("Connected, waiting for the picture...", "Connecte, en attente de l'image...")
                             : T("Opening the session...", "Ouverture de la session..."));
            if (now - begin > 30000) { fprintf(stderr, "no video after 30 s\n"); break; }
        } else if (redraw && now - frameAt > 100 && !PresentBusy()) {
            /* Only when the video pauses: the next frame carries the change anyway, and an
             * extra picture between two frames would leave one queued for good. */
            PresentTrack(0);
            RenderPresent();
            redraw = false;
        }
        if (now - statsAt >= 1000) {
            ShowStats(session, (float)(now - statsAt) / 1000);
            statsAt = now;
            redraw |= cfg.stats && started;
        }
    }
    StreamEnd end = leave || quit || interrupted ? STREAM_USER_QUIT
                    : IHS_SessionHostRequestedStop(session) ? STREAM_HOST_ENDED : STREAM_LOST;
    if (!disconnected) {
        InputRelease(session);
        IHS_SessionDisconnect(session);
        for (int i = 0; i < 100 && !disconnected; i++) SDL_Delay(10);
    }
    IHS_SessionInterrupt(session);
    IHS_SessionThreadedJoin(session);
    IHS_SessionDestroy(session); /* closes its pads, so the provider goes after */
    if (hid) IHS_HIDProviderSDLDestroy(hid);
    SDL_Event e; /* drop queued cursor data */
    while (SDL_PeepEvents(&e, 1, SDL_GETEVENT, SDL_EVENT_USER, SDL_EVENT_LAST) > 0) SDL_free(e.user.data1);
    InputReset(window);
    AudioQuit();
    return end;
}

static bool Stream(const IHS_HostInfo *host) {
    for (int losses = 0; !quit && !interrupted;) {
        HostJob job;
        int pads = 0;
        SDL_free(SDL_GetGamepads(&pads));
        bool ok = StreamStart(&job, host, pads) && WaitJob(&job, host, false);
        if (!ok) {
            JobEnd(&job, false);
            if (quit || interrupted) return false;
            char message[160];
            snprintf(message, sizeof(message), T("Stream refused: %s", "Flux refuse : %s"), StreamError(job.result));
            if (!Pause(message)) return false;
            continue;
        }
        HostRemember(host);
        Uint64 begin = SDL_GetTicks();
        StreamEnd end = RunSession(&job.info);
        if (end != STREAM_LOST) return true;
        if (SDL_GetTicks() - begin > 60000) losses = 0;
        fprintf(stderr, "session lost, reconnecting\n");
        if (++losses > 3) {
            if (!Pause(T("Connection lost several times.", "Connexion perdue plusieurs fois."))) return false;
            losses = 0;
        }
    }
    return true;
}

/* ---- offline check: natiflink test FILE.ivf [OUT.ppm] ---- */
static int TestFile(const char *path, const char *out, bool paced) {
    size_t size;
    uint8_t *data = SDL_LoadFile(path, &size);
    if (!data || size < 32 || memcmp(data, "DKIF", 4)) { fprintf(stderr, "not an IVF file\n"); return 1; }
    IHS_StreamVideoConfig config = {.width = data[12] | data[13] << 8, .height = data[14] | data[15] << 8};
    config.codec = !memcmp(data + 8, "AV01", 4) ? IHS_StreamVideoCodecAV1
                   : !memcmp(data + 8, "H264", 4) ? IHS_StreamVideoCodecH264 : IHS_StreamVideoCodecHEVC;
    if (videoCallbacks.start(NULL, &config, NULL)) return 1;
    int sent = 0, drawn = 0, loops = 0;
    Uint64 begin = SDL_GetTicksNS(), draw = 0;
    for (size_t at = 32; at + 12 <= size;) {
        size_t n = data[at] | data[at + 1] << 8 | data[at + 2] << 16 | (size_t)data[at + 3] << 24;
        at += 12;
        if (n > size - at) break;
        IHS_Buffer buffer = {.data = data + at, .size = n, .capacity = n};
        videoCallbacks.submit(NULL, (uint16_t)sent++, &buffer, IHS_StreamVideoFrameNone, NULL);
        at += n;
        Uint64 t = SDL_GetTicksNS();
        SDL_Event e;
        if (!paced) {
            IHS_StreamColorspace colorspace;
            AVFrame *frame = VideoTake(&colorspace);
            if (frame && RenderVideo(frame, colorspace)) { RenderPresent(); drawn++; }
            draw += SDL_GetTicksNS() - t;
            while (SDL_PollEvent(&e)) {}
            continue;
        }
        /* As from the network: a real session's rate and jitter. */
        Uint64 due = begin + (Uint64)sent * 16666667 + (Uint64)SDL_rand(2000000) + (SDL_rand(100) < 3 ? 8000000 : 0);
        do {
            t = SDL_GetTicksNS();
            if (ShowNewest(NULL) != SHOWN_NOTHING) { drawn++; draw += SDL_GetTicksNS() - t; }
            SDL_WaitEventTimeout(&e, 1);
        } while (SDL_GetTicksNS() < due);
        if (at + 12 > size && ++loops < 4) at = 32;
    }
    double ms = (double)(SDL_GetTicksNS() - begin) / 1e6;
    VideoStats v;
    VideoTakeStats(&v);
    printf("%s: %d sent, %d drawn, %.2f ms/frame (decode %.2f, draw %.2f)\n", VideoDescribe(), sent, drawn,
           ms / SDL_max(sent, 1), v.decodeUs / 1000. / SDL_max(sent, 1), (double)draw / 1e6 / SDL_max(sent, 1));
    PresentStats p = PresentTakeStats();
    int pw, ph;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    if (paced) printf("%s %dx%d, direct %d, screen: %.2f ms after decode (%.2f after swap), shown %d, repeats %d, discarded %d\n", SDL_GetCurrentVideoDriver(), pw, ph, p.direct,
                      p.totalMs / SDL_max(p.shown, 1), p.waitMs / SDL_max(p.shown, 1), p.shown, p.repeats, p.discarded);
    int w = cfg.width ? cfg.width : (int)config.width, h = cfg.width ? cfg.height : (int)config.height;
    bool saved = !out || (drawn && RenderSave(out, w, h));
    videoCallbacks.stop(NULL, NULL);
    SDL_free(data);
    return (paced || drawn == sent) && saved ? 0 : 1;
}

static int ListHosts(void) {
    HostList list;
    IHS_HostInfo hosts[16];
    bool ok = DiscoverStart(&list, hostAddress);
    for (int i = 0; ok && i < 30 && !interrupted; i++) SDL_Delay(100);
    int n = ok ? DiscoverSnapshot(&list, hosts, 16) : 0;
    DiscoverStop(&list);
    for (int i = 0; i < n; i++) {
        if (!HostMatches(&hosts[i])) continue;
        char *ip = IHS_IPAddressToString(&hosts[i].address.ip);
        printf("%s  %s:%u  %s\n", hosts[i].hostname, ip ? ip : "?", hosts[i].address.port,
               HostKnown(&hosts[i]) ? T("paired", "associe") : T("not paired", "non associe"));
        free(ip);
    }
    if (!n) fprintf(stderr, T("no host\n", "aucun hote\n"));
    return n ? 0 : 1;
}

static bool OpenWindow(void) {
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    window = SDL_CreateWindow("natiflink", 1280, 720, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                              SDL_WINDOW_HIGH_PIXEL_DENSITY | (cfg.fullscreen ? SDL_WINDOW_FULLSCREEN : 0));
    if (!window) { fprintf(stderr, "window: %s\n", SDL_GetError()); return false; }
    const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(window));
    if (mode) {
        if (!cfg.width) {
            cfg.width = (int)((float)mode->w * mode->pixel_density) & ~1;
            cfg.height = (int)((float)mode->h * mode->pixel_density) & ~1;
        }
        if (!cfg.fps && mode->refresh_rate > 0) cfg.fps = (int)(mode->refresh_rate + .5f);
    }
    if (!cfg.width) { cfg.width = 1920; cfg.height = 1080; }
    if (!cfg.fps) cfg.fps = 60;
    PresentInit(window);
    return RenderInit(window);
}

int main(int argc, char **argv) {
    const char *const locale[] = {getenv("LC_ALL"), getenv("LC_MESSAGES"), getenv("LANG")};
    for (int i = 0; i < 3; i++) if (locale[i] && locale[i][0]) { french = !strncmp(locale[i], "fr", 2); break; }
    const char *command = "stream", *files[2] = {NULL, NULL};
    int nfiles = 0;
    bool ok = LoadConfig();
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) { fputs(T(usageEn, usageFr), stdout); return 0; }
        if (!strncmp(argv[i], "--", 2)) {
            if (i + 1 >= argc || !SetOption(argv[i] + 2, argv[i + 1])) {
                fprintf(stderr, T("invalid option: %s (see --help)\n", "option invalide : %s (voir --help)\n"), argv[i]);
                return 2;
            }
            i++;
        } else if (i == 1) command = argv[i];
        else if (nfiles < 2) files[nfiles++] = argv[i];
    }
    if (!ok) return 2;
    bool stream = !strcmp(command, "stream"), pair = !strcmp(command, "pair"), test = !strcmp(command, "test");
    bool list = !strcmp(command, "list"), probe = !strcmp(command, "probe");
    if (!stream && !pair && !test && !list && !probe) { fputs(T(usageEn, usageFr), stderr); return 2; }

    struct sigaction action = {.sa_handler = OnSignal};
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    /* SDL prefers XWayland on compositors without fifo-v1; that adds a hop per frame. */
    if (getenv("WAYLAND_DISPLAY")) SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "wayland,x11");
    SDL_SetHint(SDL_HINT_APP_ID, "natiflink");
    SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_ALLOW_LIBDECOR, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "0");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, cfg.touch ? "0" : "1");
    SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "1");

    int code = 1;
    HostResolve(cfg.host, hostAddress, sizeof(hostAddress));
    IHS_Init();
    if (list) {
        if (HostInit()) code = ListHosts();
        IHS_Quit();
        return code;
    }
    if (!SDL_Init(probe ? 0 : SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return 1;
    }
    Uint32 base = SDL_RegisterEvents(5);
    EV_FRAME = base; EV_CURSOR_IMAGE = base + 1; EV_CURSOR_SET = base + 2;
    EV_CURSOR_SHOW = base + 3; EV_CURSOR_HIDE = base + 4;
    if (!VideoInit(&caps)) return 1;
    if (probe) {
        printf(T("VAAPI: H.264 %s, HEVC %s, 10-bit HEVC %s, AV1 %s\n", "VAAPI : H.264 %s, HEVC %s, HEVC 10 bits %s, AV1 %s\n"), caps.h264 ? T("yes", "oui") : T("no", "non"),
               caps.hevc ? T("yes", "oui") : T("no", "non"), caps.hevc10 ? T("yes", "oui") : T("no", "non"), caps.av1 ? T("yes", "oui") : T("no", "non"));
        code = 0;
    } else if (HostInit() && OpenWindow()) {
        if (test) code = files[0] ? TestFile(files[0], files[1] && strcmp(files[1], "paced") ? files[1] : NULL,
                                                files[1] && !strcmp(files[1], "paced")) : 2;
        else {
            IHS_HostInfo host;
            while (!quit && !interrupted && PickHost(&host)) {
                if ((pair || !HostKnown(&host)) && !Pair(&host)) {
                    if (quit || interrupted || !Pause(T("Pairing failed.", "Association echouee."))) break;
                    continue;
                }
                code = pair || Stream(&host) ? 0 : 1;
                break;
            }
        }
    }
    PresentQuit();
    RenderQuit();
    VideoQuit();
    SDL_DestroyWindow(window);
    SDL_Quit();
    IHS_Quit();
    return code;
}
