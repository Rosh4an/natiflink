# Changes made for natiflink

This directory is a modified copy of [kxn/ihslib](https://github.com/kxn/ihslib) at commit
`b831ca1407ecfb85b340ab7c1dc28dfdc1513a4c` (2026-11-21), itself a fork of
[mariotaku/ihslib](https://github.com/mariotaku/ihslib). It stays under LGPL-3.0-or-later (see `LICENSE`).
All changes below were made in December 2026.

| Files | Change |
|---|---|
| `src/crypto/impl_openssl.c`, `src/crypto.h`, `src/crypto/impl_mbedtls.c`, `src/session/frame_crypto.c` | OpenSSL 3 backend, shared HMAC helper |
| `include/ihslib/client.h`, `src/client/streaming.c` | Frame rate, HDR display and form factor in the streaming request |
| `include/ihslib/session.h`, `src/session/channels/ch_control_negotiation.c` | AV1 and HDR10 negotiation |
| `include/ihslib/video.h`, `src/session/channels/video/ch_data_video.c` | Colorspace passed to the video callbacks |
| `protobuf/remoteplay.proto`, `src/protobuf/remoteplay.pb-c.*` | Newer fields from SteamDatabase/Protobufs |
