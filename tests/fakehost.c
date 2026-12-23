/* A minimal Steam Remote Play host, for testing natiflink on one machine.
 * fakehost FILE.ivf PIN_LOG [channels] [drop-every-n-video-frames]
 * PIN_LOG is the client's output: the PIN is read there, as a person would. */
#include <arpa/inet.h>
#include <math.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include <opus_multistream.h>
#include "crc32c.h"
#include "crypto.h"
#include "protobuf/discovery.pb-c.h"
#include "protobuf/remoteplay.pb-c.h"

#define HOST_ID 0x1122334455667788ull
#define PORT 27531
static const uint8_t magic[8] = {0xff, 0xff, 0xff, 0xff, 0x21, 0x4c, 0x5f, 0xa0};
static uint8_t pairKey[32], sessionKey[32];
static bool paired;
static int discoverySocket, streamSocket;
static struct sockaddr_in peer;
static uint8_t clientConnection;
static uint64_t sendSequence, receiveSequence;
static uint16_t packetIds[32];
static int seen[257];
enum { LOSS = 256 }; /* loss reports, next to the control message counts */

static void Fail(const char *what) { fprintf(stderr, "HOST FAIL: %s\n", what); exit(1); }
static void W16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void W32(uint8_t *p, uint32_t v) { W16(p, v); W16(p + 2, v >> 16); }
static uint32_t R32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t Ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
static uint32_t Stamp(void) { return (uint32_t)(Ms() * 65536 / 1000); }

/* ---- discovery port ---- */
static void Reply(const struct sockaddr_in *to, ERemoteClientBroadcastMsg type, const ProtobufCMessage *body) {
    CMsgRemoteClientBroadcastHeader header = CMSG_REMOTE_CLIENT_BROADCAST_HEADER__INIT;
    header.has_client_id = header.has_msg_type = header.has_instance_id = 1;
    header.client_id = HOST_ID;
    header.instance_id = 1;
    header.msg_type = type;
    uint8_t out[2048];
    memcpy(out, magic, 8);
    size_t h = protobuf_c_message_pack(&header.base, out + 12);
    W32(out + 8, h);
    size_t b = protobuf_c_message_pack(body, out + 16 + h);
    W32(out + 12 + h, b);
    sendto(discoverySocket, out, 16 + h + b, 0, (const struct sockaddr *)to, sizeof(*to));
}
static bool ReadPin(const char *path, char pin[5]) {
    char line[256];
    bool found = false;
    FILE *file = fopen(path, "r");
    while (file && fgets(line, sizeof(line), file)) found |= sscanf(line, "PIN: %4s", pin) == 1;
    if (file) fclose(file);
    return found;
}
static void Discovery(const char *pinLog) {
    uint8_t in[4096];
    struct sockaddr_in from;
    socklen_t fromLen = sizeof(from);
    ssize_t n = recvfrom(discoverySocket, in, sizeof(in), 0, (struct sockaddr *)&from, &fromLen);
    if (n < 16 || memcmp(in, magic, 8)) return;
    uint32_t h = R32(in + 8);
    if (h > (size_t)n - 16) return;
    uint32_t b = R32(in + 12 + h);
    if (b > (size_t)n - 16 - h) return;
    CMsgRemoteClientBroadcastHeader *header = cmsg_remote_client_broadcast_header__unpack(NULL, h, in + 12);
    const uint8_t *body = in + 16 + h;
    if (!header) return;
    uint8_t token[64];
    size_t tokenLen = sizeof(token);
    switch (header->msg_type) {
        case k_ERemoteClientBroadcastMsgDiscovery: {
            CMsgRemoteClientBroadcastStatus status = CMSG_REMOTE_CLIENT_BROADCAST_STATUS__INIT;
            status.hostname = "HoteSimule";
            status.has_euniverse = status.has_connect_port = 1;
            status.euniverse = 1;
            status.connect_port = 27036;
            Reply(&from, k_ERemoteClientBroadcastMsgStatus, &status.base);
            break;
        }
        case k_ERemoteDeviceAuthorizationRequest: {
            CMsgRemoteDeviceAuthorizationRequest *q = cmsg_remote_device_authorization_request__unpack(NULL, b, body);
            CMsgRemoteDeviceAuthorizationResponse r = CMSG_REMOTE_DEVICE_AUTHORIZATION_RESPONSE__INIT;
            char pin[5];
            if (!q || q->auth_key.len != 32) Fail("authorization request");
            r.result = k_ERemoteDeviceAuthorizationInProgress;
            static int asks;
            uint8_t secret[32], public[32], hash[32], id[8];
            if (++asks >= 3 && ReadPin(pinLog, pin)) { /* let the PIN screen show first */
                uint8_t clientKey[32];
                IHS_CryptoSHA256((uint8_t *)pin, 4, hash);
                for (int i = 0; i < 32; i++) clientKey[i] = q->auth_key.data[i] ^ hash[i];
                IHS_CryptoRandomBytes(secret, 32);
                IHS_CryptoX25519PublicKey(secret, public);
                IHS_CryptoKeyExchange(secret, clientKey, pairKey);
                for (int i = 0; i < 32; i++) public[i] ^= hash[i];
                W32(id, header->client_id);
                W32(id + 4, header->client_id >> 32);
                IHS_CryptoSymmetricEncrypt(id, 8, pairKey, 32, token, &tokenLen);
                r.result = k_ERemoteDeviceAuthorizationSuccess;
                r.has_steamid = r.has_auth_key = r.has_device_token = 1;
                r.steamid = 76561197960265729ull;
                r.auth_key = (ProtobufCBinaryData){32, public};
                r.device_token = (ProtobufCBinaryData){tokenLen, token};
                paired = true;
                fprintf(stderr, "host: paired with \"%s\"\n", q->device_name);
            }
            Reply(&from, k_ERemoteDeviceAuthorizationResponse, &r.base);
            break;
        }
        case k_ERemoteDeviceStreamingRequest: {
            CMsgRemoteDeviceStreamingRequest *q = cmsg_remote_device_streaming_request__unpack(NULL, b, body);
            CMsgRemoteDeviceStreamingResponse r = CMSG_REMOTE_DEVICE_STREAMING_RESPONSE__INIT;
            if (!q) Fail("streaming request");
            uint8_t encrypted[96], id[16];
            size_t encryptedLen = sizeof(encrypted), idLen = sizeof(id);
            if (!paired || IHS_CryptoSymmetricDecrypt(q->device_token.data, q->device_token.len, pairKey, 32, id, &idLen) ||
                idLen != 8 || R32(id) != (uint32_t)header->client_id) Fail("device token");
            static bool logged;
            if (!logged) fprintf(stderr, "host: request %dx%d@%d desktop=%d hdr=%d channels=%d\n", q->maximum_resolution_x,
                    q->maximum_resolution_y, q->maximum_framerate_numerator, q->stream_desktop, q->display_hdr,
                    q->audio_channel_count);
            logged = true;
            IHS_CryptoSymmetricEncrypt(sessionKey, 32, pairKey, 32, encrypted, &encryptedLen);
            r.request_id = q->request_id;
            r.result = k_ERemoteDeviceStreamingSuccess;
            r.has_port = r.has_encrypted_session_key = 1;
            r.port = PORT;
            r.encrypted_session_key = (ProtobufCBinaryData){encryptedLen, encrypted};
            Reply(&from, k_ERemoteDeviceStreamingResponse, &r.base);
            break;
        }
        default: break;
    }
    cmsg_remote_client_broadcast_header__free_unpacked(header, NULL);
}

/* ---- streaming port ---- */
static void Packet(int type, int channel, int fragment, uint16_t id, const uint8_t *body, size_t size) {
    uint8_t out[1500] = {0x80 | type, 0, 0x5a, clientConnection, channel};
    W16(out + 5, fragment);
    W16(out + 7, id);
    W32(out + 9, Stamp());
    memcpy(out + 13, body, size);
    W32(out + 13 + size, IHS_CRC32C(out, 13 + size));
    sendto(streamSocket, out, 17 + size, 0, (struct sockaddr *)&peer, sizeof(peer));
}
/* First fragment: how many follow. Later ones: their index. */
static void Frame(int type, int channel, const uint8_t *data, size_t size) {
    const size_t limit = 1300;
    int count = (int)((size + limit - 1) / limit);
    for (int i = 0; i < count; i++) {
        size_t part = size > limit ? limit : size;
        Packet(i ? type + 1 : type, channel, i ? i - 1 : count - 1, packetIds[channel]++, data, part);
        data += part;
        size -= part;
    }
}
static void Control(EStreamControlMessage type, const ProtobufCMessage *message, bool encrypted) {
    static uint8_t plain[65536], out[65600];
    out[0] = type;
    if (!encrypted) {
        Frame(5, 1, out, 1 + protobuf_c_message_pack(message, out + 1));
        return;
    }
    W32(plain, sendSequence);
    W32(plain + 4, sendSequence >> 32);
    sendSequence++;
    size_t n = 8 + protobuf_c_message_pack(message, plain + 8), len = sizeof(out) - 17;
    IHS_CryptoHMAC(false, sessionKey, 32, plain, n, out + 1);
    if (IHS_CryptoSymmetricEncryptWithIV(plain, n, out + 1, 16, sessionKey, 32, false, out + 17, &len)) Fail("encrypt");
    Frame(5, 1, out, 17 + len);
}

static EStreamVideoCodec codec;
static int width, height, channels = 2;
static bool streaming, rewindVideo, stopped;

static void OnControl(uint8_t type, uint8_t *data, size_t size) {
    static uint8_t plain[65536];
    if (type != k_EStreamControlClientHandshake && type != k_EStreamControlAuthenticationRequest) {
        size_t len = sizeof(plain);
        uint8_t hash[16];
        if (size <= 16 || IHS_CryptoSymmetricDecryptWithIV(data + 16, size - 16, data, 16, sessionKey, 32, plain, &len))
            Fail("decrypt");
        IHS_CryptoHMAC(false, sessionKey, 32, plain, len, hash);
        if (memcmp(hash, data, 16)) Fail("HMAC");
        if (R32(plain) != (uint32_t)receiveSequence++) Fail("control sequence");
        data = plain + 8;
        size = len - 8;
    }
    if (!seen[type]++) {
        const ProtobufCEnumValue *v = protobuf_c_enum_descriptor_get_value(&estream_control_message__descriptor, type);
        fprintf(stderr, "host: <- %s\n", v ? v->name : "?");
    }
    switch (type) {
        case k_EStreamControlClientHandshake: {
            CServerHandshakeMsg m = CSERVER_HANDSHAKE_MSG__INIT;
            CStreamingServerHandshakeInfo info = CSTREAMING_SERVER_HANDSHAKE_INFO__INIT;
            info.has_mtu = 1;
            info.mtu = 1400;
            m.info = &info;
            Control(k_EStreamControlServerHandshake, &m.base, false);
            break;
        }
        case k_EStreamControlAuthenticationRequest: {
            CAuthenticationRequestMsg *q = cauthentication_request_msg__unpack(NULL, size, data);
            static const char text[] = "Steam In-Home Streaming";
            uint8_t hash[32];
            IHS_CryptoHMAC(true, sessionKey, 32, (const uint8_t *)text, 23, hash);
            if (!q || q->token.len != 32 || memcmp(hash, q->token.data, 32)) Fail("session authentication");
            CAuthenticationResponseMsg m = CAUTHENTICATION_RESPONSE_MSG__INIT;
            m.has_result = m.has_version = 1;
            m.version = q->version;
            Control(k_EStreamControlAuthenticationResponse, &m.base, false);
            CNegotiationInitMsg init = CNEGOTIATION_INIT_MSG__INIT;
            EStreamAudioCodec audio[] = {k_EStreamAudioCodecOpus};
            EStreamVideoCodec video[] = {codec, k_EStreamVideoCodecH264};
            init.has_reliable_data = init.has_supports_remote_hid = init.has_supports_touch_input = 1;
            init.supports_remote_hid = init.supports_touch_input = 1;
            init.n_supported_audio_codecs = 1;
            init.supported_audio_codecs = audio;
            init.n_supported_video_codecs = 2;
            init.supported_video_codecs = video;
            Control(k_EStreamControlNegotiationInit, &init.base, true);
            break;
        }
        case k_EStreamControlNegotiationSetConfig: {
            CNegotiationSetConfigMsg *q = cnegotiation_set_config_msg__unpack(NULL, size, data);
            if (!q) Fail("client config");
            CStreamingClientConfig *c = q->streaming_client_config;
            fprintf(stderr, "host: codec=%d fec=%d hdr_mode=%d kbps=%d\n", q->config->selected_video_codec,
                    c ? c->enable_unreliable_fec : -1, c ? c->hdr_mode : -1, c ? c->desired_bitrate_kbps : -1);
            if (q->config->selected_video_codec != codec) Fail("client picked another codec");
            Control(k_EStreamControlNegotiationSetConfig, &q->base, true);
            break;
        }
        case k_EStreamControlNegotiationComplete: {
            CStartVideoDataMsg v = CSTART_VIDEO_DATA_MSG__INIT;
            v.channel = 3;
            v.has_codec = v.has_width = v.has_height = v.has_colorspace = 1;
            v.codec = codec;
            v.width = width;
            v.height = height;
            v.colorspace = k_EStreamColorspace_BT709;
            Control(k_EStreamControlStartVideoData, &v.base, true);
            CStartAudioDataMsg a = CSTART_AUDIO_DATA_MSG__INIT;
            a.channel = 4;
            a.has_codec = a.has_frequency = a.has_channels = 1;
            a.codec = k_EStreamAudioCodecOpus;
            a.frequency = 48000;
            a.channels = channels;
            Control(k_EStreamControlStartAudioData, &a.base, true);
            CSetCursorMsg cursor = CSET_CURSOR_MSG__INIT;
            cursor.cursor_id = 42;
            Control(k_EStreamControlSetCursor, &cursor.base, true);
            streaming = true;
            break;
        }
        case k_EStreamControlGetCursorImage: {
            static uint8_t pixels[32 * 32 * 4];
            for (int i = 0; i < 32 * 32; i++) W32(pixels + i * 4, i % 32 <= i / 32 ? 0xffff8000 : 0);
            CSetCursorImageMsg m = CSET_CURSOR_IMAGE_MSG__INIT;
            m.cursor_id = 42;
            m.has_width = m.has_height = m.has_hot_x = m.has_hot_y = m.has_image = 1;
            m.width = m.height = 32;
            m.image = (ProtobufCBinaryData){sizeof(pixels), pixels};
            Control(k_EStreamControlSetCursorImage, &m.base, true);
            break;
        }
        default: break;
    }
}

static void Stream(void) {
    static uint8_t message[70000];
    static size_t messageSize;
    static int remaining;
    static uint16_t expected;
    static bool any;
    uint8_t in[2048];
    struct sockaddr_in from;
    socklen_t fromLen = sizeof(from);
    ssize_t n = recvfrom(streamSocket, in, sizeof(in), 0, (struct sockaddr *)&from, &fromLen);
    if (n < 13) return;
    bool crc = in[0] & 0x80;
    int type = in[0] & 0x7f, channel = in[4];
    size_t size = n - 13 - (crc ? 4 : 0);
    if (crc && IHS_CRC32C(in, n - 4) != R32(in + n - 4)) Fail("CRC");
    uint16_t id = in[7] | in[8] << 8;
    int fragment = (int16_t)(in[5] | in[6] << 8);
    if (type == 1) {
        peer = from;
        clientConnection = in[2];
        Packet(2, 0, 0, 0, in + 9, 4);
        return;
    }
    if (type == 9) { fprintf(stderr, "host: client disconnected\n"); stopped = true; return; }
    if (type == 10) { seen[255]++; return; } /* lost media, resend not simulated */
    if (type == 3 && size && in[13] == k_EStreamDataLost) { seen[LOSS]++; return; }
    if ((type == 5 || type == 6) && channel == 2) { /* frame statistics */
        seen[254]++;
        Packet(7, 2, 0, id, in + 9, 4);
        return;
    }
    if ((type != 5 && type != 6) || channel != 1) return;
    if (!any) { any = true; expected = id; }
    if (id == expected) {
        expected++;
        if (type == 5) { messageSize = 0; remaining = fragment; } else remaining--;
        if (messageSize + size > sizeof(message)) Fail("control message size");
        memcpy(message + messageSize, in + 13, size);
        messageSize += size;
        if (!remaining) OnControl(message[0], message + 1, messageSize - 1);
    }
    uint8_t echo[4];
    memcpy(echo, in + 9, 4);
    Packet(7, 1, 0, expected - 1, echo, 4);
}

int main(int argc, char **argv) {
    if (argc < 3) return 2;
    if (argc > 3) channels = atoi(argv[3]);
    int drop = argc > 4 ? atoi(argv[4]) : 0;
    FILE *file = fopen(argv[1], "rb");
    static uint8_t ivf[64 << 20];
    size_t ivfSize = file ? fread(ivf, 1, sizeof(ivf), file) : 0;
    if (ivfSize < 44) return 2;
    codec = !memcmp(ivf + 8, "H264", 4) ? k_EStreamVideoCodecH264
            : !memcmp(ivf + 8, "AV01", 4) ? k_EStreamVideoCodecAV1 : k_EStreamVideoCodecHEVC;
    width = ivf[12] | ivf[13] << 8;
    height = ivf[14] | ivf[15] << 8;
    IHS_CryptoRandomBytes(sessionKey, 32);
    int sockets[2] = {socket(AF_INET, SOCK_DGRAM, 0), socket(AF_INET, SOCK_DGRAM, 0)}, ports[2] = {27036, PORT};
    for (int i = 0; i < 2; i++) {
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(ports[i]), .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
        if (bind(sockets[i], (struct sockaddr *)&a, sizeof(a))) { perror("bind"); return 2; }
    }
    discoverySocket = sockets[0];
    streamSocket = sockets[1];
    static const struct { int streams, coupled; unsigned char map[8]; } layout[9] = {
        [2] = {1, 1, {0, 1}}, [6] = {4, 2, {0, 1, 4, 5, 2, 3}}, [8] = {5, 3, {0, 1, 6, 7, 4, 5, 2, 3}}};
    int error;
    OpusMSEncoder *opus = opus_multistream_encoder_create(48000, channels, layout[channels].streams,
        layout[channels].coupled, layout[channels].map, OPUS_APPLICATION_AUDIO, &error);
    if (!opus) Fail("opus");
    uint64_t begin = 0, frames = 0, audioFrames = 0, limit = Ms() + 40000;
    size_t at = 32;
    uint16_t sequence = 0, frameId = 0;
    int dropped = 0;
    static uint8_t out[4 << 20];
    while (!stopped && Ms() < limit) {
        struct pollfd fds[2] = {{discoverySocket, POLLIN, 0}, {streamSocket, POLLIN, 0}};
        poll(fds, 2, 2);
        if (fds[0].revents) Discovery(argv[2]);
        if (fds[1].revents) Stream();
        if (!streaming) continue;
        if (!begin) begin = Ms();
        static int lost;
        if (seen[LOSS] > lost) { lost = seen[LOSS]; at = 32; }
        if ((Ms() - begin) * 60 / 1000 > frames) {
            if (at + 12 >= ivfSize) at = 32;
            size_t size = R32(ivf + at);
            out[0] = 1; /* data packet */
            W16(out + 1, frameId++);
            W32(out + 3, Stamp());
            W16(out + 7, 0);
            W32(out + 9, 0);
            W16(out + 13, sequence++);
            out[15] = 0x04 | 0x08 | (at == 32 ? 0x10 : 0);
            W32(out + 16, 0);
            memcpy(out + 20, ivf + at + 12, size);
            if (drop && frames && frames % drop == 0) dropped++;
            else Frame(3, 3, out, 20 + size);
            at += 12 + size;
            frames++;
        }
        while ((Ms() - begin) / 10 > audioFrames) { /* 10 ms, very quiet 440 Hz */
            float pcm[480 * 8];
            for (int i = 0; i < 480; i++) for (int c = 0; c < channels; c++)
                pcm[i * channels + c] = .002f * sinf((float)(audioFrames * 480 + i) * 6.2831853f * 440 / 48000);
            out[0] = 1;
            W16(out + 1, audioFrames);
            W32(out + 3, Stamp());
            memset(out + 7, 0, 6);
            int n = opus_multistream_encode_float(opus, pcm, 480, out + 13, 1200);
            if (n > 0) Frame(3, 4, out, 13 + n);
            audioFrames++;
        }
    }
    fprintf(stderr, "host: %llu video frames (%d dropped), %llu audio, %d loss reports, stats %d, disconnect %s\n",
            (unsigned long long)frames, dropped, (unsigned long long)audioFrames,
            seen[LOSS], seen[254], stopped ? "clean" : "missing");
    return stopped && frames > 0 ? 0 : 1;
}
