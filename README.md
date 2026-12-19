# Seaavey LIVE

> Native Linux desktop app in C, GTK4, and GStreamer for low-overhead TikTok LIVE and RTMP streaming — without OBS, Electron, or a browser.

[![CI](https://github.com/seaavey/seaavey-live/actions/workflows/ci.yml/badge.svg)](https://github.com/seaavey/seaavey-live/actions/workflows/ci.yml)
![Version](https://img.shields.io/badge/version-0.1.0-1f6feb?style=flat-square)
[![License: MIT](https://img.shields.io/badge/license-MIT-2ea44f?style=flat-square)](LICENSE)
![Platform](https://img.shields.io/badge/platform-Wayland%20%7C%20X11-555555?style=flat-square)

**Seaavey LIVE** gives Linux streamers direct Wayland/PipeWire and X11 capture with hardware-accelerated H.264 encoding in a compact GTK4 interface. Stream keys remain strictly in memory — never written to config files, logs, or error messages.

> [!NOTE]
> Repository documentation and desktop metadata are in English; the graphical interface and CLI help text are currently localized in Indonesian.

## Quick start

Install build dependencies (Arch Linux example):

```bash
sudo pacman -S --needed base-devel meson ninja pkgconf \
  gtk4 gstreamer gst-plugins-base gst-plugins-good gst-plugins-bad gst-plugins-ugly \
  gst-plugin-va gst-plugin-gtk4 libpulse
```

For Wayland screen and window capture, install `xdg-desktop-portal` plus your compositor backend (`xdg-desktop-portal-hyprland`, `xdg-desktop-portal-gnome`, or `xdg-desktop-portal-kde`).

Build and launch:

```bash
meson setup _build --buildtype=release
ninja -C _build
./_build/seaavey-live
```

Expected result: opens the **Seaavey LIVE** window with live preview, encoder selection, and audio level meters ready to configure.

For AppImage packaging and system-wide installation, see the [Packaging guide](packaging/README.md).

## Features

- **Native Wayland & X11 capture**: Capture full screens, individual windows, or V4L2 webcams through XDG Desktop Portal + PipeWire on Wayland and native X11 capture on Xorg.
- **Portrait (9:16) and landscape (16:9) output**: Switch between `720x1280`, `1080x1920`, `1280x720`, and `1920x1080` presets with dynamic live preview and crop-to-fill or letterbox framing.
- **Hardware H.264 encoding**: Automatically selects NVENC, Intel Quick Sync, or VA-API hardware encoders, falling back safely to `x264enc` software encoding when needed.
- **Separate mic & desktop audio mixing**: Mix microphone and PipeWire/PulseAudio monitor sources with independent gain sliders, mute toggles, and real-time dB meters.
- **Offline pipeline verification**: Record FLV test files via **Local test** (`Tes lokal`) or headless `--test-record` without connecting to TikTok or an RTMP ingest server.
- **Memory-only stream keys**: Stream keys stay exclusively in memory, are omitted from `config.ini`, and are automatically redacted from logs and error banners.

## Requirements

| Component | Minimum version |
|---|---|
| GTK4 | 4.14 |
| GStreamer (`+ gst-plugin-gtk4`) | 1.22 |
| libpulse | 16 |
| Meson | 0.60 |
| Compiler (`GCC` / `Clang`) | C11 (`gnu11`) |

## Usage

### Desktop app

1. Open the **Koneksi** tab and enter your RTMP/RTMPS **URL server** and **Stream key** (from TikTok LIVE Center or your RTMP ingest endpoint).
2. Configure source (**Sumber**), resolution/FPS/bitrate/encoder (**Video**), and microphone/monitor levels (**Audio**).
3. Click **Tes lokal** for a 10-second offline FLV recording check, or **Mulai LIVE** to start streaming after confirmation.

Settings (excluding the stream key) are saved automatically to `~/.config/seaavey-live/config.ini`.

If GStreamer VA-API or x264 plugins live in a non-standard prefix, pass `GST_PLUGIN_PATH_1_0`:

```bash
GST_PLUGIN_PATH_1_0="$HOME/.cache/seaavey-live-deps/root/usr/lib/gstreamer-1.0" ./_build/seaavey-live
```

### Command-line interface

```bash
./_build/seaavey-live --version
./_build/seaavey-live --help
./_build/seaavey-live --test-record /tmp/test.flv --duration 10 \
  --width 1080 --height 1920 --fps 30 --bitrate 4000
```

Headless `--test-record` supports `--duration SEC`, `--width W`, `--height H`, `--fps N`, `--bitrate KBPS`, `--encoder ID`, and `--quiet`. Periodic telemetry prints `fps`, `kbps`, `dropped`, `rss`, and `cpu`. Inspect generated FLV streams with `gst-discoverer-1.0` or `ffprobe`.

### Optional TikTok session check helper

`scripts/tiktok-check.sh` checks whether a TikTok web session cookie has LIVE Studio access without writing cookies to disk or stdout. See the script header (`./scripts/tiktok-check.sh --help`) before use.

## Testing

```bash
meson test -C _build --print-errorlogs
```

- `config` — `GKeyFile` parsing, bounds clamping, RTMP URL/key validation, secret masking and redaction, bitrate recommendations, source type mapping.
- `engine` — GStreamer initialization, encoder detection, local FLV test recording, secret redaction in error messages, repeated start/stop cycles, dynamic portrait/landscape preview sizing.

## Project layout

```text
seaavey-live/
├── .github/          CI workflow, issue forms, pull request template
├── data/             GTK4 stylesheet, GResource manifest, desktop entry, AppStream XML, SVG icon
├── packaging/        AppImage build script and packaging notes
├── scripts/          Standalone utility scripts
├── src/              C11 application, GTK4 UI, GStreamer engine, PipeWire/X11/V4L2 capture
└── tests/            GLib unit and integration test suites
```

## Documentation

- [Packaging guide](packaging/README.md) — AppImage builds and system installation
- [Changelog](CHANGELOG.md) — version history
- [Contributing guide](CONTRIBUTING.md) — build setups, sanitizers, and style rules
- [Security policy](SECURITY.md) — stream key invariants and vulnerability reporting
- [Code of Conduct](CODE_OF_CONDUCT.md) — community expectations

## Contributing

Contributions are welcome — read [CONTRIBUTING.md](CONTRIBUTING.md) and our [Code of Conduct](CODE_OF_CONDUCT.md) before opening an issue or pull request.

## Security

Stream keys are never persisted to disk or emitted in logs; to report a vulnerability privately, see [SECURITY.md](SECURITY.md).

## License

Distributed under the MIT License. See [LICENSE](LICENSE).
