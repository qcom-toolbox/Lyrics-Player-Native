# PearLyrics Native

[![Build](https://github.com/qcom-toolbox/Lyrics-Player-Native/actions/workflows/build.yml/badge.svg)](https://github.com/qcom-toolbox/Lyrics-Player-Native/actions/workflows/build.yml)

A native port of **Pear Music Animated Lyrics** (the Electron app in
`Lyrics-Player-GUI`) for macOS, Windows and Linux. There is no web view, no
HTML and no CSS. Every screen, animation and control is drawn with Skia on the
GPU: Metal on macOS, and Vulkan on Windows and Linux with OpenGL as the
fallback. If no GPU API works, it falls back to the CPU. The panel's status line names the API in use.

![PearLyrics Native showing Jingle Bells in Instagram Block mode](docs/demo.gif)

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
| Drawing, text shaping, image decoding | Skia (JetBrains fork): prebuilt on macOS, built from source with Vulkan on Windows and Linux |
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

### Skia with Vulkan (Windows and Linux)

JetBrains' prebuilt Skia has no Vulkan, so on Windows and Linux the first
configure builds Skia from source with [`cmake/BuildSkia.cmake`](cmake/BuildSkia.cmake).
This happens once and takes about 30–60 minutes. The result goes into
`third_party/skia-vulkan`.

Skia's own build tools need **git** and **Python 3** on the build machine.
Python is used only while building and is not part of the app. On Windows,
installing LLVM (clang-cl) is recommended so Skia builds with its preferred
compiler.

To skip the source build and use the prebuilt OpenGL-only Skia, add
`-DSKIA_VULKAN=OFF` to the configure command.

### Windows (10/11, x64 or arm64)

Use Visual Studio 2022 with the "Desktop development with C++" workload, and
install curl through vcpkg. Skia uses the static `/MT` runtime, so use the
static triplet (`arm64-windows-static` on ARM):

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

This produces `build\PearLyrics.exe`, with `icudtl.dat` (ICU's text data)
next to it; keep the two together. Uptempo captures system audio through
WASAPI loopback.

### Linux (x64 or arm64)

Debian or Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build pkg-config python3 git libcurl4-openssl-dev libfontconfig1-dev libgl-dev libegl-dev libpulse-dev libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libwayland-dev libxkbcommon-dev libdecor-0-dev
```

Fedora:

```bash
sudo dnf install gcc-c++ cmake ninja-build pkgconf python3 git libcurl-devel fontconfig-devel mesa-libGL-devel mesa-libEGL-devel pulseaudio-libs-devel libX11-devel libXext-devel libXrandr-devel libXcursor-devel libXi-devel wayland-devel libxkbcommon-devel libdecor-devel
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
places. Vulkan needs a Vulkan driver (Mesa or your GPU vendor's). Without
one, the app uses OpenGL. For Uptempo, "System Audio" captures the default sink's PulseAudio (or
PipeWire-Pulse) monitor.

## Automatic builds

The [Build workflow](.github/workflows/build.yml) builds PearLyrics on every
push and pull request, for six targets:

| OS | arm64 | x64 |
| --- | --- | --- |
| macOS | `.app` (zip) | `.app` (zip), cross-built on Apple silicon |
| Windows | `PearLyrics.exe` (zip) | `PearLyrics.exe` (zip) |
| Linux | install tree (`.tar.gz`) | install tree (`.tar.gz`) |

Download them from a run's **Artifacts**.

Every push to `main` also publishes all six builds as a GitHub
**pre-release** named `v<version>-build.<run number>`. Pushing a `v*` tag
publishes a pre-release under that tag:

```bash
git tag v1.0.0 && git push origin v1.0.0
```

The Windows and Linux jobs build Skia with Vulkan once per commit of
`cmake/BuildSkia.cmake` and cache it; that first run is slow.

The macOS builds are only ad-hoc signed. The first time you open one, use
right-click → Open.

The Windows builds are not code-signed. Microsoft Defender's machine-learning
detection has flagged some of them as `Trojan:Win32/Bearfoos.A!ml`. The `!ml`
means a guess from a model, not a match against known malware: an unsigned,
brand-new exe that makes network requests, captures system audio and can
restart itself matches what the model looks for. To keep the file, open
**Windows Security → Protection history**, select the detection and choose
**Actions → Allow on device**. If you see this, please report a false
positive to Microsoft at <https://www.microsoft.com/wdsi/filesubmission>.
Every build is made from this repository by the public
[Build workflow](.github/workflows/build.yml).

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

## Demo mode

Demo mode plays a `.lrc` file on a loop without Pear running. It's how
[`docs/demo.gif`](docs/demo.gif) was recorded (Jingle Bells, which is in the
public domain).

```bash
PEARLYRICS_DEMO=song.lrc PEARLYRICS_DEMO_ART=cover.png PEARLYRICS_DATA_DIR=/tmp/pl-demo build/PearLyrics.app/Contents/MacOS/PearLyrics
```

- `PEARLYRICS_DEMO`: the `.lrc` file to play.
- `PEARLYRICS_DEMO_ART` (optional): a cover image for the background colours.
- `PEARLYRICS_DATA_DIR` (optional): a separate data folder, so the demo doesn't touch your real settings or lyrics cache.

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
| `src/gpu*` | Metal, Vulkan, OpenGL and CPU back-ends |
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
- The previous lyric line no longer flashes back for an instant before the next one. Pear reports the position in whole seconds, and Electron reset its clock back to that rounded value on every poll.

Other differences:
- On macOS, closing the window quits the app. The Electron app stayed in the Dock.
- Select menus are drawn by the app instead of using the OS's native menu.
- Saved audio devices are stored by device name.
- On Linux, "System Audio" opens the PulseAudio monitor directly.
- Text widths are within about 1.5% of Chrome's. Chrome applies SF Pro's optical size in a way that isn't fully public.
