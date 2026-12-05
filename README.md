# PearLyrics Native

[![Build](https://github.com/qcom-toolbox/Lyrics-Player-Native/actions/workflows/build.yml/badge.svg)](https://github.com/qcom-toolbox/Lyrics-Player-Native/actions/workflows/build.yml)

A native port of **Pear Music Animated Lyrics** (the Electron app in
`Lyrics-Player-GUI`) for macOS, Windows and Linux. There is no web view, no
HTML and no CSS. Every screen, animation and control is drawn with Skia on the
GPU: Metal on macOS and OpenGL on Windows and Linux, with a CPU fallback.

It has the same features, settings and look as the Electron app:
- Pear API polling and WebSocket.
- LRCLIB lookup and the lyrics cache.
- Manual `.lrc` files.
- Every lyric mode: Word by Word, Build-Up, Instagram Block and the Sideways slider.
- Both themes: Melancholic and Vivid.
- Uptempo mode with system-audio capture and the bar visualiser.
- Custom backgrounds.
- GPU and VSync toggles.
- The debug console.

Settings use the same keys and defaults as the Electron app's `localStorage`.

## Stack

| Part | Library |
| --- | --- |
| Window, input, file dialogs | SDL3 (fetched, linked statically) |
| Drawing, text shaping, image decoding | Skia (prebuilt, from JetBrains skia-pack) |
| HTTP | libcurl (system) |
| WebSocket | built in (`src/net.cpp`) |
| Audio capture | miniaudio (WASAPI loopback, PulseAudio monitor) and a CoreAudio process tap on macOS |
| JSON | nlohmann/json |

CMake downloads everything except libcurl the first time you configure.

## Build

You need CMake ≥ 3.24, Ninja, and a C++20 compiler.

### macOS (13+, Apple silicon or Intel)

```bash
brew install cmake ninja
```

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build
```

```bash
open build/PearLyrics.app
```

libcurl comes from the macOS SDK. Capturing system audio for Uptempo needs
macOS 14.2 or later; the first time, macOS asks for permission to record
system audio.

### Windows (10/11, x64)

Use Visual Studio 2022 with the "Desktop development with C++" workload, and
install curl through vcpkg. The prebuilt Skia uses the static `/MT` runtime,
so use the static triplet:

```bash
vcpkg install curl:x64-windows-static
```

From a "x64 Native Tools Command Prompt for VS 2022":

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=%VCPKG_ROOT%/scripts/buildsystems/vcpkg.cmake -DVCPKG_TARGET_TRIPLET=x64-windows-static
```

```bash
cmake --build build
```

This produces `build\PearLyrics.exe`. Uptempo captures system audio through
WASAPI loopback.

### Linux (x64 or arm64)

Debian or Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build pkg-config libcurl4-openssl-dev libfontconfig1-dev libfreetype-dev libgl-dev libpulse-dev libx11-dev libxext-dev libwayland-dev libxkbcommon-dev
```

Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build pkgconf libcurl-devel fontconfig-devel freetype-devel mesa-libGL-devel pulseaudio-libs-devel libX11-devel libXext-devel wayland-devel libxkbcommon-devel
```

Then:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

```bash
cmake --build build
```

```bash
sudo cmake --install build
```

The install puts the binary, a `.desktop` entry and the icon in their usual
places. For Uptempo, "System Audio" captures the default sink's PulseAudio (or
PipeWire-Pulse) monitor.

## Automatic builds

The [Build workflow](.github/workflows/build.yml) builds PearLyrics on every
push and pull request, for six targets:

| OS | arm64 | x64 |
| --- | --- | --- |
| macOS | `.app` (zip) | `.app` (zip), cross-built on Apple silicon |
| Windows | `PearLyrics.exe` (zip) | `PearLyrics.exe` (zip) |
| Linux | install tree (`.tar.gz`) | install tree (`.tar.gz`) |

Download them from a run's **Artifacts**. To publish them as a GitHub release,
push a version tag:

```bash
git tag v1.0.0 && git push origin v1.0.0
```

The macOS builds are only ad-hoc signed. The first time you open one, use
right-click → Open.

## Where data is kept

| OS | Folder |
| --- | --- |
| macOS | `~/Library/Application Support/qcom-toolbox/PearLyrics/` |
| Windows | `%APPDATA%\qcom-toolbox\PearLyrics\` |
| Linux | `~/.local/share/qcom-toolbox/PearLyrics/` |

This folder holds:
- `storage.json`: the settings and the lyrics cache, using the same keys as the Electron app.
- `settings.json`: the GPU and VSync toggles.
- `art-cache/`: cached cover art.

## Source layout

| File | What it does |
| --- | --- |
| `src/main.cpp` | Window, event loop, frame pacing |
| `src/app.*` | The app logic, ported from `app.js`: polling, lyric timing, modes, Uptempo |
| `src/stage.*` | Draws the background, vignette, bars and lyrics, with the CSS animations computed from the clock |
| `src/panel.*` | The control panel and all its controls |
| `src/text.*` | Fonts, shaping (HarfBuzz and ICU through SkShaper), letter-spacing, optical size |
| `src/lyrics.*` | Pear state normalisation, LRC parsing, LRCLIB lookup, lyrics cache |
| `src/art.*` | Cover download, decoding, palette, disk cache |
| `src/audio.*`, `audio_tap_mac.mm` | System-audio capture and an AnalyserNode-equivalent FFT |
| `src/gpu*` | Metal, OpenGL and CPU back-ends |
| `src/net.*` | HTTP (curl) and the WebSocket client |
| `src/platform*` | Native fonts, dialogs and relaunch, per OS |
| `src/settings.*` | `localStorage` emulation and render settings |

## Differences from the Electron app

These Electron bugs are fixed rather than copied:
- The instrumental ♪ now breathes at its intended 2.4 s. Electron ran it at 900 ms, because an inline duration overrode both animations.
- Vivid words shine at the Vivid theme's own 1.6 s, rather than the 1.8 s that was forced on both themes.
- With End Early, the line's glow fades out together with the text. Electron cut the glow off the moment the fade started.
- The "Awaiting host:port…" message no longer restarts its pulse on every poll.
- Number fields ignore text that isn't a number yet, such as an empty field or a lone "-". Electron saved `NaN` (Lead) or `0`.
- Switching to Vivid no longer flashes the background with a leftover pulse.

Other differences:
- On macOS, closing the window quits the app. The Electron app stayed in the Dock.
- Select menus are drawn by the app instead of using the OS's native menu.
- Saved audio devices are stored by device name.
- On Linux, "System Audio" opens the PulseAudio monitor directly.
- Text widths are within about 1.5% of Chrome's. Chrome applies SF Pro's optical size in a way that isn't fully public.
