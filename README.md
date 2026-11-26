# [Me Translate](https://github.com/salihcrkz/Me-Translate-)

[![Release](https://img.shields.io/github/v/release/salihcrkz/Me-Translate-?display_name=tag&style=flat-square&color=84C914&labelColor=181A1D)](https://github.com/salihcrkz/Me-Translate-/releases)
[![Build](https://img.shields.io/github/actions/workflow/status/salihcrkz/Me-Translate-/release.yml?style=flat-square&label=CI&labelColor=181A1D)](https://github.com/salihcrkz/Me-Translate-/actions)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-181A1D?style=flat-square&logo=cplusplus&logoColor=EAECEF)](#build-from-source)
[![Platforms](https://img.shields.io/badge/OS-Windows%20%7C%20macOS%20%7C%20Linux-181A1D?style=flat-square)](#build-from-source)
[![MIT licensed](https://img.shields.io/badge/license-MIT-181A1D?style=flat-square)](./LICENSE)

A fast, native dark-mode desktop translator for **Windows**, **macOS**, and **Linux**, powered by NVIDIA NIM (`nvidia/riva-translate-4b-instruct-v2`).

<p align="center">
  <img src="./assets/demo.gif" alt="Me Translate dark-mode live streaming demo" width="820" />
</p>

<p align="center">
  <sub>Prefer video? <a href="./assets/demo.mp4">Watch the MP4 demo</a> · <a href="./assets/preview.png">View static preview</a></sub>
</p>

- **Native & lightweight** — Pure C++20 (~220 KB on Windows), zero Electron/Python runtime overhead
- **Instant selection translate** — Highlight text anywhere and translate in place via global hotkeys
- **Live SSE streaming** — Persistent HTTP/2 + TLS connection pooling with debounced auto-translate as you type
- **37 languages** — English + 36 languages with automatic 2-hop English pivoting for non-English pairs
- **Reverse swap & one-click replace** — `⇄` moves output back to Source and reverse-translates; **Replace** pastes directly into your previous app
- **Customizable shortcuts & updater** — Change hotkeys in Settings on all OSes and check GitHub Releases directly from the app

## Coming Soon

- **Speech-to-Text (STT)** — Speak directly into the app via hotkey and translate your voice in real time
- **Text-to-Speech (TTS)** — Play back source text and translations with natural voice synthesis

## Shortcuts

All shortcut keys (`T`, `Q`, `S`) can be customized inside **Settings** without restarting the app.

| Action | Windows / Linux | macOS |
| --- | --- | --- |
| Translate selected text | `Ctrl + Alt + T` | `Cmd + Opt + T` |
| Open / hide window | `Ctrl + Alt + Q` | `Cmd + Opt + Q` |
| Swap languages & reverse-translate | `Ctrl + Alt + S` | `Cmd + Opt + S` |
| Force immediate translation | `Ctrl + Enter` | `Cmd + Enter` |
| Hide window to tray | `Esc` | `Esc` |

## Requirements

- An **NVIDIA API key** (`nvapi-...`) from [build.nvidia.com](https://build.nvidia.com/nvidia/riva-translate-4b-instruct-v2)
- To build from source: **CMake 3.20+**, **Ninja**, and a **C++20** compiler:
  - **Windows:** Visual Studio 2022 Build Tools (MSVC x64) + Windows 10/11 SDK
  - **macOS:** Xcode Command Line Tools (`libcurl`, Cocoa, Carbon)
  - **Linux:** GCC/Clang, `pkg-config`, `libgtk-3-dev`, `libcurl4-openssl-dev`

## Build from Source

### Windows (MSVC x64)
```cmd
"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
"build\Me Translate.exe"
```

### macOS
```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
open "build/Me Translate.app"
```
> Grant **Accessibility** permission in System Settings to enable global `Cmd + Opt + T` selection capture.

### Linux
```bash
sudo apt-get update && sudo apt-get install -y ninja-build pkg-config libgtk-3-dev libcurl4-openssl-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/me-translate
```

## Setup

1. Launch **Me Translate** (starts in the system tray / menu bar).
2. Set your API key via the `NVIDIA_API_KEY` environment variable or inside **Settings**.
3. Press `Ctrl + Alt + Q` (or highlight text and press `Ctrl + Alt + T`) to translate.

## Architecture

```text
me-translate/
├── .github/workflows/release.yml   # Multi-OS CI/CD & GitHub Releases
├── assets/
│   ├── app.ico                     # Application icon
│   ├── demo.gif                    # Animated dark UI showcase
│   ├── demo.mp4                    # H.264 demo video
│   └── preview.png                 # Static dark UI preview
├── src/
│   ├── config.hpp / .cpp           # Cross-platform settings persistence
│   ├── json_mini.hpp / .cpp        # Zero-dependency UTF-8 JSON parser/serializer
│   ├── languages.hpp / .cpp        # 37 languages + English pivot planner
│   ├── sse_parser.hpp / .cpp       # OpenAI-compatible request & SSE stream parser
│   ├── updater.hpp / .cpp          # Semver + GitHub Releases update checker
│   ├── main.cpp / ui_theme.*       # Windows Win32 dark graphite UI
│   ├── translate_client.*          # Windows WinHTTP HTTP/2 client
│   └── platform/
│       ├── posix/                  # libcurl HTTP/2 client (macOS & Linux)
│       ├── macos/                  # Cocoa/AppKit native UI
│       └── linux/                  # GTK3 native UI
└── CMakeLists.txt
```

## License

Me Translate is provided under the MIT license. See [LICENSE](./LICENSE).
