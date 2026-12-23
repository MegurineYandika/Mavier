# Mavier — High-Speed osu!mania Replay Renderer Monorepo

**Mavier** is a multi-engine **osu!mania** replay-to-video renderer built for extreme encoding throughput and client-accurate gameplay visuals. It pairs **3 parallel rendering engines** (**MercuryC C++20/CUDA**, **Go**, and **Python**) with **2 modern user interfaces** (**PySide6 Desktop GUI** and **React/Vite + FastAPI WebUI**).

---

## Architecture & Engines

| Engine | Directory | GPU & Encoding Pipeline | Reference Speed (`1080p60`) |
|---|---|---|---|
| **MercuryC Engine** *(Fastest)* | `mercuryc-engine/` | C++20 + OpenGL 3.3 Core + **CUDA-GL Interop** + **PTX BT.709 RGBA→NV12** + Pinned-DMA → FFmpeg NVENC | **~300–502 FPS** (Single/Dual + 8x Motion Blur) |
| **Go Engine** | `go-engine/` | Go + `go-gl/gl` + `glfw` + Async PBO Ring → FFmpeg NVENC | **~175–278 FPS** |
| **Python Engine** | `py-engine/` | Python 3.10.6 + ModernGL + Vectorized NumPy + Pillow | **~60–110 FPS** |

### Project Structure
```
d:\Mavier\
├── .env.example              # osu!api v2 OAuth2 Client Credentials template (copy to .env)
├── start_gui.bat             # Quick launcher for Desktop GUI (PySide6)
├── start_webui.bat           # Quick launcher for WebUI (FastAPI + Vite)
├── benchmark.py              # Unified apples-to-apples benchmark runner across engines
├── assets/                   # CJK/Unicode fonts (NotoSansCJKjp Regular/Bold)
├── presets/                  # Ready-to-use JSON profiles (1080p60, 1440p120, 4K60 MB)
├── mercuryc-engine/          # C++20 + CUDA NV12 + Dual Mode Engine
├── go-engine/                # Go + Async PBO + Dual Mode Engine
├── py-engine/                # Python 3.10.6 + ModernGL Engine & shared inspector
├── gui-desktop/              # Native Desktop GUI (PySide6 minimalist dark studio)
└── webui/                    # React + Vite + TypeScript + Tailwind + FastAPI bridge
```

---

## Key Features

### 1. Default Visuals & HUD (**Design F Revised**)
- **Top-Left:** Circular progress ring (`MM:SS` + 48-segment emerald arc) and borderless floating map header (Unicode/CJK `TitleUnicode`, `ArtistUnicode`, `[Version]` pill, `★ SR` pill, active mod badges).
- **Top-Right:** Clean comma-formatted score (`222,030`) and soft emerald accuracy (`100.00%`).
- **Middle-Right:** Borderless Judgement Counter (`MARV`, `PF`, `GRT`, `GD`, `BAD`, `MISS`) with hairline divider and inline `EARLY` / `LATE` counters.
- **Bottom-Left:** **Running Peak Player Combo** (`current / peakx`) + **2x Supersampled `FastGraph` Strain Graph** (anti-aliased emerald/slate curve with 2-quad UV split and crisp white playhead).
- **Bottom-Right:** Player tag + **Standalone Live PP (`live_pp / max_pp`)** + minimal emerald Key Overlay + `N KPS`.
- **Ending Results Screen:** osu!lazer-style results card (`--ending-duration 4.5`) with grade ring (`SS`/`S`/`A`/`B`/`C`/`D`) and 6-judgement summary grid.
- **GPU Sub-Frame Motion Blur (`GL_RGBA16F`):** `--mb-enabled --mb-samples 8 --mb-intensity 0.35` applied strictly to the playfield/notes layer so all HUD elements and text stay 100% sharp.

### 2. Dual Mode / Head-to-Head Comparison Replay (`--replay2` & `--skin2`)
- Supported in both **`mercuryc-engine`** and **`go-engine`**, with explicit **Dual Mode (P1 vs P2)** controls built into both the **WebUI** and **Desktop GUI**.
- Zseiki-inspired split-screen layout:
  - **Top Banner:** P1 & P2 circular avatars/monograms (osu!api v2 avatar fetch in Go with automatic offline monogram fallback) + angled dark trapezoid map header.
  - **Middle Split Arena:** Side-by-side playfields with **independent Dual Skins** (`--skin` & `--skin2`), center-facing stats columns (`MA`/`PR`/`GR`/`GD`/`BD`/`MS`, `EARLY`/`LATE`/`TOTAL`, **`RATIO` (`MA:PA`)**, `live_pp / max_pp`), compact UR bars, and `.osr` replay dates.
  - **Bottom Banner:** Map info, centered **`Mavier`** circular emblem, and angled beatmap metadata table (`Key Count`, `HP Drain`, `BPM`, `Star Rating`, `Accuracy`, `Length`).
- **Comparison Audio:** Strictly **music-only** (all hitsounds automatically stripped to prevent clashing clicks between P1 and P2).

### 3. Section Renders (`--start-seconds` / `--end-seconds`)
- Accepts decimal seconds (`30`, `105.5`) or `MM:SS` / `HH:MM:SS` timestamps (`00:30`, `01:45`).
- Replay simulation always runs from the beginning of the map so combo, running peak combo, score, accuracy, PP, UR, and `FastGraph` playhead at `00:30` match a full-map render 100%.

### 4. Full Customization & JSON Presets
- Unified `--config <profile.json>` (precedence: CLI > JSON > Default), arbitrary resolution & FPS, `h264_nvenc` / `hevc_nvenc` / `av1_nvenc`, `vbr` / `cqp`, `--scroll-speed`, `--bg-dim`, `--lane-opacity`, `--col-width-override`, `--hit-pos-override`, `--upside-down`, `--hit-lighting` (default `false`), `--lazer-windows`, and `--score-mode auto|v1|v2|lazer`.

---

## Setup & Build

1. **osu!api v2 Credentials (Optional):**
   Copy `.env.example` to `.env` and fill in your `OSU_CLIENT_ID` and `OSU_CLIENT_SECRET` (automatically falls back to local `.osu` Unicode tags and standalone SR/PP when offline).
2. **Build Go Engine:**
   ```powershell
   cd go-engine
   go build -o go-engine.exe .
   ```
3. **Build MercuryC Engine (MinGW g++ C++20):**
   ```powershell
   cd mercuryc-engine
   .\build.bat
   ```
4. **Setup Python Engine & UIs:**
   ```powershell
   py -3.10 -m venv py-engine/.venv
   py-engine\.venv\Scripts\pip install -r py-engine\requirements.txt -r gui-desktop\requirements.txt -r webui\server\requirements.txt
   cd webui\client; npm install; npm run build
   ```

---

## CLI Usage Examples

```powershell
# Single Replay (MercuryC — 1080p60 + 8x Motion Blur)
.\mercuryc-engine\mercuryc-engine.exe --map "<map.osu>" --replay "<rep.osr>" --skin "<skin_dir>" --out "output\single.mp4" --scroll-speed 28.5 --mb-enabled --mb-samples 8 --mb-intensity 0.35

# Section Render (00:30 - 01:45)
.\mercuryc-engine\mercuryc-engine.exe --map "<map.osu>" --replay "<rep.osr>" --skin "<skin_dir>" --out "output\section.mp4" --start-seconds 00:30 --end-seconds 01:45

# Dual Mode / Head-to-Head Comparison (P1 vs P2 with Dual Skins, Music-Only)
.\mercuryc-engine\mercuryc-engine.exe --map "<map.osu>" --replay "<p1.osr>" --replay2 "<p2.osr>" --skin "<skin_p1>" --skin2 "<skin_p2>" --out "output\compare.mp4" --start-seconds 00:30 --end-seconds 01:00
```

Or launch via the graphical studios:
- **Desktop GUI:** `start_gui.bat`
- **WebUI:** `start_webui.bat`

---

## Changelog: Features, Fixes & Hotfixes

### Engines & Rendering
- **[NEW] MercuryC Engine (`mercuryc-engine/`):** C++20 renderer with CUDA-GL Interop + PTX BT.709 RGBA→NV12 + Pinned-DMA supporting Single Mode, `GL_RGBA16F` Motion Blur, Design F HUD, Section Renders, and Dual Mode (`--replay2` / `--skin2`).
- **[NEW] Dual Mode Comparison Replay (`--replay2`, `--skin2`):** Full head-to-head split-screen implementation in `go-engine` and `mercuryc-engine`, exposed via explicit Dual Mode panels in both `webui/` and `gui-desktop/`.
- **[NEW] Section Renders (`--start-seconds`, `--end-seconds`):** Supports `MM:SS` timestamps across all 3 engines and both UIs.
- **[FIX] Percy / Tail-in-Body LN Rendering:** Auto-detection of `BodyHasTopCap`, non-overlapping LN tail cap and body separation, progressive UV tail clipping while held, and 1px vertical `TextureAtlas` extrusion to eliminate bilinear dark seams.
- **[FIX] Skin-Faithful Judgement Sprites:** `mercuryc-engine` now loads native `Hit300g..Hit0` / `mania-hit*` (`@2x` supported) sprites directly from each skin, replacing hardcoded text.
- **[FIX] Compare Mode HitPosition & 1:1 Aspect Ratio:** Removed the `0.78×` column width shrink factor and matched Single Mode's bottom-anchored receptor sizing (`ky = arena_bot - key_logical_h * pf_scale_y * fit_scale`) so circular skins (e.g. *Josh's skin*) and bar skins (*663D*, *WindyS o2jam*) render with exact 1:1 proportions.

### Scoring Accuracy (ScoreV1, ScoreV2 & Lazer)
- **[FIX] ScoreV2 (`ModScoreV2 = 1 << 29`) & Lazer Scoring:**
  - Implemented `TailNote.RELEASE_WINDOW_LENIENCE = 1.5` (`tailErr / 1.5`) matching osu!lazer's `DrawableHoldNoteTail.cs`.
  - Implemented OD-dependent `300g` hit windows (`DifficultyRange(OD, 22.4, 19.4, 13.9)`) for ScoreV2/Lazer (`ManiaHitWindows.cs`), distinct from Classic ScoreV1's fixed `16.5ms`.
  - Separated LN judgement counts: **1 judgement/LN** for ScoreV1 vs **2 judgements/LN (head + tail)** for ScoreV2/Lazer, paired with `ManiaScoreProcessor.cs` scoring (`150,000 * comboProgress + 850,000 * acc^(2 + 2*acc) * accProgress`).
  - Added `ModDaycore (1 << 31)` to `modMult` (`0.5x`) and `[score-check]` reconciliation logging (verified within `0.088%–0.15%` on the 14,066-judgement 10th Dan LN Marathon).

### Audio & UI Hotfixes
- **[HOTFIX] Go Compare Mode Audio Distortion:** Fixed [compare.go](file:///d:/Mavier/go-engine/internal/render/compare.go) audio piping from a mismatched `44100 Hz int16` WAV header to raw `-f f32le -ar 48000 -ac 2` (eliminating `0.0 dB` static noise; verified clean at `-1.4 dB` peak with zero clipping).
- **[HOTFIX] WebUI `RenderConfig.apply_dict` & `start_seconds`:** Moved `parse_time_spec` out of the `RenderConfig` class body and safely parsed empty/`MM:SS` strings in `clamp()` and `_write_temp_config()`.
- **[HOTFIX] Running Peak Player Combo:** Updated bottom-left combo readout to track live `current / peak_combo_so_farx` instead of total map hit objects.
