# G2X+ v2.00 Custom Module & Expressive Firmware Reference *(Preview)*

> **Availability Status:** The experimental **G2X+ v2.00** firmware extensions documented here are **not publicly released yet** pending discussion with Clavia DMI AB. No Clavia firmware binaries are ever distributed by this project.
>
> Today, **G2-extended** works out of the box with Clavia's official **Nord Modular G2 OS v1.62** (real USB hardware and Emulated G2), and hides these 14 preview modules from the Module Bar by default so stock users cannot accidentally drop unplayable modules into a patch. You can preview them in the editor via **Settings > Show G2X+ v2.00 Modules (Preview)** (or press **`F1`** to browse Module Reference); they also unlock automatically whenever a `v2.00` synth or emulator connects.

This reference documents all **14 native Motorola DSP56367 modules** and **expressive controller extensions** designed for the experimental **G2X+ v2.00** firmware (`OS Version v2.00 / 0x00C8`). All 14 modules use dynamic signal bandwidth (24 kHz control rate by default; automatically uprated to 96 kHz audio rate when patched with audio signals, matching stock G2 rules) and work in both the **Voice Area** and **FX Area**.

---

## Module Quick Index

| ID | Module | Category | Inputs | Outputs | Controls (Default) | Companion Demo Patch |
|---:|--------|----------|--------|---------|--------------------|----------------------|
| `2` | [WaveFold](#wavefold-id-2) | Shaper | `In` | `Out` | `Fold` (64), `Bias` (0) | `WaveFold Demo.pch2` |
| `10` | [LPG](#lpg-id-10) | Filter | `In`, `CV` | `Out` | `Level` (64) | `LPG Demo.pch2` |
| `11` | [Z1Delay](#z1delay-id-11) | Delay | `In` | `Out` | *(none)* | `Z1Delay Demo.pch2` |
| `14` | [TanhDrive](#tanhdrive-id-14) | Shaper | `In` | `Out` | `Drive` (64) | `TanhDrive Demo.pch2` |
| `16` | [RectMix](#rectmix-id-16) | Shaper | `In` | `Out` | `Mix` (64) | `RectMix Demo.pch2` |
| `37` | [BitCrush](#bitcrush-id-37) | Shaper | `In` | `Out` | `Rate` (64) | `BitCrush Demo.pch2` |
| `39` | [MathOps](#mathops-id-39) | Logic | `A`, `B` | `Sum`, `Diff`, `Min`, `Max` | *(none)* | `MathOps Demo.pch2` |
| `65` | [Turing](#turing-id-65) | Rnd / Seq | `Clk` | `CV`, `Gate` | `Lock` (64) | `Turing Demo.pch2` |
| `67` | [Maths](#maths-id-67) | Env | `In` | `Out`, `EOC` | `Rise` (32), `Fall` (64) | `Maths Demo.pch2` |
| `70` | [Euclidean](#euclidean-id-70) | Seq | `Clk`, `Rst` | `Trig` | `Steps` (64), `Hits` (40) | `Euclidean Demo.pch2` |
| `73` | [Supersaw](#supersaw-id-73) | Osc | `Pitch` | `Out` | `Tune` (64), `Detune` (48) | `Supersaw Demo.pch2` |
| `77` | [Diode303](#diode303-id-77) | Filter | `In`, `CV` | `Out` | `Cut` (80), `Res` (48) | `Diode303 Demo.pch2` |
| `80` | [SubOct](#suboct-id-80) | Osc | `In` | `Out`, `-1`, `-2` | `Mix` (64) | `SubOct Demo.pch2` |
| `93` | [CombDamp](#combdamp-id-93) | Delay | `In` | `Out` | `Fdbk` (96), `Damp` (32) | `CombDamp Demo.pch2` |

*(All controls span raw values `0..127`, are morphable, and can be assigned to Knob Pages and MIDI CCs.)*

---

## Shapers & Waveshaping

### WaveFold (ID 2)
**Category:** Shaper | **Inputs:** `In` (Audio/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Fold` (0..127, default 64), `Bias` (0..127, default 0)

West-Coast **3-pass symmetric branchless triangle wavefolder** tuned specifically for Nord Modular G2 nominal signal levels (`±0.25`).

- **DSP Behavior:**
  - Scales the input by `1 + 4 * Fold` (`1×` at `Fold=0` up to `5×` at `Fold=127`) and adds a DC offset `Bias / 8` (up to `+0.125`).
  - Runs three sequential symmetric reflection passes around threshold `±thr` (`0x140000`, `±0.15625`): whenever `a > +thr`, `a = 2*thr - a`; whenever `a < -thr`, `a = -2*thr - a`. Supports clean folding up to `±7 * thr`.
- **Patching Tips:**
  - Feed a pure **sine or triangle** oscillator into `In` for classic Buchla/Serge harmonic timbres; sweeping `Fold` via an envelope, velocity, or PolyAT morph opens complex odd harmonics.
  - Raise **`Bias`** (or morph it) to shift symmetry before folding and introduce warm **even harmonics**.
  - Pair directly into **`LPG`** (ID 10) for an authentic West-Coast voice.

### TanhDrive (ID 14)
**Category:** Shaper | **Inputs:** `In` (Audio/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Drive` (0..127, default 64)

Smooth **cubic soft-clipping saturator** approximating `tanh(x)` with warm odd-harmonic compression and no harsh digital foldover.

- **DSP Behavior:**
  - Drives input `x = sat(In * (1 + 4 * Drive))` into DSP56367 saturating headroom `[-1, +1)` (`1×..5×` gain).
  - Computes `Out = x - (1/3) * x^3`, whose slope smoothly approaches `0` at `|x| = 1`.
- **Patching Tips:**
  - Insert before a filter (`Diode303` or `FltClassic`) to push rich harmonics into the resonance, or after a filter/mixer for warm tape-style bus glue.
  - Lower `Drive` (`10–40`) subtly thickens pads and keys; high `Drive` (`90–127`) turns sine/triangle waves into fat warm square-like basses.

### RectMix (ID 16)
**Category:** Shaper | **Inputs:** `In` (Audio/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Mix` (0..127, default 64)

Continuous **Dry → Half-Wave → Full-Wave rectifier** for both audio and control signals.

- **DSP Behavior:**
  - Computes `Out = In + Mix * (|In| - In) = (1 - Mix) * In + Mix * |In|`.
  - **`Mix = 0`:** Unchanged dry signal (`In`).
  - **`Mix = 64`:** Exact half-wave rectifier (`0.5 * (In + |In|)` — positive half passes, negative half is zeroed).
  - **`Mix = 127`:** Full-wave rectifier (`|In|` — folds negative half positive, doubling fundamental frequency by an octave on symmetric waves).
- **Patching Tips:**
  - Morph `Mix` continuously from `0` to `127` on a sine/triangle oscillator for smooth octave-up harmonic morphing.
  - Use on bipolar LFOs to convert them smoothly from bipolar to unipolar bouncing curves.

### BitCrush (ID 37)
**Category:** Shaper | **Inputs:** `In` (Audio/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Rate` (0..127, default 64)

Sample-rate decimation **Sample & Hold bitcrusher** for aliasing, ring-mod-like sidebands, and retro digital grit.

- **DSP Behavior:**
  - Advances an internal phase accumulator by `inc = 0.5 * Rate^2` each sample. Whenever `phase >= 0.5`, wraps `phase -= 0.5` and latches a new input sample to the output.
  - Quadratic `Rate^2` response keeps fine control over low-frequency aliasing while `Rate = 127` approaches full sample rate.
- **Patching Tips:**
  - Follow `BitCrush` with a gentle lowpass filter (`FltLP` or `LPG`) to sculpt crunchy lo-fi electric piano or drum textures without piercing Nyquist hash.
  - Morph `Rate` with keyboard tracking or velocity for playable aliasing sweeps.

---

## Filters, Gates & Resonators

### LPG (ID 10)
**Category:** Filter | **Inputs:** `In` (Audio/Dynamic), `CV` (Control/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Level` (0..127, default 64)

Buchla-inspired **Low-Pass Gate** coupling an exponential 1-pole lowpass filter and a VCA under one control path, mimicking the organic vactrol decay of West-Coast synths.

- **DSP Behavior:**
  - Sums `g = clamp(Level + CV, 0, 1)`.
  - Filter coefficient `g_filt = g^2 / 4` drives a 1-pole integrator `z1 = z1 + g_filt * (In - z1)`.
  - Output multiplies by the same control: `Out = z1 * g`. As `CV` falls toward `0`, the tone darkens smoothly while amplitude closes to complete silence.
- **Patching Tips:**
  - Set `Level = 0` and feed a short `EnvD` or `Maths` decay into `CV` to "ping" the LPG for woody Buchla bongos, marimbas, and plucks.
  - Combine `OscB (Sine) -> WaveFold -> LPG` with `Device.Aftertouch` routed into `CV` for expressive per-voice acoustic swells on `G2X+ v2.00`.

### Diode303 (ID 77)
**Category:** Filter | **Inputs:** `In` (Audio/Dynamic), `CV` (Control/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Cut` (0..127, default 80), `Res` (0..127, default 48)

Acid **TB-303-style 4-pole nonlinear diode ladder lowpass filter** with saturating feedback.

- **DSP Behavior:**
  - Sums `c = clamp(Cut + CV, 0, 1)` and computes exponential cutoff `g = 0.5 * c^2`.
  - Subtracts `3 * Res * s4` from the input inside the DSP56367 saturating accumulator (producing warm diode-style clipping at high resonance) before cascading through four 1-pole integrator stages (`s1..s4`).
- **Patching Tips:**
  - Feed a sawtooth (`OscA`/`OscB`/`Supersaw`) into `In` and a snappy decay envelope (`EnvD` or `EnvADSR`) into `CV` for classic squelchy acid basslines.
  - At high `Res` (`95–127`), modulating `Cut` with accent velocity or PolyAT makes harmonics bark and ring musically.

### CombDamp (ID 93)
**Category:** Delay | **Inputs:** `In` (Audio/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Fdbk` (0..127, default 96), `Damp` (0..127, default 32)

Damped **4-sample micro-comb metallic resonator** with a 1-pole lowpass filter inside the feedback path.

- **DSP Behavior:**
  - Drives `In + Fdbk * lp_fb` into a 4-sample shift delay line (`d1..d4`).
  - Filters the oldest tap `d4` through a 1-pole lowpass damper `lp_new = d4 + Damp * (lp_old - d4)` before feeding back.
- **Patching Tips:**
  - Excite `In` with short noise bursts, drum hits, or `WaveFold` transients: high `Fdbk` + low `Damp` produces bright metallic/bell resonances; raising `Damp` yields warmer wooden/plucked Karplus-Strong timbres.
  - Try placing `CombDamp` in the **FX Area** with subtle feedback for stereo metallic sheen, or in the **Voice Area** per voice.

---

## Oscillators & Sample Delay

### Supersaw (ID 73)
**Category:** Osc | **Inputs:** `Pitch` (Control/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** `Tune` (0..127, default 64), `Detune` (0..127, default 48)

Three-oscillator free-running **JP-8000-style detuned sawtooth** with staggered initial phases and wraparound accumulators.

- **DSP Behavior:**
  - Computes base phase increment `inc0 = clamp(Tune + Pitch, 0, 1)^2 / 32` (at 96 kHz, `inc0 = 0x010000` is ~375 Hz).
  - Runs three 24-bit wrapping sawtooth oscillators at `inc0`, `inc0 + det`, and `inc0 - det` where `det = inc0 * Detune / 16`, initialized at staggered phases (`0`, `1/3`, `2/3`) to avoid phase-cancel clicks, summed and scaled to G2 nominal audio level (`±0.375`).
- **Patching Tips:**
  - **Pitch CV note:** `Pitch` adds linearly to `Tune` inside `clamp(Tune + Pitch)^2`, rather than using the stock 1V/oct exponential pitch bus directly. Scale `Keyboard.Pitch` (via `LevAmp` / `ShpExp` or see `Supersaw Demo.pch2`) for wide melodic sweeps, drones, and lush unison pads.
  - Run `Supersaw -> Diode303 -> StChorus` for massive rave/trance leads and pads.

### SubOct (ID 80)
**Category:** Osc | **Inputs:** `In` (Audio/Dynamic) | **Outputs:** `Out` (Audio/Dynamic), `-1` (Audio/Dynamic), `-2` (Audio/Dynamic) | **Controls:** `Mix` (0..127, default 64)

Analog-style **CMOS flip-flop frequency divider** generating locked `-1` octave and `-2` octave square waves from any pitched audio input.

- **DSP Behavior:**
  - Detects rising zero-crossings (`In > 0 && prev_In <= 0`) to flip the `-1` Oct square wave (`±0.125`), and divides rising flips of `-1` Oct again to toggle `-2` Oct (`±0.125`).
  - `Out` outputs the continuous blend `(1 - Mix) * In + Mix * ((-1) + (-2)) / 2`, while `-1` and `-2` provide independent raw divider outputs.
- **Patching Tips:**
  - Works best on clean fundamental-dominant waveforms (sine, triangle, pulse, filtered saw, or monophonic external audio from `2-In`).
  - Route `-1` and `-2` independently through separate filters, `RectMix`, or a mixer for custom analog organ/octave-divider textures.

### Z1Delay (ID 11)
**Category:** Delay | **Inputs:** `In` (Audio/Dynamic) | **Outputs:** `Out` (Audio/Dynamic) | **Controls:** *(none)*

Sample-accurate **single-sample unit delay (`z^-1`)**.

- **DSP Behavior:**
  - Stores the incoming sample into `Y[0]` and outputs the exact previous sample (`~10.4 µs` delay at 96 kHz audio rate, `~41.7 µs` at 24 kHz control rate).
- **Patching Tips:**
  - Essential DSP building block for constructing custom 1-pole / allpass / comb filters (`In - Z1Delay` = simple 6 dB highpass; `(In + Z1Delay)/2` = 1-zero lowpass), breaking algebraic feedback loops cleanly, or creating micro-phase stereo offsets.

---

## Control, Logic & Generative Sequencing

### MathOps (ID 39)
**Category:** Logic | **Inputs:** `A` (Dynamic), `B` (Dynamic) | **Outputs:** `Sum`, `Diff`, `Min`, `Max` (Dynamic) | **Controls:** *(none)*

Four-output **precision analog computer** operating simultaneously on two audio or control inputs.

- **DSP Behavior:**
  - `Sum  = (A + B) / 2` (headroom-safe average / Mid channel)
  - `Diff = (A - B) / 2` (difference / Side channel)
  - `Min  = min(A, B)` (analog AND / lower-envelope clamp)
  - `Max  = max(A, B)` (analog OR / upper-envelope peak picker)
- **Patching Tips:**
  - **Mid/Side processing:** Feed Stereo L/R into `A`/`B` → `Sum` is Mid, `Diff` is Side; process independently and run through a second `MathOps` (`Sum` = L, `Diff` = R).
  - **Audio-rate waveshaping:** Patch two detuned oscillators into `A` and `B` and listen to `Min` or `Max` for rich analog-logic ring-like sidebands.
  - **CV combining:** Take `Max` of two envelopes or LFOs for expressive legato/accent blending.

### Maths (ID 67)
**Category:** Env | **Inputs:** `In` (Dynamic) | **Outputs:** `Out` (Dynamic), `EOC` (Logic/Dynamic) | **Controls:** `Rise` (0..127, default 32), `Fall` (0..127, default 64)

Dual-slope **exponential slew limiter & function generator** (inspired by Make Noise Maths / Buchla DUSG) with an **End-of-Cycle / Falling** gate output.

- **DSP Behavior:**
  - Computes error `err = In - state`. Selects `rate = (1 - Rise)` when `err >= 0` (rising) or `(1 - Fall)` when `err < 0` (falling).
  - Updates `state += (rate^2 / 16) * err` (`0` = instantaneous slew, `127` = very slow glide).
  - `EOC` outputs `+0.5` whenever `err < 0` (signal is falling) and `0` while rising/idle.
- **Patching Tips:**
  - Patch a gate into `In` to create an asymmetric AR envelope whose `Rise` and `Fall` curves can be morphed live.
  - Patch `Keyboard.Pitch` through `Maths` for asymmetric up/down portamento glides.
  - Feed `EOC` through a logic inverter (`Invert`) back to `In` to create a self-oscillating West-Coast function LFO whose shape and rate depend on `Rise` + `Fall`!

### Turing (ID 65)
**Category:** Rnd | **Inputs:** `Clk` (Logic/Dynamic) | **Outputs:** `CV` (Control/Dynamic), `Gate` (Logic/Dynamic) | **Controls:** `Lock` (0..127, default 64)

8-step **looping shift-register random sequencer** modeled on the Music Thing Modular Turing Machine.

- **DSP Behavior:**
  - Runs a maximal-period 24-bit Hull-Dobell LCG (`prng = (5 * prng + 0x13579B) mod 2^24`).
  - On each rising edge of `Clk` (`>= +0.0625`), shifts an 8-stage register (`s0..s7`). If `|prng| >= Lock`, injects a new random step in `[-0.25, +0.25]`; otherwise recycles the oldest step `s7` back into `s0`:
    - **`Lock = 0`:** Pure random melody every step.
    - **`Lock = 64`:** Slowly mutating 8-step musical motif.
    - **`Lock = 127`:** Completely locked 8-step loop (boots with a musical 8-note seed so it plays immediately!).
  - `CV` outputs the current step `s7`; `Gate` outputs `+0.5` whenever `CV >= 0` (creating rhythmic rests automatically).
- **Patching Tips:**
  - Patch `ClkGen` → `Turing.Clk`, then `Turing.CV` → `KeyQuant` → `Osc` Pitch and `Turing.Gate` → `EnvADSR`/`LPG` for instant generative melodies.
  - Lower `Lock` briefly during a performance until a riff catches your ear, then turn `Lock` back to `127` to freeze the loop!

### Euclidean (ID 70)
**Category:** Seq | **Inputs:** `Clk` (Logic/Dynamic), `Rst` (Logic/Dynamic) | **Outputs:** `Trig` (Logic/Dynamic) | **Controls:** `Steps` (0..127, default 64), `Hits` (0..127, default 40)

Algorithmic **Bjorklund Euclidean rhythm generator and clock divider**.

- **DSP Behavior:**
  - On each rising edge of `Clk`, increments an accumulator `acc += Hits`. Whenever `acc >= Steps`, wraps `acc -= Steps` and marks a hit step.
  - Outputs a clean clock-width gate pulse (`+0.25`) on `Trig` during hit steps (gated by raw `Clk` so pulse width tracks the master clock cleanly).
  - Any rising edge on `Rst` resets `acc = 0` to realign downbeats across multiple polyrhythmic lanes.
- **Patching Tips:**
  - Run two or three `Euclidean` modules from the same `ClkGen` (with `ClkGen.Sync` wired to every `Rst`) using different `Steps` / `Hits` ratios to drive `DrumSynth`, `LPG` plucks, or `Turing.Clk` for interlocking West-African / techno polyrhythms.
  - Morph `Hits` with the Mod Wheel or Aftertouch to build rhythmic fills smoothly from sparse beats to dense rolls.

---

## Expressive Firmware Extensions (G2X+ v2.00)

### Native Per-Voice Polyphonic Aftertouch (`MIDI 0xA0`)
Stock Nord Modular G2 OS v1.62 only supports monophonic Channel Aftertouch (`0xD0`). **G2X+ v2.00** injects a native ColdFire PolyAT engine that processes `MIDI 0xA0 nn vv` per voice while remaining 100% backwards-compatible with Channel Aftertouch:

1. **Voice Area Morph Group 4 (`Aft.Tch`):** Every Voice Area parameter morphed by Group 4 (when Group 4's source is assigned to Aftertouch) modulates **independently per voice** using each module's native curve, preserved across concurrent velocity, pitch bend, mod wheel, and ramp updates.
2. **Voice Area `Device.Aftertouch` Jack:** Expands the per-voice DSP system register table from 10 to 11 slots (`reg_id 10`), so patching `Device.Aftertouch` directly into any Voice Area CV input responds per key.
3. **FX Area Behavior:** Automatically tracks the maximum held pressure across active voices (or Channel AT when received).

### Release Velocity
The Nord Modular G2 natively exposes key-off speed on **`Keyboard.Release`** (works on both stock OS v1.62 and G2X+ v2.00). Combine with `ModADSR` (for variable damper tails) or key-off noise/click exciters (spliced via `Mix1-1A.Chain`) for piano/harpsichord/pluck articulation.

### Patch Compatibility Badges & Header Metadata
G2-extended analyzes every patch and performance automatically:
- **`Stock`:** Standard G2 modules only; runs on stock OS v1.40+ / v1.62 and `G2X+ v2.00`.
- **`v2.00*`:** Stock modules only, using Voice Area Aftertouch (Morph Group 4 or `Device.Aftertouch`) — loads on stock OS with Channel AT fallback, and unlocks per-voice PolyAT on `G2X+ v2.00`.
- **`v2.00`:** Contains one or more of the 14 custom `G2X+ v2.00` modules — requires `G2X+ v2.00` firmware (hardware or Emulated G2).

Saved files store optional `MIN_FW=` metadata on line 4 of the `.pch2`/`.prf2` header (outside the CRC and ignored by Clavia's original editor).
