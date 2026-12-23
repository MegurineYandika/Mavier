from __future__ import annotations

import bisect
import json
import math
import subprocess
from dataclasses import dataclass, field
from pathlib import Path
from typing import List, Optional, Tuple

from .beatmap import Beatmap
from .replay import Mods


@dataclass
class TimedDifficulty:
    """StreamCompanion-style precomputed TimedDifficultyAttributes & Strain Graph."""

    times_ms: List[float] = field(default_factory=list)
    timed_sr: List[float] = field(default_factory=list)
    section_strains: List[float] = field(default_factory=list)
    graph_bins: List[float] = field(default_factory=list)
    start_time_ms: float = 0.0
    end_time_ms: float = 1.0
    final_sr: float = 0.5

    def star_rating_at(self, t_map_ms: float) -> float:
        if not self.times_ms:
            return self.final_sr
        idx = bisect.bisect_right(self.times_ms, t_map_ms) - 1
        if idx < 0:
            return 0.0
        if idx >= len(self.timed_sr):
            return self.timed_sr[-1]
        return self.timed_sr[idx]

    def progress_at(self, t_map_ms: float) -> float:
        span = max(1.0, self.end_time_ms - self.start_time_ms)
        return max(0.0, min(1.0, (t_map_ms - self.start_time_ms) / span))


def calculate_mania_pp_from_counts(
    star_rating: float,
    c300g: int,
    c300: int,
    c200: int,
    c100: int,
    c50: int,
    c_miss: int,
    mods: Mods,
) -> float:
    """Live or final osu!mania PP formula using hit counts (320/300/200/100/50 weights)."""
    total_hits = c300g + c300 + c200 + c100 + c50 + c_miss
    if total_hits <= 0 or star_rating <= 0.0:
        return 0.0

    weighted_sum = (
        320.0 * c300g
        + 300.0 * c300
        + 200.0 * c200
        + 100.0 * c100
        + 50.0 * c50
    )
    custom_acc = weighted_sum / (320.0 * total_hits)
    acc_factor = max(0.0, 5.0 * custom_acc - 4.0)

    difficulty_value = (
        8.0
        * math.pow(max(star_rating - 0.15, 0.05), 2.2)
        * acc_factor
        * (1.0 + 0.1 * min(1.0, total_hits / 1500.0))
    )

    multiplier = 1.0
    if mods & Mods.NO_FAIL:
        multiplier *= max(0.5, 1.0 - 0.02 * c_miss)
    if mods & Mods.EASY:
        multiplier *= 0.5

    return max(0.0, difficulty_value * multiplier)


def compute_timed_difficulty(
    bm: Beatmap,
    rate: float = 1.0,
    target_sr: float = 0.0,
    graph_bin_count: int = 100,
) -> TimedDifficulty:
    """Precompute 400ms osu!mania strain sections, cumulative Timed SR, and normalized Strain Graph."""
    objs = bm.hit_objects
    if len(objs) < 2:
        sr = target_sr if target_sr > 0.0 else 0.5
        return TimedDifficulty(
            times_ms=[0.0],
            timed_sr=[sr],
            section_strains=[0.0],
            graph_bins=[0.1] * max(1, graph_bin_count),
            start_time_ms=0.0,
            end_time_ms=1000.0,
            final_sr=round(sr, 2),
        )

    rate = max(0.25, rate)
    key_count = max(1, bm.key_count)
    individual_strain = [0.0] * key_count
    overall_strain = 1.0
    held_until = [-1e9] * key_count

    strain_step = 400.0
    first_t = objs[0].start_time / rate
    current_section_end = math.ceil(first_t / strain_step) * strain_step
    max_strain = 0.0

    peaks: List[float] = []
    section_times_map_ms: List[float] = []

    prev_time = first_t
    for obj in objs:
        t = obj.start_time / rate
        end_t = obj.end_time / rate
        while t > current_section_end:
            peaks.append(max_strain)
            section_times_map_ms.append(current_section_end * rate)
            dt_sec = (current_section_end - prev_time) / 1000.0
            if dt_sec > 0.0:
                decay_ind = math.pow(0.125, dt_sec)
                for k in range(key_count):
                    individual_strain[k] *= decay_ind
                overall_strain *= math.pow(0.30, dt_sec)
                max_strain = max(individual_strain) + overall_strain
            else:
                max_strain = 0.0
            current_section_end += strain_step

        dt = max(0.0, t - prev_time) / 1000.0
        col = max(0, min(key_count - 1, obj.column))

        hold_factor = 1.0
        hold_addition = 0.0
        for k in range(key_count):
            if k != col and held_until[k] > t + 1.0:
                hold_factor = 1.25
                if held_until[k] > end_t + 1.0:
                    hold_addition = 0.35
                break

        if dt > 0.001:
            individual_strain[col] = individual_strain[col] * math.pow(0.125, dt) + 2.0 * hold_factor
            overall_strain = overall_strain * math.pow(0.30, dt) + (1.0 + hold_addition) * hold_factor
        else:
            individual_strain[col] += 0.5 * hold_factor
            overall_strain += 0.25 * (1.0 + hold_addition) * hold_factor

        cur = individual_strain[col] + overall_strain
        if cur > max_strain:
            max_strain = cur

        if end_t > held_until[col]:
            held_until[col] = end_t
        prev_time = t

    peaks.append(max_strain)
    section_times_map_ms.append(objs[-1].end_time)

    # Incremental sorted peaks -> cumulative Timed SR (StreamCompanion TimedDifficultyAttributes)
    sorted_peaks: List[float] = []
    timed_sr: List[float] = []
    for p in peaks:
        # Insert maintaining ascending order, then iterate descending for top-40 weighted sum
        bisect.insort(sorted_peaks, p)
        diff = 0.0
        weight = 1.0
        # 0.9^60 ~ 0.0018, top 64 peaks capture >99.9% of difficulty in O(1) per section
        start_idx = max(0, len(sorted_peaks) - 64)
        for idx in range(len(sorted_peaks) - 1, start_idx - 1, -1):
            diff += sorted_peaks[idx] * weight
            weight *= 0.9
        timed_sr.append(max(0.1, diff * 0.018 * 0.55))

    local_final_sr = timed_sr[-1] if timed_sr else 0.5
    if target_sr > 0.0 and local_final_sr > 0.0:
        scale = target_sr / local_final_sr
        timed_sr = [v * scale for v in timed_sr]
        final_sr = round(target_sr, 2)
    else:
        final_sr = round(local_final_sr, 2)

    # Resample raw section strains into graph_bin_count normalized [0..1] bins
    n_bins = max(8, graph_bin_count)
    n_sec = len(peaks)
    raw_bins: List[float] = []
    for b in range(n_bins):
        i0 = int((b * n_sec) / n_bins)
        i1 = max(i0 + 1, int(((b + 1) * n_sec) / n_bins))
        i1 = min(n_sec, i1)
        if i0 < i1:
            raw_bins.append(max(peaks[i0:i1]))
        else:
            raw_bins.append(peaks[-1] if peaks else 0.0)
    peak_max = max(raw_bins) if raw_bins else 1.0
    if peak_max <= 1e-6:
        peak_max = 1.0
    graph_bins = [min(1.0, max(0.04, v / peak_max)) for v in raw_bins]

    return TimedDifficulty(
        times_ms=section_times_map_ms,
        timed_sr=timed_sr,
        section_strains=peaks,
        graph_bins=graph_bins,
        start_time_ms=objs[0].start_time,
        end_time_ms=max(objs[0].start_time + 1.0, bm.last_object_time),
        final_sr=final_sr,
    )


def _find_sc_bridge(repo_root: Optional[Path] = None) -> Optional[Path]:
    candidates = []
    if repo_root is not None:
        candidates.append(repo_root / "tools" / "sc-pp-bridge" / "bin" / "sc-pp-bridge.exe")
    candidates.extend([
        Path(__file__).resolve().parents[2] / "tools" / "sc-pp-bridge" / "bin" / "sc-pp-bridge.exe",
        Path.cwd() / "tools" / "sc-pp-bridge" / "bin" / "sc-pp-bridge.exe",
    ])
    for p in candidates:
        if p.is_file():
            return p
    return None


def compute_timed_difficulty_with_sc(
    bm: Beatmap,
    mods: Mods,
    c300g: int = 0,
    c300: int = 0,
    c200: int = 0,
    c100: int = 0,
    c50: int = 0,
    c_miss: int = 0,
    score: int = 1000000,
    graph_bin_count: int = 64,
    target_sr: float = 0.0,
    repo_root: Optional[Path] = None,
) -> Tuple[TimedDifficulty, float, bool]:
    """Use official StreamCompanion PpCalculator.dll via sc-pp-bridge.exe, with native fallback."""
    bridge = _find_sc_bridge(repo_root)
    if bridge is not None and bm.path:
        mod_badges = [m for m in mods.badges() if m != "NM"]
        cmd = [
            str(bridge),
            "--map", str(bm.path),
            "--mods", ",".join(mod_badges),
            "--bins", str(max(8, graph_bin_count)),
        ]
        if (c300g + c300 + c200 + c100 + c50 + c_miss) > 0:
            cmd.extend([
                "--geki", str(c300g),
                "--300", str(c300),
                "--katu", str(c200),
                "--100", str(c100),
                "--50", str(c50),
                "--miss", str(c_miss),
                "--score", str(score),
            ])
        try:
            creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)
            proc = subprocess.run(
                cmd,
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                timeout=20,
                creationflags=creationflags,
            )
            if proc.returncode == 0 and proc.stdout.strip():
                data = json.loads(proc.stdout.strip().splitlines()[-1])
                if data.get("ok"):
                    td = TimedDifficulty(
                        times_ms=[float(x) for x in data.get("times_ms", [])],
                        timed_sr=[float(x) for x in data.get("timed_sr", [])],
                        section_strains=[],
                        graph_bins=[float(x) for x in data.get("graph_bins", [])],
                        start_time_ms=float(data.get("start_time_ms", 0.0)),
                        end_time_ms=float(data.get("end_time_ms", 1000.0)),
                        final_sr=round(float(data.get("final_sr", 0.5)), 2),
                    )
                    final_pp = round(float(data.get("final_pp", 0.0)), 2)
                    return td, final_pp, True
        except Exception:
            pass

    td = compute_timed_difficulty(bm, rate=mods.rate_multiplier(), target_sr=target_sr, graph_bin_count=graph_bin_count)
    pp = round(calculate_mania_pp_from_counts(td.final_sr, c300g, c300, c200, c100, c50, c_miss, mods), 2)
    return td, pp, False
