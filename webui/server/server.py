from __future__ import annotations

import asyncio
import json
import os
import subprocess
import sys
import tempfile
import time
import urllib.request
import uuid
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Dict, List, Optional, Set

import psutil
from fastapi import FastAPI, HTTPException, Request, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel

REPO_ROOT = Path(__file__).resolve().parents[2]
PY_ENGINE_DIR = REPO_ROOT / "py-engine"
if str(PY_ENGINE_DIR) not in sys.path:
    sys.path.insert(0, str(PY_ENGINE_DIR))

from mania_renderer.config import RenderConfig, parse_time_spec  # noqa: E402
from mania_renderer.inspector import (  # noqa: E402
    DEFAULT_OSU_DIR,
    inspect_inputs,
    kill_process_tree,
    list_presets,
    list_skins,
    parse_metric_line,
    parse_progress_line,
    parse_stage_line,
    resolve_osu_root,
    save_preset,
)

app = FastAPI(title="Mavier WebUI Bridge", version="1.0.0")
app.add_middleware(
    CORSMiddleware,
    allow_origins=["*"],
    allow_credentials=True,
    allow_methods=["*"],
    allow_headers=["*"],
)


class InspectRequest(BaseModel):
    replay_path: str = ""
    map_path: str = ""
    songs_dir: str = ""
    offline: bool = False


class BrowseRequest(BaseModel):
    kind: str = "replay"  # replay | map | skin_file | skin_dir | skins_dir | songs_dir | out
    initial_dir: str = ""


class ListSkinsRequest(BaseModel):
    skins_dir: str = ""


class OsuDirRequest(BaseModel):
    osu_dir: str = ""


class SavePresetRequest(BaseModel):
    name: str
    config: Dict[str, Any]


class RenderRequest(BaseModel):
    engine: str = "go"  # go | py | mercuryc | both
    map_path: str
    replay_path: str
    skin_path: str = ""
    out_path: str = ""
    # Dual Mode (P1 vs P2 Comparison) & Section Renders
    dual_mode: bool = False
    replay2_path: str = ""
    skin2_path: str = ""
    start_seconds: str = ""
    end_seconds: str = ""
    score_mode: str = "auto"
    # Video & Encoding
    width: int = 1920
    height: int = 1080
    fps: int = 60
    codec: str = "h264_nvenc"
    rc: str = "cqp"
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
    bg_dim: float = 0.72
    lane_opacity: float = 0.88
    col_width_override: int = 0
    hit_pos_override: int = 0
    playfield_x_offset: int = 0
    upside_down: bool = False
    hit_lighting: bool = False
    lazer_windows: bool = False
    # Modular HUD & Intro Toggles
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
    # Runtime
    max_seconds: float = 0.0
    offline: bool = False
    no_audio: bool = False


@dataclass
class RenderJob:
    job_id: str
    status: str = "queued"  # queued | running | completed | cancelled | failed
    stage: str = "Queued"
    cancelled: bool = False
    active_pid: Optional[int] = None
    outputs: Dict[str, str] = field(default_factory=dict)
    primary_output: str = ""
    results: List[Dict[str, Any]] = field(default_factory=list)
    events: List[Dict[str, Any]] = field(default_factory=list)
    subscribers: Set[asyncio.Queue] = field(default_factory=set)
    error: str = ""

    def emit(self, event: Dict[str, Any]) -> None:
        self.events.append(event)
        if len(self.events) > 2000:
            self.events = self.events[-1500:]
        for q in list(self.subscribers):
            try:
                q.put_nowait(event)
            except asyncio.QueueFull:
                pass


JOBS: Dict[str, RenderJob] = {}


def _open_native_dialog(kind: str, initial_dir: str) -> str:
    import tkinter as tk
    from tkinter import filedialog

    root = tk.Tk()
    root.withdraw()
    try:
        root.attributes("-topmost", True)
    except Exception:
        pass
    init_d = initial_dir if initial_dir and os.path.isdir(initial_dir) else str(REPO_ROOT)

    path = ""
    try:
        if kind == "replay":
            path = filedialog.askopenfilename(
                title="Select osu! Replay (.osr)",
                initialdir=init_d,
                filetypes=[("osu! Replay", "*.osr"), ("All Files", "*.*")],
            )
        elif kind == "map":
            path = filedialog.askopenfilename(
                title="Select osu! Beatmap (.osu)",
                initialdir=init_d,
                filetypes=[("osu! Beatmap", "*.osu"), ("All Files", "*.*")],
            )
        elif kind == "skin_file":
            path = filedialog.askopenfilename(
                title="Select osu! Skin Archive (.osk)",
                initialdir=init_d,
                filetypes=[("osu! Skin Archive", "*.osk *.zip"), ("All Files", "*.*")],
            )
        elif kind == "skin_dir":
            path = filedialog.askdirectory(title="Select osu! Skin Folder", initialdir=init_d)
        elif kind == "osu_dir":
            path = filedialog.askdirectory(title="Select osu! Root Directory", initialdir=init_d or DEFAULT_OSU_DIR)
        elif kind == "skins_dir":
            path = filedialog.askdirectory(title="Select osu! Skins Directory", initialdir=init_d)
        elif kind == "songs_dir":
            path = filedialog.askdirectory(title="Select osu! Songs Directory", initialdir=init_d)
        elif kind == "out":
            path = filedialog.asksaveasfilename(
                title="Save Output Video (.mp4)",
                initialdir=init_d,
                defaultextension=".mp4",
                filetypes=[("MP4 Video", "*.mp4")],
            )
    finally:
        root.destroy()
    return path or ""


def _build_engine_cmd(req: RenderRequest, engine_key: str, out_path: str, cfg_path: str) -> List[str]:
    common = [
        "--config", cfg_path,
        "--map", req.map_path,
        "--replay", req.replay_path,
        "--out", out_path,
    ]
    if req.skin_path:
        common.extend(["--skin", req.skin_path])
    if req.dual_mode and req.replay2_path.strip() and engine_key in ("go", "mercuryc"):
        common.extend(["--replay2", req.replay2_path.strip()])
        if req.skin2_path.strip():
            common.extend(["--skin2", req.skin2_path.strip()])
    if req.start_seconds.strip():
        common.extend(["--start-seconds", req.start_seconds.strip()])
    if req.end_seconds.strip():
        common.extend(["--end-seconds", req.end_seconds.strip()])
    if req.score_mode and req.score_mode != "auto":
        common.extend(["--score-mode", req.score_mode])
    if req.max_seconds > 0:
        common.extend(["--max-seconds", f"{req.max_seconds:.1f}"])
    if req.offline:
        common.append("--offline")
    if req.no_audio:
        common.append("--no-audio")

    if engine_key == "go":
        return [str(REPO_ROOT / "go-engine" / "go-engine.exe"), *common]
    if engine_key == "mercuryc":
        return [str(REPO_ROOT / "mercuryc-engine" / "mercuryc-engine.exe"), *common]
    py_exe = REPO_ROOT / "py-engine" / ".venv" / "Scripts" / "python.exe"
    if not py_exe.exists():
        py_exe = Path(sys.executable)
    return [str(py_exe), str(REPO_ROOT / "py-engine" / "main.py"), *common]


def _write_temp_config(req: RenderRequest) -> str:
    cfg = RenderConfig()
    data = req.dict()
    data["start_seconds"] = parse_time_spec(data.get("start_seconds"))
    data["end_seconds"] = parse_time_spec(data.get("end_seconds"))
    cfg.apply_dict(data)
    cfg.clamp()
    tmp = tempfile.NamedTemporaryFile(
        mode="w", suffix=".json", prefix="mavier_web_cfg_", delete=False, encoding="utf-8"
    )
    json.dump(cfg.to_dict(), tmp, indent=2)
    tmp.close()
    return tmp.name


def _run_job_sync(job: RenderJob, req: RenderRequest, loop: asyncio.AbstractEventLoop) -> None:
    def emit_ts(ev: Dict[str, Any]) -> None:
        loop.call_soon_threadsafe(job.emit, ev)

    out_base = req.out_path.strip() or str(REPO_ROOT / "output" / f"render_{job.job_id[:8]}.mp4")
    out_obj = Path(out_base)
    out_obj.parent.mkdir(parents=True, exist_ok=True)

    cfg_path = _write_temp_config(req)
    try:
        _execute_job_tasks(job, req, out_base, out_obj, cfg_path, emit_ts)
    finally:
        try:
            if os.path.isfile(cfg_path):
                os.remove(cfg_path)
        except Exception:
            pass


def _execute_job_tasks(
    job: RenderJob,
    req: RenderRequest,
    out_base: str,
    out_obj: Path,
    cfg_path: str,
    emit_ts: Any,
) -> None:
    tasks: List[Dict[str, Any]] = []
    if req.engine == "both":
        go_out = str(out_obj.with_name(out_obj.stem + "_go.mp4"))
        py_out = str(out_obj.with_name(out_obj.stem + "_py.mp4"))
        mc_out = str(out_obj.with_name(out_obj.stem + "_mercuryc.mp4"))
        tasks.append({"key": "go", "name": "Go Engine", "cmd": _build_engine_cmd(req, "go", go_out, cfg_path), "out": go_out})
        tasks.append({"key": "py", "name": "Python Engine", "cmd": _build_engine_cmd(req, "py", py_out, cfg_path), "out": py_out})
        if (REPO_ROOT / "mercuryc-engine" / "mercuryc-engine.exe").is_file():
            tasks.append({"key": "mercuryc", "name": "MercuryC Engine", "cmd": _build_engine_cmd(req, "mercuryc", mc_out, cfg_path), "out": mc_out})
    elif req.engine == "go":
        tasks.append({"key": "go", "name": "Go Engine", "cmd": _build_engine_cmd(req, "go", out_base, cfg_path), "out": out_base})
    elif req.engine == "mercuryc":
        tasks.append({"key": "mercuryc", "name": "MercuryC Engine", "cmd": _build_engine_cmd(req, "mercuryc", out_base, cfg_path), "out": out_base})
    else:
        tasks.append({"key": "py", "name": "Python Engine", "cmd": _build_engine_cmd(req, "py", out_base, cfg_path), "out": out_base})

    job.status = "running"
    creationflags = getattr(subprocess, "CREATE_NO_WINDOW", 0)

    for idx, t in enumerate(tasks):
        if job.cancelled:
            job.status = "cancelled"
            emit_ts({"type": "cancelled", "message": "Render cancelled by user."})
            return

        label = t["name"]
        cmd = t["cmd"]
        out_path = t["out"]
        if not job.primary_output:
            job.primary_output = out_path

        stage_txt = f"[{idx + 1}/{len(tasks)}] {label}: Initializing..."
        job.stage = stage_txt
        emit_ts({"type": "stage", "stage": stage_txt, "engine": t["key"], "engine_name": label})
        emit_ts({"type": "log", "line": f"=== Starting {label} ==="})
        emit_ts({"type": "log", "line": "CMD: " + " ".join(cmd)})

        t0 = time.perf_counter()
        peak_rss = 0
        metrics: Dict[str, str] = {}

        try:
            proc = subprocess.Popen(
                cmd,
                cwd=str(REPO_ROOT),
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                encoding="utf-8",
                errors="replace",
                bufsize=1,
                creationflags=creationflags,
            )
        except Exception as exc:
            job.status = "failed"
            job.error = f"Failed to launch {label}: {exc}"
            emit_ts({"type": "error", "message": job.error})
            return

        job.active_pid = proc.pid
        ps_proc: Optional[psutil.Process] = None
        try:
            ps_proc = psutil.Process(proc.pid)
        except psutil.Error:
            ps_proc = None

        assert proc.stdout is not None
        for raw_line in proc.stdout:
            line = raw_line.rstrip("\r\n")
            if not line:
                continue

            if ps_proc is not None:
                try:
                    rss = ps_proc.memory_info().rss
                    for ch in ps_proc.children(recursive=True):
                        try:
                            rss += ch.memory_info().rss
                        except (psutil.NoSuchProcess, psutil.AccessDenied):
                            pass
                    if rss > peak_rss:
                        peak_rss = rss
                except (psutil.NoSuchProcess, psutil.AccessDenied):
                    pass

            prog = parse_progress_line(line)
            if prog is not None:
                prog["type"] = "progress"
                prog["engine"] = t["key"]
                prog["engine_name"] = label
                emit_ts(prog)
                continue

            stg = parse_stage_line(line)
            if stg is not None:
                st_txt = f"[{idx + 1}/{len(tasks)}] {label}: Rendering ({stg['total_frames']} frames)..."
                job.stage = st_txt
                emit_ts({"type": "stage", "stage": st_txt, "engine": t["key"], "total_frames": stg["total_frames"]})
                emit_ts({"type": "log", "line": line})
                continue

            met = parse_metric_line(line)
            if met is not None:
                metrics[met[0]] = met[1]

            emit_ts({"type": "log", "line": line})

            if job.cancelled:
                kill_process_tree(proc.pid)
                break

        rc = proc.wait()
        wall_sec = time.perf_counter() - t0
        job.active_pid = None

        if job.cancelled:
            job.status = "cancelled"
            emit_ts({"type": "cancelled", "message": "Render cancelled cleanly (no orphan FFmpeg)."})
            return

        if rc != 0:
            job.status = "failed"
            job.error = f"{label} exited with code {rc}."
            emit_ts({"type": "error", "message": job.error})
            return

        job.outputs[t["key"]] = out_path
        res_item = {
            "engine": t["key"],
            "name": label,
            "init_sec": float(metrics.get("init_sec", "0")),
            "render_sec": float(metrics.get("render_sec", "0")),
            "wall_sec": round(wall_sec, 3),
            "avg_fps": float(metrics.get("avg_fps", "0")),
            "peak_ram_mb": round(peak_rss / (1024.0 * 1024.0), 1),
            "frames": int(float(metrics.get("frames", "0"))),
            "out_path": out_path,
        }
        job.results.append(res_item)

    job.status = "completed"
    job.stage = "Completed"
    emit_ts({
        "type": "done",
        "results": job.results,
        "outputs": job.outputs,
        "video_url": f"/api/video/{job.job_id}",
    })


@app.get("/api/health")
async def health() -> Dict[str, Any]:
    return {
        "ok": True,
        "go_engine_ready": (REPO_ROOT / "go-engine" / "go-engine.exe").exists(),
        "py_engine_ready": (REPO_ROOT / "py-engine" / "main.py").exists(),
        "mercuryc_engine_ready": (REPO_ROOT / "mercuryc-engine" / "mercuryc-engine.exe").exists(),
        "defaults": resolve_osu_root(""),
    }


@app.post("/api/resolve-osu-dir")
async def api_resolve_osu_dir(req: OsuDirRequest) -> Dict[str, str]:
    return resolve_osu_root(req.osu_dir)


@app.get("/api/presets")
async def api_list_presets() -> Dict[str, Any]:
    return {
        "presets": await asyncio.to_thread(list_presets),
        "default": RenderConfig().to_dict(),
    }


@app.post("/api/presets")
async def api_save_preset(req: SavePresetRequest) -> Dict[str, Any]:
    name = req.name.strip()
    if not name:
        raise HTTPException(status_code=400, detail="Preset name cannot be empty")
    cfg = RenderConfig()
    cfg.apply_dict(req.config)
    cfg.clamp()
    saved_path = await asyncio.to_thread(save_preset, name, cfg.to_dict())
    return {
        "ok": True,
        "path": saved_path,
        "presets": await asyncio.to_thread(list_presets),
    }


@app.post("/api/inspect")
async def api_inspect(req: InspectRequest) -> Dict[str, Any]:
    return await asyncio.to_thread(
        inspect_inputs,
        req.replay_path,
        req.map_path,
        req.songs_dir,
        req.offline,
        REPO_ROOT,
    )


@app.get("/api/ending-previews/{code}.png")
async def api_ending_preview(code: str) -> FileResponse:
    safe = "".join(c for c in code.lower() if c.isalnum())
    target = REPO_ROOT / "assets" / "ending_previews" / f"{safe}.png"
    if not target.is_file():
        raise HTTPException(status_code=404, detail="Ending preview not found")
    return FileResponse(target, media_type="image/png")


@app.post("/api/browse")
async def api_browse(req: BrowseRequest) -> Dict[str, str]:
    selected = await asyncio.to_thread(_open_native_dialog, req.kind, req.initial_dir)
    return {"path": selected}


@app.post("/api/list-skins")
async def api_list_skins(req: ListSkinsRequest) -> Dict[str, Any]:
    skins = await asyncio.to_thread(list_skins, req.skins_dir)
    return {"skins": skins}


@app.post("/api/upload-file")
async def api_upload_file(request: Request, filename: str = "dropped.osr", kind: str = "replay") -> Dict[str, str]:
    """Receive a drag-and-dropped file from the browser and store it locally for the CLI engines."""
    raw = await request.body()
    if not raw:
        raise HTTPException(status_code=400, detail="Empty file upload")
    safe_name = Path(filename).name.replace("..", "_")
    if not safe_name:
        safe_name = f"dropped_{uuid.uuid4().hex[:8]}.osr"
    upload_dir = Path(__file__).resolve().parent / ".uploads" / kind
    upload_dir.mkdir(parents=True, exist_ok=True)
    target = upload_dir / safe_name
    target.write_bytes(raw)
    return {"path": str(target), "filename": safe_name, "kind": kind}


@app.post("/api/render")
async def api_start_render(req: RenderRequest) -> Dict[str, Any]:
    if not Path(req.map_path).is_file():
        raise HTTPException(status_code=400, detail="Invalid or missing .osu beatmap file")
    if not Path(req.replay_path).is_file():
        raise HTTPException(status_code=400, detail="Invalid or missing .osr replay file")

    job_id = uuid.uuid4().hex
    job = RenderJob(job_id=job_id)
    JOBS[job_id] = job

    loop = asyncio.get_running_loop()
    loop.run_in_executor(None, _run_job_sync, job, req, loop)
    return {"job_id": job_id, "status": "running"}


@app.delete("/api/render/{job_id}")
async def api_cancel_render(job_id: str) -> Dict[str, Any]:
    job = JOBS.get(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail="Job not found")
    job.cancelled = True
    if job.active_pid is not None:
        await asyncio.to_thread(kill_process_tree, job.active_pid)
    return {"job_id": job_id, "status": "cancelling"}


@app.get("/api/render/{job_id}")
async def api_get_job(job_id: str) -> Dict[str, Any]:
    job = JOBS.get(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail="Job not found")
    return {
        "job_id": job.job_id,
        "status": job.status,
        "stage": job.stage,
        "results": job.results,
        "outputs": job.outputs,
        "error": job.error,
        "video_url": f"/api/video/{job.job_id}" if job.primary_output else "",
    }


@app.get("/api/video/{job_id}")
async def api_stream_video(job_id: str, variant: str = "") -> FileResponse:
    job = JOBS.get(job_id)
    if job is None:
        raise HTTPException(status_code=404, detail="Job not found")
    target = job.outputs.get(variant) if variant else job.primary_output
    if not target or not Path(target).is_file():
        raise HTTPException(status_code=404, detail="Rendered video file not available")
    return FileResponse(target, media_type="video/mp4", filename=Path(target).name)


@app.websocket("/ws/logs/{job_id}")
async def ws_logs(websocket: WebSocket, job_id: str) -> None:
    await websocket.accept()
    job = JOBS.get(job_id)
    if job is None:
        await websocket.send_json({"type": "error", "message": "Unknown job_id"})
        await websocket.close()
        return

    q: asyncio.Queue = asyncio.Queue(maxsize=1000)
    job.subscribers.add(q)
    try:
        # Replay buffered events for late-joining clients
        for past in list(job.events):
            await websocket.send_json(past)
        if job.status in ("completed", "cancelled", "failed"):
            return
        while True:
            ev = await q.get()
            await websocket.send_json(ev)
            if ev.get("type") in ("done", "error", "cancelled"):
                break
    except WebSocketDisconnect:
        pass
    finally:
        job.subscribers.discard(q)


# Serve built Vite frontend if present
SC_DIR = REPO_ROOT / "External Runtime, Browser" / "StreamCompanion"
SC_EXE = SC_DIR / "osu!StreamCompanion.exe"
SC_OVERLAYS_DIR = SC_DIR / "Files" / "Web" / "overlays"
SC_HTTP_URL = "http://localhost:20727"


def _sc_status_sync() -> Dict[str, Any]:
    running = False
    pid: Optional[int] = None
    for p in psutil.process_iter(["name", "pid"]):
        try:
            name = (p.info.get("name") or "").lower()
            if name in ("osu!streamcompanion.exe", "osu!streamcompanion"):
                running = True
                pid = p.info.get("pid")
                break
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass

    web_ready = False
    if running:
        try:
            with urllib.request.urlopen(SC_HTTP_URL, timeout=0.6) as resp:
                web_ready = 200 <= resp.status < 500
        except Exception:
            web_ready = False

    overlays: List[str] = []
    if SC_OVERLAYS_DIR.is_dir():
        for d in sorted(SC_OVERLAYS_DIR.iterdir(), key=lambda x: x.name.lower()):
            if d.is_dir() and (d / "index.html").is_file():
                overlays.append(d.name)

    return {
        "installed": SC_EXE.is_file(),
        "running": running,
        "pid": pid,
        "web_ready": web_ready,
        "http_url": SC_HTTP_URL,
        "ws_url": "ws://localhost:20727/tokens",
        "overlays": overlays,
    }


@app.get("/api/sc/status")
async def api_sc_status() -> Dict[str, Any]:
    return await asyncio.to_thread(_sc_status_sync)


@app.post("/api/sc/launch")
async def api_sc_launch() -> Dict[str, Any]:
    if not SC_EXE.is_file():
        raise HTTPException(status_code=404, detail="osu!StreamCompanion.exe not found")
    st = await asyncio.to_thread(_sc_status_sync)
    if not st["running"]:
        subprocess.Popen(
            [str(SC_EXE)],
            cwd=str(SC_DIR),
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )
        for _ in range(10):
            await asyncio.sleep(0.5)
            st = await asyncio.to_thread(_sc_status_sync)
            if st["web_ready"]:
                break
    return st


@app.post("/api/sc/stop")
async def api_sc_stop() -> Dict[str, Any]:
    for p in psutil.process_iter(["name", "pid"]):
        try:
            name = (p.info.get("name") or "").lower()
            if name in ("osu!streamcompanion.exe", "osu!streamcompanion"):
                kill_process_tree(p.info["pid"])
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass
    await asyncio.sleep(0.3)
    return await asyncio.to_thread(_sc_status_sync)


# Serve built Vite frontend if present (must be mounted after all API routes)
_CLIENT_DIST = REPO_ROOT / "webui" / "client" / "dist"
if _CLIENT_DIST.is_dir():
    app.mount("/", StaticFiles(directory=str(_CLIENT_DIST), html=True), name="static")


if __name__ == "__main__":
    import uvicorn
    uvicorn.run("server:app", host="127.0.0.1", port=8765, reload=False)
