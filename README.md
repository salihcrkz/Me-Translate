# Me Translate

A fast, lightweight dark-mode desktop translator for **Windows**, **macOS**, and **Linux**, powered by NVIDIA NIM (`nvidia/riva-translate-4b-instruct-v2`).

## Highlights
- **Instant selection translate:** Highlight text in any app and press `Ctrl + Alt + T` (Windows) or `Cmd + Opt + T` (macOS).
- **Live auto-translate:** Translates as you type with a 350 ms debounce and live SSE token streaming.
- **37 languages:** English + 36 languages, with automatic 2-hop English pivoting for non-English pairs.
- **Reverse swap:** Click `⇄` (or `Ctrl + Alt + S`) to move the translation to the top and translate back.
- **Fast native footprint:** Written in C++20 with persistent HTTP/2 + TLS connection reuse, in-memory cache, and zero runtime bloat.
- **Built-in updater:** Checks GitHub Releases for new versions directly from the app.

## Requirements
- An **NVIDIA API key** (`nvapi-...`) from [build.nvidia.com](https://build.nvidia.com/nvidia/riva-translate-4b-instruct-v2).
- **Build tools:** CMake 3.20+, Ninja, and a C++20 compiler:
  - **Windows:** Visual Studio 2022 Build Tools (MSVC x64) + Windows 10/11 SDK
  - **macOS:** Xcode Command Line Tools (`libcurl`, Cocoa, Carbon)
  - **Linux:** GCC/Clang, `pkg-config`, `libgtk-3-dev`, `libcurl4-openssl-dev`

## Build & Run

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
> Grant **Accessibility** permission in System Settings if you want global `Cmd + Opt + T` selection capture.

### Linux
```bash
sudo apt-get update && sudo apt-get install -y ninja-build pkg-config libgtk-3-dev libcurl4-openssl-dev
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
./build/me-translate
```

## Setup & Shortcuts
1. Launch **Me Translate** (runs in the system tray / menu bar).
2. Set your API key either via the `NVIDIA_API_KEY` environment variable or inside **Settings**.
3. Use the shortcuts anywhere:
   - `Ctrl + Alt + T` (`Cmd + Opt + T` on macOS) — Translate selected text
   - `Ctrl + Alt + Q` (`Cmd + Opt + Q` on macOS) — Open or hide window
   - `Ctrl + Alt + S` (`Cmd + Opt + S` on macOS) — Swap languages & reverse-translate
   - `Ctrl + Enter` — Force immediate translation
   - `Esc` — Hide window to tray

## Project Structure
```text
me-translate/
├── .github/workflows/release.yml   # Multi-OS CI/CD & GitHub Releases
├── assets/app.ico                  # Application icon
├── src/
│   ├── config.hpp / .cpp           # Cross-platform settings persistence
│   ├── json_mini.hpp / .cpp        # Zero-dependency UTF-8 JSON parser/serializer
│   ├── languages.hpp / .cpp        # 37 languages + English pivot planner
│   ├── sse_parser.hpp / .cpp       # OpenAI-compatible request & SSE stream parser
│   ├── updater.hpp / .cpp          # Semver + GitHub Releases update checker
│   ├── main.cpp / ui_theme.*       # Windows Win32 dark UI
│   ├── translate_client.*          # Windows WinHTTP client
│   └── platform/
│       ├── posix/                  # libcurl HTTP/2 client (macOS & Linux)
│       ├── macos/                  # Cocoa/AppKit native UI
│       └── linux/                  # GTK3 native UI
├── tests/unit_tests.cpp            # Core unit tests
└── CMakeLists.txt
```

## License
MIT — see [LICENSE](LICENSE).
