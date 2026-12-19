# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.1.0] - 2026-12-19

### Added
- Native GTK4 and GStreamer desktop client (`seaavey-live`) with live preview, stats bar, and audio level meters.
- Screen and window capture on Wayland via XDG Desktop Portal + PipeWire (`target-object` serial / `path` node ID routing), plus native X11 window capture and V4L2 webcam capture.
- Output presets for portrait (`720x1280`, `1080x1920` — 9:16) and landscape (`1280x720`, `1920x1080` — 16:9) with dynamic preview sizing, `1/1` pixel aspect ratio locking, and crop-to-fill or letterbox framing.
- Hardware H.264 encoder auto-detection (`nvh264enc`, `qsvh264enc`, `vah264enc`, `vah264lpenc`) with fallback to `x264enc`.
- Separate microphone and desktop monitor audio mixing over PipeWire/PulseAudio with independent volume and mute controls.
- Memory-only stream key handling with secret redaction across logs and error messages.
- Offline **Local test** mode (`Tes lokal`) and headless `--test-record` FLV output mode.
- Meson test suites (`config` and `engine`) and AppImage packaging script (`packaging/build-appimage.sh`).
