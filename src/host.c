/* Identity, discovery, PIN pairing and the streaming request. */
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include "nl.h"

IHS_ClientConfig clientConfig;
static struct { uint64_t id; uint8_t key[32]; } identity;

void LogPrint(IHS_LogLevel level, const char *tag, const char *message) {
    if (level > (cfg.verbose ? IHS_LogLevelDebug : IHS_LogLevelWarn)) return;
    fprintf(stderr, "[%s %s] %s\n", IHS_LogLevelName(level), tag, message);
}

static bool DataPath(char *out, size_t size, const char *name) {
    static char *dir;
    if (!dir && !(dir = SDL_GetPrefPath(NULL, "natiflink"))) return false;
    chmod(dir, 0700);
    return snprintf(out, size, "%s%s", dir, name) < (int)size;
}

static bool ReadFile(const char *name, void *data, size_t size) {
    char path[1024];
    if (!DataPath(path, sizeof(path), name)) return false;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    bool ok = fd >= 0 && read(fd, data, size) == (ssize_t)size;
    if (fd >= 0) close(fd);
    return ok;
}

/* Written aside then renamed: a crash cannot leave half a key. */
static bool WriteFile(const char *name, const void *data, size_t size) {
    char path[1024], temp[1032];
    if (!DataPath(path, sizeof(path), name)) return false;
    snprintf(temp, sizeof(temp), "%s.new", path);
    int fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok = fd >= 0 && write(fd, data, size) == (ssize_t)size && fsync(fd) == 0;
    if (fd >= 0) close(fd);
    ok = ok && rename(temp, path) == 0;
    if (!ok) fprintf(stderr, "cannot write %s: %s\n", path, strerror(errno));
    return ok;
}

bool HostInit(void) {
    if (!ReadFile("identity", &identity, sizeof(identity))) {
        if (getrandom(&identity, sizeof(identity), 0) != sizeof(identity)) return false;
        if (!WriteFile("identity", &identity, sizeof(identity))) return false;
    }
    if (!cfg.device[0] && gethostname(cfg.device, sizeof(cfg.device) - 1) != 0)
        strcpy(cfg.device, "natiflink");
    clientConfig = (IHS_ClientConfig){
        .deviceId = identity.id, .secretKey = identity.key, .deviceName = cfg.device};
    return true;
}

static void KeyName(char out[40], const IHS_HostInfo *host) {
    snprintf(out, 40, "host-%016llx.key", (unsigned long long)host->clientId);
}
static bool LoadKey(const IHS_HostInfo *host, uint8_t key[32]) {
    char name[40];
    KeyName(name, host);
    return ReadFile(name, key, 32);
}
static bool SaveKey(const IHS_HostInfo *host, const uint8_t key[32]) {
    char name[40];
    KeyName(name, host);
    return WriteFile(name, key, 32);
}
bool HostKnown(const IHS_HostInfo *host) {
    uint8_t key[32];
    return LoadKey(host, key);
}

static void CloseClient(IHS_Client **client) {
    if (!*client) return;
    IHS_ClientStopDiscovery(*client);
    IHS_ClientStop(*client);
    IHS_ClientThreadedJoin(*client);
    IHS_ClientDestroy(*client);
    *client = NULL;
}

/* ---- discovery ---- */
static void Discovered(IHS_Client *client, const IHS_HostInfo *host, void *context) {
    (void)client;
    HostList *list = context;
    SDL_LockMutex(list->lock);
    int i = 0;
    while (i < list->count && list->host[i].clientId != host->clientId) i++;
    if (i < (int)SDL_arraysize(list->host)) {
        list->host[i] = *host;
        for (char *c = list->host[i].hostname; *c; c++)
            if ((unsigned char)*c < 0x20 || *c == 0x7f) *c = ' ';
        if (i == list->count) list->count++;
    }
    SDL_UnlockMutex(list->lock);
}
static const IHS_ClientDiscoveryCallbacks discoveryCallbacks = {.discovered = Discovered};

bool HostResolve(const char *name, char *out, size_t size) {
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_DGRAM}, *found = NULL;
    if (!name[0] || getaddrinfo(name, NULL, &hints, &found) != 0) return false;
    bool ok = getnameinfo(found->ai_addr, found->ai_addrlen, out, size, NULL, 0, NI_NUMERICHOST) == 0;
    freeaddrinfo(found);
    return ok;
}
void HostRemember(const IHS_HostInfo *host) {
    char text[64] = {0}, *ip = IHS_IPAddressToString(&host->address.ip);
    if (ip) SDL_strlcpy(text, ip, sizeof(text));
    free(ip);
    if (text[0]) WriteFile("last-address", text, sizeof(text));
}

/* Broadcast finds the local network. Direct probes reach the rest (VPN, other
 * subnet): the address asked for, and the last host that worked. */
bool DiscoverStart(HostList *list, const char *address) {
    *list = (HostList){.lock = SDL_CreateMutex(), .client = IHS_ClientCreate(&clientConfig)};
    if (!list->client) return false;
    IHS_ClientSetLogFunction(list->client, LogPrint);
    IHS_ClientSetDiscoveryCallbacks(list->client, &discoveryCallbacks, list);
    IHS_DiscoveryTarget targets[2] = {0};
    size_t count = 0;
    char last[64];
    if (address[0] && IHS_IPAddressFromString(&targets[count].ip, address)) count++;
    if (ReadFile("last-address", last, sizeof(last)) && !last[sizeof(last) - 1] && strcmp(last, address) &&
        IHS_IPAddressFromString(&targets[count].ip, last)) count++;
    if (count && !IHS_ClientSetDiscoveryTargets(list->client, targets, count)) return false;
    /* The round scheduler is the one that probes targets; StartDiscovery only broadcasts. */
    return IHS_ClientEnableDiscovery(list->client);
}
int DiscoverSnapshot(HostList *list, IHS_HostInfo *out, int max) {
    SDL_LockMutex(list->lock);
    int n = SDL_min(list->count, max);
    memcpy(out, list->host, n * sizeof(*out));
    SDL_UnlockMutex(list->lock);
    return n;
}
void DiscoverStop(HostList *list) {
    CloseClient(&list->client);
    SDL_DestroyMutex(list->lock);
    list->lock = NULL;
}

/* ---- pairing ---- */
static void JobDone(HostJob *job, bool ok, int result) {
    job->result = result;
    job->ok = ok;
    job->done = true;
}
static void PairPersist(IHS_Client *client, const IHS_HostInfo *host, uint64_t steamId,
                        const uint8_t key[32], void *context) {
    (void)client; (void)steamId; (void)context;
    SaveKey(host, key);
}
static void PairSuccess(IHS_Client *client, const IHS_HostInfo *host, uint64_t steamId, void *context) {
    (void)steamId;
    uint8_t key[32];
    IHS_ClientGetSecretKey(client, key);
    JobDone(context, SaveKey(host, key), IHS_AuthorizationSuccess);
}
static void PairFailed(IHS_Client *client, const IHS_HostInfo *host, IHS_AuthorizationResult result, void *context) {
    (void)client; (void)host;
    JobDone(context, false, result);
}
static const IHS_ClientAuthorizationCallbacks pairCallbacks = {
    .success = PairSuccess, .failed = PairFailed, .persist = PairPersist};

static bool JobClient(HostJob *job) {
    memset(job, 0, sizeof(*job));
    job->client = IHS_ClientCreate(&clientConfig);
    if (!job->client) return false;
    IHS_ClientSetLogFunction(job->client, LogPrint);
    return true;
}
bool PairStart(HostJob *job, const IHS_HostInfo *host) {
    if (!JobClient(job)) return false;
    uint32_t random;
    if (getrandom(&random, sizeof(random), 0) != sizeof(random)) return false;
    snprintf(job->pin, sizeof(job->pin), "%04u", random % 10000);
    job->pinShown = true;
    IHS_ClientSetAuthorizationCallbacks(job->client, &pairCallbacks, job);
    IHS_ClientStartDiscovery(job->client, 0); /* services the socket */
    return IHS_ClientAuthorizationRequest(job->client, host, job->pin);
}

/* ---- streaming request ---- */
static void StreamSuccess(IHS_Client *client, const IHS_HostInfo *host, const IHS_SocketAddress *address,
                          const uint8_t *key, size_t keyLen, void *context) {
    (void)client; (void)host;
    HostJob *job = context;
    if (keyLen > sizeof(job->info.sessionKey)) {
        JobDone(job, false, IHS_StreamingFailed);
        return;
    }
    job->info.address = *address;
    memcpy(job->info.sessionKey, key, keyLen);
    job->info.sessionKeyLen = keyLen;
    JobDone(job, true, IHS_StreamingSuccess);
}
static void StreamFailed(IHS_Client *client, const IHS_HostInfo *host, IHS_StreamingResult result, void *context) {
    (void)client; (void)host;
    JobDone(context, false, result);
}
/* The host forgot this device: the library re-pairs inside the same request. */
static void StreamAuthorization(IHS_Client *client, const IHS_HostInfo *host, const char *pin,
                                uint64_t steamId, void *context) {
    (void)steamId;
    HostJob *job = context;
    if (pin) {
        SDL_strlcpy(job->pin, pin, sizeof(job->pin));
        job->pinShown = true;
    } else {
        uint8_t key[32];
        IHS_ClientGetSecretKey(client, key);
        SaveKey(host, key);
        job->pinShown = false;
    }
}
static void StreamAuthorizationFailed(IHS_Client *client, const IHS_HostInfo *host,
                                      IHS_AuthorizationResult result, void *context) {
    (void)client; (void)host;
    fprintf(stderr, "pairing failed: %s\n", PairError(result));
    JobDone(context, false, IHS_StreamingUnauthorized);
}
static void StreamProof(IHS_Client *client, const IHS_HostInfo *host, uint64_t steamId,
                        const uint8_t key[32], void *context) {
    (void)client; (void)steamId; (void)context;
    SaveKey(host, key);
}
static const IHS_ClientStreamingCallbacks streamCallbacks = {
    .success = StreamSuccess, .failed = StreamFailed, .authorization = StreamAuthorization,
    .authorizationFailed = StreamAuthorizationFailed, .persistProof = StreamProof};

bool StreamStart(HostJob *job, const IHS_HostInfo *host, int gamepads) {
    if (!JobClient(job)) return false;
    uint8_t key[32];
    if (LoadKey(host, key)) IHS_ClientSetSecretKey(job->client, key);
    IHS_ClientSetAuthorizationCallbacks(job->client, &pairCallbacks, job);
    IHS_ClientSetStreamingCallbacks(job->client, &streamCallbacks, job);
    IHS_StreamingRequest request = {
        .streamingEnable = {true, cfg.audio, true},
        .maxResolution = {cfg.width, cfg.height},
        .audioChannelCount = cfg.channels,
        .streamingInterface = cfg.desktop ? IHS_StreamInterfaceDesktop : IHS_StreamInterfaceBigPicture,
        .streamDesktop = cfg.desktop,
        .gamepadCount = gamepads,
        .maxFps = cfg.fps,
        .displayHdr = cfg.hdr,
        .formFactor = 3, /* computer */
    };
    IHS_ClientStartDiscovery(job->client, 0);
    return IHS_ClientStreamingRequest(job->client, host, &request);
}

void JobEnd(HostJob *job, bool pairing) {
    if (!job->client) return;
    if (!job->done) { /* otherwise Steam keeps its dialog open */
        if (pairing) IHS_ClientAuthorizationCancel(job->client);
        else IHS_ClientStreamingCancel(job->client);
    }
    CloseClient(&job->client);
}

const char *PairError(int result) {
    static const char *const en[] = {"ok", "refused by the host", "Steam is not signed in on the host",
        "host offline", "host busy", "in progress", "timed out", "failed (wrong PIN?)", "canceled"};
    static const char *const fr[] = {"ok", "refuse par l'hote", "Steam n'est pas connecte sur l'hote",
        "hote hors ligne", "hote occupe", "en cours", "delai depasse", "echec (PIN errone ?)", "annule"};
    return result >= 0 && result < (int)SDL_arraysize(en) ? T(en, fr)[result] : T("unknown error", "erreur inconnue");
}
const char *StreamError(int result) {
    static const char *const en[] = {"ok", "device not authorized", "host screen locked", "failed",
        "host busy", "in progress", "canceled", "drivers missing on the host", "Remote Play disabled",
        "broadcast in progress", "VR active", "PIN required", "transport unavailable", "invisible",
        "the game did not start"};
    static const char *const fr[] = {"ok", "appareil non autorise", "ecran de l'hote verrouille", "echec",
        "hote occupe", "en cours", "annule", "pilotes manquants sur l'hote", "lecture a distance desactivee",
        "diffusion en cours", "VR active", "PIN requis", "transport indisponible", "invisible",
        "le jeu n'a pas demarre"};
    if (result == IHS_StreamingTimeout) return T("no answer", "pas de reponse");
    return result >= 0 && result < (int)SDL_arraysize(en) ? T(en, fr)[result] : T("unknown error", "erreur inconnue");
}
