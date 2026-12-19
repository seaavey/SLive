# Packaging

## AppImage

```bash
./packaging/build-appimage.sh            # outputs to dist/
APPIMAGETOOL=/path/to/appimagetool ./packaging/build-appimage.sh dist
```

The script performs the following steps:

1. Configures `_build-release` with `meson setup --buildtype=release` if absent and compiles via `ninja`.
2. Populates `dist/SeaaveyLIVE.AppDir` with the binary, desktop entry, SVG/PNG icons, AppStream metadata, `LICENSE`, and `AppRun`.
3. Invokes `appimagetool` to create `SeaaveyLIVE-<version>-<arch>.AppImage`.

> [!NOTE]
> The AppImage intentionally does **not** bundle GTK4, GStreamer, PulseAudio, PipeWire, or GPU drivers (VA-API/Mesa). Keeping those libraries provided by the host avoids ABI mismatches with graphics drivers and keeps the image lightweight. Target systems must provide the runtime dependencies listed in [README.md](../README.md) (`gtk4 >= 4.14`, `gstreamer >= 1.22` with base/good/bad/ugly/va/`gst-plugin-gtk4`, `libpulse`).

If GStreamer plugins are installed in a non-standard directory, run the AppImage with `GST_PLUGIN_PATH_1_0` pointing to that directory.

## Desktop integration files

- `data/id.seaavey.Live.desktop` — installed to `share/applications`
- `data/icons/id.seaavey.Live.svg` — installed to `share/icons/hicolor/scalable/apps`
- `data/id.seaavey.Live.appdata.xml` — installed to `share/metainfo`
- `data/style.css` — embedded in the binary via GResource

All installation paths honor `meson install --destdir`.

## Native system install

```bash
meson setup _build --buildtype=release --prefix=/usr
ninja -C _build
sudo ninja -C _build install
```
