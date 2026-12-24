from __future__ import annotations

import io
import math
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from .osuapi import PlayerProfile, ResolvedMetadata


def cubic_bezier_x(t: float, p1x: float, p1y: float, p2x: float, p2y: float) -> float:
    """Evaluate 1D cubic-bezier(p1x, p1y, p2x, p2y) at parameter x=t using Newton-Raphson."""
    t = max(0.0, min(1.0, t))
    if t == 0.0 or t == 1.0:
        return t

    # Solve x(u) = t
    u = t
    for _ in range(8):
        inv = 1.0 - u
        x = 3.0 * inv * inv * u * p1x + 3.0 * inv * u * u * p2x + u * u * u
        dx = 3.0 * inv * inv * p1x + 6.0 * inv * u * (p2x - p1x) + 3.0 * u * u * (1.0 - p2x)
        if abs(dx) < 1e-6:
            break
        u = max(0.0, min(1.0, u - (x - t) / dx))

    inv = 1.0 - u
    return 3.0 * inv * inv * u * p1y + 3.0 * inv * u * u * p2y + u * u * u


def intro_animation_state(video_sec: float, duration: float = 4.0) -> Tuple[bool, float, float]:
    """Return (visible, slide_offset_norm, alpha) for 0.0s - duration intro card."""
    if duration <= 0.0 or video_sec < 0.0 or video_sec > duration:
        return False, 0.0, 0.0
    fade = min(0.75, duration * 0.25)
    if video_sec < fade:
        p = video_sec / max(1e-4, fade)
        e = cubic_bezier_x(p, 0.16, 1.0, 0.30, 1.0)
        return True, (1.0 - e), min(1.0, p * 1.6)
    if video_sec <= duration - fade:
        return True, 0.0, 1.0
    p = (video_sec - (duration - fade)) / max(1e-4, fade)
    e = cubic_bezier_x(p, 0.70, 0.0, 0.84, 0.0)
    return True, -e * 0.6, max(0.0, 1.0 - e)


def find_cjk_fonts(assets_dir: Optional[Path] = None) -> Tuple[Optional[Path], Optional[Path]]:
    search_dirs: List[Path] = []
    if assets_dir is not None:
        search_dirs.append(assets_dir)
    search_dirs.extend([
        Path(__file__).resolve().parents[2] / "assets",
        Path.cwd() / "assets",
        Path(r"C:\Windows\Fonts"),
    ])
    reg: Optional[Path] = None
    bold: Optional[Path] = None
    for d in search_dirs:
        if not d.exists():
            continue
        for name in ("NotoSansCJKjp-Regular.otf", "NotoSansCJK-Regular.ttc", "NotoSansJP-VF.ttf", "meiryo.ttc"):
            p = d / name
            if p.exists() and reg is None:
                reg = p
        for name in ("NotoSansCJKjp-Bold.otf", "NotoSansCJK-Bold.ttc", "NotoSansJP-VF.ttf", "meiryob.ttc"):
            p = d / name
            if p.exists() and bold is None:
                bold = p
    return reg, bold or reg


def _load_font(path: Optional[Path], size: int) -> ImageFont.FreeTypeFont | ImageFont.ImageFont:
    if path and path.exists():
        try:
            return ImageFont.truetype(str(path), size)
        except Exception:
            pass
    return ImageFont.load_default()


def _truncate_text(draw: ImageDraw.ImageDraw, text: str, font: ImageFont.ImageFont, max_w: int) -> str:
    if not text:
        return ""
    bbox = draw.textbbox((0, 0), text, font=font)
    if (bbox[2] - bbox[0]) <= max_w:
        return text
    trimmed = text
    while len(trimmed) > 1:
        trimmed = trimmed[:-1]
        cand = trimmed + "..."
        bb = draw.textbbox((0, 0), cand, font=font)
        if (bb[2] - bb[0]) <= max_w:
            return cand
    return "..."


def render_intro_card(
    meta: ResolvedMetadata,
    width: int = 860,
    height: int = 230,
    assets_dir: Optional[Path] = None,
    player_profile: Optional[PlayerProfile] = None,
) -> np.ndarray:
    """Pre-bake the 0.0s-4.0s animated intro card RGBA image with CJK/Unicode support."""
    reg_path, bold_path = find_cjk_fonts(assets_dir)
    font_title = _load_font(bold_path, 34)
    font_artist = _load_font(reg_path, 22)
    font_sub = _load_font(reg_path, 20)
    font_badge = _load_font(bold_path, 20)

    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    # Glassmorphic dark slate card with neon cyan-pink accent bar
    draw.rounded_rectangle(
        [4, 4, width - 5, height - 5],
        radius=18,
        fill=(14, 17, 28, 228),
        outline=(110, 205, 255, 190),
        width=2,
    )
    draw.rounded_rectangle([18, 22, 26, height - 23], radius=4, fill=(90, 215, 255, 255))

    pad_x = 46
    max_text_w = width - pad_x - 30

    title = _truncate_text(draw, meta.title_unicode, font_title, max_text_w)
    artist = _truncate_text(draw, meta.artist_unicode, font_artist, max_text_w)
    diff_line = _truncate_text(draw, f"[{meta.version}]  •  Mapped by {meta.creator}", font_sub, max_text_w)

    draw.text((pad_x, 24), title, font=font_title, fill=(255, 255, 255, 255))
    draw.text((pad_x, 70), artist, font=font_artist, fill=(185, 205, 235, 255))
    draw.text((pad_x, 106), diff_line, font=font_sub, fill=(145, 165, 200, 255))

    # Bottom metrics row: Star Rating pill, PP pill, Mod badges
    cur_x = pad_x
    pill_y = 154
    pill_h = 44

    # Star rating pill
    star_txt = f"★ {meta.star_rating:.2f}"
    sb = draw.textbbox((0, 0), star_txt, font=font_badge)
    sw = (sb[2] - sb[0]) + 28
    draw.rounded_rectangle([cur_x, pill_y, cur_x + sw, pill_y + pill_h], radius=10, fill=(255, 196, 55, 38), outline=(255, 204, 70, 210), width=2)
    draw.text((cur_x + 14, pill_y + 9), star_txt, font=font_badge, fill=(255, 218, 100, 255))
    cur_x += sw + 12

    # PP Achieved pill
    pp_txt = f"{meta.pp_achieved:.0f} pp"
    pb = draw.textbbox((0, 0), pp_txt, font=font_badge)
    pw = (pb[2] - pb[0]) + 28
    draw.rounded_rectangle([cur_x, pill_y, cur_x + pw, pill_y + pill_h], radius=10, fill=(90, 210, 255, 42), outline=(90, 215, 255, 220), width=2)
    draw.text((cur_x + 14, pill_y + 9), pp_txt, font=font_badge, fill=(140, 235, 255, 255))
    cur_x += pw + 12

    # Active mod badges
    badges = meta.mod_badges if meta.mod_badges else ["NM"]
    for mod in badges:
        mb = draw.textbbox((0, 0), mod, font=font_badge)
        mw = (mb[2] - mb[0]) + 24
        if cur_x + mw > width - 20:
            break
        is_speed = mod in ("DT", "NC", "HT")
        bg_c = (255, 105, 180, 50) if is_speed else (175, 185, 210, 36)
        bd_c = (255, 125, 195, 220) if is_speed else (175, 185, 210, 170)
        tx_c = (255, 175, 220, 255) if is_speed else (225, 232, 245, 255)
        draw.rounded_rectangle([cur_x, pill_y, cur_x + mw, pill_y + pill_h], radius=10, fill=bg_c, outline=bd_c, width=2)
        draw.text((cur_x + 12, pill_y + 9), mod, font=font_badge, fill=tx_c)
        cur_x += mw + 8

    if player_profile and (player_profile.global_rank > 0 or player_profile.country_code):
        ptxt = player_profile.username or ""
        if player_profile.global_rank > 0:
            ptxt += f"  #{player_profile.global_rank:,}"
        if player_profile.country_code:
            ptxt += f" [{player_profile.country_code}]"
        avail = width - 24 - cur_x - 8
        if avail >= 160 and ptxt:
            font_small = _load_font(reg_path, 17)
            flag_w = 24 if player_profile.flag_bytes else 0
            flag_pad = 32 if flag_w else 0
            txt = _truncate_text(draw, ptxt, font_small, avail - 24 - flag_pad)
            bb = draw.textbbox((0, 0), txt, font=font_small)
            pw = (bb[2] - bb[0]) + 24 + flag_pad
            px0 = width - 22 - pw
            if px0 >= cur_x + 8:
                draw.rounded_rectangle(
                    [px0, pill_y, width - 22, pill_y + pill_h],
                    radius=10,
                    fill=(20, 26, 42, 220),
                    outline=(95, 130, 185, 175),
                    width=1,
                )
                tx_start = px0 + 12
                if player_profile.flag_bytes:
                    try:
                        fimg = Image.open(io.BytesIO(player_profile.flag_bytes)).convert("RGBA").resize((24, 16), Image.Resampling.LANCZOS)
                        img.paste(fimg, (px0 + 10, pill_y + 14), fimg)
                        tx_start = px0 + 40
                    except Exception:
                        pass
                draw.text((tx_start, pill_y + 12), txt, font=font_small, fill=(215, 235, 255, 245))

    return np.array(img, dtype=np.uint8)


@dataclass
class GlyphAtlas:
    image: np.ndarray
    uvs: Dict[str, Tuple[float, float, float, float]]
    advances: Dict[str, float]
    line_height: int


def build_hud_glyph_atlas(assets_dir: Optional[Path] = None, font_size: int = 56) -> GlyphAtlas:
    """Pre-bake ASCII HUD digits and symbols into a single RGBA sprite strip."""
    _, bold_path = find_cjk_fonts(assets_dir)
    font = _load_font(bold_path, font_size)
    chars = "0123456789.,%x+-pKPSMAXRU*: /ELYTVFGBDINO"
    cell_w = font_size
    cell_h = int(font_size * 1.45)
    total_w = cell_w * len(chars)
    img = Image.new("RGBA", (total_w, cell_h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    uvs: Dict[str, Tuple[float, float, float, float]] = {}
    advances: Dict[str, float] = {}
    for i, ch in enumerate(chars):
        x0 = i * cell_w
        if ch != " ":
            draw.text((x0 + 6, 6), ch, font=font, fill=(0, 0, 0, 170))
            draw.text((x0 + 4, 4), ch, font=font, fill=(255, 255, 255, 255))
        bb = draw.textbbox((0, 0), ch if ch != " " else "0", font=font)
        gw = max(12, (bb[2] - bb[0]) + 8)
        u0 = (x0 + 2) / total_w
        u1 = (x0 + min(cell_w - 1, gw + 4)) / total_w
        uvs[ch] = (u0, 0.0, u1, 1.0)
        advances[ch] = float(max(10, bb[2] - bb[0]) + (2 if ch not in (".", "%") else 3))

    return GlyphAtlas(
        image=np.array(img, dtype=np.uint8),
        uvs=uvs,
        advances=advances,
        line_height=cell_h,
    )


def ending_animation_state(
    video_sec: float, start_sec: float, duration: float
) -> Tuple[bool, float, float, float, float]:
    if duration <= 0.0 or video_sec < start_sec:
        return False, 0.0, 0.0, 0.0, 1.0
    age = video_sec - start_sec
    dim_alpha = min(1.0, age / 0.45) * 0.74
    p = min(1.0, age / 0.55)
    e = 1.0 - (1.0 - p) ** 5
    card_alpha = min(1.0, p * 1.8)
    slide_y = (1.0 - e) * 48.0
    scale = 0.94 + 0.06 * e
    return True, dim_alpha, card_alpha, slide_y, scale


def render_ending_card(
    meta: ResolvedMetadata,
    replay: object,
    assets_dir: Path,
) -> np.ndarray:
    """Render osu!lazer-style Results Screen card (680x820) with CJK/Unicode support."""
    w, h = 680, 820
    img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    draw.rounded_rectangle([1, 1, w - 2, h - 2], radius=22, fill=(18, 22, 34, 242), outline=(72, 160, 240, 165), width=2)
    draw.rounded_rectangle([1, 1, w - 2, 9], radius=4, fill=(56, 189, 248, 255))

    reg_path, bold_path = find_cjk_fonts(assets_dir)
    f_title = _load_font(bold_path, 26)
    f_artist = _load_font(reg_path, 18)
    f_sub = _load_font(bold_path, 16)
    f_grade = _load_font(bold_path, 66)
    f_score = _load_font(bold_path, 44)
    f_lbl = _load_font(bold_path, 13)
    f_val = _load_font(bold_path, 23)

    def draw_centered(text: str, fnt: ImageFont.FreeTypeFont, cx: float, cy: float, col: Tuple[int, int, int, int]) -> None:
        bb = draw.textbbox((0, 0), text, font=fnt)
        tw, th = bb[2] - bb[0], bb[3] - bb[1]
        draw.text((cx - tw * 0.5, cy - th * 0.5 - bb[1]), text, font=fnt, fill=col)

    player = getattr(replay, "player_name", "") or "Player"
    draw.text((28, 24), player[:28], font=f_sub, fill=(236, 244, 255, 255))
    mods_lbl = "".join(meta.mod_badges) if getattr(meta, "mod_badges", None) else "NM"
    sr_txt = f"★ {meta.star_rating:.2f}  •  {mods_lbl}"
    draw.rounded_rectangle([w - 220, 18, w - 24, 52], radius=10, fill=(30, 40, 62, 235), outline=(56, 189, 248, 120), width=1)
    draw_centered(sr_txt, f_sub, w - 122, 35, (130, 220, 255, 255))

    draw_centered(meta.title_unicode[:40], f_title, w * 0.5, 84, (255, 255, 255, 255))
    draw_centered(meta.artist_unicode[:48], f_artist, w * 0.5, 117, (176, 192, 220, 255))
    draw_centered(f"[{meta.version}]  •  mapped by {meta.creator}"[:52], f_sub, w * 0.5, 147, (96, 195, 255, 255))

    c_g = int(getattr(replay, "count_geki", 0))
    c_3 = int(getattr(replay, "count_300", 0))
    c_k = int(getattr(replay, "count_katu", 0))
    c_1 = int(getattr(replay, "count_100", 0))
    c_5 = int(getattr(replay, "count_50", 0))
    c_m = int(getattr(replay, "count_miss", 0))
    tot_h = c_g + c_3 + c_k + c_1 + c_5 + c_m
    acc = ((300.0 * (c_g + c_3) + 200.0 * c_k + 100.0 * c_1 + 50.0 * c_5) / (300.0 * tot_h) * 100.0) if tot_h > 0 else 100.0
    mods_val = int(getattr(replay, "mods", 0))
    silver = (mods_val & ((1 << 3) | (1 << 10) | (1 << 20))) != 0
    if acc >= 99.999:
        grade, gcol = "SS", ((232, 240, 255, 255) if silver else (255, 215, 64, 255))
    elif acc >= 95.0:
        grade, gcol = "S", ((226, 236, 252, 255) if silver else (255, 210, 60, 255))
    elif acc >= 90.0:
        grade, gcol = "A", (74, 222, 128, 255)
    elif acc >= 80.0:
        grade, gcol = "B", (56, 189, 248, 255)
    elif acc >= 70.0:
        grade, gcol = "C", (192, 132, 252, 255)
    else:
        grade, gcol = "D", (248, 113, 113, 255)

    rcx, rcy, rr = w * 0.5, 290.0, 90.0
    box = [rcx - rr, rcy - rr, rcx + rr, rcy + rr]
    draw.arc(box, start=0, end=360, fill=(40, 48, 72, 220), width=16)
    draw.arc(box, start=-90, end=-90 + max(1.0, min(360.0, (acc / 100.0) * 360.0)), fill=gcol, width=16)
    draw_centered(grade, f_grade, rcx, rcy, gcol)

    total_score = int(getattr(replay, "total_score", 0))
    draw_centered(f"{total_score:,}", f_score, w * 0.5, 436, (255, 255, 255, 255))

    draw.rounded_rectangle([28, 480, w - 28, 566], radius=14, fill=(26, 32, 48, 225), outline=(56, 72, 104, 150), width=1)
    cw3 = (w - 56) / 3.0
    max_combo = int(getattr(replay, "max_combo", 0))
    top3 = [
        ("ACCURACY", f"{acc:.2f}%", (130, 232, 255, 255)),
        ("MAX COMBO", f"{max_combo}x", (255, 220, 100, 255)),
        ("PERFORMANCE", f"{int(round(getattr(meta, 'pp_achieved', 0.0)))}pp", (178, 148, 255, 255)),
    ]
    for i, (lbl, val, col) in enumerate(top3):
        cx = 28.0 + (i + 0.5) * cw3
        draw_centered(lbl, f_lbl, cx, 503, (148, 166, 196, 255))
        draw_centered(val, f_val, cx, 537, col)

    judges = [
        ("MAX", int(getattr(replay, "count_geki", 0)), (140, 240, 255, 255)),
        ("300", int(getattr(replay, "count_300", 0)), (255, 220, 90, 255)),
        ("200", int(getattr(replay, "count_katu", 0)), (108, 235, 140, 255)),
        ("100", int(getattr(replay, "count_100", 0)), (102, 174, 255, 255)),
        ("50", int(getattr(replay, "count_50", 0)), (214, 140, 255, 255)),
        ("MISS", int(getattr(replay, "count_miss", 0)), (255, 88, 98, 255)),
    ]
    cell_w = (w - 56 - 20) / 3.0
    cell_h = 90.0
    for i, (lbl, val, col) in enumerate(judges):
        r, c = divmod(i, 3)
        x0 = 28.0 + c * (cell_w + 10.0)
        y0 = 588.0 + r * (cell_h + 12.0)
        draw.rounded_rectangle([x0, y0, x0 + cell_w, y0 + cell_h], radius=12, fill=(24, 30, 45, 225), outline=(col[0], col[1], col[2], 110), width=1)
        draw.rounded_rectangle([x0 + 14, y0 + 10, x0 + cell_w - 14, y0 + 14], radius=2, fill=col)
        draw_centered(lbl, f_lbl, x0 + cell_w * 0.5, y0 + 33, col)
        draw_centered(str(val), f_val, x0 + cell_w * 0.5, y0 + 64, (242, 247, 255, 255))

    return np.array(img, dtype=np.uint8)


def render_progress_ring_disc(size: int = 82) -> np.ndarray:
    """Anti-aliased circular dark disc + translucent white ring track for Design F top-left."""
    ss = 2
    sw = size * ss
    img = Image.new("RGBA", (sw, sw), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    pad = 2 * ss
    draw.ellipse([pad, pad, sw - pad - 1, sw - pad - 1], fill=(10, 14, 24, 155))
    track_w = max(2, int(round(size * 0.065 * ss)))
    draw.ellipse([pad, pad, sw - pad - 1, sw - pad - 1], outline=(255, 255, 255, 56), width=track_w)
    out = img.resize((size, size), resample=Image.Resampling.LANCZOS)
    return np.array(out, dtype=np.uint8)


def render_top_left_header(
    meta: ResolvedMetadata,
    assets_dir: Optional[Path] = None,
    width: int = 500,
    height: int = 114,
) -> np.ndarray:
    """Borderless floating map header with CJK/Unicode title, artist, and rounded pills."""
    reg_path, bold_path = find_cjk_fonts(assets_dir)
    f_title = _load_font(bold_path, 30)
    f_artist = _load_font(reg_path, 15)
    f_pill = _load_font(bold_path, 13)

    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)

    title = _truncate_text(draw, meta.title_unicode, f_title, width - 12)
    artist_line = _truncate_text(draw, f"{meta.artist_unicode}  mapped by {meta.creator}", f_artist, width - 12)
    draw.text((6, 6), title, font=f_title, fill=(0, 0, 0, 185))
    draw.text((4, 4), title, font=f_title, fill=(255, 255, 255, 255))
    draw.text((6, 46), artist_line, font=f_artist, fill=(0, 0, 0, 185))
    draw.text((4, 44), artist_line, font=f_artist, fill=(210, 224, 244, 240))

    cur_x = 4
    pill_y = 72
    pill_h = 26

    def draw_pill(txt: str, bg: Tuple[int, int, int, int], bd: Tuple[int, int, int, int], fg: Tuple[int, int, int, int]) -> None:
        nonlocal cur_x
        bb = draw.textbbox((0, 0), txt, font=f_pill)
        pw = min(220, max(44, (bb[2] - bb[0]) + 22))
        if cur_x + pw > width - 4:
            return
        draw.rounded_rectangle([cur_x, pill_y, cur_x + pw, pill_y + pill_h], radius=13, fill=bg, outline=bd, width=1)
        tw, th = bb[2] - bb[0], bb[3] - bb[1]
        draw.text((cur_x + (pw - tw) * 0.5, pill_y + (pill_h - th) * 0.5 - bb[1]), txt, font=f_pill, fill=fg)
        cur_x += pw + 8

    draw_pill(meta.version, (18, 24, 38, 210), (255, 255, 255, 78), (240, 246, 255, 255))
    draw_pill(f"\u2605 {meta.star_rating:.2f}", (56, 46, 18, 215), (255, 208, 80, 180), (255, 224, 118, 255))
    badges = meta.mod_badges if meta.mod_badges else ["NM"]
    for mod in badges:
        draw_pill(mod, (32, 42, 66, 215), (120, 200, 255, 175), (180, 228, 255, 255))

    return np.array(img, dtype=np.uint8)


def render_player_tag(
    player_name: str,
    assets_dir: Optional[Path] = None,
    width: int = 340,
    height: int = 38,
) -> np.ndarray:
    """Right-aligned floating player tag with CJK/Unicode support and drop shadow."""
    _, bold_path = find_cjk_fonts(assets_dir)
    f_player = _load_font(bold_path, 22)
    name = (player_name or "Player").strip()[:28]

    img = Image.new("RGBA", (width, height), (0, 0, 0, 0))
    draw = ImageDraw.Draw(img)
    bb = draw.textbbox((0, 0), name, font=f_player)
    tw, th = bb[2] - bb[0], bb[3] - bb[1]
    tx = max(4.0, width - tw - 4.0)
    ty = (height - th) * 0.5 - bb[1]
    draw.text((tx + 2, ty + 2), name, font=f_player, fill=(0, 0, 0, 190))
    draw.text((tx, ty), name, font=f_player, fill=(245, 250, 255, 255))
    return np.array(img, dtype=np.uint8)


def render_fastgraph_sprites(
    strains: List[float],
    width: int = 560,
    height: int = 88,
) -> Tuple[np.ndarray, np.ndarray]:
    """Render 2x supersampled anti-aliased FastGraph played (emerald) and unplayed (slate) textures."""
    def _build_one(fill_col: Tuple[int, int, int, int], line_col: Tuple[int, int, int, int]) -> np.ndarray:
        ss = 2
        sw, sh = width * ss, height * ss
        img = Image.new("RGBA", (sw, sh), (0, 0, 0, 0))
        draw = ImageDraw.Draw(img)
        n = len(strains)
        if n < 2:
            return np.array(img.resize((width, height), resample=Image.Resampling.LANCZOS), dtype=np.uint8)
        mx = max(max(strains), 1e-4)
        top_pad = 8 * ss
        bot_pad = 4 * ss
        usable_h = sh - top_pad - bot_pad
        pts: List[Tuple[float, float]] = []
        for i, val in enumerate(strains):
            norm = max(0.0, min(1.0, val / mx))
            x = (i / float(n - 1)) * (sw - 1)
            y = sh - bot_pad - norm * usable_h
            pts.append((x, y))
        poly = [(0.0, float(sh - bot_pad))] + pts + [(float(sw - 1), float(sh - bot_pad))]
        draw.polygon(poly, fill=fill_col)
        draw.line(pts, fill=line_col, width=max(2, int(round(1.6 * ss))), joint="curve")
        return np.array(img.resize((width, height), resample=Image.Resampling.LANCZOS), dtype=np.uint8)

    played = _build_one((110, 231, 183, 96), (110, 231, 183, 250))
    unplayed = _build_one((148, 163, 184, 52), (148, 163, 184, 150))
    return played, unplayed
