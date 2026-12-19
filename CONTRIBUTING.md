# Contributing to Seaavey LIVE

Thank you for your interest in contributing to Seaavey LIVE.

## Development setup

Configure debug, release, and sanitizer builds using Meson:

```bash
# Standard development build
meson setup _build -Dbuildtype=debugoptimized
ninja -C _build

# AddressSanitizer + UndefinedBehaviorSanitizer build
meson setup _build-asan -Dbuildtype=debug -Db_sanitize=address,undefined
ninja -C _build-asan
```

Run the test suites before submitting any change:

```bash
meson test -C _build --print-errorlogs
ASAN_OPTIONS=detect_leaks=0 meson test -C _build-asan --print-errorlogs
```

Validate desktop integration files whenever modifying `data/`:

```bash
desktop-file-validate data/id.seaavey.Live.desktop
appstreamcli validate --pedantic --no-net data/id.seaavey.Live.appdata.xml
```

## Coding standards

- Target **C11 (`gnu11`)** with `warning_level=2` — all builds must remain warning-free.
- Preserve existing code style, small focused helpers, and GLib/GStreamer reference-counting hygiene (`g_autoptr`, `g_clear_object`, `g_object_add_weak_pointer`, explicit GstPad/GstElement unrefs).
- **Stream key privacy invariant**: never persist the RTMP stream key to disk, print it to stdout/stderr, or include it verbatim in logs or error banners. Keep secret redaction tests passing.

## Pull requests

1. Keep each pull request focused on a single bug fix or feature.
2. Add or update tests in [tests/](tests/) for behavior changes.
3. Verify `meson test -C _build --print-errorlogs` and clean builds pass locally before opening your PR.
4. By contributing, you agree that your contributions will be licensed under the [MIT License](LICENSE).
