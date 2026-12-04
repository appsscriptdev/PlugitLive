# PlugitLive

Ultra-low-latency live AU and VST3 plugin rack optimized for Apple Silicon (ARM64) Macs, inspired by Waves SoundGrid Native and LiveProfessor.

## Key Features

- **Native CoreAudio HAL + Zero-FIFO Private Aggregate Device**: Runs a single direct `AudioDeviceCreateIOProcID` callback for duplex interfaces and automatically creates a Private CoreAudio Aggregate Device with drift compensation (and zero software FIFO) when using separate input and output devices.
- **Apple Silicon Multi-Core DSP Pool**: Lock-free Mach real-time worker pool (`THREAD_TIME_CONSTRAINT_POLICY`) with `os_workgroup_join` and sub-microsecond hybrid spin-before-sleep synchronization.
- **Sample-Accurate PDC & Shared Master Clock**: Automatically aligns every channel strip to the highest-latency plugin chain via clickless `LatencyDelayLine`s and keeps all plugins locked to a shared `AudioPlayHead`.
- **Out-of-Process AU/VST3 Scanner & Cache**: Isolated `PlugitLiveScanner` child processes scan plugins without Dock bounce or host crash risk, caching results in `~/Library/Application Support/PlugitLive/PluginCache.xml`.
- **Flexible Channel Strips**: Reorder channels via drag-and-drop or `<` / `>` buttons, route mono/stereo hardware inputs and outputs, add/remove plugin slots, monitor per-channel delay/PDC compensation, and track real-time CPU load and XRUNs.
- **Session Save/Load, Auto-Save & Scoped Snapshots**: Save/open `.plugitlive` sessions, auto-save every 30s and on quit (`AutoSave.plugitlive`), and capture/recall **scoped snapshots** targeting specific plugins (`Full State`) or individual parameters (e.g., Waves Tune `Key`/`Scale`) from the top-right dropdown.

## Building (macOS Apple Silicon)

```bash
git clone --recursive https://github.com/appsscriptdev/PlugitLive.git
cd PlugitLive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
```

The built app bundle is output to `build/PlugitLive_artefacts/Release/PlugitLive.app` (with `PlugitLiveScanner` embedded inside `Contents/MacOS/`).

## Running Tests

```bash
./build/PlugitLiveTests_artefacts/Release/PlugitLiveTests
```

## Shortcuts

- `Cmd+N` — New Session
- `Cmd+O` — Open Session
- `Cmd+S` / `Shift+Cmd+S` — Save / Save As
- `Cmd+,` — Settings
- `Cmd+K` — Save Scoped Snapshot
- `Shift+Cmd+K` — Update Active Snapshot
- `Cmd+1`..`Cmd+9` — Recall Snapshot
