from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Dict, List, Optional

import psutil


@dataclass
class EngineResult:
    name: str
    init_sec: float
    render_sec: float
    wall_sec: float
    peak_ram_mb: float
    avg_fps: float
    frames: int
    output_path: Path
    summary_line: str


def _parse_metrics(stdout: str) -> Dict[str, str]:
    metrics: Dict[str, str] = {}
    for line in stdout.splitlines():
        m = re.match(r"^METRIC\s+(\w+)=(.+)$", line.strip())
        if m:
            metrics[m.group(1)] = m.group(2).strip()
    return metrics


def _ensure_go_binary(repo_root: Path) -> Path:
    go_dir = repo_root / "go-engine"
    exe = go_dir / "go-engine.exe"
    if exe.exists():
        return exe
    print("[benchmark] Building go-engine.exe ...")
    env = os.environ.copy()
    env["CGO_ENABLED"] = "1"
    subprocess.run(["go", "build", "-o", str(exe), "."], cwd=str(go_dir), env=env, check=True)
    return exe


def _run_with_ram_monitor(cmd: List[str], cwd: Path) -> tuple[int, str, str, float, float]:
    t0 = time.perf_counter()
    proc = subprocess.Popen(
        cmd,
        cwd=str(cwd),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    peak_bytes = 0
    ps_proc = psutil.Process(proc.pid)

    while proc.poll() is None:
        try:
            rss = ps_proc.memory_info().rss
            for child in ps_proc.children(recursive=True):
                try:
                    rss += child.memory_info().rss
                except (psutil.NoSuchProcess, psutil.AccessDenied):
                    pass
            if rss > peak_bytes:
                peak_bytes = rss
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass
        time.sleep(0.015)

    wall_sec = time.perf_counter() - t0
    stdout, stderr = proc.communicate()
    return proc.returncode, stdout, stderr, wall_sec, peak_bytes / (1024.0 * 1024.0)


def run_engine(
    name: str,
    cmd: List[str],
    cwd: Path,
    out_path: Path,
) -> EngineResult:
    print(f"\n=== Running {name} ===")
    rc, stdout, stderr, wall_sec, peak_mb = _run_with_ram_monitor(cmd, cwd)
    if stdout:
        print(stdout.strip())
    if rc != 0:
        raise RuntimeError(f"{name} failed (exit {rc}):\n{stderr}")

    metrics = _parse_metrics(stdout)
    summary = next((ln for ln in stdout.splitlines() if ln.startswith("[")), "")
    return EngineResult(
        name=name,
        init_sec=float(metrics.get("init_sec", "0")),
        render_sec=float(metrics.get("render_sec", "0")),
        wall_sec=wall_sec,
        peak_ram_mb=peak_mb,
        avg_fps=float(metrics.get("avg_fps", "0")),
        frames=int(float(metrics.get("frames", "0"))),
        output_path=out_path,
        summary_line=summary,
    )


def print_comparison_table(results: List[EngineResult]) -> None:
    headers = [
        "Engine",
        "Init (s)",
        "Render (s)",
        "Total Wall (s)",
        "Peak RAM (MB)",
        "Avg FPS",
    ]
    rows = [
        [
            r.name,
            f"{r.init_sec:.3f}",
            f"{r.render_sec:.3f}",
            f"{r.wall_sec:.3f}",
            f"{r.peak_ram_mb:.1f}",
            f"{r.avg_fps:.2f}",
        ]
        for r in results
    ]

    widths = [max(len(headers[i]), *(len(row[i]) for row in rows)) for i in range(len(headers))]
    sep = "+-" + "-+-".join("-" * w for w in widths) + "-+"
    fmt_row = lambda vals: "| " + " | ".join(v.ljust(widths[i]) if i == 0 else v.rjust(widths[i]) for i, v in enumerate(vals)) + " |"

    print("\n" + "=" * len(sep))
    print("OSU!MANIA REPLAY RENDERER BENCHMARK (GO vs PYTHON vs MERCURYC)")
    print("=" * len(sep))
    print(sep)
    print(fmt_row(headers))
    print(sep)
    for row in rows:
        print(fmt_row(row))
    print(sep)

    if len(results) == 2:
        go_r, py_r = results[0], results[1]
        if go_r.wall_sec > 0 and py_r.wall_sec > 0:
            speedup = py_r.wall_sec / go_r.wall_sec
            fps_ratio = go_r.avg_fps / max(1e-6, py_r.avg_fps)
            print(f"Speedup (Wall-Clock): Go is {speedup:.2f}x vs Python | Render FPS Ratio: {fps_ratio:.2f}x")


def main() -> int:
    parser = argparse.ArgumentParser(description="Benchmark Go vs Python osu!mania Replay Renderers")
    parser.add_argument("--map", required=True, help="Path to .osu beatmap file")
    parser.add_argument("--replay", required=True, help="Path to .osr replay file")
    parser.add_argument("--skin", default="", help="Path to skin directory or .osk archive (optional)")
    parser.add_argument("--out-dir", default="output", help="Directory for output benchmark MP4 files")
    parser.add_argument("--width", type=int, default=1920)
    parser.add_argument("--height", type=int, default=1080)
    parser.add_argument("--fps", type=int, default=60)
    parser.add_argument("--scroll-speed", type=float, default=24.0)
    parser.add_argument("--max-seconds", type=float, default=0.0)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--no-audio", action="store_true")
    args = parser.parse_args()

    repo_root = Path(__file__).resolve().parent
    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    go_exe = _ensure_go_binary(repo_root)
    py_exe = repo_root / "py-engine" / ".venv" / "Scripts" / "python.exe"
    if not py_exe.exists():
        py_exe = Path(sys.executable)
    py_main = repo_root / "py-engine" / "main.py"

    common_flags: List[str] = [
        "--map", str(Path(args.map).resolve()),
        "--replay", str(Path(args.replay).resolve()),
        "--width", str(args.width),
        "--height", str(args.height),
        "--fps", str(args.fps),
        "--scroll-speed", str(args.scroll_speed),
    ]
    if args.skin:
        common_flags.extend(["--skin", str(Path(args.skin).resolve())])
    if args.max_seconds > 0:
        common_flags.extend(["--max-seconds", str(args.max_seconds)])
    if args.offline:
        common_flags.append("--offline")
    if args.no_audio:
        common_flags.append("--no-audio")

    go_out = out_dir / "render_go.mp4"
    py_out = out_dir / "render_py.mp4"
    mc_out = out_dir / "render_mercuryc.mp4"

    results: List[EngineResult] = [
        run_engine("go-engine", [str(go_exe), *common_flags, "--out", str(go_out)], repo_root, go_out),
        run_engine("py-engine", [str(py_exe), str(py_main), *common_flags, "--out", str(py_out)], repo_root, py_out),
    ]
    mc_exe = repo_root / "mercuryc-engine" / "mercuryc-engine.exe"
    if mc_exe.is_file():
        results.append(run_engine("mercuryc-engine (CUDA+NV12)", [str(mc_exe), *common_flags, "--out", str(mc_out)], repo_root, mc_out))

    print_comparison_table(results)
    return 0


if __name__ == "__main__":
    sys.exit(main())
