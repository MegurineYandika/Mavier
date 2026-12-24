from __future__ import annotations

import argparse
import sys
import time
from pathlib import Path

from mania_renderer.audio import build_mixed_pcm
from mania_renderer.beatmap import parse_osu
from mania_renderer.config import RenderConfig, parse_time_spec
from mania_renderer.osuapi import fetch_player_profile, resolve_metadata_and_pp
from mania_renderer.renderer import render_video
from mania_renderer.replay import Mods, parse_osr
from mania_renderer.simulation import simulate_replay
from mania_renderer.skin import load_skin


def _add_bool_flag(parser: argparse.ArgumentParser, name: str, help_text: str) -> None:
    """Add --flag and --no-flag with default=None so CLI overrides JSON config cleanly (Python 3.10)."""
    dest = name.replace("-", "_")
    parser.add_argument(f"--{name}", dest=dest, action="store_true", default=None, help=help_text)
    parser.add_argument(f"--no-{name}", dest=dest, action="store_false", default=None, help=f"Disable --{name}")


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description="osu!mania Replay Renderer (Python + ModernGL)")
    p.add_argument("--config", default="", help="Path to JSON render profile config")
    p.add_argument("--map", required=True, help="Path to .osu beatmap file")
    p.add_argument("--replay", required=True, help="Path to .osr replay file")
    p.add_argument("--skin", default="", help="Path to skin directory or .osk archive (optional)")
    p.add_argument("--out", required=True, help="Output .mp4 video path")

    # Video & Encoding (default=None -> CLI > JSON config > RenderConfig default)
    p.add_argument("--width", type=int, default=None, help="Output video width")
    p.add_argument("--height", type=int, default=None, help="Output video height")
    p.add_argument("--fps", type=int, default=None, help="Output video FPS")
    p.add_argument("--codec", default=None, choices=["h264_nvenc", "hevc_nvenc", "av1_nvenc"], help="NVENC codec")
    p.add_argument("--rc", default=None, choices=["vbr", "cqp"], help="Rate control mode")
    p.add_argument("--bitrate", default=None, help="Target video bitrate (e.g. 16M)")
    p.add_argument("--maxrate", default=None, help="Max video bitrate (e.g. 24M)")
    p.add_argument("--cq", type=int, default=None, help="Constant quality / QP (12-35)")
    p.add_argument("--audio-bitrate", dest="audio_bitrate", default=None, help="Audio bitrate (e.g. 192k, 320k)")

    # GPU Sub-Frame Motion Blur
    _add_bool_flag(p, "mb-enabled", "Enable GPU GL_RGBA16F sub-frame motion blur")
    p.add_argument("--mb-samples", dest="mb_samples", type=int, default=None, help="Motion blur sub-frame samples (2-32)")
    p.add_argument("--mb-intensity", dest="mb_intensity", type=float, default=None, help="Motion blur intensity (0.05-1.0)")

    # Playfield & Skin Overrides
    p.add_argument("--scroll-speed", dest="scroll_speed", type=float, default=None, help="osu!mania scroll speed (1-40)")
    p.add_argument("--bg-dim", dest="bg_dim", type=float, default=None, help="Background dim (0.0-1.0)")
    p.add_argument("--lane-opacity", dest="lane_opacity", type=float, default=None, help="Lane background opacity (0.0-1.0)")
    p.add_argument("--col-width-override", dest="col_width_override", type=int, default=None, help="Override column width (0 = skin.ini)")
    p.add_argument("--hit-pos-override", dest="hit_pos_override", type=int, default=None, help="Override hit position (0 = skin.ini)")
    p.add_argument("--playfield-x-offset", dest="playfield_x_offset", type=int, default=None, help="Horizontal playfield offset in px")
    _add_bool_flag(p, "upside-down", "Enable upside-down (upscroll) mode")
    _add_bool_flag(p, "hit-lighting", "Enable hit lighting effect on note hits")
    _add_bool_flag(p, "lazer-windows", "Use osu!lazer hit windows instead of Classic/osu!stable")

    # Modular HUD & Intro
    p.add_argument("--intro-duration", dest="intro_duration", type=float, default=None, help="Intro card duration in seconds (0 = off)")
    p.add_argument("--ending-duration", dest="ending_duration", type=float, default=None, help="Ending results screen duration in seconds (0 = off)")
    p.add_argument("--ending-design", dest="ending_design", default=None, help="Dual ending screen preset (n0=off, n1..n12)")
    _add_bool_flag(p, "show-ur-bar", "Show hit-error UR bar")
    _add_bool_flag(p, "show-judgement-counter", "Show judgement counter panel")
    _add_bool_flag(p, "show-early-late", "Show Early/Late counter (100/50 hits)")
    _add_bool_flag(p, "show-key-overlay", "Show key overlay & KPS")
    _add_bool_flag(p, "show-hp-bar", "Show HP bar")
    _add_bool_flag(p, "show-score-acc", "Show score & accuracy HUD")
    _add_bool_flag(p, "show-pp-counter", "Show live in-game PP & Star Rating counter")
    _add_bool_flag(p, "show-strain-graph", "Show live strain difficulty graph")

    # Execution options
    p.add_argument("--start-seconds", dest="start_seconds", default=None, help="Section start time (seconds or MM:SS)")
    p.add_argument("--end-seconds", dest="end_seconds", default=None, help="Section end time (seconds or MM:SS)")
    p.add_argument("--score-mode", dest="score_mode", default=None, choices=["auto", "v1", "v2", "lazer"], help="Scoring mode override")
    p.add_argument("--max-seconds", type=float, default=0.0, help="Optional cap on rendered video duration (0 = full map)")
    p.add_argument("--offline", action="store_true", help="Skip osu!api v2 network lookup")
    p.add_argument("--no-audio", action="store_true", help="Disable audio mixing/encoding")
    return p


def _resolve_config(args: argparse.Namespace) -> RenderConfig:
    cfg = RenderConfig.from_json_file(args.config) if args.config else RenderConfig()
    overrides = {k: getattr(args, k, None) for k in cfg.to_dict().keys()}
    if overrides.get("start_seconds") is not None:
        overrides["start_seconds"] = parse_time_spec(overrides["start_seconds"])
    if overrides.get("end_seconds") is not None:
        overrides["end_seconds"] = parse_time_spec(overrides["end_seconds"])
    cfg.apply_dict(overrides)
    cfg.clamp()
    return cfg


def main() -> int:
    t_total_start = time.perf_counter()
    args = build_parser().parse_args()
    cfg = _resolve_config(args)

    t_init_start = time.perf_counter()
    bm = parse_osu(args.map, scroll_speed=cfg.scroll_speed)
    replay = parse_osr(args.replay, key_count=bm.key_count)

    repo_root = Path(__file__).resolve().parents[1]
    assets_dir = repo_root / "assets"

    meta = resolve_metadata_and_pp(bm, replay, offline=args.offline, env_root=repo_root)
    prof = fetch_player_profile(replay.player_name, offline=args.offline, env_root=repo_root, fetch_images=True)
    if prof.from_api:
        print(
            f"[osuapi] P1={prof.username} global_rank=#{prof.global_rank} "
            f"country={prof.country_code}(#{prof.country_rank}) profile_pp={prof.profile_pp:.0f}"
        )
    sim = simulate_replay(bm, replay, lazer_windows=cfg.lazer_windows, score_mode=cfg.score_mode)
    print(
        f"[score-check] mode={sim.score_mode} sim_score={sim.final_score} "
        f"osr_score={replay.total_score} diff={sim.final_score - replay.total_score:+d} "
        f"sim_acc={sim.final_acc:.2f}%"
    )

    rate = replay.mods.rate_multiplier()
    preserve_pitch = (replay.mods & (Mods.NIGHTCORE | Mods.DAYCORE)) == 0

    full_start_map_ms = min(-1500.0, bm.first_object_time - 2000.0)
    full_end_map_ms = bm.last_object_time + 2200.0
    video_start_map_ms = full_start_map_ms + cfg.start_seconds * 1000.0 * rate
    video_end_map_ms = full_end_map_ms
    if cfg.end_seconds > cfg.start_seconds:
        video_end_map_ms = min(full_end_map_ms, full_start_map_ms + cfg.end_seconds * 1000.0 * rate)
    total_video_sec = max(1.0, ((video_end_map_ms - video_start_map_ms) / rate) / 1000.0)
    if cfg.ending_duration > 0.0 and video_end_map_ms >= bm.last_object_time + 1000.0:
        total_video_sec += cfg.ending_duration
    if args.max_seconds > 0.0:
        total_video_sec = min(total_video_sec, args.max_seconds)

    font_reg = assets_dir / "NotoSansCJKjp-Bold.otf"
    skin = load_skin(args.skin or None, bm.key_count, font_path=font_reg if font_reg.exists() else None)

    if args.no_audio:
        import numpy as np
        mixed_pcm = np.zeros((0, 2), dtype=np.float32)
    else:
        mixed_pcm = build_mixed_pcm(
            bm=bm,
            audio_events=sim.audio_events,
            video_start_map_ms=video_start_map_ms,
            total_video_sec=total_video_sec,
            rate=rate,
            preserve_pitch=preserve_pitch,
            skin_path=args.skin or None,
        )

    init_sec = time.perf_counter() - t_init_start

    stats = render_video(
        bm=bm,
        replay=replay,
        meta=meta,
        skin=skin,
        sim=sim,
        mixed_pcm=mixed_pcm,
        out_path=args.out,
        cfg=cfg,
        video_start_map_ms=video_start_map_ms,
        total_video_sec=total_video_sec,
        assets_dir=assets_dir,
        no_audio=args.no_audio,
        player_profile=prof,
    )

    total_sec = time.perf_counter() - t_total_start
    print(
        f"[py-engine] Map={meta.artist_unicode} - {meta.title_unicode} [{meta.version}] "
        f"| {bm.key_count}K | SR={meta.star_rating:.2f} | PP={meta.pp_achieved:.2f} "
        f"| Mods={','.join(meta.mod_badges) or 'NM'} | {cfg.width}x{cfg.height}@{cfg.fps} {cfg.codec}"
        + (f" MB({cfg.mb_samples}x@{cfg.mb_intensity:.2f})" if cfg.mb_enabled else "")
    )
    print(f"METRIC init_sec={init_sec:.4f}")
    print(f"METRIC render_sec={stats.render_time_sec:.4f}")
    print(f"METRIC total_sec={total_sec:.4f}")
    print(f"METRIC frames={stats.total_frames}")
    print(f"METRIC avg_fps={stats.avg_fps:.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
