from __future__ import annotations

import bisect
import hashlib
import math
from dataclasses import dataclass, field
from pathlib import Path
from typing import List, Optional


@dataclass
class TimingPoint:
    time: float
    beat_length: float
    uninherited: bool
    meter: int = 4
    sample_set: int = 1
    sample_index: int = 0
    volume: float = 1.0
    kiai: bool = False
    omit_first_bar_line: bool = False
    # Computed fields
    base_beat_length: float = 500.0
    sv_multiplier: float = 1.0
    bpm: float = 120.0
    velocity: float = 1.0
    cum_scroll: float = 0.0


@dataclass
class HitObject:
    index: int
    column: int
    start_time: float
    end_time: float
    is_hold: bool
    hitsound: int = 0
    sample_set: int = 0
    addition_set: int = 0
    custom_index: int = 0
    volume: float = 0.0
    sample_file: str = ""
    # Precomputed scroll positions (virtual 480p units from start of map)
    start_scroll: float = 0.0
    end_scroll: float = 0.0


@dataclass
class Beatmap:
    path: Path
    directory: Path
    md5_hash: str
    format_version: int = 14
    mode: int = 3
    audio_filename: str = ""
    preview_time: int = 0
    sample_set: int = 1

    title: str = ""
    title_unicode: str = ""
    artist: str = ""
    artist_unicode: str = ""
    creator: str = ""
    version: str = ""
    source: str = ""
    tags: str = ""
    beatmap_id: int = 0
    beatmapset_id: int = 0

    hp_drain: float = 5.0
    circle_size: float = 4.0  # Key count in osu!mania
    overall_difficulty: float = 8.0
    approach_rate: float = 5.0
    slider_multiplier: float = 1.4
    slider_tick_rate: float = 1.0

    key_count: int = 4
    background_file: str = ""
    breaks: List[tuple[float, float]] = field(default_factory=list)
    timing_points: List[TimingPoint] = field(default_factory=list)
    hit_objects: List[HitObject] = field(default_factory=list)

    # Precomputed fast-culling arrays
    start_times: List[float] = field(default_factory=list)
    prefix_max_end: List[float] = field(default_factory=list)
    start_scrolls: List[float] = field(default_factory=list)
    prefix_max_end_scroll: List[float] = field(default_factory=list)
    timing_times: List[float] = field(default_factory=list)
    barline_times: List[float] = field(default_factory=list)
    barline_scrolls: List[float] = field(default_factory=list)

    reference_bpm: float = 120.0
    min_bpm: float = 120.0
    max_bpm: float = 120.0
    first_object_time: float = 0.0
    last_object_time: float = 0.0
    scroll_px_per_ms_base: float = 0.8

    def display_title(self) -> str:
        return self.title_unicode or self.title or self.path.stem

    def display_artist(self) -> str:
        return self.artist_unicode or self.artist or "Unknown Artist"

    def scroll_at(self, time_ms: float) -> float:
        """Return cumulative scroll distance at time_ms in O(log T)."""
        if not self.timing_points:
            return time_ms * self.scroll_px_per_ms_base
        idx = bisect.bisect_right(self.timing_times, time_ms) - 1
        if idx < 0:
            tp = self.timing_points[0]
            return tp.cum_scroll + (time_ms - tp.time) * tp.velocity
        tp = self.timing_points[idx]
        return tp.cum_scroll + (time_ms - tp.time) * tp.velocity

    def visible_range(self, min_time: float, max_time: float) -> tuple[int, int]:
        """O(log N) culling over HitObjects sorted by start_time."""
        if not self.hit_objects:
            return 0, 0
        lo = bisect.bisect_left(self.prefix_max_end, min_time)
        hi = bisect.bisect_right(self.start_times, max_time)
        if lo > hi:
            return 0, 0
        return lo, hi

    def visible_scroll_range(self, min_scroll: float, max_scroll: float) -> tuple[int, int]:
        """Exact O(log N) culling in cumulative scroll-distance space (handles arbitrary SV/scroll speed)."""
        if not self.hit_objects:
            return 0, 0
        lo = bisect.bisect_left(self.prefix_max_end_scroll, min_scroll)
        hi = bisect.bisect_right(self.start_scrolls, max_scroll)
        if lo > hi:
            return 0, 0
        return lo, hi


def _clamp(val: float, low: float, high: float) -> float:
    return max(low, min(high, val))


def _sample_set_from_str(name: str) -> int:
    low = name.strip().lower()
    if low in ("soft", "none"):
        return 2
    if low == "drum":
        return 3
    return 1


def parse_osu(osu_path: str | Path, scroll_speed: float = 24.0) -> Beatmap:
    scroll_speed = _clamp(scroll_speed, 1.0, 40.0)
    path = Path(osu_path).resolve()
    raw_bytes = path.read_bytes()
    md5_hash = hashlib.md5(raw_bytes).hexdigest()
    text = raw_bytes.decode("utf-8-sig", errors="replace")

    bm = Beatmap(path=path, directory=path.parent, md5_hash=md5_hash)
    section = ""
    raw_points: List[TimingPoint] = []
    raw_objects: List[HitObject] = []

    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("//"):
            continue
        if line.startswith("osu file format v"):
            try:
                bm.format_version = int(line[len("osu file format v"):].strip())
            except ValueError:
                pass
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip()
            continue

        if section in ("General", "Metadata", "Difficulty"):
            if ":" not in line:
                continue
            key, val = line.split(":", 1)
            key = key.strip()
            val = val.strip()

            if section == "General":
                if key == "AudioFilename":
                    bm.audio_filename = val
                elif key == "PreviewTime":
                    bm.preview_time = int(float(val))
                elif key == "Mode":
                    bm.mode = int(float(val))
                elif key == "SampleSet":
                    bm.sample_set = _sample_set_from_str(val)

            elif section == "Metadata":
                if key == "Title":
                    bm.title = val
                elif key == "TitleUnicode":
                    bm.title_unicode = val
                elif key == "Artist":
                    bm.artist = val
                elif key == "ArtistUnicode":
                    bm.artist_unicode = val
                elif key == "Creator":
                    bm.creator = val
                elif key == "Version":
                    bm.version = val
                elif key == "Source":
                    bm.source = val
                elif key == "Tags":
                    bm.tags = val
                elif key == "BeatmapID":
                    bm.beatmap_id = int(val)
                elif key == "BeatmapSetID":
                    bm.beatmapset_id = int(val)

            elif section == "Difficulty":
                fval = float(val)
                if key == "HPDrainRate":
                    bm.hp_drain = _clamp(fval, 0.0, 10.0)
                elif key == "CircleSize":
                    bm.circle_size = _clamp(fval, 1.0, 18.0)
                elif key == "OverallDifficulty":
                    bm.overall_difficulty = _clamp(fval, 0.0, 10.0)
                elif key == "ApproachRate":
                    bm.approach_rate = _clamp(fval, 0.0, 10.0)
                elif key == "SliderMultiplier":
                    bm.slider_multiplier = fval
                elif key == "SliderTickRate":
                    bm.slider_tick_rate = fval

        elif section == "Events":
            parts = [p.strip() for p in line.split(",")]
            if len(parts) >= 3 and parts[0] in ("0", "Background"):
                bm.background_file = parts[2].strip('"')
            elif len(parts) >= 3 and parts[0] in ("2", "Break"):
                bm.breaks.append((float(parts[1]), float(parts[2])))

        elif section == "TimingPoints":
            parts = [p.strip() for p in line.split(",")]
            if len(parts) < 2:
                continue
            t = float(parts[0])
            bl = float(parts[1])
            if math.isnan(bl) or math.isinf(bl) or bl > 2147483647.0 or bl == 0.0:
                continue
            meter = int(parts[2]) if len(parts) > 2 and parts[2] else 4
            if meter <= 0:
                meter = 4
            sset = int(parts[3]) if len(parts) > 3 and parts[3] else bm.sample_set
            sidx = int(parts[4]) if len(parts) > 4 and parts[4] else 0
            vol = int(parts[5]) / 100.0 if len(parts) > 5 and parts[5] else 1.0
            uninherited = (int(parts[6]) != 0) if len(parts) > 6 and parts[6] else (bl > 0)
            if bl < 0:
                uninherited = False
            effects = int(parts[7]) if len(parts) > 7 and parts[7] else 0
            raw_points.append(
                TimingPoint(
                    time=t,
                    beat_length=bl,
                    uninherited=uninherited,
                    meter=meter,
                    sample_set=sset,
                    sample_index=sidx,
                    volume=vol,
                    kiai=(effects & 1) != 0,
                    omit_first_bar_line=(effects & 8) != 0,
                )
            )

        elif section == "HitObjects":
            parts = [p.strip() for p in line.split(",")]
            if len(parts) < 5:
                continue
            raw_objects.append(_parse_hit_object_raw(parts))

    bm.key_count = max(1, min(10, int(round(bm.circle_size))))
    if bm.mode == 3 and bm.key_count == 0:
        bm.key_count = 4

    # Map X -> column [0, key_count-1]
    for obj in raw_objects:
        x_val = obj.column  # temporarily holds raw x
        col = int(math.floor(x_val * bm.key_count / 512.0))
        obj.column = max(0, min(bm.key_count - 1, col))

    raw_objects.sort(key=lambda o: (o.start_time, o.column))
    for i, obj in enumerate(raw_objects):
        obj.index = i
    bm.hit_objects = raw_objects

    if raw_objects:
        bm.first_object_time = raw_objects[0].start_time
        bm.last_object_time = max(o.end_time for o in raw_objects)

    _finalize_timings_and_scroll(bm, raw_points, scroll_speed)
    _precompute_culling_and_barlines(bm)
    return bm


def _parse_hit_object_raw(parts: List[str]) -> HitObject:
    x = float(parts[0])
    t = float(parts[2])
    obj_type = int(parts[3])
    hitsound = int(parts[4])
    is_slider = (obj_type & 2) != 0
    is_spinner = (obj_type & 8) != 0
    is_hold = (obj_type & 128) != 0

    end_time = t
    extras_str = ""
    if is_hold and len(parts) > 5:
        hold_field = parts[5]
        colon_parts = hold_field.split(":", 1)
        end_time = float(colon_parts[0])
        extras_str = colon_parts[1] if len(colon_parts) > 1 else ""
    elif is_spinner and len(parts) > 5:
        try:
            end_time = float(parts[5])
        except ValueError:
            end_time = t
        extras_str = parts[6] if len(parts) > 6 else ""
    elif is_slider:
        extras_str = parts[10] if len(parts) > 10 else ""
    else:
        extras_str = parts[5] if len(parts) > 5 else ""

    sample_set = 0
    addition_set = 0
    custom_index = 0
    volume = 0.0
    sample_file = ""
    if extras_str:
        ex = extras_str.split(":")
        try:
            if len(ex) > 0 and ex[0]:
                sample_set = int(ex[0])
            if len(ex) > 1 and ex[1]:
                addition_set = int(ex[1])
            if len(ex) > 2 and ex[2]:
                custom_index = int(ex[2])
            if len(ex) > 3 and ex[3]:
                volume = int(ex[3]) / 100.0
            if len(ex) > 4 and ex[4]:
                sample_file = ex[4].strip()
        except ValueError:
            pass

    return HitObject(
        index=0,
        column=int(x),  # converted after key_count known
        start_time=t,
        end_time=max(t, end_time),
        is_hold=is_hold,
        hitsound=hitsound,
        sample_set=sample_set,
        addition_set=addition_set,
        custom_index=custom_index,
        volume=volume,
        sample_file=sample_file,
    )


def _finalize_timings_and_scroll(
    bm: Beatmap, raw_points: List[TimingPoint], scroll_speed: float
) -> None:
    if not raw_points:
        raw_points = [TimingPoint(time=0.0, beat_length=500.0, uninherited=True)]

    # Sort stable: uninherited before inherited at identical timestamps
    raw_points.sort(key=lambda p: (p.time, 0 if p.uninherited else 1))

    uninherited = [p for p in raw_points if p.uninherited and p.beat_length > 0]
    if not uninherited:
        uninherited = [TimingPoint(time=0.0, beat_length=500.0, uninherited=True)]

    # Dominant BPM (longest active duration across the map)
    bpm_durations: dict[float, float] = {}
    last_t = max(bm.last_object_time, uninherited[-1].time + 1000.0)
    min_bpm = float("inf")
    max_bpm = 0.0
    for i, p in enumerate(uninherited):
        bpm = 60000.0 / p.beat_length
        min_bpm = min(min_bpm, bpm)
        max_bpm = max(max_bpm, bpm)
        nxt = uninherited[i + 1].time if i + 1 < len(uninherited) else last_t
        dur = max(0.0, nxt - p.time)
        rounded_bpm = round(bpm, 3)
        bpm_durations[rounded_bpm] = bpm_durations.get(rounded_bpm, 0.0) + dur

    bm.min_bpm = min_bpm
    bm.max_bpm = max_bpm
    bm.reference_bpm = max(bpm_durations.items(), key=lambda kv: kv[1])[0] if bpm_durations else 120.0
    if bm.reference_bpm <= 0:
        bm.reference_bpm = 120.0

    # Official osu!lazer formula: ComputeScrollTime(S) = 11485 / S ms over 402 osu!px
    travel_time_ms = 11485.0 / max(1.0, scroll_speed)
    bm.scroll_px_per_ms_base = 402.0 / travel_time_ms

    current_base_bl = uninherited[0].beat_length
    current_sv = 1.0
    prev_time = raw_points[0].time
    cum_scroll = 0.0

    for i, p in enumerate(raw_points):
        if p.uninherited and p.beat_length > 0:
            current_base_bl = p.beat_length
            current_sv = 1.0  # uninherited timing point resets SV to 1.0
        else:
            if p.beat_length < 0:
                current_sv = _clamp(100.0 / (-p.beat_length), 0.01, 10.0)
            else:
                current_sv = 1.0

        p.base_beat_length = current_base_bl
        p.bpm = 60000.0 / current_base_bl
        p.sv_multiplier = current_sv
        if i > 0:
            prev_vel = raw_points[i - 1].velocity
            cum_scroll += (p.time - prev_time) * prev_vel
        p.cum_scroll = cum_scroll
        p.velocity = bm.scroll_px_per_ms_base * (p.bpm / bm.reference_bpm) * current_sv
        prev_time = p.time

    bm.timing_points = raw_points
    bm.timing_times = [p.time for p in raw_points]

    for obj in bm.hit_objects:
        obj.start_scroll = bm.scroll_at(obj.start_time)
        obj.end_scroll = bm.scroll_at(obj.end_time) if obj.is_hold else obj.start_scroll


def _precompute_culling_and_barlines(bm: Beatmap) -> None:
    bm.start_times = [o.start_time for o in bm.hit_objects]
    bm.start_scrolls = [o.start_scroll for o in bm.hit_objects]
    bm.prefix_max_end = []
    bm.prefix_max_end_scroll = []
    cur_max = -1e18
    cur_max_scroll = -1e18
    for o in bm.hit_objects:
        if o.end_time > cur_max:
            cur_max = o.end_time
        if o.end_scroll > cur_max_scroll:
            cur_max_scroll = o.end_scroll
        bm.prefix_max_end.append(cur_max)
        bm.prefix_max_end_scroll.append(cur_max_scroll)

    # Generate measure barlines from uninherited timing points
    uninherited = [p for p in bm.timing_points if p.uninherited and p.beat_length > 0]
    end_limit = bm.last_object_time + 2000.0
    bar_times: List[float] = []
    for i, tp in enumerate(uninherited):
        next_t = uninherited[i + 1].time if i + 1 < len(uninherited) else end_limit
        measure_len = tp.beat_length * max(1, tp.meter)
        if measure_len <= 1.0:
            continue
        t = tp.time
        if tp.omit_first_bar_line:
            t += measure_len
        while t < next_t - 1.0:
            bar_times.append(t)
            t += measure_len

    bm.barline_times = bar_times
    bm.barline_scrolls = [bm.scroll_at(t) for t in bar_times]
