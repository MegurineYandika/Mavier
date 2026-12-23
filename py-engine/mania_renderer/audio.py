from __future__ import annotations

import subprocess
from pathlib import Path
from typing import Dict, List, Optional

import numpy as np

from .beatmap import Beatmap
from .simulation import KeyPressAudioEvent

SAMPLE_RATE = 48000
CHANNELS = 2


def decode_audio_to_f32(path: Path, rate: float = 1.0, preserve_pitch: bool = True) -> Optional[np.ndarray]:
    """Decode any audio file via FFmpeg into stereo float32 PCM (N, 2) at 48kHz."""
    if not path.exists():
        return None
    cmd = ["ffmpeg", "-v", "error", "-i", str(path)]
    if abs(rate - 1.0) > 1e-4:
        if preserve_pitch:
            cmd.extend(["-af", f"atempo={rate:.6f}"])
        else:
            # Nightcore / Daycore pitch shift
            cmd.extend(["-af", f"asetrate={int(48000 * rate)},aresample=48000"])
    cmd.extend([
        "-f", "f32le",
        "-acodec", "pcm_f32le",
        "-ar", str(SAMPLE_RATE),
        "-ac", str(CHANNELS),
        "pipe:1",
    ])
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=False)
    if proc.returncode != 0 or not proc.stdout:
        return None
    arr = np.frombuffer(proc.stdout, dtype=np.float32)
    usable = (len(arr) // CHANNELS) * CHANNELS
    return arr[:usable].reshape(-1, CHANNELS).copy()


def _synthesize_default_hitsound() -> np.ndarray:
    """Crisp soft procedural tick if skin/map has no hitsound wav."""
    dur_samples = int(SAMPLE_RATE * 0.045)
    t = np.arange(dur_samples, dtype=np.float32) / SAMPLE_RATE
    env = np.exp(-t * 110.0)
    sig = (np.sin(2.0 * np.pi * 1200.0 * t) * 0.55 + np.sin(2.0 * np.pi * 2400.0 * t) * 0.25) * env * 0.35
    stereo = np.stack([sig, sig], axis=1).astype(np.float32)
    return stereo


def _load_hitsound_bank(bm: Beatmap, skin_dir: Optional[Path]) -> Dict[str, np.ndarray]:
    bank: Dict[str, np.ndarray] = {}
    search_dirs: List[Path] = [bm.directory]
    if skin_dir and skin_dir.is_dir():
        search_dirs.append(skin_dir)

    names = [
        "normal-hitnormal", "normal-hitwhistle", "normal-hitfinish", "normal-hitclap",
        "soft-hitnormal", "soft-hitwhistle", "soft-hitfinish", "soft-hitclap",
        "drum-hitnormal", "drum-hitwhistle", "drum-hitfinish", "drum-hitclap",
    ]
    for sdir in search_dirs:
        for base in names:
            if base in bank:
                continue
            for ext in (".wav", ".ogg", ".mp3"):
                cand = sdir / f"{base}{ext}"
                if cand.exists():
                    pcm = decode_audio_to_f32(cand, rate=1.0)
                    if pcm is not None and len(pcm) > 0:
                        bank[base] = pcm
                    break
    if "normal-hitnormal" not in bank:
        bank["normal-hitnormal"] = _synthesize_default_hitsound()
    return bank


def build_mixed_pcm(
    bm: Beatmap,
    audio_events: List[KeyPressAudioEvent],
    video_start_map_ms: float,
    total_video_sec: float,
    rate: float,
    preserve_pitch: bool,
    skin_path: Optional[str | Path] = None,
) -> np.ndarray:
    """Preload and mix main song + hitsounds into a single float32 stereo PCM buffer in RAM."""
    total_samples = max(SAMPLE_RATE, int(round(total_video_sec * SAMPLE_RATE)))
    mix = np.zeros((total_samples, CHANNELS), dtype=np.float32)

    audio_path = bm.directory / bm.audio_filename if bm.audio_filename else None
    if audio_path and audio_path.exists():
        song_pcm = decode_audio_to_f32(audio_path, rate=rate, preserve_pitch=preserve_pitch)
        if song_pcm is not None and len(song_pcm) > 0:
            # Map time 0ms corresponds to video time (-video_start_map_ms / rate) ms
            offset_sec = (-video_start_map_ms / rate) / 1000.0
            start_sample = int(round(offset_sec * SAMPLE_RATE))
            src_start = max(0, -start_sample)
            dst_start = max(0, start_sample)
            copy_len = min(len(song_pcm) - src_start, total_samples - dst_start)
            if copy_len > 0:
                mix[dst_start : dst_start + copy_len] += song_pcm[src_start : src_start + copy_len] * 0.82

    skin_dir = Path(skin_path) if skin_path and Path(skin_path).is_dir() else None
    bank = _load_hitsound_bank(bm, skin_dir)
    custom_cache: Dict[str, Optional[np.ndarray]] = {}

    set_names = {1: "normal", 2: "soft", 3: "drum"}
    for ev in audio_events:
        video_sec = ((ev.time_ms - video_start_map_ms) / rate) / 1000.0
        idx = int(round(video_sec * SAMPLE_RATE))
        if idx < 0 or idx >= total_samples:
            continue

        sample: Optional[np.ndarray] = None
        if ev.sample_file:
            if ev.sample_file not in custom_cache:
                custom_cache[ev.sample_file] = decode_audio_to_f32(bm.directory / ev.sample_file, rate=1.0)
            sample = custom_cache[ev.sample_file]

        if sample is None:
            sname = set_names.get(ev.sample_set, "normal")
            sample = bank.get(f"{sname}-hitnormal")
            if sample is None:
                sample = bank["normal-hitnormal"]

        vol = max(0.08, min(1.0, ev.volume)) * 0.45
        copy_len = min(len(sample), total_samples - idx)
        if copy_len > 0:
            mix[idx : idx + copy_len] += sample[:copy_len] * (vol * 0.8)

        # Layer addition hitsounds (whistle=2, finish=4, clap=8) aligned with danser-go osuaudio.go
        aname = set_names.get(ev.addition_set, "normal")
        for bit, suffix, weight in ((2, "hitwhistle", 0.85), (4, "hitfinish", 1.0), (8, "hitclap", 0.85)):
            if ev.hitsound & bit:
                add_pcm = bank.get(f"{aname}-{suffix}")
                if add_pcm is None:
                    add_pcm = bank.get(f"normal-{suffix}")
                if add_pcm is not None:
                    alen = min(len(add_pcm), total_samples - idx)
                    if alen > 0:
                        mix[idx : idx + alen] += add_pcm[:alen] * (vol * weight)

    np.clip(mix, -0.99, 0.99, out=mix)
    return np.ascontiguousarray(mix, dtype=np.float32)
