# Mavier — High-Speed osu!mania Replay Renderer Monorepo

**Mavier** adalah monorepo *osu!mania replay-to-video renderer* yang dirancang untuk kecepatan encoding ekstrem dan akurasi visual/gameplay setara klien resmi, terdiri dari **3 engine grafis paralel** (**MercuryC C++20/CUDA**, **Go**, dan **Python**) serta **2 antarmuka pengguna modern** (**PySide6 Desktop GUI** dan **React/Vite + FastAPI WebUI**).

---

## Arsitektur & Daftar Engine

| Engine | Direktori | Stack & Pipeline GPU | Kecepatan Referensi (`1080p60`) |
|---|---|---|---|
| **MercuryC Engine** *(Tercepat)* | `mercuryc-engine/` | C++20 + OpenGL 3.3 Core + **CUDA-GL Interop** + **PTX BT.709 RGBA→NV12** + Pinned-DMA → FFmpeg NVENC | **~300–502 FPS** (Dual/Single + 8x Motion Blur) |
| **Go Engine** | `go-engine/` | Go + `go-gl/gl` + `glfw` + Async PBO Ring → FFmpeg NVENC | **~175–278 FPS** |
| **Python Engine** | `py-engine/` | Python 3.10.6 + ModernGL + Vectorized NumPy + Pillow | **~60–110 FPS** |

### Struktur Proyek
```
d:\Mavier\
├── .env.example              # Template kredensial osu!api v2 (salin ke .env)
├── start_gui.bat             # Peluncur cepat Desktop GUI (PySide6)
├── start_webui.bat           # Peluncur cepat WebUI (FastAPI + Vite)
├── benchmark.py              # Runner benchmark apples-to-apples antar engine
├── assets/                   # Font CJK/Unicode (NotoSansCJKjp Regular/Bold)
├── presets/                  # Profil JSON siap pakai (1080p60, 1440p120, 4K60 MB)
├── mercuryc-engine/          # C++20 + CUDA NV12 + Dual Mode Engine
├── go-engine/                # Go + Async PBO + Dual Mode Engine
├── py-engine/                # Python 3.10.6 + ModernGL Engine & shared inspector
├── gui-desktop/              # Aplikasi Desktop PySide6 (dark studio UI)
└── webui/                    # React + Vite + TypeScript + Tailwind + FastAPI bridge
```

---

## Fitur Utama

### 1. Visual & HUD Default (**Design F Revised**)
- **Top-Left:** Ring progres melingkar (`MM:SS` + arc emerald 48 segmen) & header map borderless (Unicode/CJK `TitleUnicode`, `ArtistUnicode`, `[Version]`, `★ SR`, badge mod).
- **Top-Right:** Skor berformat koma (`222,030`) & akurasi emerald (`100.00%`).
- **Middle-Right:** Borderless Judgement Counter (`MARV`, `PF`, `GRT`, `GD`, `BAD`, `MISS`) + garis pemisah tipis + counter `EARLY` / `LATE`.
- **Bottom-Left:** **Running Peak Player Combo** (`current / peakx`) + **2x Supersampled `FastGraph` Strain Graph** anti-aliased dengan playhead putih.
- **Bottom-Right:** Player tag + **Standalone Live PP (`live_pp / max_pp`)** + Key Overlay emerald + `N KPS`.
- **Ending Results Screen:** Kartu hasil akhir bergaya osu!lazer (`--ending-duration 4.5`) dengan grade ring (`SS`/`S`/`A`/`B`/`C`/`D`) dan grid 6 judgement.
- **GPU Sub-Frame Motion Blur (`GL_RGBA16F`):** `--mb-enabled --mb-samples 8 --mb-intensity 0.35` khusus pada layer playfield/notes sehingga HUD dan teks tetap 100% tajam.

### 2. Dual Mode / Head-to-Head Comparison Replay (`--replay2` & `--skin2`)
- Tersedia di **`mercuryc-engine`** dan **`go-engine`**, serta dapat langsung diaktifkan lewat panel eksplisit **Dual Mode (P1 vs P2)** di **WebUI** maupun **Desktop GUI**.
- Layout split-screen bergaya Zseiki:
  - **Top Banner:** Avatar/monogram P1 & P2 (dukungan fetch avatar via **osu!api v2** di Go, fallback monogram otomatis saat offline) + trapesium judul map.
  - **Middle Split Arena:** Playfield P1 & P2 dengan **Dual Skin independen** (`--skin` & `--skin2`), kolom statistik menghadap tengah (`MA`/`PR`/`GR`/`GD`/`BD`/`MS`, `EARLY`/`LATE`/`TOTAL`, **`RATIO` (`MA:PA`)**, `live_pp / max_pp`), UR bar, dan tanggal replay dari timestamp `.osr`.
  - **Bottom Banner:** Info map, emblem tengah **`Mavier`**, dan tabel metadata (`Key Count`, `HP Drain`, `BPM`, `Star Rating`, `Accuracy`, `Length`).
- **Audio Comparison:** 100% **music-only** (seluruh hitsound otomatis dimatikan agar tidak bentrok antara P1 & P2).

### 3. Section Renders (`--start-seconds` / `--end-seconds`)
- Mendukung format detik desimal (`30`, `105.5`) maupun `MM:SS` (`00:30`, `01:45`).
- Simulasi tetap dijalankan dari awal lagu agar combo, running peak combo, skor, akurasi, PP, UR, dan playhead pada menit `00:30` identik 100% dengan full render.

### 4. Kustomisasi Penuh & Preset JSON
- Mendukung `--config <profile.json>` (prioritas: CLI > JSON > Default), resolusi & FPS bebas, codec `h264_nvenc` / `hevc_nvenc` / `av1_nvenc`, `vbr` / `cqp`, `--scroll-speed`, `--bg-dim`, `--lane-opacity`, `--col-width-override`, `--hit-pos-override`, `--upside-down`, `--hit-lighting` (default `false`), `--lazer-windows`, dan `--score-mode auto|v1|v2|lazer`.

---

## Setup & Build

1. **Konfigurasi osu!api v2 (Opsional):**
   Salin `.env.example` menjadi `.env` lalu isi `OSU_CLIENT_ID` dan `OSU_CLIENT_SECRET`.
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
4. **Setup Python Engine & UI:**
   ```powershell
   py -3.10 -m venv py-engine/.venv
   py-engine\.venv\Scripts\pip install -r py-engine\requirements.txt -r gui-desktop\requirements.txt -r webui\server\requirements.txt
   cd webui\client; npm install; npm run build
   ```

---

## Contoh Penggunaan CLI

```powershell
# Single Replay (MercuryC — 1080p60 + 8x Motion Blur)
.\mercuryc-engine\mercuryc-engine.exe --map "<map.osu>" --replay "<rep.osr>" --skin "<skin_dir>" --out "output\single.mp4" --scroll-speed 28.5 --mb-enabled --mb-samples 8 --mb-intensity 0.35

# Section Render (00:30 - 01:45)
.\mercuryc-engine\mercuryc-engine.exe --map "<map.osu>" --replay "<rep.osr>" --skin "<skin_dir>" --out "output\section.mp4" --start-seconds 00:30 --end-seconds 01:45

# Dual Mode / Head-to-Head Comparison (P1 vs P2 dengan Dual Skin, Music-Only)
.\mercuryc-engine\mercuryc-engine.exe --map "<map.osu>" --replay "<p1.osr>" --replay2 "<p2.osr>" --skin "<skin_p1>" --skin2 "<skin_p2>" --out "output\compare.mp4" --start-seconds 00:30 --end-seconds 01:00
```

Atau jalankan langsung melalui UI:
- **Desktop GUI:** `start_gui.bat`
- **WebUI:** `start_webui.bat`

---

## Changelog Perbaikan & Hotfix

### Engine & Rendering
- **[NEW] MercuryC Engine (`mercuryc-engine/`):** Engine C++20 dengan CUDA-GL Interop + PTX BT.709 RGBA→NV12 + Pinned-DMA, mendukung Single Mode, Motion Blur `GL_RGBA16F`, Design F HUD, Section Renders, dan Dual Mode (`--replay2` / `--skin2`).
- **[NEW] Dual Mode Comparison Replay (`--replay2`, `--skin2`):** Implementasi penuh di `go-engine` dan `mercuryc-engine`, lengkap dengan panel UI eksplisit di `webui/` dan `gui-desktop/`.
- **[NEW] Section Renders (`--start-seconds`, `--end-seconds`):** Mendukung format `MM:SS` di ketiga engine dan kedua UI.
- **[FIX] Percy / Tail-in-Body LN Rendering:** Auto-deteksi `BodyHasTopCap`, pemisahan non-overlapping antara LN tail cap dan body, progressive UV tail clipping saat hold, serta ekstrusi 1px vertikal pada `TextureAtlas` untuk mencegah dark seams.
- **[FIX] Skin-Faithful Judgement Sprites:** `mercuryc-engine` kini memuat sprite asli `Hit300g..Hit0` / `mania-hit*` (`@2x` didukung) dari skin masing-masing, menggantikan teks hardcoded sebelumnya.
- **[FIX] Compare Mode HitPosition & Aspect Ratio 1:1:** Menghapus faktor penyusutan lebar kolom `0.78×` dan menyamakan penjangkaran receptor (`ky = arena_bot - key_logical_h * pf_scale_y * fit_scale`) dengan Single Mode agar skin bulat (seperti *Josh's skin*) maupun bar (*663D*, *WindyS o2jam*) tampil proporsional 1:1.

### Akurasi Scoring (ScoreV1, ScoreV2 & Lazer)
- **[FIX] ScoreV2 (`ModScoreV2 = 1 << 29`) & Lazer Scoring:**
  - Menerapkan `TailNote.RELEASE_WINDOW_LENIENCE = 1.5` (`tailErr / 1.5`) sesuai `DrawableHoldNoteTail.cs` di osu!lazer.
  - Menerapkan window `300g` berbasis OD (`DifficultyRange(OD, 22.4, 19.4, 13.9)`) untuk ScoreV2/Lazer (`ManiaHitWindows.cs`), membedakannya dari Classic ScoreV1 (`16.5ms`).
  - Membedakan jumlah judgement LN: **1 judgement/LN** pada ScoreV1 vs **2 judgement/LN (head + tail)** pada ScoreV2/Lazer, serta rumus `ManiaScoreProcessor.cs` (`150,000 * comboProgress + 850,000 * acc^(2 + 2*acc) * accProgress`).
  - Menambahkan `ModDaycore (1 << 31)` ke `modMult` (`0.5x`) dan log rekonsiliasi `[score-check]` (terverifikasi selisih `0.088%–0.15%` pada 10th Dan LN Marathon 14,066 judgements).

### Hotfix Audio & WebUI
- **[HOTFIX] Go Compare Mode Audio Distortion:** Memperbaiki piping audio pada [compare.go](file:///d:/Mavier/go-engine/internal/render/compare.go) dari header WAV `44100 Hz int16` yang tidak cocok ke raw `-f f32le -ar 48000 -ac 2` (menghilangkan static noise `0.0 dB`, kini jernih di `-1.4 dB` tanpa clipping).
- **[HOTFIX] WebUI `RenderConfig.apply_dict` & `start_seconds`:** Memindahkan fungsi `parse_time_spec` ke luar class `RenderConfig` dan mem-parse string kosong / `MM:SS` dengan aman di `clamp()` serta `_write_temp_config()`.
- **[HOTFIX] Running Peak Player Combo:** Mengubah tampilan combo kiri bawah menjadi `current / peak_combo_so_farx` (bukan total hit objects map).
