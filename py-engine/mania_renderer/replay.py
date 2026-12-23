from __future__ import annotations

import lzma
import struct
from dataclasses import dataclass, field
from enum import IntFlag
from pathlib import Path
from typing import List


class Mods(IntFlag):
    NONE = 0
    NO_FAIL = 1 << 0
    EASY = 1 << 1
    TOUCH_DEVICE = 1 << 2
    HIDDEN = 1 << 3
    HARD_ROCK = 1 << 4
    SUDDEN_DEATH = 1 << 5
    DOUBLE_TIME = 1 << 6
    RELAX = 1 << 7
    HALF_TIME = 1 << 8
    NIGHTCORE = 1 << 9
    FLASHLIGHT = 1 << 10
    AUTOPLAY = 1 << 11
    SPUN_OUT = 1 << 12
    AUTOPILOT = 1 << 13
    PERFECT = 1 << 14
    KEY4 = 1 << 15
    KEY5 = 1 << 16
    KEY6 = 1 << 17
    KEY7 = 1 << 18
    KEY8 = 1 << 19
    FADE_IN = 1 << 20
    RANDOM = 1 << 21
    CINEMA = 1 << 22
    TARGET = 1 << 23
    KEY9 = 1 << 24
    KEY_COOP = 1 << 25
    KEY1 = 1 << 26
    KEY3 = 1 << 27
    KEY2 = 1 << 28
    SCORE_V2 = 1 << 29
    MIRROR = 1 << 30
    DAYCORE = 1 << 31

    def rate_multiplier(self) -> float:
        if (self & Mods.DOUBLE_TIME) or (self & Mods.NIGHTCORE):
            return 1.5
        if (self & Mods.HALF_TIME) or (self & Mods.DAYCORE):
            return 0.75
        return 1.0

    def badges(self) -> List[str]:
        result: List[str] = []
        ordered = [
            (Mods.EASY, "EZ"),
            (Mods.NO_FAIL, "NF"),
            (Mods.DAYCORE, "DC"),
            (Mods.HALF_TIME, "HT"),
            (Mods.HARD_ROCK, "HR"),
            (Mods.SUDDEN_DEATH, "SD"),
            (Mods.PERFECT, "PF"),
            (Mods.NIGHTCORE, "NC"),
            (Mods.DOUBLE_TIME, "DT"),
            (Mods.HIDDEN, "HD"),
            (Mods.FADE_IN, "FI"),
            (Mods.FLASHLIGHT, "FL"),
            (Mods.RANDOM, "RD"),
            (Mods.MIRROR, "MR"),
            (Mods.AUTOPLAY, "AT"),
            (Mods.SCORE_V2, "V2"),
        ]
        has_nc = bool(self & Mods.NIGHTCORE)
        has_dc = bool(self & Mods.DAYCORE)
        has_pf = bool(self & Mods.PERFECT)
        for flag, label in ordered:
            if flag == Mods.DOUBLE_TIME and has_nc:
                continue
            if flag == Mods.HALF_TIME and has_dc:
                continue
            if flag == Mods.SUDDEN_DEATH and has_pf:
                continue
            if self & flag:
                result.append(label)
        return result


@dataclass
class ReplayFrame:
    time_ms: float
    key_mask: int


@dataclass
class Replay:
    path: Path
    mode: int
    version: int
    beatmap_md5: str
    player_name: str
    replay_md5: str
    count_300: int
    count_100: int
    count_50: int
    count_geki: int  # 300g / MAX
    count_katu: int  # 200
    count_miss: int
    total_score: int
    max_combo: int
    perfect: bool
    mods_raw: int
    mods: Mods
    life_bar: str
    timestamp_ticks: int
    frames: List[ReplayFrame] = field(default_factory=list)
    rng_seed: int = 0


class _BinaryReader:
    def __init__(self, data: bytes) -> None:
        self.data = data
        self.pos = 0

    def read_byte(self) -> int:
        val = self.data[self.pos]
        self.pos += 1
        return val

    def read_u16(self) -> int:
        val = struct.unpack_from("<H", self.data, self.pos)[0]
        self.pos += 2
        return val

    def read_u32(self) -> int:
        val = struct.unpack_from("<I", self.data, self.pos)[0]
        self.pos += 4
        return val

    def read_u64(self) -> int:
        val = struct.unpack_from("<Q", self.data, self.pos)[0]
        self.pos += 8
        return val

    def read_uleb128(self) -> int:
        result = 0
        shift = 0
        while True:
            byte = self.read_byte()
            result |= (byte & 0x7F) << shift
            if (byte & 0x80) == 0:
                break
            shift += 7
        return result

    def read_osu_string(self) -> str:
        marker = self.read_byte()
        if marker == 0x00:
            return ""
        if marker != 0x0B:
            raise ValueError(f"Invalid osu! string marker: 0x{marker:02x}")
        length = self.read_uleb128()
        raw = self.data[self.pos : self.pos + length]
        self.pos += length
        return raw.decode("utf-8", errors="replace")

    def read_bytes(self, n: int) -> bytes:
        raw = self.data[self.pos : self.pos + n]
        self.pos += n
        return raw


def parse_osr(osr_path: str | Path, key_count: int = 4) -> Replay:
    path = Path(osr_path).resolve()
    data = path.read_bytes()
    r = _BinaryReader(data)

    mode = r.read_byte()
    version = r.read_u32()
    beatmap_md5 = r.read_osu_string()
    player_name = r.read_osu_string()
    replay_md5 = r.read_osu_string()
    c300 = r.read_u16()
    c100 = r.read_u16()
    c50 = r.read_u16()
    cgeki = r.read_u16()
    ckatu = r.read_u16()
    cmiss = r.read_u16()
    total_score = r.read_u32()
    max_combo = r.read_u16()
    perfect = r.read_byte() != 0
    mods_raw = r.read_u32()
    life_bar = r.read_osu_string()
    timestamp_ticks = r.read_u64()
    comp_len = r.read_u32()
    comp_data = r.read_bytes(comp_len)

    frames: List[ReplayFrame] = []
    rng_seed = 0
    col_mask = (1 << max(1, min(10, key_count))) - 1

    if comp_data:
        decompressed = lzma.decompress(comp_data).decode("utf-8", errors="replace")
        cur_time = 0.0
        for token in decompressed.split(","):
            token = token.strip()
            if not token:
                continue
            parts = token.split("|")
            if len(parts) < 4:
                continue
            w = float(parts[0])
            x = float(parts[1])
            y = float(parts[2])
            z = int(float(parts[3])) if parts[3] else 0

            if int(round(w)) == -12345:
                rng_seed = z
                continue

            cur_time += w
            # Ignore osu!stable legacy cursor init sentinel frames (y == -500)
            if abs(y + 500.0) < 1e-3:
                continue

            key_mask = int(round(x)) & col_mask
            frames.append(ReplayFrame(time_ms=cur_time, key_mask=key_mask))

    return Replay(
        path=path,
        mode=mode,
        version=version,
        beatmap_md5=beatmap_md5,
        player_name=player_name,
        replay_md5=replay_md5,
        count_300=c300,
        count_100=c100,
        count_50=c50,
        count_geki=cgeki,
        count_katu=ckatu,
        count_miss=cmiss,
        total_score=total_score,
        max_combo=max_combo,
        perfect=perfect,
        mods_raw=mods_raw,
        mods=Mods(mods_raw),
        life_bar=life_bar,
        timestamp_ticks=timestamp_ticks,
        frames=frames,
        rng_seed=rng_seed,
    )
