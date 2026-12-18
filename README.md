<img src="Resources/Icon/StageRack-1024.png" width="128" alt="StageRack icon">

# StageRack

A plugin host for **live sound** on macOS: racks of plugins in series, snapshots, MIDI control, a built-in automixer, and an engine built for **zero added latency** and small buffers (16–32 samples). Universal app (Apple Silicon and Intel), macOS 11+.

> **Beta software.** Test it thoroughly before relying on it at a real show. See [NOTICE.md](NOTICE.md) (no warranty).

*Italiano: [README.it.md](README.it.md). The manual and the technical documents are in Italian for now.*

## Highlights
- **No added latency**: every rack, chain, bus and send runs inside the audio device callback.
- **Multicore**: racks run in parallel on real-time threads that join the CoreAudio *Audio Workgroup*; adaptive (one core when the load is low).
- **Heavy block-based plugins**: StageRack measures each plugin and spreads their heavy "hops" across callbacks (also live, without clicks), and keeps a core awake only for plugins that need it.
- **Racks** of 8 plugin slots, mono/stereo I/O, multiple outputs, chained racks, latency groups A–H, meters, trim, gain, mute/solo/bypass.
- **True bypass**: a bypassed plugin stops completely and uses no CPU (10 ms fade).
- **Buses, sends and folders** (per session), Pro Tools-style rack views.
- **Live view** for concerts and touch monitors: one rack at a time with the plugin editor inside, plus a second-screen overview.
- **Automixer** with gain sharing, groups A–D, meters window, zero latency.
- **Snapshots** recalled by MIDI (Program Change, CC), **tap tempo** (MIDI clock, OSC, audio detection, MIDI/OSC out), **MIDI mapping** of any control (MIDImix and nanoKONTROL2 profiles).
- **Safety**: autosave and crash recovery, automatic restart after a crash, dropout counter and log, system warnings (Low Power, thermal, memory), optional plugin isolation in separate processes, start-up even when `coreaudiod` is stuck, **Show mode** (no sleep, no Time Machine, Wi-Fi off).
- **Built-in performance and latency test**, and a numeric audio-quality battery (`--audio-quality-test`).
- **Formats**: Audio Units (v2/v3), VST3, CLAP (own host), LV2.
- **Updates** from GitHub releases, verified before installing.

## Install
1. Download `StageRack-<version>-macOS11-universal.zip` from the [latest release](https://github.com/Bio00/StageRack/releases), unzip, move `StageRack.app` to *Applications*.
2. The app is signed ad hoc, not notarized (there is no Apple Developer ID). The first time, macOS blocks it: open **System Settings → Privacy & Security**, scroll to the message about StageRack and click **Open Anyway** (on older macOS: right-click → Open).
3. Allow microphone access when asked: without it CoreAudio delivers silent inputs.

**Do not update during a show**: the audio stops for a few seconds.

## Build
Requires Xcode Command Line Tools, `cmake` and `ninja` (`brew install cmake ninja`).
```bash
git clone --recursive https://github.com/Bio00/StageRack.git
cd StageRack
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```
The app is `build/StageRack_artefacts/Release/StageRack.app`. Tests: `StageRack --selftest` (see [docs/ARCHITETTURA.md](docs/ARCHITETTURA.md)). `scripts/package.sh` makes the signed zip.

## Documentation
- [Manual](docs/MANUALE.md) (Italian): every function, shortcuts, tests.
- [Measurements](docs/MISURE.md) (Italian): multicore, stability, automixer.
- [Architecture and developer notes](docs/ARCHITETTURA.md) (Italian).
- [Changelog](CHANGELOG.md) and [history of earlier functions](docs/STORIA-FUNZIONI.md).

## Reporting problems
In the app: **StageRack menu → Report a Problem…** shows a short report (version, Mac, audio device, plugin names, end of the dropout log) with your name, computer name and file paths removed, and lets you copy it or open a GitHub issue. Nothing is ever sent automatically. See [PRIVACY.md](PRIVACY.md). Security issues: [SECURITY.md](SECURITY.md). Contributing: [CONTRIBUTING.md](CONTRIBUTING.md).

## License
StageRack is free software under the **GNU AGPL v3** ([LICENSE](LICENSE)); it is built on [JUCE](https://juce.com) (AGPLv3 or commercial) and uses the [CLAP](https://github.com/free-audio/clap) headers (MIT). Third-party notices and trademarks: [NOTICE.md](NOTICE.md). The name and icon "StageRack" are not covered by the license (see NOTICE).
