# G2-extended User Guide

**G2-extended** is a cross-platform stand-alone app and VST3/AU plugin for editing, performing, and emulating the Clavia **Nord Modular G2 / G2X**. Today it runs out of the box on Clavia's official **Nord Modular G2 OS v1.62** (real USB hardware and the built-in Emulated G2), and also carries preview support for experimental **G2X+ v2.00** firmware extensions (currently unreleased pending discussion with Clavia DMI AB).

For preview specifications of the 14 experimental custom DSP modules and PolyAT extensions, see **[G2X+ v2.00 Module Reference (Preview)](G2X_MODULES.md)**.

---

## 1. Getting Started

### Emulated G2 (Playing without Hardware)
G2-extended includes a cycle-accurate full-machine G2 emulator (ColdFire CPU + 4 or 8 Motorola DSP56367 DSPs), without bundling any Clavia software:

1. Obtain Clavia's free **Nord Modular G2 OS v1.62 Update** (`.dmg`) from Nord's website (used on macOS, Windows, and Linux), or build an augmented **G2X+ v2.00** `.nmg2` firmware image.
2. Choose **Synth > Use Emulated G2** (or press `⌘L` / `Ctrl+L` to open **Live View**).
3. Select the `.dmg` or `.nmg2` file when prompted. To switch between stock `v1.62` and custom `v2.00` later, choose **Synth > Emulated G2 > Choose G2 OS...**.
4. In the stand-alone app, open **Settings > Audio/MIDI Settings...** to select your audio output, optional audio inputs (routed to G2 `IN 1–4`), MIDI keyboard inputs, and optional `G2 MIDI OUT to:` output port.

### Connecting a Real Nord Modular G2 / G2X over USB
1. **macOS:** Plug in via USB — no driver required.
2. **Windows:** Install the **WinUSB** driver once using [Zadig](https://zadig.akeo.ie/) (*Options > List All Devices* → *Nord Modular G2* → *WinUSB* → *Replace Driver*).
3. **Linux:** Create `/etc/udev/rules.d/50-nord-g2.rules` containing:
   ```text
   SUBSYSTEM=="usb", ATTRS{idVendor}=="0ffc", ATTRS{idProduct}=="0002", MODE="0666"
   ```
   then run `sudo udevadm control --reload` and replug the G2.
4. Choose **Synth > G2 or G2X (USB)**. The status bar displays the synth model and OS version (e.g., `Nord Modular G2X v2.00`).
5. To play a hardware G2/G2X from your DAW or USB MIDI keyboard with full velocity, PolyAT, and pitch/mod wheels, choose your hardware MIDI interface under **Settings > Forward MIDI to Hardware G2**.

### Classic Look
Choose **View > Classic Look** to use Clavia's original module artwork (including DXRouter FM algorithm bitmaps). Graphics are extracted at run time from your local v1.62 `.dmg` into `ClassicSkin` inside the settings folder and are never bundled with G2-extended.

### Settings & Flash Storage
To keep upgrades seamless with upstream G2fresh, preferences, `Emulated G2 flash.bin`, `ClassicSkin`, `PatchLibrary.cache`, and `InitPatch1.pch2` / `InitPatch2.pch2` are stored in:
- **macOS:** `~/Library/Application Support/G2fresh`
- **Windows:** `%APPDATA%\G2fresh`
- **Linux:** `~/.config/G2fresh`

---

## 2. Editor Layout & Menus

G2-extended uses a clean 7-menu bar (`File | Edit | View | Patch | Synth | Settings | Help`):

- **File:** New Patch / Performance, Open, Open Recent, **Patch Library (`⌘B`)**, Save / Save As, **Save Selection as Patch...**, and **Slot Actions** (`New To`, `Open To`, `Save From`, `Save InitPatch 1/2`).
- **Edit:** Undo/Redo, Cut, Copy, Paste, **Paste Params (`⌘E`)**, Duplicate (`⌘D`), Delete, Select All.
- **View:** **Live (`⌘L`)**, Zoom (`⌘=`, `⌘-`, `⌘0`, `⇧⌘0` Zoom to Fit), Cable visibility/style/opacity/animation, **Classic Look**, Morph Group Colours, Show Load Estimate Offline.
- **Patch:** Patch Settings (`⌘P`), floating **Patch Notes / Textpad (`⌘J`)**, Rename, Performance Settings (`⌘R`), **Parameter Pages & Overview (`⌘F`)**, **Patch Adjuster (`⌘3`)**, Copy Variation, Recall Init, **Patch Mutator (`⌘2`)**, Randomize / Mutate, Insert Patch File, Delete Unused Modules, Remove Cable Bend Points, and **MIDI Controllers** auto-assign / deassign.
- **Synth:** Connect to G2/G2X (USB) or Emulated G2, Disconnect, Send/Get Patch & Performance, Live Editing bind/unbind, **Performance Mode** toggle, **Synth Memory (Banks)**, **Synth Settings (`⌘G`)**, **Send Controller Snapshot (`⌘M`)**, **Dump One (`⌘1`)**, and **Emulated G2** options (Choose G2 OS, Buffer, Voice Expansion Board, Follow Host Tempo, Mix Out 3/4).
- **Settings:** Audio/MIDI Settings (stand-alone), Forward MIDI to Hardware G2, **Knob Control** (`Vertical | Circular | Horizontal`), Mouse Wheel Edits Knobs, Double-Click on a Knob (`Morph | Reset | Nothing`), **Show G2X+ v2.00 Modules (Preview)** (off by default on stock OS v1.62; auto-enabled if a `v2.00` synth connects), and **Diagnostics** (`Show USB Log` / `Full USB Log`).
- **Help:** **Module Reference (`F1`)** and **Quick Reference & Shortcuts (`⌘/`)**.

### Toolbar & Status Bar Highlights
- **Variations `1–8` & `Init`:** Click to switch; **right-click** any Variation button to copy it to another variation or recall Init.
- **Init 1 & Init 2:** Quick-recall your two personal starter patches (`File > Slot Actions > Save InitPatch 1/2`).
- **Cable Strip:** Seven one-click cable colour visibility toggles plus **`H`** (Hide/Show All Cables, `Space`) and **`S`** (Shake Curved Cables, `Ctrl+Space`).
- **Performance Controls:** Slot buttons `A–D` (click to focus, `Shift+click` to enable/disable, `Option/Ctrl+click` to assign keyboard) plus Master Clock **`BPM`** and **`Run`** (`R`).
- **4-Bar Patch Load Meters:** Status bar displays real-time (or offline estimated) VA Cycles, VA Memory, FX Cycles, and FX Memory bars alongside numeric totals.

---

## 3. Patch Canvas Workflows

- **Module Bar:** `Tab` / `Shift+Tab` switches categories, `<` / `>` walks modules, `Return` or double-click inserts below the current selection. Press **`⇧⌘F` (`Ctrl+Shift+F`)** to search all 183 modules by name or description.
- **Right-click a Module:** `Cut`, `Copy`, `Paste`, `Paste Params`, `Rename...`, `Assign` (to Knob Page A–E / Column 1–3 or Multi-Column), `Exclude From Mutation`, **`Help...`** (opens full Module Reference), `Delete`, `Replace With`, `Colour`, and `Duplicate`.
- **Right-click a Control (Knob/Slider/Button):** Morph Assign (with group name), Knob Page Assign, MIDI Controller Assign / Learn / Clear, Reset to Default, and **`Type a Value...`** (accepts displayed text like `440Hz`, `1.2s`, `126m`, or raw `#64`).
- **Right-click a Patch Cable:** Change Chain Colour, Delete Chain, or Add/Remove Bend Points (bend points are saved in a sidecar file, never altering the `.pch2` binary).
- **Copy-Drag:** Hold `Option` (macOS) or `Ctrl` (Windows/Linux) while dragging selected modules to duplicate them in place.
- **In-App Module Reference (`F1`):** Press `F1` with any module selected (or right-click → **Help...**) to open the searchable non-modal **Module Reference** window displaying the module's firmware badge, allowed areas, overview, every input/output jack & signal rate, all parameters with exact min/max/default ranges and `[Morph]` / `[MIDI]` flags, and modes.

---

## 4. Unified Patch Library & Synth Memory (`⌘B` / `Ctrl+B`)

Open from **File > Patch Library...**, **Synth > Synth Memory (Banks)...**, `⌘B` / `Ctrl+B`, or by **double-clicking the Live View LCD above Keyboard Assign**.

- **Disk Tab:**
  - Add patch folders with **Folders > Add Folder...** (indexed asynchronously with subfolders into `PatchLibrary.cache`; patch files are never modified).
  - Filter with instant text search and zero-dropdown clickable facets: **Type** (Patch / Performance), **Category**, **Modules**, **Audio In**, **Firmware (`Stock`, `v2.00`, `v2.00*`)**, **Starred**, and **Recent**.
  - Click **`Slot: [A][B][C][D]`** to open a patch directly into a slot, double-click or press `Return` to open, or press **`Space`** to audition live on the connected synth without touching your open document or synth flash.
  - Right-click any disk entry and choose **Store in Synth...** to write it straight into a hardware or emulated flash bank.
- **Synth Patches & Synth Perfs Tabs:**
  - Browse all banks on the connected synth, **Sort (`Num | Name | Cat`)**, load to any slot, store from slot, **Delete Program**, **Delete Bank**, **Import Bank** (from a folder or `.pchList`), and **Export Bank** (to a folder + `.pchList`).
  - **Memory Protect:** To write or delete flash programs, first turn off *Memory Protect* in **Synth > Synth Settings... (`⌘G`)** (or on the synth's System menu).

---

## 5. Classic Production Windows

- **Parameter Pages & Overview (`⌘F` / `Ctrl+F`):**
  - Displays the G2's 5×3 front-panel pages (`A1–E3`) with 8 interactive rotary encoders, 15-LED collars, and LCD boxes, syncing PageFocus live with hardware.
  - Switch to the **Overview** grid to see all 120 knob assignments at once and **drag-and-drop** knobs between slots to reorganize pages.
  - Toggle **Global Pages** when editing a Performance to assign and sync Performance Global Knobs (`0x1C`/`0x1D`).
  - Includes **View MIDI**, **Assign MIDI** (auto-assign CCs from knobs), **Clear MIDI**, and **Assign Focused**.
- **Patch Adjuster (`⌘3` / `Ctrl+3`):**
  - Eight bipolar macro controls (`-50 .. +50`) grouped by Clavia's parameter taxonomy (Oscillator Pitch/Timbre, Filter Cutoff/Resonance, Envelope Attack/Decay, LFO Rate, FX Mix) for instant macro sculpting without rewiring.
- **Patch Mutator (`⌘2` / `Ctrl+2`):**
  - Breed, randomize, mutate, interpolate, and cross Variations with Mother/Father selection and gene bank storage. Single-key shortcuts while open: `U` Mutate, `N` Randomize, `I` Interpolate, `X` Cross, `S` Store Child, `O` Mother, `T` Father, `E` Mutate Current.
- **Floating Textpad (`⌘J` / `Ctrl+J`):**
  - Non-modal Patch Notes editor that stays open while you patch and syncs notes to the synth on apply.

---

## 6. Live View (`⌘L` / `Ctrl+L`)

Live View presents the Nord Modular G2X front panel (5 LCD displays, encoder LED collars, buttons, dial, Master Level, pitch stick, mod wheel, global wheels 1 & 2, and a 61-key keyboard) synced to **either the Emulated G2 or real USB G2/G2X hardware**:

- **Playing:** Click/drag keys (vertical position sets velocity), use the computer keyboard (`Z`/`X` shifts octave), or play an external MIDI controller.
- **Expressive Key Telemetry:** Active keys display real-time **attack velocity** bars and high-contrast **Polyphonic Aftertouch / Channel Aftertouch** pressure bars directly on the keyboard.
- **Panel Tips:** `Option+click` (`Alt+click`) latches a panel button; clicking `Shift` holds it for the next button press; double-clicking the LCD above **Keyboard Assign** opens the Patch Library; right-clicking **Mic Level** switches `In 1` between line input and the `0..+40 dB` mic preamp.
- **Emulated G2 Audio & Latency:**
  - **Synth > Emulated G2 > Buffer (latency)** sets reserve headroom (`Safe` 21 ms, `Normal` 6 ms [default], `Low` 2 ms) and reports exact latency to DAW hosts.
  - **Synth > Emulated G2 > Voice Expansion Board** benchmarks your CPU on 8 DSPs (~20 s) and enables full G2X 8-DSP polyphony when your system has sufficient headroom.
  - **Out 3/4** appear as a second stereo output in DAW plugins (or check **Mix Out 3/4 into Out 1/2**).
  - **Follow the Host's Tempo** drives the G2's Master Clock from your DAW transport.

---

## 7. Expressive Playing: PolyAT & Release Velocity

- **Polyphonic Aftertouch (`MIDI 0xA0`, G2X+ v2.00):**
  - **Morph Group 4 (`Aft.Tch`):** Assign Voice Area parameters to Morph Group 4 (with Group 4 source set to Aftertouch). On `G2X+ v2.00` firmware, each held voice modulates independently according to its own key pressure; on stock `v1.62`, the same patch degrades cleanly to Channel Aftertouch.
  - **`Device.Aftertouch` Jack (Voice Area):** Patch directly from the `Device` module's `Aftertouch` output to any Voice Area CV input (filter cutoff, wavefold amount, LPG CV, vibrato depth via `LevMult`) for per-voice pressure control. FX Area tracks the maximum pressure across held voices.
- **Release Velocity (Stock OS & G2X+ v2.00):**
  - Patch **`Keyboard.Release`** into a `ModADSR` Release modulation input (e.g., through `LevConv` `Pos->BipInv` so normal release velocity 64 preserves the base release time, fast lift shortens it, and gentle lift lengthens the tail), or trigger a key-off mechanical exciter / damper noise burst.
- **Firmware Compatibility Badges:**
  - **`Stock`**: Compatible with stock Nord Modular G2 OS v1.40+ / v1.62.
  - **`v2.00*`**: Compatible with stock OS (Channel AT fallback), enhanced with true per-voice PolyAT on `G2X+ v2.00`.
  - **`v2.00`**: Uses one or more custom `G2X+ v2.00` DSP modules; G2-extended warns before sending to stock hardware.

---

## 8. Keyboard Shortcuts Reference

*(Use `Ctrl` instead of `Cmd` and `Alt` instead of `Option` on Windows and Linux.)*

| Shortcut | Action |
|----------|--------|
| `Cmd+N` / `Cmd+O` / `Cmd+S` / `Shift+Cmd+S` | New Patch / Open / Save / Save As |
| `Cmd+B` | Unified Patch Library & Synth Memory |
| `Cmd+L` | Toggle Edit / Live View |
| `Cmd+F` | Parameter Pages & Overview |
| `Shift+Cmd+F` | Find Module in Module Bar |
| `Cmd+P` / `Cmd+R` / `Cmd+J` | Patch Settings / Performance Settings / Floating Textpad |
| `Cmd+2` / `Cmd+3` | Patch Mutator / Patch Adjuster |
| `Cmd+G` / `Cmd+U` | Synth Settings / Get Patch from Focused Slot |
| `Cmd+M` / `Cmd+1` | Send MIDI Controller Snapshot / Request SysEx Dump One |
| `F1` | Module Reference (selected module or full searchable browser) |
| `Cmd+/` | Quick Reference & Shortcuts window |
| `Cmd+Z` / `Shift+Cmd+Z` | Undo / Redo |
| `Cmd+X` / `C` / `V` / `E` / `D` / `A` | Cut / Copy / Paste / Paste Params / Duplicate / Select All |
| `Cmd+=` / `Cmd+-` / `Cmd+0` / `Shift+Cmd+0` | Zoom In / Out / 100% / Zoom to Fit |
| `Space` / `Ctrl+Space` | Hide-Show All Cables / Shake Curved Cables |
| `1`..`8` / `A`..`D` | Select Variation 1..8 / Performance Slot A..D |
| `V` / `F` / `R` | Focus Voice Area / FX Area / Toggle Performance Master Clock |
| `L` / `M` | Learn Last MIDI CC / Open MIDI Controller Dialog for focused parameter |
| `Arrow keys` / `Shift+Arrows` | Step focused parameter / Walk parameters / Move to neighbouring module |
| `Option+Up/Down` (`Ctrl+Up/Down` Win/Lin) | Step morph range in focused morph group |
| `F5`..`F8` (hold) | Hint overlays (Knobs, MIDI CCs, Morphs, Parameter Values) |
| `Tab` / `Shift+Tab`, `<` / `>`, `Return` | Navigate Module Bar categories & modules, insert focused module |
