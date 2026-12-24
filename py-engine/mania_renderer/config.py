from __future__ import annotations

import json
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any, Dict


@dataclass
class RenderConfig:
    # Video & Encoding
    width: int = 1920
    height: int = 1080
    fps: int = 60
    codec: str = "h264_nvenc"  # h264_nvenc | hevc_nvenc | av1_nvenc
    rc: str = "vbr"            # vbr | cqp
    bitrate: str = "16M"
    maxrate: str = "24M"
    cq: int = 18
    audio_bitrate: str = "192k"

    # GPU Sub-Frame Motion Blur
    mb_enabled: bool = False
    mb_samples: int = 8
    mb_intensity: float = 0.35

    # Playfield & Skin Overrides
    scroll_speed: float = 24.0
    bg_dim: float = 0.68
    lane_opacity: float = 0.88
    col_width_override: int = 0
    hit_pos_override: int = 0
    playfield_x_offset: int = 0
    upside_down: bool = False
    hit_lighting: bool = False
    lazer_windows: bool = False

    # Section Renders & Scoring
    start_seconds: float = 0.0
    end_seconds: float = 0.0
    score_mode: str = "auto"

    # Modular HUD & Intro
    intro_duration: float = 4.0
    ending_duration: float = 4.5
    ending_design: str = "n11"
    show_ur_bar: bool = True
    show_judgement_counter: bool = True
    show_early_late: bool = True
    show_key_overlay: bool = True
    show_hp_bar: bool = True
    show_score_acc: bool = True
    show_pp_counter: bool = True
    show_strain_graph: bool = True

    def clamp(self) -> None:
        self.width = max(16, int(self.width) - (int(self.width) % 2))
        self.height = max(16, int(self.height) - (int(self.height) % 2))
        self.fps = max(1, min(10727, int(self.fps)))
        if self.codec not in ("h264_nvenc", "hevc_nvenc", "av1_nvenc"):
            self.codec = "h264_nvenc"
        if self.rc not in ("vbr", "cqp"):
            self.rc = "vbr"
        self.cq = max(1, min(51, int(self.cq)))
        if not self.bitrate:
            self.bitrate = "16M"
        if not self.maxrate:
            self.maxrate = "24M"
        if not self.audio_bitrate:
            self.audio_bitrate = "192k"
        self.mb_samples = max(2, min(32, int(self.mb_samples)))
        self.mb_intensity = max(0.05, min(1.0, float(self.mb_intensity)))
        self.scroll_speed = max(1.0, min(40.0, float(self.scroll_speed)))
        self.bg_dim = max(0.0, min(1.0, float(self.bg_dim)))
        self.lane_opacity = max(0.0, min(1.0, float(self.lane_opacity)))
        self.col_width_override = max(0, min(120, int(self.col_width_override)))
        self.hit_pos_override = max(0, min(480, int(self.hit_pos_override)))
        self.intro_duration = max(0.0, min(15.0, float(self.intro_duration)))
        self.start_seconds = parse_time_spec(self.start_seconds)
        self.end_seconds = parse_time_spec(self.end_seconds)
        if self.score_mode not in ("auto", "v1", "v2", "lazer"):
            self.score_mode = "auto"
        s = str(self.ending_design or "n11").strip().lower()
        if s in ("off", "none", "0", "n0", "design_0"):
            self.ending_design = "n0"
        else:
            if s.startswith("design_"):
                s = s[7:]
            if s.startswith("n"):
                s = s[1:]
            try:
                num = int(s)
                if num == 0:
                    self.ending_design = "n0"
                elif 1 <= num <= 12:
                    self.ending_design = f"n{num}"
                else:
                    self.ending_design = "n11"
            except ValueError:
                self.ending_design = "n11"

    def apply_dict(self, data: Dict[str, Any]) -> None:
        valid = set(asdict(self).keys())
        for k, v in data.items():
            if k in valid and v is not None:
                setattr(self, k, v)

    def to_dict(self) -> Dict[str, Any]:
        return asdict(self)

    @classmethod
    def from_json_file(cls, path: str | Path) -> "RenderConfig":
        cfg = cls()
        p = Path(path)
        if p.is_file():
            raw = json.loads(p.read_text(encoding="utf-8-sig"))
            if isinstance(raw, dict):
                cfg.apply_dict(raw)
        cfg.clamp()
        return cfg


def parse_time_spec(s: str | float | None) -> float:
    if s is None:
        return 0.0
    if isinstance(s, (int, float)):
        return max(0.0, float(s))
    txt = str(s).strip()
    if not txt:
        return 0.0
    if ":" not in txt:
        return max(0.0, float(txt))
    total = 0.0
    for part in txt.split(":"):
        total = total * 60.0 + float(part.strip())
    return max(0.0, total)
