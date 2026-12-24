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
├── assets/                   # CJK/Unicode fonts (NotoSansCJKjp) & ending_previews/ (N0..N12)
├── presets/                  # Ready-to-use JSON profiles (1080p60, 1440p120, 4K60 MB)
├── mercuryc-engine/          # C++20 + CUDA NV12 + WinHTTP osu!api v2 + Dual Mode Engine
├── go-engine/                # Go + Async PBO + osu!api v2 + Dual Mode Engine
├── py-engine/                # Python 3.10.6 + ModernGL Engine & shared inspector
├── gui-desktop/              # Native Desktop GUI (PySide6 minimalist dark studio + preview picker)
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
- **Intro & Ending Cards:** Animated CJK/Unicode Intro Card (now showing **Country Flag + Mania Global Rank** pill when online) and osu!lazer-style Ending Card (`--ending-duration 4.5`).
- **GPU Sub-Frame Motion Blur (`GL_RGBA16F`):** `--mb-enabled --mb-samples 8 --mb-intensity 0.35` applied strictly to the playfield/notes layer so all HUD elements and text stay 100% sharp.

### 2. osu!api v2 Integration (Global Rank, Country Flag & Beatmap Metadata)
- Implemented consistently across **`go-engine`**, **`mercuryc-engine` (native WinHTTP + GDI+)**, **`py-engine`**, **WebUI**, and **Desktop GUI**.
- Automatically fetches from `GET /api/v2/users/{username}/mania?key=username`:
  - **Live Player Avatar**, **Nationality Country Flag** (`flagcdn.com/w80/{cc}.png` with `osu.ppy.sh/images/flags/{CC}.png` fallback), **osu!mania Global Rank** (`#6,937`), **Country Rank**, and **Profile PP**.
- Caches OAuth2 `client_credentials` tokens in memory and strips non-difficulty mods (`V2`, `MR`, `HD`, `FL`) when querying `POST /api/v2/beatmaps/{id}/attributes` to avoid HTTP 422 errors.

### 3. Dual Mode Comparison Replay (`--replay2` & `--skin2`)
- Supported in both **`mercuryc-engine`** and **`go-engine`**, with dedicated **Dual Mode (P1 vs P2)** panels in **WebUI** and **Desktop GUI**.
- **Top Banner:** Real circular player avatars, **rounded country flags**, **Global/Country Mania ranks**, and angled dark trapezoid map header.
- **Middle Split Arena:** Side-by-side playfields with **independent Dual Skins** (`--skin` & `--skin2`), center-facing stats columns (`MA`/`PR`/`GR`/`GD`/`BD`/`MS`, `EARLY`/`LATE`/`TOTAL`, **`RATIO` (`MA:PA`)**, `live_pp / max_pp`), compact UR bars, and `.osr` replay dates.
- **Comparison Audio:** Strictly **music-only** (all hitsounds stripped to prevent clashing clicks between P1 and P2).

---

## Categorized Dual Mode Ending Presets (`N0` – `N12`)

Both WebUI and Desktop GUI feature a **mood-grouped preset selector with mini thumbnail previews and context recommendation tags**, with **`N11` (Modular Bento Grid Dashboard)** set as the balanced default (`--ending-design n11`).

### Clean & Data-First
| Preset | Preview | Context & Visual Style |
| :---: | :---: | :--- |
| **`N11`** *(Default)* | ![N11 — Modular Bento Grid](assets/ending_previews/n11.png) | **Modular Bento Grid Dashboard** — *Balanced All-Rounder Default*: clean modular tiles, Judgement Comparison Matrix (`+/-` delta), Avatar/Flag/Rank badges, and Early/Late telemetry. |
| **`N4`** | ![N4 — Minimalist Emerald Telemetry](assets/ending_previews/n4.png) | **Minimalist Emerald Telemetry** — *Borderless Clean + Full Strain Graph*: open typography pairing with a full-map strain timeline across the bottom. |
| **`N2`** | ![N2 — osu!lazer Split Glass Cards](assets/ending_previews/n2.png) | **osu!lazer Split Glass Cards** — *Modern Glass + Center VS Delta*: clean symmetric cards flanking a center score/accuracy lead badge. |

### Analytical / Telemetry
| Preset | Preview | Context & Visual Style |
| :---: | :---: | :--- |
| **`N9`** | ![N9 — Strain Lead & Tug-of-War](assets/ending_previews/n9.png) | **Telemetry + Strain Lead & Early/Late Tug-of-War** — *Deep Technical Analysis*: full intensity strain trace on top paired with Early-vs-Late timing bias tug-of-war bars. |
| **`N8`** | ![N8 — Vinyl Jacket & Studio Delta](assets/ending_previews/n8.png) | **Vinyl Jacket & Studio Delta Monitor** — *Music Showcase / Editorial*: beatmap cover vinyl sleeve alongside a 5-metric Studio Lollipop Delta chart. |
| **`N3`** | ![N3 — Esports Matchup VS Bars](assets/ending_previews/n3.png) | **Esports Matchup VS Bars** — *Head-to-Head Match*: opposing horizontal comparison bars across 10 core performance metrics. |

### Broadcast & Hype
| Preset | Preview | Context & Visual Style |
| :---: | :---: | :--- |
| **`N7`** | ![N7 — Cyber-Broadcast HUD + Skill Radar](assets/ending_previews/n7.png) | **Cyber-Broadcast HUD + Skill Radar** — *Tournament Broadcast*: neon esports framing featuring an overlaid 5-axis Pentagonal Skill Radar chart. |
| **`N12`** | ![N12 — Holographic Trading Card Duel](assets/ending_previews/n12.png) | **Holographic Trading Card Duel** — *YouTube Showcase / Thumbnail*: floating Champion vs Challenger foil cards with cropped cover banners. |
| **`N10`** | ![N10 — Fighting Game KO + Rank Upset](assets/ending_previews/n10.png) | **Fighting Game KO Verdict + Rank Upset** — *Hype Bracket Set*: EVO-inspired KO crest and automatic `RANK UPSET!` callout when a lower global rank wins. |
| **`N6`** | ![N6 — Cinematic Diagonal Split Poster](assets/ending_previews/n6.png) | **Cinematic Diagonal Split Poster** — *Dramatic Poster*: angled split canvas with oversized Grade lettering and central WIN medallion. |

### Compact, Classic & Utility
| Preset | Preview | Context & Visual Style |
| :---: | :---: | :--- |
| **`N5`** | ![N5 — Horizontal Stacked Distribution](assets/ending_previews/n5.png) | **Horizontal Stacked Distribution** — *Compact for Discord*: vertically stacked banners with proportional rainbow hit-distribution bars (`MA..MS`). |
| **`N1`** | ![N1 — Zseiki Arena Dual Cards](assets/ending_previews/n1.png) | **Zseiki Arena Dual Cards** — *Matches Design F Gameplay HUD*: shares the top player bar and bottom beatmap metadata strip for a seamless transition. |
| **`N0`** | ![N0 — Off](assets/ending_previews/n0.png) | **Off (No Ending Card)** — Disables the Dual Ending Screen and finishes immediately after gameplay. |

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

# Dual Mode / Head-to-Head Comparison (P1 vs P2, Dual Skins, Custom Ending Preset)
.\mercuryc-engine\mercuryc-engine.exe --map "<map.osu>" --replay "<p1.osr>" --replay2 "<p2.osr>" --skin "<skin_p1>" --skin2 "<skin_p2>" --ending-design n11 --ending-duration 4.5 --out "output\compare.mp4"
```

Or launch via the graphical studios:
- **Desktop GUI:** `start_gui.bat`
- **WebUI:** `start_webui.bat`

---

## Changelog: Features, Fixes & Hotfixes

### Dual Ending Presets, API & UI Upgrades
- **[NEW] Categorized Dual Ending Presets (`N0`–`N12`, default `N11`):** Implemented 12 full `1920x1080` Dual Ending Screens across `go-engine` ([dual_ending.go](go-engine/internal/render/dual_ending.go)) and `mercuryc-engine` ([dual_ending.cpp](mercuryc-engine/src/dual_ending.cpp)), grouped by mood with mini thumbnail previews (`assets/ending_previews/`) and context tags in `webui/` ([EndingDesignPicker.tsx](webui/client/src/EndingDesignPicker.tsx)) and `gui-desktop/` ([app.py](gui-desktop/app.py)).
- **[NEW] osu!api v2 Global Rank (Mania) & Nationality Flags:** Added cached OAuth2 + `users/{user}/mania` fetching with live avatar, country flag PNGs, global/country rank, and profile PP across `go-engine`, `mercuryc-engine` (WinHTTP), `py-engine`, and both UIs.
- **[FIX] osu!api v2 `/attributes` 422 Error:** Filtered non-difficulty mod flags (`V2`, `MR`, `HD`, `FL`) so `/attributes` requests succeed cleanly for ScoreV2 replays.

### Scoring Calibration (`N=300` Stratified Replay Benchmark: 150 SV1 + 150 SV2)
- **[FIX] ScoreV2 vs osu!lazer Split:** Aligned osu!stable `ModScoreV2` scoring to `200,000` combo + `800,000` `acc^(2+2acc)` (keeping `150k/850k` for `lazer`), strict early release (`< End - 1.5*WMiss` → `0`), `> End + 1.5*W50` overhold miss, and `"50"` tail cap when LN head is missed/dropped (reducing 10th Dan P1/P2 score delta from `~90,000` down to `< 0.03%`).
- **[FIX] ScoreV1 Raw LN & Combo Reset:** Removed the `/ 1.5` LN divisor on Classic ScoreV1 (`(|headErr| + |tailErr|) * 0.5`) and added the `combo % 384 == 0` `comboAddition = 100` reset while retaining `-100` on misses.

### Prior Engine, Audio & UI Fixes
- **[NEW] MercuryC Engine (`mercuryc-engine/`):** C++20 renderer with CUDA-GL Interop + PTX BT.709 RGBA→NV12 + Pinned-DMA supporting Single Mode, `GL_RGBA16F` Motion Blur, Design F HUD, Section Renders, and Dual Mode (`--replay2` / `--skin2`).
- **[FIX] Percy / Tail-in-Body LN Rendering:** Auto-detection of `BodyHasTopCap`, non-overlapping LN tail cap and body separation, progressive UV tail clipping while held, and 1px vertical `TextureAtlas` extrusion.
- **[FIX] Skin-Faithful Judgement Sprites & 1:1 HitPosition:** Native `Hit300g..Hit0` (`@2x`) sprites in MercuryC and bottom-anchored 1:1 receptor geometry in Compare Mode.
- **[HOTFIX] Go Compare Audio, WebUI Config & Desktop GUI Layout:** Fixed `f32le 48kHz` audio piping in Go Compare Mode, `parse_time_spec` empty-string handling in `server.py`, and `db_lay.addLayout(r2_row)` in `gui-desktop/app.py`.
