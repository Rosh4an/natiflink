First public release of natiflink, a native Steam Remote Play client for Linux and Wayland.

**Arch Linux, CachyOS and derivatives:** download the `.pkg.tar.zst` file below, then

```sh
sudo pacman -U ./natiflink-*.pkg.tar.zst
```

Other distributions: see [Build](https://github.com/Rosh4an/natiflink#build).

- HEVC at 1080p and 1440p, 60 fps, hardware decoded with VAAPI
- Launcher in English and French that resumes the game already running on the host
- Xbox gamepads, keyboard and mouse, stereo sound

Tested on one Intel laptop with one Linux host (AMD GPU). HDR, AV1, 5.1/7.1 sound and other gamepads
have not been confirmed with a real host yet: reports are welcome.
