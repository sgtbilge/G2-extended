# G2-extended (G2fresh Spinoff)

> **Spinoff & Firmware Status Notice:** **G2-extended** is a spinoff of [r0main-f/G2fresh](https://github.com/r0main-f/G2fresh) built with the goal of supporting **augmented Nord Modular G2 / G2X firmware** (`G2X+ v2.00`) alongside rich classic editor workflows — while working out of the box today with Clavia's official **Nord Modular G2 OS v1.62** on real hardware and in the built-in Emulated G2.
>
> **Important:** The experimental `G2X+ v2.00` firmware extensions (14 custom DSP modules + per-voice PolyAT) are **not publicly released yet** pending discussion with Clavia DMI AB. No Clavia firmware binaries are ever distributed. By default, the 14 preview modules are hidden from the Module Bar so stock OS v1.62 users never accidentally place unplayable modules (they unlock automatically if a `v2.00` synth connects, or via **Settings > Show G2X+ v2.00 Modules (Preview)**).
>
> All credit for the original reverse-engineering, core editor, USB protocol, and full-machine G2 emulator belongs to upstream **G2fresh** (and Bruno Verhue's open-source editor).

A modern, native editor and emulator for the Clavia **Nord Modular G2 / G2X** (and augmented **G2X+ v2.00** firmware), for **macOS 11+ (Universal: Apple Silicon & Intel)**, **Windows 10+ (x64)**, and **Linux (x64)**. It runs as a stand-alone app and as a VST3/AU plugin.

**Documentation:** **[User Guide](docs/USER_GUIDE.md)** · **[G2X+ v2.00 Custom Modules & PolyAT Reference](docs/G2X_MODULES.md)** · **[Releasing & Signing Guide](docs/RELEASING.md)** · In-app **Help > Module Reference (`F1`)** & **Quick Reference (`⌘/`)**

## What G2-extended Adds

### Available Today on Stock Nord Modular G2 OS v1.62 (Hardware & Emulated G2)
- **Classic G2 Editor Workflows & Modernized UI**:
  - Unified **Patch Browser (`⌘B` / `Ctrl+B`)** combining a 3-pane Disk Library (instant search, clickable facets, firmware filters, Spacebar audition) with **Synth Patches** & **Synth Perfs** flash memory (Load, Store, Delete, Sort, Bank Import/Export).
  - **Parameter Pages & Overview (`⌘F` / `Ctrl+F`)** with 5×3 front-panel encoders, 120-knob drag-to-reorganize Overview grid, Global Parameter Pages for Performances, and MIDI CC auto-assignment.
  - **Patch Adjuster (`⌘3` / `Ctrl+3`)** 8-knob macro sculpting, **DXRouter** 32-algorithm FM diagrams, non-modal floating **Textpad (`⌘J`)**, one-click toolbar cable controls (`H`/`S`), right-click Variation & Patch Settings menus, and selectable Knob Control modes (`Vertical / Circular / Horizontal`).
  - **In-App Help**: Searchable **Module Reference (`F1` / right-click `Help...`)** covering every jack, signal rate, and parameter range, plus **Quick Reference & Shortcuts (`⌘/`)**.
- **Live View Hardware Sync & Expressive Telemetry**: Playable G2X front panel and 61-key keyboard synced with both the Emulated G2 and real USB G2/G2X hardware, with per-key velocity and high-contrast aftertouch pressure indicators, plus full **Release Velocity** support.

### Preview Support for Experimental G2X+ v2.00 Firmware *(Unreleased — Pending Discussion with Clavia)*
- **14 Custom DSP Modules & Per-Voice PolyAT**: Editor database, load estimator, and emulator hooks for 14 custom DSP56367 modules (WaveFold, TanhDrive, LPG, BitCrush, Diode303, Supersaw, SubOct, CombDamp, Z1Delay, RectMix, Euclidean, Turing, Maths, MathOps) and firmware-level per-voice Polyphonic Aftertouch — hidden by default via **Settings > Show G2X+ v2.00 Modules (Preview)** until a `v2.00` synth connects.
- **Patch Firmware Compatibility Tracking & Guards**: Automatic detection of minimum/recommended firmware (`Stock`, `v2.00`, `v2.00*`), header metadata tags, Patch Browser badges/filters, and pre-upload guards when talking to stock OS v1.62 hardware.

---

## Upstream G2fresh Background

Clavia's last editor (v1.62) is a 32-bit Carbon app on the Mac and depends on a proprietary kernel driver on Windows, so it no longer runs on current systems. G2fresh is a rewrite. Ghidra analysis of the original editor serves as the specification, cross-checked against Bruno Verhue's open-source editor.

**Status:** `v2.0.2` (based on upstream G2fresh 0.14.1), extended for augmented G2X+ v2.00 firmware and tested against real Nord Modular G2 / G2X hardware over USB as well as the built-in **Emulated G2**. It opens, edits and saves G2 patches and performances; every public G2 file we know of loads (5,589 files from Clavia's banks and the community archives). Without a G2, the Emulated G2 runs the G2's own operating system (from Clavia's free OS update, which you download yourself, or your own augmented firmware build) inside the app or DAW plugin: see "Playing without a G2" below.

## Layout

| Path | What |
|------|------|
| `re/ghidra_scripts/` | Headless Ghidra scripts (`ExportAll.java`: decompiled C, symbols, call graph, strings) |
| `re/notes/` | Recovered specifications (file format, USB protocol, resources, parameter display) |
| `tools/rsrc/` | Extractors for the original editor's resources (`rsrc.py`, `panl.py`) |
| `core/` | `libg2core`: `.pch2`/`.prf2` codec (`file.hpp`), patch model (`patch.hpp`), edit operations (`edit.hpp`), module database (`module_db.hpp`), parameter display text (`param_text.hpp`), the patch library's index (`library.hpp`) |
| `proto/` | `libg2proto`: the USB protocol (framing, molecules, the client's handshake / sync / edits) and a virtual G2 for tests (`emulator.hpp`); spec in `re/notes/usb-protocol.md` |
| `flash/` | `libg2flash`: `BOOT_128.bin`-exact `.nmg2` verifier (LZO1X + checksums) and USB Update Mode protocol framing |
| `usb/` | `libg2usb`: the USB connection through libusb (`LibusbTransport`); libusb is built from source |
| `bridge/` | `g2bridge`, the process that owns the G2's USB connection and serves every editor over a local socket or authenticated TCP, and `BridgeLink`, an editor's link to it |
| `engine/` | `libg2engine`: shared host/emulator sound engine abstractions |
| `assets/clavia/` | The original's module panel layouts (positions, sizes, captions; no pixels, see NOTICE) |
| `data/` | Module and parameter database (JSON), compiled into the core by `tools/moduledb/gen_cpp.py` |
| `plugin/` | JUCE target: stand-alone app, VST3, AU |
| `emu/` | Emulation, built with `-DG2_BUILD_EMU=ON`: `g2emu`, the whole G2 in C++ running the user's own firmware (`re/notes/g2-hardware-and-emulation.md` §3.9), and the DSP experiments |
| `tests/` | Catch2 tests; `tests/corpus/` holds freely licensed patch files. Set `G2_EXTRA_CORPUS=<dir>` to also test your own patches |
| `tools/package/` | What a release is made of: the macOS installer and its signing and notarization (`macos.sh`), the Windows installer (`windows.ps1`, Inno Setup), the Linux archive and its install script (`linux.sh`); `docs/RELEASING.md` says how a release is cut |

## Download

Each [release](https://github.com/sgtbilge/G2-extended/releases) (and CI workflow artifact on [GitHub Actions](https://github.com/sgtbilge/G2-extended/actions)) has an installer and a plain archive for macOS (11+, universal), Windows (10+, x64) and Linux (x64, Ubuntu 24.04 / glibc 2.39+). A release's notes say whether its macOS and Windows files are signed.

- **macOS** (11 or later; releases up to 0.10.0 needed macOS 26): open `G2-extended-<version>-macOS-universal.pkg`. It installs the app in Applications, the VST3 plugin in `/Library/Audio/Plug-Ins/VST3` and the Audio Unit in `/Library/Audio/Plug-Ins/Components`; untick what you do not want on the Installation Type page. The `.zip` holds the same three bundles, to put there by hand (or the plugins in `~/Library/Audio/Plug-Ins/VST3/` and `~/Library/Audio/Plug-Ins/Components/`, for you alone).
  - A release signed with a Developer ID and notarized by Apple opens like any other software.
  - A release that is not (builds made without Apple signing certificates) is refused by macOS at first. Either run `xattr -dr com.apple.quarantine` on the downloaded `.pkg` (or on the three bundles from the zip) in Terminal, or try to open it once and then choose Open Anyway in System Settings > Privacy & Security (on macOS 14 and earlier: right-click the file and choose Open).
  - To remove G2-extended, put `/Applications/G2-extended.app`, `/Library/Audio/Plug-Ins/VST3/G2-extended.vst3` and `/Library/Audio/Plug-Ins/Components/G2-extended.component` in the Trash. Your patches and settings (`~/Library/Application Support/G2fresh`) stay.
- **Windows:** run `G2-extended-<version>-Windows-x64-setup.exe`. It installs the app in `Program Files\G2-extended`, with a Start menu entry, and the VST3 plugin in `C:\Program Files\Common Files\VST3` (each optional), and removes them again from Settings > Apps. The `.zip` holds the same files: put `G2-extended.exe` and `g2bridge.exe` together where you like, and `G2-extended.vst3` in `C:\Program Files\Common Files\VST3\`. If the release is not signed, SmartScreen warns: choose "More info", then "Run anyway". A real G2 needs the WinUSB driver: see "Connecting a G2".
- **Linux:** unpack `G2-extended-<version>-Linux-x64.tar.gz` and run `./install.sh` in it: the app and `g2bridge` go to `~/.local/bin` with an entry in the applications menu, the VST3 plugin to `~/.vst3`, all without root (`./uninstall.sh` removes them). By hand: keep `G2-extended` and `g2bridge` together, and copy `G2-extended.vst3` to `~/.vst3/`. A real G2 needs a udev rule, which the script prints and "Connecting a G2" has.

How the releases are built, signed and notarized: `docs/RELEASING.md`.

## Playing without a G2 (and with Custom Firmware)

G2-extended can make the G2's sound itself, in the stand-alone app and in the plugin, with the **Emulated G2**: a whole G2 in software (its ColdFire processor, four or eight Motorola DSP56367 DSPs, and the USB link) running either Clavia's stock G2 OS v1.62 or your own augmented **G2X+ v2.00** `.nmg2` firmware image. G2-extended contains no Clavia code: download the free **Nord Modular G2 OS v1.62 update for the Mac** from Nord's website ([nordkeyboards.com](https://www.nordkeyboards.com), in the Nord Modular G2 downloads) and keep the `.dmg` (G2-extended reads the Mac download on every platform), or select an augmented `.nmg2` firmware file via **Synth > Emulated G2 > Choose G2 OS...**. Choose **Synth > Use Emulated G2**: the first time, G2-extended asks where the `.dmg` (or `.nmg2` / updater app) is. The synth boots in about 2 seconds; your patch is sent to it and plays from MIDI (the plugin's track, or a MIDI input in **Settings > Audio/MIDI Settings...**), and every edit, variation, knob, and memory bank works as with a G2. In a DAW, each G2-extended instance keeps its emulated G2's memory (stored patches and settings) in the project and starts it again when the project opens; the stand-alone app keeps its memory in `Emulated G2 flash.bin` inside its settings folder (`~/Library/Application Support/G2fresh` on macOS, `%APPDATA%\G2fresh` on Windows, `~/.config/G2fresh` on Linux — kept compatible with upstream G2fresh so existing settings carry over).

**Live** (in the toolbar, **View > Live** or `⌘L` / `Ctrl+L`) turns the editor into a playable G2X instrument panel and works with **both the Emulated G2 and a real G2/G2X connected over USB**. If neither is connected yet, switching to Live starts the Emulated G2 automatically (unless another G2-extended instance in the same host already runs one). The Live view reproduces the G2X front panel (five LCDs and menus, LEDs, knob rings, buttons, encoders, dial, master level), pitch stick, mod wheel, two global wheels, and a 61-key keyboard played via mouse (vertical hit position sets velocity), computer keyboard (`Z`/`X`: octave), or external MIDI — with per-key velocity bars and high-contrast PolyAT / Channel AT pressure indicators. Double-clicking the LCD above **Keyboard Assign** opens the Patch Library (`⌘B` / `Ctrl+B`).

A new emulated G2 starts as a G2 leaves the factory, without its sounds. Its system settings are the G2 OS's own: MIDI Local on, slots A–D on MIDI channels 1–4 (so a track on channel 1 plays slot A, channels 2–4 play slots B–D), MIDI Ctrl and Program Change on Send & Receive, synth name "ModularG2". G2-extended then sets, once, the two factory defaults from the manual: Global MIDI channel Off and Memory Protect On. To store patches in its memory, first switch Memory Protect off in **Synth > Synth Settings...** (`⌘G` / `Ctrl+G`), or in the G2's own System menu (Live view: System, then Down to "Memory Prot", then the dial); until then the G2 refuses, and G2-extended reports it as the original does ("Flash Problem: Memory protect on"). Synth Settings holds the G2's other system settings too (name, MIDI channels, clock, controllers, tuning, pedals), for both the Emulated G2 and a G2 on USB; each change takes effect immediately, and Cancel restores the previous state. Clavia's factory sounds are not included: the memory starts empty.

- Polyphony: the emulated G2X has a G2's four DSPs by default, without the voice expansion board. A heavy patch therefore gets fewer voices than on a G2X: the bench pack's heaviest gets 3 voices plus effects where a G2X gives 7, as the manual says (p.121); a light one 16 where a G2X gives 32. The emulator supports the expansion board (eight DSPs, detected by the G2 OS itself), which roughly doubles the DSP workload: choose **Synth > Emulated G2 > Voice Expansion Board** to run a ~20 s benchmark on your machine first and enable 8-DSP mode if your CPU has the headroom (the running emulated G2 restarts with its flash memory preserved).
- CPU requirements: one emulated G2 uses about 1.3 (light patches) to 1.6 (heavy ones) CPU cores of an Apple M1, running at 2–2.8× real time there. Only the first G2-extended instance in a host starts one automatically; additional instances can be started explicitly from the **Synth** menu.
- Host clock & outputs: in a DAW, the emulated G2's master clock (arpeggiator, clocked LFOs and delays) can follow the host's tempo and transport via **Synth > Emulated G2 > Follow the Host's Tempo** (off by default; enabling it also turns on the G2's "MIDI Clk Recv"). Out 3/4 appear on a second stereo plugin output (`Out 3/4`), or can be mixed into Out 1/2 via **Synth > Emulated G2 > Mix Out 3/4 into Out 1/2**.
- **Audio inputs.** The G2's four inputs IN 1–4 reach the In modules (`2-In`, `4-In`) of every slot, for vocoders and effects on external audio.
  - In a DAW the plugin has two stereo side-chain inputs (`In 1/2` and `In 3/4`, off until routed).
  - In the stand-alone app the audio device's inputs 1–4 are IN 1–4: choose the input device and its channels in **Settings > Audio/MIDI Settings...** (macOS asks once for microphone permission). Until an input is chosen, the app opens output only so Bluetooth headphones do not switch to call mode.
  - An input at 0 dBFS is a signal of 1.0 in the patch and clips at +12 dBFS, matching the G2's converters. The three In 1 Level LEDs in Live view show IN 1's level (-12 dB at 0 dBFS). Right-click the Mic Level knob in Live view to switch In 1 to the microphone preamp (0 to +40 dB).
- **Sample rate.** The G2 computes at 96 kHz. At a 96 kHz host its samples pass straight through; at other rates G2-extended resamples flat to 20 kHz with 100 dB stopband rejection (both outputs and inputs).
- **Latency and the buffer.** **Synth > Emulated G2 > Buffer (latency)** chooses the reserve buffer between the emulator and the audio host (Safe: 21 ms, Normal [default]: 6 ms, Low: 2 ms) and reports exact latency to the host for delay compensation. Genuine audio dropouts after startup are reported in the status bar. On macOS the emulated G2's threads run at audio priority when they fit on performance cores; set `G2FRESH_EMULATOR_REALTIME=0` to disable this.
- **MIDI OUT.** What the G2 sends on its MIDI OUT jack is the plugin's MIDI output; in the stand-alone app it goes to the device chosen as "G2 MIDI OUT to:" in **Settings > Audio/MIDI Settings...**. It carries notes, velocities, pitch stick, wheels, aftertouch, sustain pedal, MIDI-assigned knobs/buttons, variation changes (CC 70), program changes, MIDI clock (AU & stand-alone; VST3 has no clock event), MIDI modules (`NoteSend`, `CtrlSend`, `PCSend`, `Automate`), and SysEx dumps (**Synth > Dump One** `⌘1`, **Synth > Send Controller Snapshot** `⌘M`). **MIDI IN** also accepts SysEx dumps and requests. To avoid MIDI feedback loops when a host echoes MIDI OUT back to MIDI IN, set **MIDI Local Off** in **Synth > Synth Settings...**.
- On macOS the emulator uses JIT code generation (`allow-jit` entitlement on `G2-extended.app`); hosts running plugins under hardened runtime must allow `allow-jit` or `allow-unsigned-executable-memory` (standard in Ableton Live, Logic/AU hosting service, `auval`, and `pluginval`).
- G2-extended is not affiliated with Clavia. The G2 OS is Clavia DMI AB's copyright: download it yourself from Nord's website and do not share the file; G2-extended never includes or distributes it.

## Patch Library & Synth Memory (`⌘B` / `Ctrl+B`)

**File > Patch Library...** (`⌘B` / `Ctrl+B`, or double-click the Live LCD above Keyboard Assign) is a unified browser covering both your local patch folders and the connected synth's internal flash banks:

- **Disk tab:** Indexes your folders of `.pch2` and `.prf2` files (including subfolders) in the background and caches the index beside G2-extended's settings (`PatchLibrary.cache`), never modifying your patch files.
  - **Find & Filter:** Instant search across file name, folder, patch notes, slot names, category, and module names — paired with zero-dropdown clickable facets for type (Patch/Performance), category, modules, audio-input patches, **firmware compatibility (`Stock`, `v2.00` custom modules, `v2.00*` PolyAT enhanced)**, starred, and recent files.
  - **Inspect:** Detail pane displays a visual patch preview (or performance slots), module list, voices, estimated DSP load & 4-DSP voice fit, firmware requirement badge/summary, and patch notes.
  - **Audition (`Space`):** Sends the selected file temporarily to the connected Emulated G2 or USB hardware synth without touching the open document or synth flash; press `Space`, `Esc`, open a file, or close the window to restore the previous sound.
  - **Open & Store:** Double-click or `Return` opens the file; clickable **`Slot: [A][B][C][D]`** strip opens directly into a slot; right-click includes **Store in Synth...** to write straight to a hardware/emulated flash bank.
- **Synth Patches & Synth Perfs tabs:** Direct management of the connected G2's flash memory (also reachable via **Synth > Synth Memory (Banks)...**): load into any slot, store from slot, sort (`Num | Name | Cat`), **Delete Program**, **Delete Bank**, **Bank Import** (folder or `.pchList` → flash), and **Bank Export** (flash → folder + `.pchList`).

G2-extended ships without Clavia's factory patches. Add your own patch folders (or download Clavia's factory banks and community archives) via **Folders > Add Folder...**.

## Patch Firmware Compatibility & Guards

G2-extended inspects every patch and performance to determine its firmware requirements:
- **`Stock`**: Standard Nord Modular G2 OS v1.40+ / v1.62 compatible.
- **`v2.00`**: Uses one or more custom **G2X+ v2.00** DSP modules (WaveFold, TanhDrive, LPG, BitCrush, Diode303, Supersaw, SubOct, CombDamp, Z1Delay, RectMix, Euclidean, Turing, Maths, MathOps) and requires augmented firmware.
- **`v2.00*`**: Compatible with stock OS v1.62 (falls back to Channel Aftertouch), while unlocking true per-voice **Polyphonic Aftertouch** on `G2X+ v2.00` firmware.

Saved `.pch2`/`.prf2` files optionally record backwards-compatible `MIN_FW=` metadata in line 4 of the text header (outside the CRC and safely ignored by Clavia's original editor). Before uploading a `v2.00` custom-module patch to a synth running stock OS v1.62, G2-extended displays a compatibility guard warning so you aren't caught off guard by missing-module errors.

## The Classic Look

G2-extended draws modules in its own Modern look by default. **View > Classic Look** draws them with the original editor's module faces, knobs, buttons, icons, and DXRouter FM algorithm bitmaps. Because those graphics are Clavia's property, G2-extended never bundles them: it extracts them once from your own copy of the free **Nord Modular G2 OS v1.62 Update** `.dmg` into `ClassicSkin` inside the settings folder (`~/Library/Application Support/G2fresh` on macOS).

## Connecting a Real G2 / G2X over USB

Only one program can hold the G2's USB connection, while you may run the stand-alone app and multiple plugin instances at once. A small helper process, `g2bridge`, owns the USB link and serves every editor over a local socket; it starts automatically and quits shortly after the last editor closes. `g2bridge --emulator` serves a virtual G2 for testing without hardware.

- **macOS:** nothing to install.
- **Windows:** libusb needs the WinUSB driver for the G2. Install it once with [Zadig](https://zadig.akeo.ie/): plug in the G2, choose "Options > List All Devices", select the Nord Modular G2, choose "WinUSB" and click "Replace Driver". (Switch back to Clavia's driver with Zadig if you still run the original editor.)
- **Linux:** add a udev rule, e.g. `/etc/udev/rules.d/50-nord-g2.rules` containing `SUBSYSTEM=="usb", ATTRS{idVendor}=="0ffc", ATTRS{idProduct}=="0002", MODE="0666"`, then run `sudo udevadm control --reload` and replug the G2.

### Using & Troubleshooting USB Hardware

USB connectivity has been verified against real **Nord Modular G2 Engine/Rack** and **Nord Modular G2X** hardware (running both stock OS v1.62 and augmented `G2X+ v2.00` firmware):

1. Connect the G2/G2X by USB and choose **Synth > G2 or G2X (USB)**. The status bar shows the synth model and OS version.
2. Live editing, **Send/Get Patch & Performance**, **Live View** front-panel sync, **Parameter Pages & Overview (`⌘F`)**, **Synth Memory (Banks)**, **Send Controller Snapshot (`⌘M`)**, and **Dump One (`⌘1`)** all operate live over USB. To send full-expressive MIDI (velocity, PolyAT, wheels) from a DAW or USB controller to hardware, select your MIDI interface in **Settings > Forward MIDI to Hardware G2**.
3. If you hit a USB issue, open **Settings > Diagnostics > Show USB Log (for bug reports)** and attach `usb.log` (patch names/contents are redacted by default; enable **Full USB Log** only when needed) to an issue at [sgtbilge/G2-extended/issues](https://github.com/sgtbilge/G2-extended/issues).

## Deliberate Deviations from Clavia Editor v1.62

G2-extended follows Clavia's Nord Modular G2 / G2X (OS 1.62) and Editor v1.62 closely, while adding modern workflows and support for augmented `G2X+ v2.00` firmware. Differences that change audio or visual fidelity are opt-in where practical; the upstream comparison is archived in [re/notes/fidelity-audit.md](re/notes/fidelity-audit.md).

**Settings (off by default unless noted)**

| Setting | Menu Path | Default (matching original) |
|---|---|---|
| Follow the Host's Tempo | Synth > Emulated G2 | Off: the G2 keeps its own clock |
| Mix Out 3/4 into Out 1/2 | Synth > Emulated G2 | Off: Out 3/4 on their own plugin output |
| Knob Control | Settings > Knob Control | Vertical (Circular and Horizontal available) |
| Mouse Wheel Edits Knobs | Settings | Off: the wheel scrolls |
| Double-Click on a Knob | Settings | Drag morph range (`Reset to Default` and `Nothing` available) |
| Show G2X+ v2.00 Modules (Preview) | Settings | Off: hides unreleased v2.00 modules (auto-shown on v2.00 synths) |
| Show Load Estimate Offline | View | Off: `--` until a synth reports |
| Morph Groups in Eight Colours | View | Off: focused morph group in red, others in blue |

**Key additions & differences in G2-extended**
- **Augmented firmware (`G2X+ v2.00`)**: 14 custom DSP56367 modules in the module database/editor/load estimator, per-voice Polyphonic Aftertouch & Release Velocity support, firmware compatibility badges/header tags/guards, and custom `.nmg2` loading in the Emulated G2.
- **Streamlined 7-menu layout**: `File | Edit | View | Patch | Synth | Settings | Help` (replacing the original's `Setup`/`Tools`/`Window`/`Help` split while keeping classic shortcuts: `⌘B` Patch Library, `⌘F` Parameter Pages & Overview, `⇧⌘F` Find Module, `⌘3` Patch Adjuster, `⌘J` floating Textpad, `⌘L` Live View, `⌘G` Synth Settings, `⌘M` Send Controller Snapshot, `⌘1` Dump One, `⌘2` Patch Mutator, `⌘P` Patch Settings, `⌘R` Performance Settings, `⌘U` Upload Slot, `F1` Module Reference, `⌘/` Quick Reference & Shortcuts).
- **Unified Patch Library + Synth Memory (`⌘B`)**: Combines indexed Disk browsing (background cache, instant search, clickable facets, firmware filters, Spacebar audition, stars, recents, right-click `Store in Synth...`) with live `Synth Patches` and `Synth Perfs` flash bank management (Sort, Delete Program/Bank, Bank Import/Export).
- **Parameter Pages & Overview (`⌘F`) & Patch Adjuster (`⌘3`)**: Interactive 5×3 encoder pages (`A1–E3`), 120-knob drag-to-reorganize Overview grid, Performance Global Parameter Pages (`0x1C`/`0x1D` live sync), MIDI CC auto-assignment, and 8-knob macro Patch Adjuster.
- **Toolbar & patch canvas**: One-click 7-color + `H`/`S` Cable Strip on the toolbar, Cable Opacity (`100% / 75% / 50% / 25%`), optional animated cables, cable bend points, Zoom / Zoom to Fit, right-click cord menus, right-click Variation `1–8` & Patch Settings menus, `Type a Value...`, `Save Selection as Patch...` / `Insert Patch File...`, Performance Master Clock `BPM` + `Run`, and 4-bar visual Patch Load meters.
- **Live View (`⌘L`)**: Syncs with both the Emulated G2 and real USB G2/G2X hardware, adds per-key velocity & PolyAT/Channel AT telemetry bars, and opens the Patch Library on double-clicking the LCD above Keyboard Assign.
- **Safety & session restore**: Prompts before discarding unsaved changes and before overwriting occupied flash programs on Store / Bank Import (Clavia Editor v1.62 `CDialogSaveInSynth::Idle @0x3dc80` overwrote without prompting), refuses USB bulk-OUT frames above 32 KB on real hardware, restores the last stand-alone session on startup (preserving original host state bytes on partial restore errors), autosaves standalone emulated flash atomically, records undo for header/notes/variation/arrow-key edits, and ships without any Clavia ROMs, graphics, or factory banks.
- **USB request timeout (`re/notes/usb-crosscheck.md` L7)**: Times unanswered stop-and-wait USB requests from their own send timestamp rather than `max(lastSend, lastReceive)`, so continuous unsolicited LED/meter traffic cannot freeze the command queue indefinitely on a dropped reply.

## Build

```sh
brew install cmake ninja   # macOS (JUCE, Catch2 and libusb are fetched by CMake)
cmake -S . -B build -G Ninja && cmake --build build && ctest --test-dir build
```

`-DG2_WITH_USB=OFF` builds without libusb (the bridge then only serves the virtual G2). `-DG2_BUILD_EMU=ON` adds the Emulated G2 (it fetches the DSP56300 emulator and Gearmulator's ColdFire core, both GPL-3); the release builds have it. `tools/package/macos.sh` (`linux.sh`, `windows.ps1`) then makes a build's installer and archive in `dist/`, as CI does for a release.

With Clang (Xcode's), you can make the Emulated G2 faster on your own computer by profile-guided optimisation: `python3 tools/firmware/g2emupgo.py --fw <your Nord Modular G2 OS v1.62 Update.dmg>` builds an instrumented emulator in `build-pgo/`, plays some bench-pack patches on it and prints the `cmake` line that builds with the profile. It is optional and local: the release builds do not have it, since making the profile needs Clavia's firmware. Make the profile again after a change to the emulator or a compiler update.

## Reverse-engineering setup

You need your own copy of the original editor: the "Nord Modular G2 OS v1.62 Update" DMG from nordkeyboards.com. The binary, the Ghidra database and the decompiled output stay in the gitignored `original/`, `re/ghidra-db/` and `re/out/` directories. Only the module panel layouts are committed, without their pixels, in `assets/clavia/panels.json` (see NOTICE); `tools/assets/build_assets.py` regenerates it from the editor's `.rsrc`, and `build_assets.py --check` (run by ctest) fails if any pixel or image comes back. The Classic look's graphics are read from the user's download at run time (`clavia/`); `G2_CLAVIA_DMG=<the .dmg> ctest` also checks them, pixel for pixel, against `tests/clavia_skin_fingerprints.txt`, and `G2_LOOK=classic G2_CLAVIA_DMG=<the .dmg> g2render ...` renders with them.

```sh
lipo "Nord Modular G2 Editor.app/Contents/MacOS/Nord Modular G2 Editor" -thin i386 -output original/mac/G2Editor_i386
$GHIDRA/support/analyzeHeadless re/ghidra-db G2 -import original/mac/G2Editor_i386 \
    -scriptPath re/ghidra_scripts -postScript ExportAll.java re/out
```

On Apple Silicon, first build Ghidra's native components: `cd $GHIDRA/support/gradle && ./gradlew buildNatives`.

## License

AGPL-3.0-or-later (required by JUCE); see `LICENSE` and `NOTICE`. Not affiliated with Clavia DMI AB.
