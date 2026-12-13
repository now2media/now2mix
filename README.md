🇬🇧 **English** | [🇹🇷 Türkçe Dokümantasyon](README.tr.md)
<div align="center">
  <p><strong>Zero-Copy GPU Live Video Mixer & Broadcast Production Switcher for Linux, Windows, and macOS</strong></p>

  <p>
    <a href="https://github.com/now2media/now2mix/releases"><img src="https://img.shields.io/github/v/release/now2media/now2mix?style=flat-square&color=blue" alt="Latest Release"></a>
    <a href="https://github.com/now2media/now2mix/stargazers"><img src="https://img.shields.io/github/stars/now2media/now2mix?style=flat-square&color=gold" alt="GitHub Stars"></a>
    <a href="https://github.com/now2media/now2mix/discussions"><img src="https://img.shields.io/github/discussions/now2media/now2mix?style=flat-square&color=green" alt="Discussions"></a>
  </p>
  <p>
    <em>If you find <strong>now2mix</strong> useful for your broadcast or Linux video workflow, please consider giving it a ⭐ to help others discover the project!</em>
  </p>

  <p>
    <a href="https://github.com/now2media/now2mix/releases">📥 Download Binaries</a> •
    <a href="https://github.com/now2media/now2mix/discussions">💬 Join Discussions</a> •
    <a href="https://sdk.now2media.com">⚡ Powered by now2sdk</a>
  </p>
</div>

---
<div align="center">
  <img src="logo-mix.png" alt="now2mix" width="220"/>
  <h3>Open-Source Live Broadcast Switcher, Compositor, Audio Console, Recorder & Multi-Streamer</h3>
  <p>
    <a href="LICENSE"><img src="https://img.shields.io/badge/License-GPLv3-blue.svg" alt="License: GPLv3"/></a>
    <img src="https://img.shields.io/badge/Platform-Linux%20x64%20%7C%20Windows%20x64%20%7C%20macOS-lightgrey.svg" alt="Platform: Linux x64 | Windows x64 | macOS"/>
    <img src="https://img.shields.io/badge/Engine-now2sdk-orange.svg" alt="Engine: now2sdk"/>
    <img src="https://img.shields.io/badge/UI-Qt6%20%2F%20OpenGL-41CD52.svg" alt="UI: Qt6 / OpenGL"/>
    <a href="https://github.com/now2media/now2mix/releases/latest"><img src="https://img.shields.io/github/v/release/now2media/now2mix?label=Latest%20Release" alt="Latest Release"/></a>
  </p>
</div>

**now2mix** is a free, open-source live video production & broadcast switching application built with **Qt6 / OpenGL** and powered by the **[now2sdk](https://sdk.now2media.com)** broadcast engine for **Linux**, **Windows**, and **macOS**.

<img width="1960" height="1120" alt="now2mix" src="https://github.com/user-attachments/assets/9691b8c9-0a45-4c56-869a-68c8b1083a34" />

<img width="2600" height="1448" alt="now2mix2" src="https://github.com/user-attachments/assets/e5ddbabb-40db-4d54-9efa-494e5c9874f9" />


![now2mix 3-Monitor Studio Setup](now2mix-image/13.png)

---

## Direct Downloads (Ready-to-Run)

Official precompiled portable builds on GitHub Releases are **officially signed & pre-activated by now2media** (free to use with **no SDK evaluation watermark**). Download, extract, and launch immediately without installing compilers or SDKs:

| Platform | Package | Download Link |
|---|---|---|
| **Linux (x86_64 Portable Bundle)** | `now2mix-linux-x86_64.tar.gz` | [Download Latest Linux Release](https://github.com/now2media/now2mix/releases/latest) |
| **Windows (x64 Portable Bundle)** | `now2mix-win64.zip` | [Download Latest Windows Release](https://github.com/now2media/now2mix/releases/latest) |
| **macOS (Apple Silicon & Intel)** | `now2mix-macos-arm64.dmg` / `now2mix-macos-x86_64.dmg` | [Download Latest macOS Release](https://github.com/now2media/now2mix/releases/latest) |

> **Linux quick launch:** Extract the archive and run `./now2mix` inside the folder.  
> **Windows quick launch:** Extract the archive and double-click `now2mix.exe`.  
> **macOS quick launch:** Open the `.dmg` and drag `now2mix.app` to Applications.

---

## What's New in 0.1.6

- **Configurable Multiview Designer:** Added a dedicated Multiview tab in Output Settings with 4/10/20/34-View presets, PVW/PGM screen placement and swap controls, and per-window source routing.
- **10 Built-in Lower-Third GFX Templates:** Added 10 distinct broadcast Lower-Third `.gfxs` templates with preview thumbnails in `templates/gfx/`, bundled automatically on Linux, Windows, and macOS.
- **Visual GFX Editing in CG Designer:** Added an **Edit** button inside the GFX Editor tab to open `.gfxs` graphics directly in CG Designer with live sync back to the channel.
- **Fullscreen Designers:** Enabled maximize and fullscreen modes for **CG Designer** and **Mixer Layers** dialogs.
- **Input Position / PiP & Bidirectional Merge:** Added a dedicated Position / PiP tab with quick presets, crop, border, corner radius, and an interactive live preview canvas (drag and corner resize), plus smooth bidirectional **Merge** transitions between PiP overlays (or Scene sub-layers) and fullscreen.
- **Ubuntu 22.04 LTS & Broader Linux Compatibility:** Linux release packages are now built against Ubuntu 22.04 LTS (`GLIBC 2.35`) without bundling host GLIBC libraries so `.deb` and portable bundles run cleanly across Ubuntu 22.04+, Debian 12+, Fedora, and Arch.
- **Streamlined KJ & Output Workflow:** Restricted GFX and CG (KJ) inputs to overlay/DSK layers (removing PVW/CUT/AUTO clutter), clarified Outputs start/stop controls and red/green status indicators, fixed quick Add Input selection, duplicate title bar painting, and session autosave on exit.

---

## Features & Visual Tour

### 1. Multi-Monitor Studio: Multiview + Switcher + Live Video Scopes
Run the main production console alongside dedicated fullscreen or windowed secondary displays for **Live Multiview** (PGM/PVW + input grid with tally borders and per-source VU meters) and **Real-Time Video Scopes** (**Waveform**, **RGB Parade**, **Vectorscope**, and **RGB Histogram**):

![3-Monitor Multiview, Main Console and Video Scopes](now2mix-image/13.png)

---

### 2. Dual-Monitor Live Production Switcher & Flexible Inputs
- Independent **Preview (PVW)** and **Program (PGM)** monitors with real-time timecode, resolution/FPS readout, and broadcast stereo/multi-channel peak meters.
- **CUT**, **AUTO**, and manual **T-Bar** transitions supporting **Mix / Crossfade**, **Wipe**, **Dip**, and **Stinger Animation** folder sequences.
- **8x Downstream Overlay Slots (`OV 1–8`)** with configurable smooth fade transitions and per-bus visibility masking.
- Versatile input cards supporting **Media Files** (paused first-frame cueing, in/out scrubbing, loop), **Blackmagic DeckLink SDI/HDMI**, **NDI**, **VTP**, **IP Streams (SRT / RTMP / RTSP / UDP)**, **USB Capture**, **Images / Animated Sequences (`now2gfx`)**, and **Multi-Layer Mixer Scenes**.

![Main Switcher & Input Cards](now2mix-image/6.png)

![Live Production with Multi-Channel Sources & Mixer Scene](now2mix-image/12.png)

---

### 3. Multi-Layer Scene & PiP Compositor (Up to 10 Alpha Layers)
Compose rich picture-in-picture, split-screen, and graphic scenes directly on a GPU alpha canvas:
- Instant layout presets: **Full Screen**, **PiP BR/BL/TR/TL**, **Split Left / Split Right**.
- Pixel-accurate **X / Y / Width / Height** positioning with **Aspect Ratio Lock**, **Up / Down** z-order stacking, **0–90% per-edge Crop**, **Opacity**, **Border Width & Color**, and **Rounded Corners (%)**.

![Multi-Layer Mixer Scene Editor](now2mix-image/5.png)

---

### 4. 16-Channel Broadcast Audio Console & Multi-Track Sub-Mixer
- Studio fader strips per input plus **Master Fader** with high-resolution peak metering and **AFV** (Audio-Follow-Video), **ON**, and **PVW (PFL)** monitoring toggles.
- Expandable **Sub-Channel Mixer** for multi-channel (`2–16 ch`) SDI/NDI/Video inputs with stereo pair linking (**LINK 1-2**, **3 | 4**, **5 | 6**), per-channel trim faders, and bus assignment buttons.

![Audio Console Tab](now2mix-image/8.png)

![Expanded Sub-Channel Mixer Popup](now2mix-image/11.png)

![6-Channel Sub-Mixer Strips](now2mix-image/7.png)

---

### 5. Full Crosspoint Matrix & Per-Input Audio DSP
- Interactive **Crosspoint Routing Matrix** (`In 1..16 -> Main Out 1..16`) for routing any embedded track to any output channel.
- Input Trim gain, **Lip-Sync Audio Delay (ms)**, per-channel fader controls with pair linking, and **Gate / Compressor / EQ** processing.

![Audio Crosspoint Matrix](now2mix-image/9.png)

![Per-Channel Faders & Stereo Linking](now2mix-image/10.png)

---

### 6. Master Format, Stinger & Multi-Bus (`Outputs 1–4`) Engine
- Configure Master Production resolution/FPS (**720p** through **4K**, **25p / 29.97p / 30p / 50p / 59.94p / 60p**) and multi-channel audio format.
- Load **Stinger Animation** image-sequence folders with custom duration and cut point.
- Configure **4 independent internal output buses (`Out 1–4`)** feeding `Program`, `Program Clean`, `Preview`, or `Multiview`, each with independent `Overlay 1–8` checkboxes.

![Master Settings & Output Buses](now2mix-image/4.png)

---

### 7. Multi-Slot Program & Clean Recording (3x Simultaneous Recorders)
- Run up to **3 independent recorders (`Recorder 1–3`)** simultaneously targeting any Output bus.
- Choose container (**MP4 / MKV / MOV / TS**), hardware/software video encoder (**H.264 / NVENC / AMF / QSV / VAAPI**), audio encoder, bitrate, channel mapping, and automatic timed or live **File Splitting (`Split min`)**.

![Multi-Recorder Settings](now2mix-image/3.png)

---

### 8. Simultaneous Multi-Platform Live Streaming (Up to 5x Streams)
- Stream simultaneously to up to **5 RTMP / RTMPS / SRT targets** (YouTube Live, Twitch, Facebook Live, or custom RTMP/SRT servers).
- Independent source bus per stream, **Strict CBR**, encoder preset/profile/tune (`zerolatency`), custom FFmpeg encoder flags, and optional **local `.mp4` backup recording**.

![Multi-Destination Live Streaming](now2mix-image/2.png)

---

### 9. External Hardware, Network & Multi-Monitor Outputs
- Add unlimited configured output slots supporting **Blackmagic DeckLink SDI/HDMI**, **NDI**, **VTP**, **SRT (Caller / Listener)**, **Secondary Monitor Display Outputs (Fullscreen / Windowed)**, **Live Multiview**, and **Real-Time Video Scopes**.
- Active output configurations and running states persist automatically across application restarts.

![External Outputs & Multi-Monitor Configuration](now2mix-image/1.png)

---

## Building from Source

`now2sdk` ships completely **self-contained C++ headers** — you do **not** need to install FFmpeg, SDL2, Cairo, ThorVG, NDI, DeckLink, or VTP headers/development packages to compile `now2mix`. Only **CMake**, a **C++20 compiler**, and **Qt6** (`Widgets`, `OpenGL`, `OpenGLWidgets`, `Svg`) are required.

### Step 1 — Clone the Repository
```bash
git clone https://github.com/now2media/now2mix.git
cd now2mix
```

### Step 2 — Download and Place `now2sdk`
1. Download the latest **now2sdk** archive (Linux and/or Windows x64) from **[https://sdk.now2media.com](https://sdk.now2media.com)**.
2. Extract the downloaded files directly into the `SDK/` (Linux) and/or `win_SDK/` (Windows x64) directories at the root of the repository:

```text
now2mix/
├── SDK/                  <-- Linux now2sdk package goes here
│   ├── header/               (now2sdk.h, LSwitcher.h, LMultiview.h, ...)
│   ├── libnow2sdk.so
│   ├── libnow2sdk_qt.so
│   └── *.so*                 (bundled SDK runtime libraries)
├── win_SDK/              <-- Windows x64 now2sdk package goes here
│   ├── header/               (now2sdk.h, LSwitcher.h, LMultiview.h, ...)
│   ├── now2sdk.dll
│   ├── libnow2sdk.dll.a
│   ├── now2sdk_qt.dll
│   ├── libnow2sdk_qt.dll.a
│   └── *.dll                 (bundled SDK runtime DLLs)
└── ssl/                  <-- Optional: .pfx code-signing cert (skipped if empty)
```

---

### Step 3A — Build on Linux (CLI or Qt Creator)

**Prerequisites:**
- **Arch Linux:**
  ```bash
  sudo pacman -S cmake gcc qt6-base qt6-svg patchelf
  ```
- **Ubuntu / Debian:**
  ```bash
  sudo apt install build-essential cmake qt6-base-dev libqt6svg6-dev libqt6opengl6-dev patchelf
  ```

**Configure & Build:**
```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
```

After compilation finishes, a self-contained portable Linux bundle is created automatically at `build/now2mix/`:
```bash
./build/now2mix/now2mix
```
*(If `win_SDK/` is empty or MinGW-w64 is not installed, the optional Windows cross-compile step in post-build is skipped automatically without error.)*

---

### Step 3B — Cross-Compile Windows x64 from Linux

**Prerequisites:** MinGW-w64 (`x86_64-w64-mingw32-gcc`), `wget` or `curl`, `zstd`, `python3` (and optionally `osslsigncode` if placing a `.pfx` certificate in `ssl/`).

Place the Windows SDK files into `win_SDK/` and run:
```bash
./build_win64.sh
```
On first run, `download_win_qt_deps.sh` automatically downloads and configures the Windows Qt6 packages into `win_deps/mingw64/`, compiles `now2mix.exe`, bundles all required DLLs and Qt6 plugins into `build_win64/now2mix/`, and skips SSL Authenticode signing automatically if `ssl/` is empty.

---

### Step 3C — Native Build on Windows (Qt Creator / MinGW 64-bit)

1. Place the Windows SDK files into `win_SDK/`.
2. Open `CMakeLists.txt` in **Qt Creator** with a **Qt6 MinGW 64-bit** kit and click **Build**, or run in PowerShell/MinGW shell:
```powershell
cmake -B build -G "MinGW Makefiles" -DCMAKE_PREFIX_PATH="C:/Qt/6.8.0/mingw_64" -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```
The portable output folder is assembled at `build/now2mix/`.

---

## Note on Prebuilt Releases vs Self-Compiled Builds

- **Official Releases ([GitHub Releases](https://github.com/now2media/now2mix/releases/latest)):** Compiled and distributed by **now2media** with embedded commercial `now2sdk` keys — **100% free with zero watermark**.
- **Community / Custom Source Builds:** `src/SdkLicense.h` is intentionally excluded from Git (`.gitignore`). Without a commercial `now2sdk` license file, `now2mix` still compiles cleanly and runs with full functionality in `now2sdk` evaluation mode (displaying the `now2media` watermark). Commercial OEM licenses for custom commercial products built on `now2sdk` are available at **[https://sdk.now2media.com](https://sdk.now2media.com)**.

---

## License

`now2mix` is free and open-source software licensed under the **GNU General Public License v3.0 (GPLv3)** with a **`now2sdk` Section 7 Linking Exception** — see [`LICENSE`](LICENSE) for full terms.

- You are free to use, study, modify, and share `now2mix`.
- **Copyleft requirement:** Anyone who distributes modified or compiled versions of `now2mix` **must distribute their full `now2mix` source code under GPLv3**; proprietary closed-source redistribution or commercial repackaging without keeping changes open-source under GPLv3 is strictly prohibited.
- `now2sdk` itself remains proprietary software governed by the now2sdk Software License Agreement (`https://sdk.now2media.com`).
