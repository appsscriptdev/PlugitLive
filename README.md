# PlugitLive

**Your favorite AU and VST3 plugins, live on stage—built from the ground up for Apple Silicon.**

PlugitLive is a fast, ultra-low-latency live plugin rack for macOS (Apple Silicon / ARM64), inspired by Waves SoundGrid Native and LiveProfessor—without proprietary hardware lock-in. Route any audio interface, stack any AudioUnit or VST3 plugins, keep every channel phase-locked automatically, and recall surgical snapshots mid-show in a single click.

---

## Why PlugitLive?

### Surgical Scoped Snapshots & Snapshot Groups
Live shows move fast—and you shouldn't have to overwrite your whole mix just to change one setting for the next song.
- **Instant Recall**: Switch snapshots right from the **top-right dropdown** in the main window (or press `⌘1`–`⌘9`).
- **Limit Scope to Any Plugin or Parameter**: When saving a snapshot, choose whether to capture an entire plugin's state, channel gain/mute, or **only specific parameters**. Want a snapshot that changes *only* the Key and Scale in Waves Tune while leaving your EQ, compression, reverb, and every other channel completely untouched? Search for `Key` and `Scale`, check those two boxes, and save.
- **Snapshot Groups**: Define reusable scope groups (like *"Keys"* or *"Reverb"*) with mutually exclusive snapshots underneath, accessed via a layered submenu dropdown in the top bar—allowing multiple groups to stay active simultaneously while preserving standalone ungrouped snapshots.
- **Manage & Re-Capture Anytime**: Update an active snapshot's live values (`⇧⌘K`), edit its scope later, rename, or organize your snapshots in the **Manage Snapshots** window.

### Cue Set Lists, Custom Hotkeys & CoreMIDI Recall
- **Pop-Out Cue Set List (`⌘L`)**: Build song-by-song cues in a dedicated **Cue Set List** window, picking one snapshot per Snapshot Group plus any ungrouped snapshots for each song.
- **Show Transport & Custom Hotkeys**: Step cleanly through your set with `< Prev` / `Next >` (`⌘[` / `⌘]`), double-click cues to fire, or assign a custom per-cue hotkey combination.
- **CoreMIDI Recall & MIDI Learn**: Enable MIDI in **Settings** (`⌘,`) to choose a MIDI input device (or **All MIDI Inputs**), then click **Assign MIDI Note** directly in Snapshot and Cue editors for hands-free pedal or controller recall.

### Flexible, Reorderable Channel Strips
- **Organize Your Rack Your Way**: Drag channels by their grip handle (or click `<` / `>`) to arrange your strips in any order.
- **Clean In-to-Out Signal Flow**: Every strip starts with an **Input** routing dropdown (Mono or Stereo pairs), flows through a flexible stack of **Plugin Slots** (add or remove slots on the fly), and ends with an **Output** routing dropdown.
- **Fast Plugin Search & Control**: Cached AU and VST3 dropdowns with instant text search, one-click native plugin editor windows (`E`), and instant bypass toggles (`B`).

### Always In Sync, Zero Guesswork
- **Per-Channel Delay & Sync Gauge**: Each strip displays its own plugin latency and the exact compensation delay applied to keep every channel locked in time with your highest-latency chain.
- **Live Performance Gauges**: Real-time **CPU load** bar (with peak-hold and XRUN counter) and **Total Round-Trip Latency** readout sit right in the top bar so you always know how much headroom you have.
- **Mix & Match Any Interfaces**: Select independent Input and Output audio interfaces in **Settings** (`⌘,`) with full multi-channel support.

### Worry-Free Sessions & Auto-Save
- **Show Files (`.plugitlive`)**: Save and load complete setups—channels, routing, plugin states, and snapshots—from the macOS **File** menu.
- **Automatic Safety Net**: Your active session auto-saves every **30 seconds** and automatically on quit, restoring right where you left off when you reopen PlugitLive.

---

## Download & Install (macOS ARM64)

Pre-built **semi-signed (ad-hoc signed)** `.dmg` installers are available on [GitHub Releases](https://github.com/appsscriptdev/PlugitLive/releases):

1. Download `PlugitLive-0.2.0-arm64.dmg` and drag **PlugitLive.app** into **Applications**.
2. Because the build is ad-hoc signed rather than Apple Developer notarized, macOS Gatekeeper may ask for confirmation on first launch. Either:
   - Right-click `PlugitLive.app` → **Open** (or **System Settings → Privacy & Security → Open Anyway**), **or**
   - Clear the quarantine flag in Terminal:
     ```bash
     xattr -cr /Applications/PlugitLive.app
     ```

## Keyboard Shortcuts

| Shortcut | Action |
| --- | --- |
| `⌘N` | New Session |
| `⌘O` | Open Session... |
| `⌘S` / `⇧⌘S` | Save / Save Session As... |
| `⌘,` | Audio & Plugin Settings |
| `⌘K` | Save New Scoped Snapshot... |
| `⇧⌘K` | Update Active Snapshot |
| `⌘L` | Open Cue Set List... |
| `⌘[` | Fire Previous Cue |
| `⌘]` | Fire Next Cue |
| `⌘1` – `⌘9` | Recall Snapshot 1–9 |

---

## Under the Hood (Apple Silicon Architecture)

For engineers and power users who want to know how PlugitLive achieves hardware-minimum latency and glitch-free live stability on M-series Macs:

- **Direct CoreAudio HAL + Zero-FIFO Private Aggregate Device**: Instead of bridging separate input/output devices through a software ring-buffer FIFO, `CoreAudioHalDriver` uses a single `AudioDeviceCreateIOProcID` callback for duplex interfaces and automatically creates a Private CoreAudio Aggregate Device (`AudioHardwareCreateAggregateDevice` with high-quality drift compensation and zero extra software buffering) whenever input and output devices differ.
- **Apple Silicon M4 Real-Time Worker Pool**: Independent channel strips process concurrently across Performance cores using Mach `THREAD_TIME_CONSTRAINT_POLICY`, `os_workgroup_join` (`kAudioDevicePropertyIOThreadOSWorkgroup`), and sub-microsecond hybrid spin-before-sleep synchronization (toggleable in Settings) to minimize wake jitter at 32/64-sample buffer sizes.
- **Lock-Free RCU Audio Graph**: Adding/removing channels, reordering strips, loading/unloading plugins, and toggling bypass publish immutable `RenderGraph` snapshots atomically with epoch-based reclamation—zero mutexes and zero heap allocations on the audio thread.
- **Exact Block-Size Plugin Preparation & Sample-Accurate PDC**: Plugins are prepared with the exact active hardware buffer size (avoiding inflated internal lookahead buffers), driven by a shared lock-free `MasterPlayHead` (`AudioPlayHead`), sanitized for `NaN`/`Inf` outputs, and aligned via clickless power-of-two `LatencyDelayLine`s.
- **Out-of-Process Plugin Scanner**: `PlugitLiveScanner` runs isolated child processes (`NSApplicationActivationPolicyProhibited` so no Dock icon bounces) with per-plugin timeouts and persistent XML caching in `~/Library/Application Support/PlugitLive/PluginCache.xml`.

---

## Building from Source

```bash
git clone --recursive https://github.com/appsscriptdev/PlugitLive.git
cd PlugitLive
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j 8
```

### Run Backend & Live HAL Tests

```bash
./build/PlugitLiveTests_artefacts/Release/PlugitLiveTests
```

### Package Semi-Signed DMG

```bash
./scripts/package_dmg.sh 0.2.0
```
