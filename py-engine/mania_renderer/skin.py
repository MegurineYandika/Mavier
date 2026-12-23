from __future__ import annotations

import io
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np
from PIL import Image, ImageDraw, ImageFont


@dataclass
class ManiaLayout:
    keys: int
    column_widths: List[float]
    column_spacings: List[float]
    column_start: float
    hit_position: float
    light_position: float = 413.0
    combo_position: float = 111.0
    score_position: float = 300.0
    column_line_width: float = 2.0
    keys_under_notes: bool = True
    upside_down: bool = False
    judgement_line: bool = True
    barline_height: float = 1.2
    width_for_note_height_scale: float = 0.0
    colour_barline: Tuple[int, int, int, int] = (255, 255, 255, 160)
    column_colors: List[Tuple[int, int, int, int]] = field(default_factory=list)
    key_image: List[str] = field(default_factory=list)
    key_image_d: List[str] = field(default_factory=list)
    note_image: List[str] = field(default_factory=list)
    note_image_h: List[str] = field(default_factory=list)
    note_image_l: List[str] = field(default_factory=list)
    note_image_t: List[str] = field(default_factory=list)
    hit_images: Dict[str, str] = field(default_factory=dict)


@dataclass
class SkinTextures:
    layout: ManiaLayout
    # Per-column RGBA uint8 arrays (H, W, 4)
    key_up: List[np.ndarray]
    key_down: List[np.ndarray]
    key_up_logical_h: List[float]
    key_down_logical_h: List[float]
    note: List[np.ndarray]
    note_head: List[np.ndarray]
    note_body: List[np.ndarray]
    note_tail: List[np.ndarray]
    body_has_top_cap: List[bool]
    # Judgement textures: "300g", "300", "200", "100", "50", "0"
    judgements: Dict[str, np.ndarray]
    stage_left: Optional[np.ndarray] = None
    stage_right: Optional[np.ndarray] = None
    stage_hint: Optional[np.ndarray] = None
    stage_light: Optional[np.ndarray] = None
    lighting_n: Optional[np.ndarray] = None


def _default_column_palette(keys: int) -> List[Tuple[int, int, int, int]]:
    """Symmetrical procedural color scheme supporting 4K through 10K."""
    cyan = (90, 210, 255, 255)
    pink = (255, 110, 190, 255)
    gold = (255, 210, 75, 255)
    white = (235, 240, 250, 255)
    palettes = {
        4: [white, cyan, cyan, white],
        5: [white, cyan, gold, cyan, white],
        6: [white, cyan, white, white, cyan, white],
        7: [white, cyan, white, gold, white, cyan, white],
        8: [gold, white, cyan, white, white, cyan, white, gold],
        9: [white, cyan, white, pink, gold, pink, white, cyan, white],
        10: [gold, white, cyan, white, pink, pink, white, cyan, white, gold],
    }
    if keys in palettes:
        return palettes[keys]
    return [cyan if (i % 2 == 1) else white for i in range(keys)]


def _parse_rgba(text: str, default: Tuple[int, int, int, int]) -> Tuple[int, int, int, int]:
    parts = [p.strip() for p in text.split(",") if p.strip()]
    if len(parts) < 3:
        return default
    r = max(0, min(255, int(float(parts[0]))))
    g = max(0, min(255, int(float(parts[1]))))
    b = max(0, min(255, int(float(parts[2]))))
    a = max(0, min(255, int(float(parts[3])))) if len(parts) >= 4 else 255
    return (r, g, b, a)


def _parse_float_list(text: str, count: int, default: float) -> List[float]:
    vals = []
    for p in text.split(","):
        p = p.strip()
        if p:
            try:
                vals.append(float(p))
            except ValueError:
                pass
    while len(vals) < count:
        vals.append(vals[-1] if vals else default)
    return vals[:count]


class _SkinArchive:
    def __init__(self, skin_path: Optional[str | Path]) -> None:
        self.root_dir: Optional[Path] = None
        self.zip_file: Optional[zipfile.ZipFile] = None
        self.file_map: Dict[str, str] = {}
        self.img_cache: Dict[str, Optional[np.ndarray]] = {}

        if not skin_path:
            return
        p = Path(skin_path)
        if not p.exists():
            return
        if p.is_file() and p.suffix.lower() in (".osk", ".zip"):
            self.zip_file = zipfile.ZipFile(p, "r")
            for name in self.zip_file.namelist():
                norm = name.replace("\\", "/").lstrip("./").lower()
                self.file_map[norm] = name
        elif p.is_dir():
            self.root_dir = p
            for item in p.rglob("*"):
                if item.is_file():
                    rel = item.relative_to(p).as_posix().lower()
                    self.file_map[rel] = str(item)

    def close(self) -> None:
        if self.zip_file is not None:
            self.zip_file.close()

    def read_bytes(self, rel_path: str) -> Optional[bytes]:
        norm = rel_path.replace("\\", "/").lstrip("./").lower()
        key = self.file_map.get(norm)
        if key is None:
            return None
        if self.zip_file is not None:
            return self.zip_file.read(key)
        return Path(key).read_bytes()

    def load_image_info(self, base_name: str, max_w: int = 256, max_h: int = 256) -> Tuple[Optional[np.ndarray], int, bool]:
        if not base_name:
            return None, 0, False
        clean = base_name.replace("\\", "/").strip()
        if clean.lower().endswith(".png"):
            clean = clean[:-4]
        candidates = [(f"{clean}@2x.png", True), (f"{clean}.png", False)]
        for cand, is_2x in candidates:
            raw = self.read_bytes(cand)
            if raw is not None:
                try:
                    img = Image.open(io.BytesIO(raw)).convert("RGBA")
                    w, h = img.size
                    orig_h = h
                    if w > max_w or h > max_h:
                        scale = min(max_w / w, max_h / h)
                        nw = max(1, int(round(w * scale)))
                        nh = max(1, int(round(h * scale)))
                        if h > w * 8 and w <= max_w:
                            nw = w
                            nh = max_h
                        img = img.resize((nw, nh), Image.Resampling.BILINEAR)
                    return np.array(img, dtype=np.uint8), orig_h, is_2x
                except Exception:
                    continue
        return None, 0, False

    def load_image(self, base_name: str, max_w: int = 256, max_h: int = 256) -> Optional[np.ndarray]:
        if not base_name:
            return None
        clean = base_name.replace("\\", "/").strip()
        if clean.lower().endswith(".png"):
            clean = clean[:-4]
        cache_key = f"{clean.lower()}:{max_w}x{max_h}"
        if cache_key in self.img_cache:
            return self.img_cache[cache_key]
        arr, _, _ = self.load_image_info(base_name, max_w=max_w, max_h=max_h)
        self.img_cache[cache_key] = arr
        return arr


def _parse_mania_sections(ini_text: str) -> Dict[int, Dict[str, str]]:
    """Parse all [Mania] sections keyed by Keys=N (supports duplicate [Mania] headers)."""
    blocks: Dict[int, Dict[str, str]] = {}
    in_mania = False
    cur_kv: Dict[str, str] = {}

    def flush() -> None:
        if cur_kv and "keys" in cur_kv:
            try:
                k = int(float(cur_kv["keys"]))
                blocks[k] = dict(cur_kv)
            except ValueError:
                pass

    for raw_line in ini_text.splitlines():
        line = raw_line.strip()
        if "//" in line:
            line = line.split("//", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            if in_mania:
                flush()
            sec = line[1:-1].strip().lower()
            in_mania = sec == "mania"
            cur_kv = {}
            continue
        if in_mania and ":" in line:
            k, v = line.split(":", 1)
            cur_kv[k.strip().lower()] = v.strip()
    if in_mania:
        flush()
    return blocks


def _make_procedural_note(color: Tuple[int, int, int, int], width: int = 128, height: int = 44, variant: str = "note") -> np.ndarray:
    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    r, g, b, _ = color
    if variant == "body":
        body_col = (int(r * 0.72), int(g * 0.72), int(b * 0.72), 185)
        draw.rectangle([6, 0, width - 7, height - 1], fill=body_col)
        draw.rectangle([10, 0, 15, height - 1], fill=(255, 255, 255, 110))
        draw.rectangle([width - 16, 0, width - 11, height - 1], fill=(255, 255, 255, 110))
    elif variant == "tail":
        draw.rounded_rectangle([6, 2, width - 7, height - 1], radius=10, fill=(r, g, b, 220), outline=(255, 255, 255, 220), width=3)
    else:
        draw.rounded_rectangle([4, 2, width - 5, height - 3], radius=10, fill=(r, g, b, 245), outline=(255, 255, 255, 240), width=3)
        draw.rounded_rectangle([12, 7, width - 13, height // 2], radius=5, fill=(255, 255, 255, 95))
    return np.array(img, dtype=np.uint8)


def _make_procedural_key(color: Tuple[int, int, int, int], pressed: bool, width: int = 128, height: int = 180) -> np.ndarray:
    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    r, g, b, _ = color
    if pressed:
        fill = (r, g, b, 230)
        outline = (255, 255, 255, 255)
    else:
        fill = (30, 34, 46, 230)
        outline = (r, g, b, 190)
    draw.rounded_rectangle([3, 6, width - 4, height - 6], radius=10, fill=fill, outline=outline, width=4)
    draw.rectangle([10, 12, width - 11, 22], fill=(255, 255, 255, 210 if pressed else 90))
    return np.array(img, dtype=np.uint8)


def _make_procedural_judgement(label: str, color: Tuple[int, int, int, int], font_path: Optional[Path]) -> np.ndarray:
    w, h = 280, 96
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    font = None
    if font_path and font_path.exists():
        try:
            font = ImageFont.truetype(str(font_path), 46)
        except Exception:
            font = None
    if font is None:
        font = ImageFont.load_default()
    bbox = draw.textbbox((0, 0), label, font=font)
    tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
    x = (w - tw) // 2 - bbox[0]
    y = (h - th) // 2 - bbox[1]
    draw.text((x + 2, y + 3), label, font=font, fill=(0, 0, 0, 200))
    draw.text((x, y), label, font=font, fill=color)
    return np.array(img, dtype=np.uint8)


def _make_procedural_lighting() -> np.ndarray:
    w, h = 128, 128
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    for rad, alpha in [(56, 35), (42, 75), (28, 130), (16, 210)]:
        draw.ellipse([64 - rad, 64 - rad, 64 + rad, 64 + rad], fill=(255, 255, 255, alpha))
    return np.array(img, dtype=np.uint8)


def _first_image(archive: _SkinArchive, *names: str) -> Optional[np.ndarray]:
    for name in names:
        if not name:
            continue
        img = archive.load_image(name)
        if img is not None:
            return img
    return None


def load_skin(
    skin_path: Optional[str | Path],
    key_count: int,
    font_path: Optional[Path] = None,
) -> SkinTextures:
    archive = _SkinArchive(skin_path)
    try:
        ini_bytes = archive.read_bytes("skin.ini")
        mania_blocks: Dict[int, Dict[str, str]] = {}
        if ini_bytes:
            mania_blocks = _parse_mania_sections(ini_bytes.decode("utf-8-sig", errors="replace"))

        kv = mania_blocks.get(key_count, {})
        default_col_w = 46.0 if key_count <= 5 else (38.0 if key_count <= 7 else 32.0)
        col_widths = _parse_float_list(kv.get("columnwidth", ""), key_count, default_col_w)
        # Clamp unreasonably tiny/huge widths within mania skin.ini range
        col_widths = [max(10.0, min(120.0, w)) for w in col_widths]

        col_spacings = _parse_float_list(kv.get("columnspacing", ""), max(0, key_count - 1), 0.0)
        total_w = sum(col_widths) + sum(col_spacings)
        default_start = 426.667 - total_w * 0.5  # centered in 16:9 480p virtual space (853.33 / 2)
        col_start = float(kv.get("columnstart", default_start)) if kv.get("columnstart") else default_start
        # Keep playfield cleanly centered in 16:9 widescreen if skin used narrow 4:3 ColumnStart
        if "columnstart" in kv and total_w > 0:
            # Map 4:3 osu! playfield center (320) -> 16:9 center (426.667)
            col_start = float(kv["columnstart"]) + (853.333 - 640.0) * 0.5

        hit_pos = float(kv.get("hitposition", "402"))
        hit_pos = max(240.0, min(480.0, hit_pos))
        light_pos = float(kv.get("lightposition", "413"))
        combo_pos = float(kv.get("comboposition", "111"))
        score_pos = float(kv.get("scoreposition", "300"))
        col_line_w = 2.0
        if kv.get("columnlinewidth"):
            try:
                col_line_w = max(0.0, float(kv["columnlinewidth"].split(",")[0].strip()))
            except ValueError:
                pass
        keys_under_notes = kv.get("keysundernotes", "1").strip() != "0"
        upside_down = kv.get("upsidedown", "0").strip() == "1"
        judgement_line = kv.get("judgementline", "1").strip() != "0"
        barline_height = float(kv.get("barlineheight", "1.2"))
        width_for_note_h = float(kv.get("widthfornoteheightscale", "0")) if kv.get("widthfornoteheightscale") else 0.0
        colour_barline = _parse_rgba(kv.get("colourbarline", ""), (255, 255, 255, 140))

        palette = _default_column_palette(key_count)
        col_colors = []
        for i in range(key_count):
            col_colors.append(_parse_rgba(kv.get(f"colour{i+1}", ""), (15, 18, 26, 215)))

        layout = ManiaLayout(
            keys=key_count,
            column_widths=col_widths,
            column_spacings=col_spacings,
            column_start=col_start,
            hit_position=hit_pos,
            light_position=light_pos,
            combo_position=combo_pos,
            score_position=score_pos,
            column_line_width=col_line_w,
            keys_under_notes=keys_under_notes,
            upside_down=upside_down,
            judgement_line=judgement_line,
            barline_height=barline_height,
            width_for_note_height_scale=width_for_note_h,
            colour_barline=colour_barline,
            column_colors=col_colors,
        )

        key_up: List[np.ndarray] = []
        key_down: List[np.ndarray] = []
        key_up_lh: List[float] = []
        key_down_lh: List[float] = []
        note: List[np.ndarray] = []
        note_head: List[np.ndarray] = []
        note_body: List[np.ndarray] = []
        note_tail: List[np.ndarray] = []
        body_has_top_cap: List[bool] = []

        for i in range(key_count):
            pcol = palette[i]
            ku, ku_oh, ku_2x = archive.load_image_info(kv.get(f"keyimage{i}", ""), max_w=256, max_h=1024)
            if ku is None:
                ku, ku_oh, ku_2x = archive.load_image_info(f"mania-key{1 if i % 2 == 0 else 2}", max_w=256, max_h=1024)
            kd, kd_oh, kd_2x = archive.load_image_info(kv.get(f"keyimage{i}d", ""), max_w=256, max_h=1024)
            if kd is None:
                kd, kd_oh, kd_2x = archive.load_image_info(f"mania-key{1 if i % 2 == 0 else 2}D", max_w=256, max_h=1024)
            nt = _first_image(archive, kv.get(f"noteimage{i}", ""), f"mania-note{1 if i % 2 == 0 else 2}")
            nh = _first_image(archive, kv.get(f"noteimage{i}h", ""))
            if nh is None:
                nh = nt
            nl, nl_oh, _ = archive.load_image_info(kv.get(f"noteimage{i}l", ""), max_w=256, max_h=512)
            if nl is None:
                nl, nl_oh, _ = archive.load_image_info(f"mania-note{1 if i % 2 == 0 else 2}L", max_w=256, max_h=512)
            ntail = _first_image(archive, kv.get(f"noteimage{i}t", ""), f"mania-note{1 if i % 2 == 0 else 2}T")
            tail_explicit = ntail is not None and int(ntail[:, :, 3].max()) >= 8

            # Handle super-tall osu!mania LN strips (e.g. 128x40000 in Josh's skin / bojii / IceTea Orbs):
            # Preserve the native un-squashed top cap (y=0..256) as tail when NoteImage*T is transparent/missing,
            # and use y=256..512 as the uniform straight body!
            has_top_cap = False
            if nl is not None and nl_oh > 2048:
                raw_nl = archive.read_bytes(
                    (kv.get(f"noteimage{i}l", "") or f"mania-note{1 if i % 2 == 0 else 2}L").replace("\\", "/").strip() + "@2x.png"
                ) or archive.read_bytes(
                    (kv.get(f"noteimage{i}l", "") or f"mania-note{1 if i % 2 == 0 else 2}L").replace("\\", "/").strip() + ".png"
                )
                if raw_nl is not None:
                    try:
                        full_im = Image.open(io.BytesIO(raw_nl)).convert("RGBA")
                        fw, fh = full_im.size
                        if fh > 2048 and fw > 0:
                            arr_full = np.array(full_im, dtype=np.int16)
                            ref_row = arr_full[fh // 2]
                            max_scan = min(2048, fh - 2)
                            diffs = np.abs(arr_full[:max_scan] - ref_row[None, :, :]).max(axis=(1, 2))
                            matches = np.nonzero(diffs <= 2)[0]
                            cap_end_y = int(matches[0]) if len(matches) > 0 else min(256, fh // 2)
                            cap_h = max(16, min(fh // 2, cap_end_y + 2))
                            cap_im = full_im.crop((0, 0, fw, cap_h))
                            body_im = full_im.crop((0, cap_h, fw, min(fh, cap_h + 64)))
                            if fw > 256:
                                sc = 256.0 / fw
                                cap_im = cap_im.resize((256, max(1, int(round(cap_h * sc)))), Image.Resampling.BILINEAR)
                                body_im = body_im.resize((256, max(1, int(round(body_im.height * sc)))), Image.Resampling.BILINEAR)
                            nl = np.array(body_im, dtype=np.uint8)
                            if not tail_explicit:
                                ntail = np.array(cap_im, dtype=np.uint8)
                                has_top_cap = True
                    except Exception:
                        pass

            if tail_explicit and ntail is not None:
                ntail = np.ascontiguousarray(ntail[::-1, :, :])

            if ntail is None and nh is not None:
                # osu!stable mania defaults missing NoteImage*T to NoteImage*H vertically flipped
                ntail = np.ascontiguousarray(nh[::-1, :, :])

            if ku is None:
                ku = _make_procedural_key(pcol, pressed=False)
                ku_lh = max(48.0, 480.0 - hit_pos)
            else:
                ku_lh = ku_oh * (0.3125 if ku_2x else 0.625)
            if kd is None:
                kd = _make_procedural_key(pcol, pressed=True)
                kd_lh = max(48.0, 480.0 - hit_pos)
            else:
                kd_lh = kd_oh * (0.3125 if kd_2x else 0.625)
            if nt is None:
                nt = _make_procedural_note(pcol, variant="note")
            if nh is None:
                nh = nt
            if nl is None:
                nl = _make_procedural_note(pcol, height=64, variant="body")
            if ntail is None:
                ntail = np.ascontiguousarray(nh[::-1, :, :])

            key_up.append(ku)
            key_down.append(kd)
            key_up_lh.append(ku_lh)
            key_down_lh.append(kd_lh)
            note.append(nt)
            note_head.append(nh)
            note_body.append(nl)
            note_tail.append(ntail)
            body_has_top_cap.append(has_top_cap)

        judgement_specs = [
            ("300g", kv.get("hit300g", "mania-hit300g"), "MAX", (180, 245, 255, 255)),
            ("300", kv.get("hit300", "mania-hit300"), "300", (255, 225, 100, 255)),
            ("200", kv.get("hit200", "mania-hit200"), "200", (110, 235, 140, 255)),
            ("100", kv.get("hit100", "mania-hit100"), "100", (105, 175, 255, 255)),
            ("50", kv.get("hit50", "mania-hit50"), "50", (220, 150, 255, 255)),
            ("0", kv.get("hit0", "mania-hit0"), "MISS", (255, 85, 85, 255)),
        ]
        judgements: Dict[str, np.ndarray] = {}
        for jkey, skin_name, fallback_label, jcol in judgement_specs:
            tex = archive.load_image(skin_name)
            if tex is None:
                tex = _make_procedural_judgement(fallback_label, jcol, font_path)
            judgements[jkey] = tex

        stage_left = archive.load_image(kv.get("stageleft", "mania-stage-left"))
        stage_right = archive.load_image(kv.get("stageright", "mania-stage-right"))
        stage_hint = archive.load_image(kv.get("stagehint", "mania-stage-hint"))
        stage_light = archive.load_image(kv.get("stagelight", "mania-stage-light"))
        if stage_light is None:
            ys = np.linspace(0.0, 1.0, 128, dtype=np.float32)[:, None]
            sl = np.zeros((128, 32, 4), dtype=np.uint8)
            sl[:, :, 0] = 130
            sl[:, :, 1] = 215
            sl[:, :, 2] = 255
            sl[:, :, 3] = np.clip(np.round((ys * ys) * 140.0), 0, 255).astype(np.uint8)
            stage_light = sl
        lighting_n = archive.load_image(kv.get("lightingn", "lightingN"))
        if lighting_n is None:
            lighting_n = _make_procedural_lighting()

        return SkinTextures(
            layout=layout,
            key_up=key_up,
            key_down=key_down,
            key_up_logical_h=key_up_lh,
            key_down_logical_h=key_down_lh,
            note=note,
            note_head=note_head,
            note_body=note_body,
            note_tail=note_tail,
            body_has_top_cap=body_has_top_cap,
            judgements=judgements,
            stage_left=stage_left,
            stage_right=stage_right,
            stage_hint=stage_hint,
            stage_light=stage_light,
            lighting_n=lighting_n,
        )
    finally:
        archive.close()
