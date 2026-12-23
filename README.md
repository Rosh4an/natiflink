# natiflink

[![Build](https://github.com/Rosh4an/natiflink/actions/workflows/build.yml/badge.svg)](https://github.com/Rosh4an/natiflink/actions/workflows/build.yml)

[Français](README.fr.md)

A native Steam Remote Play client for Linux and Wayland: an open source alternative to the Steam Link app,
written in C with SDL3, FFmpeg/VAAPI and OpenGL ES. It talks directly to Steam on the host PC. Decoded frames go from VAAPI
to OpenGL ES as DMABUFs, with no copy.

![natiflink launcher](docs/launcher.png)

The interface is in English, or in French when the system is.

- 1080p or 1440p at 60 fps with hardware decoding, tuned for low latency
- Resumes the game already running on the host instead of opening Big Picture
- Works on the local network or through a VPN such as Tailscale

## Install

**Arch Linux, CachyOS and derivatives:** download the package from the
[latest release](https://github.com/Rosh4an/natiflink/releases/latest), then

```sh
sudo pacman -U ./natiflink-*.pkg.tar.zst
```

Other distributions: build it as below. Every change is also built on Fedora.

## Build

You need CMake, Ninja, SDL3, FFmpeg, libva, libdrm, EGL/GLES, Opus, OpenSSL 3, wayland-protocols and
wayland-scanner. The launcher also needs [Quickshell](https://quickshell.org), Python 3, and the Google Sans Flex and
Material Symbols Rounded fonts.

```sh
cmake -S . -B build -G Ninja -DCMAKE_INSTALL_PREFIX=$HOME/.local
cmake --build build
cmake --install build      # adds "natiflink" to the application menu
```

## Use

```sh
natiflink                     # find a host, pair if needed, open Big Picture
natiflink --host my-pc        # a host outside the local network (VPN)
natiflink --desktop on        # the desktop instead of Big Picture
natiflink --size 2560x1440 --bitrate 50000
natiflink --help              # every option
```

On first use, type the 4-digit code into Steam on the host. While streaming, `Ctrl+Alt+Shift` +
`Q` quits, `F` toggles fullscreen, `M` relative mouse, `S` statistics.

If a game is already running on a Linux host with an AMD GPU, the launcher resumes it instead of opening Big Picture.
This needs key-based SSH access to the host.

## Status

| Feature | State |
|---|---|
| Pairing, HEVC at 1080p and 1440p 60 fps, stereo sound, Big Picture | works with Steam on a Linux host |
| H.264, 10-bit HEVC, AV1, 5.1/7.1, recovery after loss | tested against a simulated host |
| HDR10 to SDR | conversion tested, never received from a real host |
| Xbox gamepads | work |
| Other gamepads, rumble, touch | written, not confirmed |
| PyroWave, Valve relay (SDR), microphone | missing |

Developed on one laptop (Intel N100, niri). Reports from other hardware are welcome.

## Picture freezing over a VPN

A VPN puts the whole stream in a single flow, and Linux's `fq` queue caps a flow at 100 packets, which
truncates large frames. On a Linux host, with your own network interface:

```sh
sudo tc qdisc replace dev eth0 root fq flow_limit 2000    # until reboot
```

## Credits and license

natiflink is licensed under GPL-3.0-or-later. Code in `third_party` keeps its own license:

- [IHSlib](https://github.com/mariotaku/ihslib) by Mariotaku, from the [kxn fork](https://github.com/kxn/ihslib),
  LGPL-3.0-or-later, [modified](third_party/ihslib/NATIFLINK-CHANGES.md).
- [protobuf-c](https://github.com/protobuf-c/protobuf-c), BSD.
- Message definitions from [SteamDatabase/Protobufs](https://github.com/SteamDatabase/Protobufs).

This is an independent project, not affiliated with Valve. Steam and Steam Link are trademarks of Valve Corporation.
