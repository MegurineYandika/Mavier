from __future__ import annotations

import bisect
import math
import os
import queue
import subprocess
import tempfile
import threading
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional

import moderngl
import numpy as np
from PIL import Image

from .beatmap import Beatmap
from .config import RenderConfig
from .difficulty import (
    calculate_mania_pp_from_counts,
    compute_timed_difficulty,
    compute_timed_difficulty_with_sc,
)
from .intro import (
    GlyphAtlas,
    build_hud_glyph_atlas,
    ending_animation_state,
    intro_animation_state,
    render_ending_card,
    render_fastgraph_sprites,
    render_intro_card,
    render_player_tag,
    render_progress_ring_disc,
    render_top_left_header,
)
from .osuapi import PlayerProfile, ResolvedMetadata
from .replay import Replay
from .simulation import SimTimeline
from .skin import SkinTextures


VERTEX_SHADER = """
#version 330 core
layout(location = 0) in vec2 in_pos;      // unit quad [0..1]
layout(location = 1) in vec4 in_rect;     // x, y, w, h in pixels
layout(location = 2) in vec4 in_uv;       // u0, v0, u1, v1
layout(location = 3) in vec4 in_color;    // rgba [0..1]

uniform vec2 u_resolution;

out vec2 v_uv;
out vec4 v_color;

void main() {
    vec2 px = in_rect.xy + in_pos * in_rect.zw;
    // Map top-left (0,0) -> NDC (-1,-1) so fbo.read_into() outputs top-down without vflip!
    vec2 ndc = (px / u_resolution) * 2.0 - 1.0;
    gl_Position = vec4(ndc, 0.0, 1.0);
    v_uv = mix(in_uv.xy, in_uv.zw, in_pos);
    v_color = in_color;
}
"""

FRAGMENT_SHADER = """
#version 330 core
uniform sampler2D u_atlas;

in vec2 v_uv;
in vec4 v_color;
out vec4 frag_color;

void main() {
    vec4 tex = texture(u_atlas, v_uv);
    frag_color = tex * v_color;
}
"""


@dataclass
class UVRect:
    u0: float
    v0: float
    u1: float
    v1: float
    aspect: float


class TextureAtlas:
    """Packs all skin sprites, intro card, and HUD glyphs into a single GPU atlas."""

    def __init__(self, width: int = 4096, height: int = 4096) -> None:
        self.width = width
        self.height = height
        self.canvas = np.zeros((height, width, 4), dtype=np.uint8)
        self.cur_x = 2
        self.cur_y = 2
        self.row_h = 0
        self.entries: Dict[str, UVRect] = {}

    def add(self, name: str, img: np.ndarray, inset_v: bool = False) -> UVRect:
        h, w = img.shape[0], img.shape[1]
        if self.cur_x + w + 4 > self.width:
            self.cur_x = 2
            self.cur_y += self.row_h + 4
            self.row_h = 0
        if self.cur_y + h + 4 > self.height:
            raise RuntimeError(f"TextureAtlas overflow adding {name} ({w}x{h})")

        self.canvas[self.cur_y : self.cur_y + h, self.cur_x : self.cur_x + w] = img
        self.canvas[self.cur_y : self.cur_y + h, self.cur_x - 1] = img[:, 0]
        self.canvas[self.cur_y : self.cur_y + h, self.cur_x + w] = img[:, -1]
        # Extrude 1px top and bottom rows (with corners) to prevent bilinear dark seams
        self.canvas[self.cur_y - 1, self.cur_x - 1 : self.cur_x + w + 1] = self.canvas[self.cur_y, self.cur_x - 1 : self.cur_x + w + 1]
        self.canvas[self.cur_y + h, self.cur_x - 1 : self.cur_x + w + 1] = self.canvas[self.cur_y + h - 1, self.cur_x - 1 : self.cur_x + w + 1]

        pad_y = 0.5 / self.height if inset_v and h > 2 else 0.0
        uv = UVRect(
            u0=(self.cur_x + 0.25) / self.width,
            v0=(self.cur_y + 0.25) / self.height + pad_y,
            u1=(self.cur_x + w - 0.25) / self.width,
            v1=(self.cur_y + h - 0.25) / self.height - pad_y,
            aspect=(w / h) if h > 0 else 1.0,
        )
        self.cur_x += w + 4
        self.row_h = max(self.row_h, h)
        self.entries[name] = uv
        return uv


def _load_background(bm: Beatmap, width: int, height: int, bg_dim: float) -> Optional[np.ndarray]:
    if not bm.background_file or bg_dim >= 0.999:
        return None
    bg_path = bm.directory / bm.background_file
    if not bg_path.exists():
        return None
    try:
        img = Image.open(bg_path).convert("RGBA")
        iw, ih = img.size
        scale = max(width / iw, height / ih)
        nw, nh = int(round(iw * scale)), int(round(ih * scale))
        img = img.resize((nw, nh), Image.Resampling.BILINEAR)
        left = (nw - width) // 2
        top = (nh - height) // 2
        img = img.crop((left, top, left + width, top + height))
        arr = np.array(img, dtype=np.uint8)
        brightness = max(0.0, min(1.0, 1.0 - bg_dim))
        arr[:, :, :3] = (arr[:, :, :3].astype(np.float32) * brightness).astype(np.uint8)
        arr[:, :, 3] = 255
        return arr
    except Exception:
        return None


def _pack_atlas(
    bm: Beatmap,
    skin: SkinTextures,
    intro_img: np.ndarray,
    glyph_atlas: GlyphAtlas,
    width: int,
    height: int,
    bg_dim: float,
) -> tuple[TextureAtlas, Optional[np.ndarray]]:
    atlas = TextureAtlas(4096, 4096)
    white = np.full((4, 4, 4), 255, dtype=np.uint8)
    atlas.add("white", white)
    grad_v = np.zeros((128, 4, 4), dtype=np.uint8)
    grad_v[:, :, 3] = np.round(np.linspace(0.0, 255.0, 128))[:, None].astype(np.uint8)
    atlas.add("grad_v", grad_v, inset_v=True)
    atlas.add("intro", intro_img)
    atlas.add("glyphs", glyph_atlas.image)

    for i in range(skin.layout.keys):
        atlas.add(f"key_up_{i}", skin.key_up[i])
        atlas.add(f"key_dn_{i}", skin.key_down[i])
        atlas.add(f"note_{i}", skin.note[i])
        atlas.add(f"head_{i}", skin.note_head[i])
        atlas.add(f"body_{i}", skin.note_body[i], inset_v=True)
        atlas.add(f"tail_{i}", skin.note_tail[i])

    for jkey, jimg in skin.judgements.items():
        atlas.add(f"judge_{jkey}", jimg)

    if skin.lighting_n is not None:
        atlas.add("lighting", skin.lighting_n)
    if skin.stage_left is not None:
        atlas.add("stage_left", skin.stage_left)
    if skin.stage_right is not None:
        atlas.add("stage_right", skin.stage_right)
    if skin.stage_hint is not None:
        atlas.add("stage_hint", skin.stage_hint)
    if skin.stage_light is not None:
        atlas.add("stage_light", skin.stage_light)

    bg_arr = _load_background(bm, width, height, bg_dim)
    return atlas, bg_arr


@dataclass
class RenderStats:
    total_frames: int
    render_time_sec: float
    avg_fps: float


def render_video(
    bm: Beatmap,
    replay: Replay,
    meta: ResolvedMetadata,
    skin: SkinTextures,
    sim: SimTimeline,
    mixed_pcm: np.ndarray,
    out_path: str | Path,
    cfg: RenderConfig,
    video_start_map_ms: float = -1500.0,
    total_video_sec: float = 10.0,
    assets_dir: Optional[Path] = None,
    no_audio: bool = False,
    player_profile: Optional[PlayerProfile] = None,
) -> RenderStats:
    width = cfg.width
    height = cfg.height
    fps = cfg.fps

    out_file = Path(out_path).resolve()
    out_file.parent.mkdir(parents=True, exist_ok=True)

    intro_img = render_intro_card(meta, assets_dir=assets_dir, player_profile=player_profile)
    ending_img = render_ending_card(meta, replay, assets_dir=assets_dir)
    glyph_atlas = build_hud_glyph_atlas(assets_dir=assets_dir)
    ring_disc_img = render_progress_ring_disc(82)
    header_img = render_top_left_header(meta, assets_dir=assets_dir)
    player_tag_img = render_player_tag(replay.player_name, assets_dir=assets_dir)
    timed_diff_pre = compute_timed_difficulty(bm, replay.mods.rate_multiplier(), meta.star_rating, 100)
    fg_played_img, fg_unplayed_img = render_fastgraph_sprites(timed_diff_pre.section_strains, 560, 88)
    atlas, bg_arr = _pack_atlas(bm, skin, intro_img, glyph_atlas, width, height, cfg.bg_dim)
    ending_uv = atlas.add("ending", ending_img)
    ring_disc_uv = atlas.add("ring_disc", ring_disc_img)
    header_uv = atlas.add("tl_header", header_img)
    player_tag_uv = atlas.add("player_tag", player_tag_img)
    fg_played_uv = atlas.add("fg_played", fg_played_img)
    fg_unplayed_uv = atlas.add("fg_unplayed", fg_unplayed_img)

    # Create standalone OpenGL 3.3 Core context & offscreen FBOs
    ctx = moderngl.create_standalone_context(require=330)
    ctx.enable(moderngl.BLEND)
    ctx.blend_func = (moderngl.SRC_ALPHA, moderngl.ONE_MINUS_SRC_ALPHA)

    out_tex = ctx.texture((width, height), 4)
    out_fbo = ctx.framebuffer(color_attachments=[out_tex])

    mb_active = cfg.mb_enabled and cfg.mb_samples >= 2
    sub_tex = None
    sub_fbo = None
    accum_tex = None
    accum_fbo = None
    if mb_active:
        sub_tex = ctx.texture((width, height), 4)
        sub_tex.filter = (moderngl.NEAREST, moderngl.NEAREST)
        sub_fbo = ctx.framebuffer(color_attachments=[sub_tex])
        # GL_RGBA16F (dtype='f2') accumulation buffer for artifact-free GPU sub-frame motion blur
        accum_tex = ctx.texture((width, height), 4, dtype="f2")
        accum_tex.filter = (moderngl.NEAREST, moderngl.NEAREST)
        accum_fbo = ctx.framebuffer(color_attachments=[accum_tex])

    out_fbo.use()

    prog = ctx.program(vertex_shader=VERTEX_SHADER, fragment_shader=FRAGMENT_SHADER)
    prog["u_resolution"].value = (float(width), float(height))
    prog["u_atlas"].value = 0

    atlas_tex = ctx.texture((atlas.width, atlas.height), 4, data=atlas.canvas.tobytes())
    atlas_tex.filter = (moderngl.LINEAR, moderngl.LINEAR)
    atlas_tex.use(location=0)

    bg_tex = None
    if bg_arr is not None:
        bg_tex = ctx.texture((width, height), 4, data=bg_arr.tobytes())
        bg_tex.filter = (moderngl.LINEAR, moderngl.LINEAR)

    quad_vbo = ctx.buffer(
        np.array([0.0, 0.0, 1.0, 0.0, 0.0, 1.0, 1.0, 1.0], dtype=np.float32).tobytes()
    )
    max_instances = 16384
    inst_buffer_cpu = np.zeros((max_instances, 12), dtype=np.float32)
    inst_vbo = ctx.buffer(reserve=max_instances * 12 * 4, dynamic=True)

    vao = ctx.vertex_array(
        prog,
        [
            (quad_vbo, "2f", "in_pos"),
            (inst_vbo, "4f 4f 4f /i", "in_rect", "in_uv", "in_color"),
        ],
    )

    # Precompute playfield layout with Non-Destructive Overrides
    scale_y = height / 480.0
    layout = skin.layout
    k = layout.keys
    if cfg.col_width_override > 0:
        col_widths = [float(cfg.col_width_override) * scale_y for _ in range(k)]
    else:
        col_widths = [w * scale_y for w in layout.column_widths]
    col_spacings = [s * scale_y for s in layout.column_spacings]
    total_pf_w = sum(col_widths) + sum(col_spacings)
    pf_x0 = (width - total_pf_w) * 0.5 + float(cfg.playfield_x_offset)
    col_xs: List[float] = []
    cx = pf_x0
    for i in range(k):
        col_xs.append(cx)
        cx += col_widths[i] + (col_spacings[i] if i < len(col_spacings) else 0.0)

    eff_hit_pos = float(cfg.hit_pos_override) if cfg.hit_pos_override > 0 else layout.hit_position
    eff_upside_down = cfg.upside_down or layout.upside_down
    hit_y = (480.0 - eff_hit_pos) * scale_y if eff_upside_down else eff_hit_pos * scale_y
    scroll_dir = -1.0 if eff_upside_down else 1.0  # +1 downscroll, -1 upscroll

    # Faithful osu!stable skin.ini aspect ratios for receptors, notes, LN heads, and LN tails
    h_scale_widths = [
        (layout.width_for_note_height_scale * scale_y) if layout.width_for_note_height_scale > 0.0 else col_widths[i]
        for i in range(k)
    ]
    key_up_heights = [max(1.0, skin.key_up_logical_h[i] * scale_y) for i in range(k)]
    key_dn_heights = [max(1.0, skin.key_down_logical_h[i] * scale_y) for i in range(k)]
    note_heights = [max(8.0, h_scale_widths[i] / max(0.15, atlas.entries[f"note_{i}"].aspect)) for i in range(k)]
    head_heights = [max(8.0, h_scale_widths[i] / max(0.15, atlas.entries[f"head_{i}"].aspect)) for i in range(k)]
    tail_heights = [max(8.0, h_scale_widths[i] / max(0.15, atlas.entries[f"tail_{i}"].aspect)) for i in range(k)]

    g_uv = atlas.entries["glyphs"]
    g_u_span = g_uv.u1 - g_uv.u0
    g_v0, g_v1 = g_uv.v0, g_uv.v1
    white_uv = atlas.entries["white"]
    intro_uv = atlas.entries["intro"]
    light_uv = atlas.entries["lighting"]

    # Build FFmpeg command with expanded codec / rate-control / bitrate options
    temp_audio_file: Optional[Path] = None
    ffmpeg_cmd = [
        "ffmpeg", "-y", "-v", "error",
        "-f", "rawvideo", "-pix_fmt", "rgba",
        "-s", f"{width}x{height}", "-r", str(fps),
        "-i", "pipe:0",
    ]
    if not no_audio and len(mixed_pcm) > 0:
        fd, tname = tempfile.mkstemp(prefix="mavier_py_audio_", suffix=".f32")
        os.close(fd)
        temp_audio_file = Path(tname)
        temp_audio_file.write_bytes(mixed_pcm.tobytes())
        ffmpeg_cmd.extend(["-f", "f32le", "-ar", "48000", "-ac", "2", "-i", str(temp_audio_file)])

    ffmpeg_cmd.extend(["-c:v", cfg.codec, "-preset", "p4"])
    if cfg.rc == "cqp":
        ffmpeg_cmd.extend(["-rc", "constqp", "-qp", str(cfg.cq)])
    else:
        ffmpeg_cmd.extend(["-rc", "vbr", "-cq", str(cfg.cq), "-b:v", cfg.bitrate, "-maxrate", cfg.maxrate])
    ffmpeg_cmd.extend(["-pix_fmt", "yuv420p", "-movflags", "+faststart"])

    if temp_audio_file is not None:
        ffmpeg_cmd.extend(["-c:a", "aac", "-b:a", cfg.audio_bitrate, "-shortest"])
    else:
        ffmpeg_cmd.append("-an")
    ffmpeg_cmd.append(str(out_file))

    ff_proc = subprocess.Popen(
        ffmpeg_cmd,
        stdin=subprocess.PIPE,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.PIPE,
    )

    # Async background pipe thread + pooled readback buffers
    frame_bytes_len = width * height * 4
    pbo_pool: queue.Queue[bytearray] = queue.Queue(maxsize=4)
    for _ in range(4):
        pbo_pool.put(bytearray(frame_bytes_len))
    write_queue: queue.Queue[Optional[bytearray]] = queue.Queue(maxsize=4)
    pipe_errors: List[BaseException] = []

    def pipe_worker() -> None:
        try:
            assert ff_proc.stdin is not None
            while True:
                buf = write_queue.get()
                if buf is None:
                    break
                ff_proc.stdin.write(buf)
                pbo_pool.put(buf)
        except BaseException as exc:
            pipe_errors.append(exc)

    writer_thread = threading.Thread(target=pipe_worker, daemon=True)
    writer_thread.start()

    rate = replay.mods.rate_multiplier()
    timed_diff, _, _ = compute_timed_difficulty_with_sc(
        bm,
        replay.mods,
        c300g=replay.count_geki,
        c300=replay.count_300,
        c200=replay.count_katu,
        c100=replay.count_100,
        c50=replay.count_50,
        c_miss=replay.count_miss,
        score=replay.total_score,
        graph_bin_count=64,
        target_sr=meta.star_rating,
    )
    total_frames = max(1, int(math.ceil(total_video_sec * fps)))

    bg_inst = np.array(
        [[0.0, 0.0, float(width), float(height), 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0]],
        dtype=np.float32,
    )

    def push_inst(idx: int, x: float, y: float, w: float, h: float, uv: UVRect, r: float, g: float, b: float, a: float) -> int:
        if idx >= max_instances:
            return idx
        row = inst_buffer_cpu[idx]
        row[0], row[1], row[2], row[3] = x, y, w, h
        row[4], row[5], row[6], row[7] = uv.u0, uv.v0, uv.u1, uv.v1
        row[8], row[9], row[10], row[11] = r, g, b, a
        return idx + 1

    def push_text(idx: int, text: str, x: float, y: float, scale: float, r: float, g: float, b: float, a: float, align_right: bool = False) -> int:
        if align_right:
            total_tw = sum(glyph_atlas.advances.get(ch, 24.0) * scale for ch in text)
            x -= total_tw
        gh = glyph_atlas.line_height * scale
        for ch in text:
            cuv = glyph_atlas.uvs.get(ch)
            adv = glyph_atlas.advances.get(ch, 24.0) * scale
            if cuv is not None and ch != " ":
                u0 = g_uv.u0 + cuv[0] * g_u_span
                u1 = g_uv.u0 + cuv[2] * g_u_span
                gw = (cuv[2] - cuv[0]) * glyph_atlas.image.shape[1] * scale
                if idx < max_instances:
                    row = inst_buffer_cpu[idx]
                    row[0], row[1], row[2], row[3] = x, y, gw, gh
                    row[4], row[5], row[6], row[7] = u0, g_v0, u1, g_v1
                    row[8], row[9], row[10], row[11] = r, g, b, a
                    idx += 1
            x += adv
        return idx

    objs = bm.hit_objects
    states = sim.object_states
    hit_events = sim.hit_events
    hw = sim.hit_windows
    max_visible_scroll_dist = (max(hit_y, height - hit_y) / scale_y) + 80.0
    min_visible_scroll_dist = -(max(hit_y, height - hit_y) / scale_y) - 60.0

    def render_playfield_pass(t_map: float) -> None:
        """Render background + lanes + barlines + notes + receptors + lighting."""
        if cfg.bg_dim >= 0.999:
            ctx.clear(0.0, 0.0, 0.0, 1.0)
        else:
            ctx.clear(0.03, 0.04, 0.06, 1.0)
        if bg_tex is not None:
            bg_tex.use(location=0)
            inst_vbo.write(bg_inst.tobytes())
            vao.render(moderngl.TRIANGLE_STRIP, instances=1)
            atlas_tex.use(location=0)

        n_inst = 0
        # Playfield backdrop & columns with configurable lane_opacity
        n_inst = push_inst(
            n_inst,
            pf_x0 - 6.0 * scale_y,
            0.0,
            total_pf_w + 12.0 * scale_y,
            float(height),
            white_uv,
            0.04, 0.05, 0.08, cfg.lane_opacity * 0.95,
        )
        for col in range(k):
            cr, cg, cb, _ = layout.column_colors[col]
            n_inst = push_inst(
                n_inst,
                col_xs[col],
                0.0,
                col_widths[col],
                float(height),
                white_uv,
                cr / 255.0, cg / 255.0, cb / 255.0, cfg.lane_opacity,
            )

        cur_scroll = bm.scroll_at(t_map)
        scroll_scale = scale_y / max(0.25, rate)

        # StageLeft / StageRight + Column Dividers + StageHint + JudgementLine + StageLight
        if "stage_left" in atlas.entries:
            sl_w = 12.0 * scale_y
            n_inst = push_inst(
                n_inst, pf_x0 - sl_w, 0.0, sl_w, float(height),
                atlas.entries["stage_left"], 1.0, 1.0, 1.0, 0.95,
            )
        if "stage_right" in atlas.entries:
            sr_w = 12.0 * scale_y
            n_inst = push_inst(
                n_inst, pf_x0 + total_pf_w, 0.0, sr_w, float(height),
                atlas.entries["stage_right"], 1.0, 1.0, 1.0, 0.95,
            )
        if layout.column_line_width > 0:
            clw = max(1.0, layout.column_line_width * 0.74 * scale_y)
            for col in range(1, k):
                n_inst = push_inst(n_inst, col_xs[col] - clw * 0.5, 0.0, clw, float(height), white_uv, 1.0, 1.0, 1.0, 0.22)

        if "stage_hint" in atlas.entries:
            sh_uv = atlas.entries["stage_hint"]
            sh_h = max(24.0 * scale_y, total_pf_w / max(0.5, sh_uv.aspect) * 0.25 * 1.44225)
            n_inst = push_inst(
                n_inst, pf_x0, hit_y - sh_h * 0.5, total_pf_w, sh_h,
                sh_uv, 1.0, 1.0, 1.0, 0.92,
            )
        if layout.judgement_line or ("stage_hint" not in atlas.entries):
            n_inst = push_inst(
                n_inst, pf_x0, hit_y - 1.5 * scale_y, total_pf_w, 3.0 * scale_y,
                white_uv, 0.92, 0.96, 1.0, 0.85,
            )

        key_mask = sim.key_mask_at(t_map)
        if "stage_light" in atlas.entries:
            sl_uv = atlas.entries["stage_light"]
            light_y = layout.light_position * scale_y
            if eff_upside_down:
                light_y = float(height) - light_y
            light_max_h = float(height) * 0.42
            for col in range(k):
                pressed = (key_mask & (1 << col)) != 0
                f_sl = 1.0 if pressed else 0.0
                if not pressed:
                    rel_age = t_map - sim.last_release_before(col, t_map)
                    if 0.0 <= rel_age < 250.0:
                        f_sl = 1.0 - rel_age / 250.0
                if f_sl > 0.01:
                    lh = light_max_h * f_sl
                    ly = light_y if eff_upside_down else (light_y - lh)
                    n_inst = push_inst(n_inst, col_xs[col], ly, col_widths[col], lh, sl_uv, 1.0, 1.0, 1.0, f_sl * 0.82)

        # BarLines (150ms fade-out past HitPosition)
        if bm.barline_scrolls and layout.barline_height > 0:
            b_lo = bisect.bisect_left(bm.barline_scrolls, cur_scroll + min_visible_scroll_dist * rate)
            b_hi = bisect.bisect_right(bm.barline_scrolls, cur_scroll + max_visible_scroll_dist * rate)
            br, bg_c, bb, ba = layout.colour_barline
            bh = max(1.0, layout.barline_height * scale_y)
            for bi in range(b_lo, b_hi):
                ds = bm.barline_scrolls[bi] - cur_scroll
                by = hit_y - ds * scroll_scale * scroll_dir
                if -4.0 <= by <= height + 4.0:
                    ba_f = ba / 255.0
                    if ds < 0.0:
                        ba_f *= max(0.0, 1.0 + ds / (bm.scroll_px_per_ms_base * 150.0 + 1e-6))
                    if ba_f > 0.01:
                        n_inst = push_inst(
                            n_inst,
                            pf_x0, by - bh * 0.5, total_pf_w, bh,
                            white_uv,
                            br / 255.0, bg_c / 255.0, bb / 255.0, ba_f,
                        )

        if layout.keys_under_notes:
            for col in range(k):
                rel_age = t_map - sim.last_release_before(col, t_map)
                vis_pressed = ((key_mask & (1 << col)) != 0) or (0.0 <= rel_age < 80.0)
                kuv = atlas.entries[f"key_dn_{col}" if vis_pressed else f"key_up_{col}"]
                kh = key_dn_heights[col] if vis_pressed else key_up_heights[col]
                ky = 0.0 if eff_upside_down else (height - kh)
                n_inst = push_inst(
                    n_inst, col_xs[col], ky, col_widths[col], kh,
                    kuv, 1.0, 1.0, 1.0, 1.0,
                )

        # Notes & LNs with O(log N) scroll-space culling + progressive UV clipping
        lo_idx, hi_idx = bm.visible_scroll_range(
            cur_scroll + min_visible_scroll_dist * rate,
            cur_scroll + max_visible_scroll_dist * rate,
        )
        for oi in range(lo_idx, hi_idx):
            obj = objs[oi]
            st = states[oi]
            col = obj.column
            cx_col = col_xs[col]
            cw = col_widths[col]
            nh = note_heights[col]

            if obj.is_hold:
                if st.release_time is not None and t_map >= st.release_time and not st.dropped:
                    continue
                is_holding = (
                    st.press_time is not None
                    and t_map >= st.press_time
                    and (st.release_time is None or t_map < st.release_time)
                )
                is_holding_clamped = is_holding and t_map >= obj.start_time
                y_head = hit_y - (obj.start_scroll - cur_scroll) * scroll_scale * scroll_dir
                y_tail = hit_y - (obj.end_scroll - cur_scroll) * scroll_scale * scroll_dir
                if is_holding_clamped:
                    y_head = hit_y
                hh = head_heights[col]
                th = tail_heights[col]
                tint = 1.0
                if st.missing_start_time is not None and t_map >= st.missing_start_time:
                    mt = min(1.0, (t_map - st.missing_start_time) / 60.0)
                    tint = 1.0 - 0.55 * mt
                max_h = max(hh, th)

                if not eff_upside_down:
                    head_top = y_head - hh
                    clip_y = hit_y - hh * 0.5
                    tuv_orig = atlas.entries[f"tail_{col}"]
                    if skin.body_has_top_cap[col]:
                        body_start_y = y_tail
                        body_end_y = y_head - hh * 0.5
                        if is_holding_clamped and body_end_y > clip_y:
                            body_end_y = clip_y
                        cap_h = cw / max(0.15, tuv_orig.aspect)
                        if body_start_y > height + hh or y_head < -hh:
                            continue
                        if body_end_y > body_start_y:
                            split_y = body_start_y + cap_h
                            if body_end_y >= split_y:
                                n_inst = push_inst(n_inst, cx_col, body_start_y, cw, cap_h, tuv_orig, tint, tint, tint, 1.0)
                                n_inst = push_inst(n_inst, cx_col, split_y, cw, body_end_y - split_y, atlas.entries[f"body_{col}"], tint, tint, tint, 1.0)
                            else:
                                vis_h = body_end_y - body_start_y
                                tuv_c = UVRect(
                                    tuv_orig.u0, tuv_orig.v0, tuv_orig.u1,
                                    tuv_orig.v0 + (tuv_orig.v1 - tuv_orig.v0) * (vis_h / cap_h),
                                    tuv_orig.aspect,
                                )
                                n_inst = push_inst(n_inst, cx_col, body_start_y, cw, vis_h, tuv_c, tint, tint, tint, 1.0)
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, atlas.entries[f"head_{col}"], tint, tint, tint, 1.0)
                    else:
                        body_bottom = y_head - hh * 0.5
                        body_top = y_tail - th * 0.5
                        if is_holding_clamped and body_bottom > clip_y:
                            body_bottom = clip_y
                        if body_top > height + max_h or y_head < -max_h:
                            continue
                        if body_bottom > body_top and y_tail < y_head:
                            n_inst = push_inst(
                                n_inst, cx_col, body_top, cw, body_bottom - body_top,
                                atlas.entries[f"body_{col}"], tint, tint, tint, 1.0,
                            )
                        tail_top = y_tail - th
                        tail_bot = y_tail
                        if is_holding_clamped:
                            if tail_top < clip_y:
                                if tail_bot > clip_y:
                                    vis_h = clip_y - tail_top
                                    tuv_c = UVRect(
                                        tuv_orig.u0, tuv_orig.v0, tuv_orig.u1,
                                        tuv_orig.v0 + (tuv_orig.v1 - tuv_orig.v0) * (vis_h / th),
                                        tuv_orig.aspect,
                                    )
                                    n_inst = push_inst(n_inst, cx_col, tail_top, cw, vis_h, tuv_c, tint, tint, tint, 1.0)
                                else:
                                    n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tuv_orig, tint, tint, tint, 1.0)
                        elif y_tail < y_head:
                            n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tuv_orig, tint, tint, tint, 1.0)
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, atlas.entries[f"head_{col}"], tint, tint, tint, 1.0)
                else:
                    head_top = y_head
                    clip_y = hit_y + hh * 0.5
                    tuv_orig = atlas.entries[f"tail_{col}"]
                    tuv_u = UVRect(tuv_orig.u0, tuv_orig.v1, tuv_orig.u1, tuv_orig.v0, tuv_orig.aspect)
                    if skin.body_has_top_cap[col]:
                        body_start_y = y_tail
                        body_end_y = y_head + hh * 0.5
                        if is_holding_clamped and body_end_y < clip_y:
                            body_end_y = clip_y
                        cap_h = cw / max(0.15, tuv_orig.aspect)
                        if y_head > height + hh or body_start_y < -hh:
                            continue
                        if body_start_y > body_end_y:
                            split_y = body_start_y - cap_h
                            if body_end_y <= split_y:
                                n_inst = push_inst(n_inst, cx_col, split_y, cw, cap_h, tuv_u, tint, tint, tint, 1.0)
                                n_inst = push_inst(n_inst, cx_col, body_end_y, cw, split_y - body_end_y, atlas.entries[f"body_{col}"], tint, tint, tint, 1.0)
                            else:
                                vis_h = body_start_y - body_end_y
                                tuv_c = UVRect(
                                    tuv_u.u0, tuv_u.v1 - (tuv_u.v1 - tuv_u.v0) * (vis_h / cap_h),
                                    tuv_u.u1, tuv_u.v1, tuv_u.aspect,
                                )
                                n_inst = push_inst(n_inst, cx_col, body_end_y, cw, vis_h, tuv_c, tint, tint, tint, 1.0)
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, atlas.entries[f"head_{col}"], tint, tint, tint, 1.0)
                    else:
                        body_top = y_head + hh * 0.5
                        body_bottom = y_tail + th * 0.5
                        if is_holding_clamped and body_top < clip_y:
                            body_top = clip_y
                        if y_head > height + max_h or body_bottom < -max_h:
                            continue
                        if body_bottom > body_top and y_tail > y_head:
                            n_inst = push_inst(
                                n_inst, cx_col, body_top, cw, body_bottom - body_top,
                                atlas.entries[f"body_{col}"], tint, tint, tint, 1.0,
                            )
                        tail_top = y_tail
                        tail_bot = y_tail + th
                        if is_holding_clamped:
                            if tail_bot > clip_y:
                                if tail_top < clip_y:
                                    vis_h = tail_bot - clip_y
                                    tuv_c = UVRect(
                                        tuv_u.u0, tuv_u.v1 - (tuv_u.v1 - tuv_u.v0) * (vis_h / th),
                                        tuv_u.u1, tuv_u.v1, tuv_u.aspect,
                                    )
                                    n_inst = push_inst(n_inst, cx_col, clip_y, cw, vis_h, tuv_c, tint, tint, tint, 1.0)
                                else:
                                    n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tuv_u, tint, tint, tint, 1.0)
                        elif y_tail > y_head:
                            n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tuv_u, tint, tint, tint, 1.0)
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, atlas.entries[f"head_{col}"], tint, tint, tint, 1.0)
            else:
                if st.hit_time is not None and not st.missed and t_map >= st.hit_time:
                    continue
                y_note = hit_y - (obj.start_scroll - cur_scroll) * scroll_scale * scroll_dir
                note_top = y_note if eff_upside_down else (y_note - nh)
                if note_top < -nh or note_top > height + nh:
                    continue
                tint = 1.0
                alpha = 1.0
                if st.missed and st.hit_time is not None and t_map >= st.hit_time:
                    age = t_map - st.hit_time
                    if age >= 150.0:
                        continue
                    mt = min(1.0, age / 60.0)
                    tint = 1.0 - 0.55 * mt
                    alpha = max(0.0, 1.0 - age / 150.0)
                n_inst = push_inst(
                    n_inst, cx_col, note_top, cw, nh,
                    atlas.entries[f"note_{col}"], tint, tint, tint, alpha,
                )

        if not layout.keys_under_notes:
            for col in range(k):
                rel_age = t_map - sim.last_release_before(col, t_map)
                vis_pressed = ((key_mask & (1 << col)) != 0) or (0.0 <= rel_age < 80.0)
                kuv = atlas.entries[f"key_dn_{col}" if vis_pressed else f"key_up_{col}"]
                kh = key_dn_heights[col] if vis_pressed else key_up_heights[col]
                ky = 0.0 if eff_upside_down else (height - kh)
                n_inst = push_inst(
                    n_inst, col_xs[col], ky, col_widths[col], kh,
                    kuv, 1.0, 1.0, 1.0, 1.0,
                )

        if cfg.hit_lighting:
            recent_evs = sim.recent_hit_events(t_map, window_ms=140.0, max_items=20)
            last_col_hit = [-1e9] * k
            for ev in recent_evs:
                if ev.judgement != "0" and ev.time_ms > last_col_hit[ev.column]:
                    last_col_hit[ev.column] = ev.time_ms
            for col in range(k):
                age = t_map - last_col_hit[col]
                if 0.0 <= age < 140.0:
                    fa = 1.0 - (age / 140.0)
                    ls = col_widths[col] * 1.45
                    n_inst = push_inst(
                        n_inst,
                        col_xs[col] + (col_widths[col] - ls) * 0.5,
                        hit_y - ls * 0.5, ls, ls,
                        light_uv, 1.0, 1.0, 1.0, fa * 0.85,
                    )

        # Visual Mod Overlays (osu!mania HD / FI / FL) over playfield, underneath HUD
        mods_i = int(replay.mods)
        has_hd = (mods_i & (1 << 3)) != 0
        has_fi = (mods_i & (1 << 20)) != 0
        has_fl = (mods_i & (1 << 10)) != 0
        if has_hd or has_fi or has_fl:
            pf_combo, _, _, _ = sim.stats_at(t_map)
            grad_v_uv = atlas.entries["grad_v"]
            grad_flip_uv = UVRect(grad_v_uv.u0, grad_v_uv.v1, grad_v_uv.u1, grad_v_uv.v0, grad_v_uv.aspect)
            if has_hd:
                cov = min(400.0, 160.0 + pf_combo * 0.5) / 768.0
                cov_h = cov * height
                grad_h = min(cov_h * 0.45, 56.0 * scale_y)
                if not eff_upside_down:
                    top_y = hit_y - cov_h
                    n_inst = push_inst(n_inst, pf_x0, top_y, total_pf_w, grad_h, grad_v_uv, 1.0, 1.0, 1.0, 1.0)
                    if cov_h > grad_h:
                        n_inst = push_inst(n_inst, pf_x0, top_y + grad_h, total_pf_w, cov_h - grad_h, white_uv, 0.0, 0.0, 0.0, 1.0)
                else:
                    if cov_h > grad_h:
                        n_inst = push_inst(n_inst, pf_x0, hit_y, total_pf_w, cov_h - grad_h, white_uv, 0.0, 0.0, 0.0, 1.0)
                    n_inst = push_inst(n_inst, pf_x0, hit_y + cov_h - grad_h, total_pf_w, grad_h, grad_flip_uv, 1.0, 1.0, 1.0, 1.0)
            if has_fi:
                cov = min(400.0, 160.0 + pf_combo * 0.5) / 768.0
                cov_h = cov * height
                grad_h = min(cov_h * 0.45, 56.0 * scale_y)
                if not eff_upside_down:
                    if cov_h > grad_h:
                        n_inst = push_inst(n_inst, pf_x0, 0.0, total_pf_w, cov_h - grad_h, white_uv, 0.0, 0.0, 0.0, 1.0)
                    n_inst = push_inst(n_inst, pf_x0, cov_h - grad_h, total_pf_w, grad_h, grad_flip_uv, 1.0, 1.0, 1.0, 1.0)
                else:
                    top_y = float(height) - cov_h
                    n_inst = push_inst(n_inst, pf_x0, top_y, total_pf_w, grad_h, grad_v_uv, 1.0, 1.0, 1.0, 1.0)
                    if cov_h > grad_h:
                        n_inst = push_inst(n_inst, pf_x0, top_y + grad_h, total_pf_w, cov_h - grad_h, white_uv, 0.0, 0.0, 0.0, 1.0)
            if has_fl:
                cs = 0.625 if pf_combo >= 200 else (0.8125 if pf_combo >= 100 else 1.0)
                band_half = 31.25 * cs * scale_y
                grad_h = band_half * 0.70
                mid_y = height * 0.5
                top_c = mid_y - band_half
                bot_c = mid_y + band_half
                if top_c - grad_h > 0.0:
                    n_inst = push_inst(n_inst, 0.0, 0.0, float(width), top_c - grad_h, white_uv, 0.0, 0.0, 0.0, 1.0)
                n_inst = push_inst(n_inst, 0.0, top_c - grad_h, float(width), grad_h, grad_flip_uv, 1.0, 1.0, 1.0, 1.0)
                n_inst = push_inst(n_inst, 0.0, bot_c, float(width), grad_h, grad_v_uv, 1.0, 1.0, 1.0, 1.0)
                if bot_c + grad_h < float(height):
                    n_inst = push_inst(n_inst, 0.0, bot_c + grad_h, float(width), float(height) - (bot_c + grad_h), white_uv, 0.0, 0.0, 0.0, 1.0)

        if n_inst > 0:
            inst_vbo.write(inst_buffer_cpu[:n_inst].tobytes())
            vao.render(moderngl.TRIANGLE_STRIP, instances=n_inst)

    def render_hud_and_intro_pass(video_sec: float, t_map: float) -> None:
        """Render crisp unblurred HUD elements and Animated Intro Card on top of out_fbo."""
        atlas_tex.use(location=0)
        n_inst = 0
        key_mask = sim.key_mask_at(t_map)
        combo, score, acc, last_ev = sim.stats_at(t_map)
        counts, hp_val = sim.extended_stats_at(t_map)

        # Judgement popup (LegacyManiaJudgementPiece: 220ms elastic pop at ScorePosition)
        if last_ev is not None:
            ev_age = t_map - last_ev.time_ms
            if 0.0 <= ev_age < 220.0:
                juv = atlas.entries[f"judge_{last_ev.judgement}"]
                if ev_age < 20.0:
                    t_a = ev_age / 20.0
                    alpha = 1.0 - (1.0 - t_a) * (1.0 - t_a)
                elif ev_age < 180.0:
                    alpha = 1.0
                else:
                    t_a = (ev_age - 180.0) / 40.0
                    alpha = max(0.0, 1.0 - t_a * t_a)
                if last_ev.judgement == "0":
                    t_p = min(1.0, ev_age / 100.0)
                    pop = 1.2 - 0.2 * (1.0 - (1.0 - t_p) * (1.0 - t_p))
                elif ev_age < 40.0:
                    pop = 0.8 + 0.2 * (ev_age / 40.0)
                elif ev_age < 80.0:
                    pop = 0.85 - 0.15 * ((ev_age - 40.0) / 40.0)
                elif ev_age < 180.0:
                    pop = 0.70
                else:
                    t_p = (ev_age - 180.0) / 40.0
                    pop = 0.70 - 0.30 * t_p * t_p
                jw = 168.0 * scale_y * pop
                jh = jw / max(0.2, juv.aspect)
                score_y = layout.score_position * scale_y
                if eff_upside_down:
                    score_y = float(height) - score_y
                n_inst = push_inst(
                    n_inst,
                    pf_x0 + (total_pf_w - jw) * 0.5,
                    score_y - jh * 0.5,
                    jw, jh, juv, 1.0, 1.0, 1.0, alpha,
                )

        # Combo Counter (LegacyManiaComboCounter: 300ms vertical stretch pop at ComboPosition)
        if combo > 0:
            last_combo_t, _ = sim.combo_anim_at(t_map)
            c_age = t_map - last_combo_t
            stretch_y = 1.0
            if 0.0 <= c_age < 300.0:
                t_c = c_age / 300.0
                out_c = 1.0 - (1.0 - t_c) * (1.0 - t_c)
                stretch_y = 1.4 - 0.4 * out_c
            combo_str = str(combo)
            c_scale = 0.72 * scale_y * 0.45
            c_total = sum(glyph_atlas.advances.get(ch, 24.0) * c_scale for ch in combo_str)
            combo_y = layout.combo_position * scale_y
            if eff_upside_down:
                combo_y = float(height) - combo_y
            ch_h = glyph_atlas.line_height * c_scale * stretch_y
            gx = pf_x0 + (total_pf_w - c_total) * 0.5
            gy = combo_y - ch_h * 0.5
            for ch in combo_str:
                if ch not in glyph_atlas.uvs:
                    gx += 24.0 * c_scale
                    continue
                gu0, gu1 = glyph_atlas.uvs[ch]
                gw = glyph_atlas.widths[ch] * c_scale
                guv = UVRect(glyph_uv.u0 + gu0 * g_u_span, glyph_uv.v0, glyph_uv.u0 + gu1 * g_u_span, glyph_uv.v1, 1.0)
                n_inst = push_inst(n_inst, gx, gy, gw, ch_h, guv, 1.0, 1.0, 1.0, 0.96)
                gx += glyph_atlas.advances.get(ch, 24.0) * c_scale

        s_res = height / 1080.0
        prog_all = max(0.0, min(1.0, timed_diff.progress_at(t_map)))

        # 0. Top-Left: Circular Progress Ring + Borderless Map Header (Design F revised)
        ring_sz = 82.0 * s_res
        rx = 28.0 * s_res
        ry = 24.0 * s_res
        rcx = rx + ring_sz * 0.5
        rcy = ry + ring_sz * 0.5
        n_inst = push_inst(n_inst, rx, ry, ring_sz, ring_sz, ring_disc_uv, 1.0, 1.0, 1.0, 1.0)
        arc_r = ring_sz * 0.5 - 3.5 * s_res
        arc_segs = int(round(prog_all * 48.0))
        for si in range(arc_segs):
            ang = -math.pi * 0.5 + (si / 48.0) * (2.0 * math.pi)
            dot = 4.5 * s_res
            n_inst = push_inst(
                n_inst,
                rcx + math.cos(ang) * arc_r - dot * 0.5,
                rcy + math.sin(ang) * arc_r - dot * 0.5,
                dot,
                dot,
                white_uv,
                0.43, 0.91, 0.72, 0.96,
            )
        elap = max(0, int(math.floor((t_map - video_start_map_ms) / 1000.0 / max(1e-4, rate))))
        t_str = f"{elap // 60:02d}:{elap % 60:02d}"
        t_scale = 0.25 * scale_y * 0.45
        t_w = sum(glyph_atlas.advances.get(ch, 16.0) * t_scale for ch in t_str)
        n_inst = push_text(
            n_inst, t_str,
            rcx - t_w * 0.5, rcy - glyph_atlas.line_height * t_scale * 0.5,
            t_scale, 1.0, 1.0, 1.0, 0.96, align_right=False,
        )
        n_inst = push_inst(
            n_inst,
            rx + ring_sz + 18.0 * s_res, ry - 2.0 * s_res,
            header_img.shape[1] * s_res, header_img.shape[0] * s_res,
            header_uv, 1.0, 1.0, 1.0, 1.0,
        )

        # 1. Top-Right: Clean floating comma-formatted Score + emerald Accuracy
        if cfg.show_score_acc:
            rx_tr = width - 34.0 * s_res
            hud_scale = 0.50 * scale_y * 0.45
            n_inst = push_text(
                n_inst, f"{score:,}",
                rx_tr, 20.0 * s_res,
                hud_scale * 1.12, 1.0, 1.0, 1.0, 0.98, align_right=True,
            )
            n_inst = push_text(
                n_inst, f"{acc:.2f}%",
                rx_tr, 78.0 * s_res,
                hud_scale * 0.58, 0.59, 0.96, 0.82, 0.94, align_right=True,
            )

        # 2. HP Bar (slim vertical glowing bar on right side of playfield)
        if cfg.show_hp_bar:
            hp_x = pf_x0 + total_pf_w + 10.0 * scale_y
            hp_h_full = height * 0.62
            hp_y_bot = height * 0.82
            hp_w = 8.0 * scale_y
            n_inst = push_inst(
                n_inst, hp_x, hp_y_bot - hp_h_full, hp_w, hp_h_full,
                white_uv, 0.08, 0.10, 0.16, 0.78,
            )
            fill_h = hp_h_full * max(0.05, min(1.0, hp_val))
            r_hp = 0.95 if hp_val < 0.3 else 0.28
            g_hp = 0.25 if hp_val < 0.3 else 0.84
            b_hp = 0.35 if hp_val < 0.3 else 1.0
            n_inst = push_inst(
                n_inst, hp_x + 1.0, hp_y_bot - fill_h, hp_w - 2.0, fill_h,
                white_uv, r_hp, g_hp, b_hp, 0.95,
            )

        # 3. UR / Hit-Error Bar (osu!stable ScoreMeter = Error design, bottom-center, compact)
        if cfg.show_ur_bar:
            ur_scale = 1.25 * scale_y
            ur_w = 180.0 * ur_scale
            strip_h = 3.2 * ur_scale
            bg_h = strip_h * 4.2
            ur_cx = pf_x0 + total_pf_w * 0.5
            ur_y = height - bg_h * 0.5 - 12.0 * scale_y
            max_err = max(1.0, hw.w50)

            n_inst = push_inst(
                n_inst, ur_cx - ur_w * 0.5 - 6.0 * scale_y, ur_y - bg_h * 0.5,
                ur_w + 12.0 * scale_y, bg_h, white_uv, 0.02, 0.03, 0.06, 0.72,
            )

            zones = [
                (hw.w50, (0.98, 0.18, 0.14, 0.78)),
                (hw.w100, (0.85, 0.68, 0.27, 0.85)),
                (hw.w200, (0.44, 0.98, 0.18, 0.88)),
                (hw.w300, (0.20, 0.80, 1.00, 0.92)),
                (hw.w300g, (0.58, 0.95, 1.00, 0.96)),
            ]
            for win_ms, col_rgba in zones:
                zw = (win_ms / max_err) * ur_w
                n_inst = push_inst(
                    n_inst, ur_cx - zw * 0.5, ur_y - strip_h * 0.5, zw, strip_h,
                    white_uv, col_rgba[0], col_rgba[1], col_rgba[2], col_rgba[3],
                )

            n_inst = push_inst(
                n_inst, ur_cx - 1.0 * scale_y, ur_y - bg_h * 0.46,
                2.0 * scale_y, bg_h * 0.92, white_uv, 1.0, 1.0, 1.0, 0.92,
            )

            ema_err = 0.0
            has_ema = False
            sum_err = 0.0
            sum_sq = 0.0
            ur_count = 0
            tick_colors = {
                "300g": (0.58, 0.95, 1.00),
                "300": (0.20, 0.80, 1.00),
                "200": (0.44, 0.98, 0.18),
                "100": (0.85, 0.68, 0.27),
                "50": (0.98, 0.18, 0.14),
            }
            for ev in sim.recent_hit_events(t_map, window_ms=5000.0, max_items=50):
                if ev.judgement == "0":
                    continue
                age = max(0.0, t_map - ev.time_ms)
                if age < 100.0:
                    t_u = age / 100.0
                    ta = 0.75 * (1.0 - (1.0 - t_u) ** 5)
                else:
                    ta = max(0.0, 1.0 - (age - 100.0) / 4900.0) * 0.75
                norm = max(-1.0, min(1.0, ev.error_ms / max_err))
                tx = ur_cx + norm * (ur_w * 0.5)
                tr, tg, tb = tick_colors.get(ev.judgement, (0.58, 0.95, 1.00))
                tick_w = 2.2 * scale_y
                tick_h = bg_h * 0.82
                n_inst = push_inst(
                    n_inst, tx - tick_w * 0.5, ur_y - tick_h * 0.5, tick_w, tick_h,
                    white_uv, tr, tg, tb, ta,
                )
                if not has_ema:
                    ema_err = ev.error_ms
                    has_ema = True
                else:
                    ema_err = ema_err * 0.9 + ev.error_ms * 0.1
                sum_err += ev.error_ms
                sum_sq += ev.error_ms * ev.error_ms
                ur_count += 1

            if has_ema:
                norm_avg = max(-1.0, min(1.0, ema_err / max_err))
                ax = ur_cx + norm_avg * (ur_w * 0.5)
                n_inst = push_inst(
                    n_inst, ax - 3.5 * scale_y, ur_y - bg_h * 0.5 - 5.0 * scale_y,
                    7.0 * scale_y, 4.0 * scale_y, white_uv, 0.0, 1.0, 1.0, 0.95,
                )

            if ur_count >= 2:
                mean_all = sum_err / float(ur_count)
                variance = max(0.0, sum_sq / float(ur_count) - mean_all * mean_all)
                ur_val = 10.0 * math.sqrt(variance)
                ur_txt_scale = 0.24 * scale_y * 0.45
                n_inst = push_text(
                    n_inst, f"{ur_val:.1f}UR",
                    ur_cx + ur_w * 0.5 + 14.0 * scale_y, ur_y - bg_h * 0.32,
                    ur_txt_scale, 0.82, 0.90, 1.0, 0.88, align_right=False,
                )

        # 4. Judgement Counter (Design B borderless floating list, hugging right of HP bar)
        if cfg.show_judgement_counter:
            jc_w = 180.0 * s_res
            jc_rh = 38.0 * s_res
            jc_x = pf_x0 + total_pf_w + 74.0 * s_res
            if jc_x + jc_w > width - 20.0 * s_res:
                jc_x = width - jc_w - 20.0 * s_res
            jc_y = height * 0.352
            j_labels = ["MARV", "PF", "GRT", "GD", "BAD", "MISS"]
            j_colors = [
                (0.49, 0.91, 1.0),
                (1.0, 0.85, 0.31),
                (0.38, 0.91, 0.52),
                (0.38, 0.66, 1.0),
                (0.81, 0.52, 1.0),
                (1.0, 0.34, 0.38),
            ]
            j_lbl_s = 0.24 * scale_y * 0.45
            j_val_s = 0.28 * scale_y * 0.45
            for idx_j in range(6):
                ry = jc_y + idx_j * jc_rh
                rc, gc, bc = j_colors[idx_j]
                n_inst = push_inst(
                    n_inst, jc_x, ry + 5.0 * s_res,
                    4.0 * s_res, 22.0 * s_res,
                    white_uv, rc, gc, bc, 0.96,
                )
                n_inst = push_text(
                    n_inst, j_labels[idx_j],
                    jc_x + 16.0 * s_res, ry + 4.0 * s_res,
                    j_lbl_s, rc, gc, bc, 0.96, align_right=False,
                )
                n_inst = push_text(
                    n_inst, str(counts[idx_j]),
                    jc_x + jc_w, ry + 2.0 * s_res,
                    j_val_s, 1.0, 1.0, 1.0, 0.98, align_right=True,
                )
            if cfg.show_early_late:
                early_cnt, late_cnt = sim.early_late_at(t_map)
                div_y = jc_y + 6.0 * jc_rh + 4.0 * s_res
                n_inst = push_inst(
                    n_inst, jc_x, div_y,
                    jc_w, 1.0 * s_res,
                    white_uv, 1.0, 1.0, 1.0, 0.25,
                )
                el_s = 0.21 * scale_y * 0.45
                n_inst = push_text(
                    n_inst, f"EARLY {early_cnt}",
                    jc_x, div_y + 10.0 * s_res,
                    el_s, 0.38, 0.65, 0.98, 0.96, align_right=False,
                )
                n_inst = push_text(
                    n_inst, f"LATE {late_cnt}",
                    jc_x + jc_w, div_y + 10.0 * s_res,
                    el_s, 0.98, 0.57, 0.24, 0.96, align_right=True,
                )

        # 5. Bottom-Right: Stacked Player + Standalone PP + Minimal Emerald Key Overlay + KPS
        rx_br = width - 34.0 * s_res
        if cfg.show_key_overlay:
            ko_box = min(26.0 * s_res, (180.0 * s_res) / max(1, k))
            ko_gap = 6.0 * s_res
            ko_total_w = k * ko_box + max(0, k - 1) * ko_gap
            ko_y = height - 82.0 * s_res
            ko_x = rx_br - ko_total_w - 102.0 * s_res
            for col in range(k):
                pressed = (key_mask & (1 << col)) != 0
                kx = ko_x + col * (ko_box + ko_gap)
                if pressed:
                    n_inst = push_inst(n_inst, kx, ko_y, ko_box, ko_box, white_uv, 0.43, 0.91, 0.72, 0.95)
                else:
                    n_inst = push_inst(n_inst, kx, ko_y, ko_box, ko_box, white_uv, 1.0, 1.0, 1.0, 0.16)
            kps = sim.kps_at(t_map, rate=rate)
            kps_scale = 0.24 * scale_y * 0.45
            n_inst = push_text(
                n_inst, f"{kps} KPS",
                rx_br, ko_y + 1.0 * s_res,
                kps_scale, 0.59, 0.96, 0.82, 0.94, align_right=True,
            )

        if cfg.show_pp_counter:
            live_sr = timed_diff.star_rating_at(t_map)
            live_pp = calculate_mania_pp_from_counts(
                live_sr, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], replay.mods,
            )
            n_inst = push_inst(
                n_inst,
                rx_br - player_tag_img.shape[1] * s_res, height - 160.0 * s_res,
                player_tag_img.shape[1] * s_res, player_tag_img.shape[0] * s_res,
                player_tag_uv, 1.0, 1.0, 1.0, 1.0,
            )
            pp_scale = 0.32 * scale_y * 0.45
            n_inst = push_text(
                n_inst, f"{int(round(live_pp))}pp / {int(round(meta.pp_achieved))}pp",
                rx_br, height - 122.0 * s_res,
                pp_scale, 0.43, 0.91, 0.72, 0.98, align_right=True,
            )

        # 5b. Bottom-Left: Clean "current / maxx" Combo (running peak player combo) + 2x Supersampled FastGraph Strain Curve
        peak_combo = max(combo, sim.max_combo_at(t_map))
        c_cur = str(combo)
        c_max = f"/ {peak_combo}x"
        cs_big = 0.48 * scale_y * 0.45
        cs_sm = 0.30 * scale_y * 0.45
        bl_x = 34.0 * s_res
        bl_y = height - 166.0 * s_res
        n_inst = push_text(n_inst, c_cur, bl_x, bl_y, cs_big, 1.0, 1.0, 1.0, 0.98, align_right=False)
        cw_big = sum(glyph_atlas.advances.get(ch, 22.0) * cs_big for ch in c_cur)
        n_inst = push_text(
            n_inst, c_max,
            bl_x + cw_big + 10.0 * s_res, bl_y + 14.0 * s_res,
            cs_sm, 0.80, 0.86, 0.95, 0.88, align_right=False,
        )

        if cfg.show_strain_graph and len(timed_diff_pre.section_strains) > 1:
            sg_w = 560.0 * s_res
            sg_h = 88.0 * s_res
            sg_x = 28.0 * s_res
            sg_y = height - 108.0 * s_res
            su = max(0.0, min(1.0, prog_all))
            if su > 0.001:
                luv = UVRect(
                    fg_played_uv.u0, fg_played_uv.v0,
                    fg_played_uv.u0 + (fg_played_uv.u1 - fg_played_uv.u0) * su, fg_played_uv.v1,
                    fg_played_uv.aspect,
                )
                n_inst = push_inst(n_inst, sg_x, sg_y, sg_w * su, sg_h, luv, 1.0, 1.0, 1.0, 1.0)
            if su < 0.999:
                ruv = UVRect(
                    fg_unplayed_uv.u0 + (fg_unplayed_uv.u1 - fg_unplayed_uv.u0) * su, fg_unplayed_uv.v0,
                    fg_unplayed_uv.u1, fg_unplayed_uv.v1,
                    fg_unplayed_uv.aspect,
                )
                n_inst = push_inst(n_inst, sg_x + sg_w * su, sg_y, sg_w * (1.0 - su), sg_h, ruv, 1.0, 1.0, 1.0, 1.0)
            n_inst = push_inst(
                n_inst, sg_x + su * sg_w - 1.0 * s_res, sg_y + 8.0 * s_res,
                2.0 * s_res, sg_h - 14.0 * s_res,
                white_uv, 1.0, 1.0, 1.0, 0.88,
            )

        # 6. Animated Video Intro Overlay (0.0s - intro_duration)
        if cfg.intro_duration > 0.0:
            intro_vis, slide_norm, intro_alpha = intro_animation_state(video_sec, cfg.intro_duration)
            if intro_vis and intro_alpha > 0.01:
                iw = intro_img.shape[1] * (height / 1080.0)
                ih = intro_img.shape[0] * (height / 1080.0)
                ix = 42.0 * (width / 1920.0) - slide_norm * 260.0
                iy = height - ih - 42.0 * (height / 1080.0)
                n_inst = push_inst(
                    n_inst, ix, iy, iw, ih, intro_uv,
                    1.0, 1.0, 1.0, intro_alpha,
                )

        # 7. osu!lazer-style Ending Results Screen
        if cfg.ending_duration > 0.0 and t_map >= bm.last_object_time + 1000.0:
            evis, dim_a, card_a, slide_y, sc = ending_animation_state(
                video_sec, total_video_sec - cfg.ending_duration, cfg.ending_duration
            )
            if evis and card_a > 0.01:
                n_inst = push_inst(n_inst, 0.0, 0.0, float(width), float(height), white_uv, 0.03, 0.04, 0.07, dim_a)
                s_res = height / 1080.0
                ew = ending_img.shape[1] * s_res * sc
                eh = ending_img.shape[0] * s_res * sc
                ex = (width - ew) * 0.5
                ey = (height - eh) * 0.5 + slide_y * s_res
                n_inst = push_inst(n_inst, ex, ey, ew, eh, ending_uv, 1.0, 1.0, 1.0, card_a)

        if n_inst > 0:
            inst_vbo.write(inst_buffer_cpu[:n_inst].tobytes())
            vao.render(moderngl.TRIANGLE_STRIP, instances=n_inst)

    t_render_start = time.perf_counter()
    print(f"STAGE rendering total_frames={total_frames}", flush=True)

    dt_frame_sec = 1.0 / float(fps)
    shutter_sec = dt_frame_sec * cfg.mb_intensity
    sub_weight = 1.0 / float(cfg.mb_samples) if mb_active else 1.0
    sub_blit_inst = np.array(
        [[0.0, 0.0, float(width), float(height), 0.0, 0.0, 1.0, 1.0, sub_weight, sub_weight, sub_weight, sub_weight]],
        dtype=np.float32,
    )
    final_blit_inst = np.array(
        [[0.0, 0.0, float(width), float(height), 0.0, 0.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0]],
        dtype=np.float32,
    )

    try:
        for frame_idx in range(total_frames):
            if pipe_errors:
                raise pipe_errors[0]

            video_sec = frame_idx / float(fps)
            t_map = video_start_map_ms + video_sec * 1000.0 * rate

            if mb_active and sub_fbo is not None and accum_fbo is not None and sub_tex is not None and accum_tex is not None:
                # 1. Clear GL_RGBA16F accumulation FBO
                accum_fbo.use()
                ctx.clear(0.0, 0.0, 0.0, 0.0)

                # 2. Render N sub-frames of playfield/notes only & accumulate in 16-bit float
                for s in range(cfg.mb_samples):
                    frac = s / float(cfg.mb_samples - 1)
                    sample_sec = video_sec - shutter_sec * (1.0 - frac)
                    t_map_sub = video_start_map_ms + sample_sec * 1000.0 * rate

                    sub_fbo.use()
                    ctx.blend_func = (moderngl.SRC_ALPHA, moderngl.ONE_MINUS_SRC_ALPHA)
                    render_playfield_pass(t_map_sub)

                    accum_fbo.use()
                    ctx.blend_func = (moderngl.ONE, moderngl.ONE)
                    sub_tex.use(location=0)
                    inst_vbo.write(sub_blit_inst.tobytes())
                    vao.render(moderngl.TRIANGLE_STRIP, instances=1)

                # 3. Blit blurred playfield to out_fbo
                out_fbo.use()
                ctx.disable(moderngl.BLEND)
                accum_tex.use(location=0)
                inst_vbo.write(final_blit_inst.tobytes())
                vao.render(moderngl.TRIANGLE_STRIP, instances=1)

                # 4. Composite crisp HUD + Intro Card on top
                ctx.enable(moderngl.BLEND)
                ctx.blend_func = (moderngl.SRC_ALPHA, moderngl.ONE_MINUS_SRC_ALPHA)
                render_hud_and_intro_pass(video_sec, t_map)
            else:
                out_fbo.use()
                ctx.blend_func = (moderngl.SRC_ALPHA, moderngl.ONE_MINUS_SRC_ALPHA)
                render_playfield_pass(t_map)
                render_hud_and_intro_pass(video_sec, t_map)

            # Strictly 1x readback per output frame
            buf = pbo_pool.get()
            out_fbo.read_into(buf, components=4)
            write_queue.put(buf)

            done_frames = frame_idx + 1
            if done_frames % 15 == 0 or done_frames == total_frames:
                el = max(1e-6, time.perf_counter() - t_render_start)
                cur_fps = done_frames / el
                eta = max(0.0, (total_frames - done_frames) / max(1e-6, cur_fps))
                print(
                    f"PROGRESS frame={done_frames}/{total_frames} fps={cur_fps:.2f} elapsed={el:.2f} eta={eta:.2f}",
                    flush=True,
                )

        write_queue.put(None)
        writer_thread.join()
        if pipe_errors:
            raise pipe_errors[0]
    finally:
        if ff_proc.stdin and not ff_proc.stdin.closed:
            try:
                ff_proc.stdin.close()
            except Exception:
                pass
        ret = ff_proc.wait()
        stderr_txt = ff_proc.stderr.read().decode("utf-8", errors="replace") if ff_proc.stderr else ""
        if temp_audio_file is not None and temp_audio_file.exists():
            try:
                temp_audio_file.unlink()
            except Exception:
                pass
        ctx.release()
        if ret != 0:
            raise RuntimeError(f"FFmpeg failed (code {ret}): {stderr_txt}")

    elapsed = max(1e-6, time.perf_counter() - t_render_start)
    return RenderStats(
        total_frames=total_frames,
        render_time_sec=elapsed,
        avg_fps=total_frames / elapsed,
    )
