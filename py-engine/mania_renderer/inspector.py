from __future__ import annotations

import hashlib
import json
import os
import re
import threading
from pathlib import Path
from typing import Any, Dict, List, Optional, Tuple

import psutil

from .beatmap import parse_osu
from .config import RenderConfig
from .osuapi import ResolvedMetadata, estimate_mania_star_rating, fetch_player_profile, resolve_metadata_and_pp
from .replay import Mods, Replay, parse_osr

DEFAULT_OSU_DIR = r"D:\G\osu!\osu!"
PRESETS_DIR = Path(__file__).resolve().parents[2] / "presets"
_MD5_LOCK = threading.Lock()
_MD5_CACHE: Dict[str, Tuple[float, int, str]] = {}
_MD5_CACHE_LOADED = False
_MD5_CACHE_FILE = Path(__file__).resolve().parents[2] / ".songs_md5_cache.json"

_PROGRESS_RE = re.compile(
    r"^PROGRESS\s+frame=(\d+)/(\d+)\s+fps=([0-9.]+)\s+elapsed=([0-9.]+)\s+eta=([0-9.]+)"
)
_STAGE_RE = re.compile(r"^STAGE\s+(\w+)(?:\s+total_frames=(\d+))?")
_METRIC_RE = re.compile(r"^METRIC\s+(\w+)=(.+)$")


def parse_progress_line(line: str) -> Optional[Dict[str, Any]]:
    m = _PROGRESS_RE.match(line.strip())
    if not m:
        return None
    cur = int(m.group(1))
    total = max(1, int(m.group(2)))
    return {
        "frame": cur,
        "total_frames": total,
        "percent": round(min(100.0, (cur / total) * 100.0), 2),
        "fps": float(m.group(3)),
        "elapsed": float(m.group(4)),
        "eta": float(m.group(5)),
    }


def parse_stage_line(line: str) -> Optional[Dict[str, Any]]:
    m = _STAGE_RE.match(line.strip())
    if not m:
        return None
    return {
        "stage": m.group(1),
        "total_frames": int(m.group(2)) if m.group(2) else 0,
    }


def parse_metric_line(line: str) -> Optional[Tuple[str, str]]:
    m = _METRIC_RE.match(line.strip())
    if not m:
        return None
    return m.group(1), m.group(2).strip()


def resolve_osu_root(osu_dir: str | Path = "") -> Dict[str, str]:
    """Derive Songs, Skins, and Replays directories from an osu! root folder."""
    raw = str(osu_dir).strip() if osu_dir else ""
    if not raw and Path(DEFAULT_OSU_DIR).is_dir():
        raw = DEFAULT_OSU_DIR
    if not raw:
        return {"osu_dir": "", "songs_dir": "", "skins_dir": "", "replays_dir": ""}

    root = Path(raw)
    songs = root / "Songs"
    skins = root / "Skins"
    replays = root / "Replays"
    return {
        "osu_dir": str(root),
        "songs_dir": str(songs) if songs.is_dir() else str(songs),
        "skins_dir": str(skins) if skins.is_dir() else str(skins),
        "replays_dir": str(replays) if replays.is_dir() else str(replays),
    }


def _load_md5_cache() -> None:
    global _MD5_CACHE_LOADED
    with _MD5_LOCK:
        if _MD5_CACHE_LOADED:
            return
        _MD5_CACHE_LOADED = True
        try:
            if _MD5_CACHE_FILE.is_file():
                raw = json.loads(_MD5_CACHE_FILE.read_text(encoding="utf-8"))
                if isinstance(raw, dict):
                    for k, v in raw.items():
                        if isinstance(v, list) and len(v) == 3:
                            _MD5_CACHE[k] = (float(v[0]), int(v[1]), str(v[2]))
        except Exception:
            pass


def _save_md5_cache() -> None:
    try:
        with _MD5_LOCK:
            payload = {k: [v[0], v[1], v[2]] for k, v in _MD5_CACHE.items()}
        _MD5_CACHE_FILE.write_text(json.dumps(payload), encoding="utf-8")
    except Exception:
        pass


def list_presets(presets_dir: Optional[Path] = None) -> List[Dict[str, Any]]:
    pdir = presets_dir or PRESETS_DIR
    pdir.mkdir(parents=True, exist_ok=True)
    items: List[Dict[str, Any]] = []
    for p in sorted(pdir.glob("*.json"), key=lambda x: x.name.lower()):
        try:
            cfg = RenderConfig.from_json_file(p)
            items.append({"name": p.stem, "path": str(p), "config": cfg.to_dict()})
        except Exception:
            continue
    return items


def save_preset(name: str, data: Dict[str, Any], presets_dir: Optional[Path] = None) -> Dict[str, Any]:
    pdir = presets_dir or PRESETS_DIR
    pdir.mkdir(parents=True, exist_ok=True)
    safe = "".join(c for c in name.strip() if c.isalnum() or c in " _-").strip() or "Custom_Preset"
    safe = safe.replace(" ", "_")
    cfg = RenderConfig()
    cfg.apply_dict(data)
    cfg.clamp()
    target = pdir / f"{safe}.json"
    target.write_text(json.dumps(cfg.to_dict(), indent=2), encoding="utf-8")
    return {"name": safe, "path": str(target), "config": cfg.to_dict()}


def list_skins(skins_dir: str | Path) -> List[Dict[str, str]]:
    """Scan a Skins directory for skin subfolders (containing skin.ini or images) and .osk/.zip archives."""
    if not skins_dir:
        return []
    root = Path(skins_dir)
    if not root.exists() or not root.is_dir():
        return []

    found: List[Dict[str, str]] = []
    try:
        entries = sorted(root.iterdir(), key=lambda p: p.name.lower())
    except OSError:
        return []

    for item in entries:
        if item.is_dir():
            if (item / "skin.ini").is_file() or any(
                f.suffix.lower() == ".png" for f in item.iterdir() if f.is_file()
            ):
                found.append({"name": item.name, "path": str(item), "kind": "dir"})
        elif item.is_file() and item.suffix.lower() in (".osk", ".zip"):
            found.append({"name": item.stem, "path": str(item), "kind": "osk"})
    return found


def find_beatmap_by_md5(
    songs_dir: str | Path,
    target_md5: str,
    cancel_event: Optional[threading.Event] = None,
) -> Optional[Path]:
    """Scan an osu! Songs directory (thread-safe, cancellable, persistent MD5 cache)."""
    if not songs_dir or not target_md5:
        return None
    root = Path(songs_dir)
    if not root.exists() or not root.is_dir():
        return None

    _load_md5_cache()
    target = target_md5.strip().lower()

    # Fast-path: check already-cached paths inside songs_dir first
    root_norm = os.path.normcase(str(root))
    with _MD5_LOCK:
        snapshot = list(_MD5_CACHE.items())
    for full, (mtime, size, digest) in snapshot:
        if cancel_event is not None and cancel_event.is_set():
            return None
        if digest == target and os.path.normcase(full).startswith(root_norm):
            try:
                st = os.stat(full)
                if st.st_mtime == mtime and st.st_size == size:
                    return Path(full)
            except OSError:
                continue

    dirty = False
    matched: Optional[Path] = None
    for dirpath, _dirnames, filenames in os.walk(root):
        if cancel_event is not None and cancel_event.is_set():
            break
        for fn in filenames:
            if cancel_event is not None and cancel_event.is_set():
                break
            if not fn.lower().endswith(".osu"):
                continue
            full = os.path.join(dirpath, fn)
            try:
                st = os.stat(full)
                with _MD5_LOCK:
                    cached = _MD5_CACHE.get(full)
                if cached and cached[0] == st.st_mtime and cached[1] == st.st_size:
                    digest = cached[2]
                else:
                    with open(full, "rb") as f:
                        digest = hashlib.md5(f.read()).hexdigest().lower()
                    with _MD5_LOCK:
                        _MD5_CACHE[full] = (st.st_mtime, st.st_size, digest)
                    dirty = True
                if digest == target:
                    matched = Path(full)
                    break
            except OSError:
                continue
        if matched is not None:
            break

    if dirty:
        _save_md5_cache()
    return matched


def compute_replay_accuracy(rep: Replay) -> float:
    mode = getattr(rep, "mode", 3)
    if mode == 1:  # osu!taiko
        total = rep.count_300 + rep.count_100 + rep.count_miss
        if total <= 0:
            return 100.0
        return round(((rep.count_300 + 0.5 * rep.count_100) / total) * 100.0, 2)
    if mode == 2:  # osu!catch
        caught = rep.count_300 + rep.count_100 + rep.count_50
        total = caught + rep.count_katu + rep.count_miss
        if total <= 0:
            return 100.0
        return round((caught / total) * 100.0, 2)
    # osu!mania (mode 3)
    total = (
        rep.count_geki
        + rep.count_300
        + rep.count_katu
        + rep.count_100
        + rep.count_50
        + rep.count_miss
    )
    if total <= 0:
        return 100.0
    weighted = (
        300.0 * (rep.count_geki + rep.count_300)
        + 200.0 * rep.count_katu
        + 100.0 * rep.count_100
        + 50.0 * rep.count_50
    )
    return round((weighted / (300.0 * total)) * 100.0, 2)


def _mode_name(mode: int) -> str:
    return {0: "osu!standard", 1: "osu!taiko", 2: "osu!catch", 3: "osu!mania"}.get(mode, f"mode-{mode}")


def inspect_inputs(
    replay_path: str = "",
    map_path: str = "",
    songs_dir: str = "",
    offline: bool = False,
    repo_root: Optional[Path] = None,
    cancel_event: Optional[threading.Event] = None,
) -> Dict[str, Any]:
    """Inspect .osr and/or .osu files, perform Smart Beatmap Lookup by MD5, and return preview metadata."""
    if repo_root is None:
        repo_root = Path(__file__).resolve().parents[2]

    result: Dict[str, Any] = {
        "ok": True,
        "error": "",
        "auto_matched_map": "",
        "map_path": map_path or "",
        "replay_path": replay_path or "",
        "has_map": False,
        "has_replay": False,
        "mode": 3,
        "mode_name": "osu!mania",
        "md5_match": None,
        "title_unicode": "",
        "artist_unicode": "",
        "creator": "",
        "version": "",
        "key_count": 4,
        "od": 8.0,
        "hp": 5.0,
        "object_count": 0,
        "duration_sec": 0.0,
        "md5_map": "",
        "md5_replay": "",
        "player_name": "",
        "mod_badges": [],
        "rate_multiplier": 1.0,
        "accuracy": 100.0,
        "total_score": 0,
        "max_combo": 0,
        "counts": {"300g": 0, "300": 0, "200": 0, "100": 0, "50": 0, "miss": 0},
        "star_rating": 0.0,
        "pp_achieved": 0.0,
        "from_api": False,
        "player_profile": {
            "user_id": 0,
            "username": "",
            "avatar_url": "",
            "country_code": "",
            "country_name": "",
            "flag_url": "",
            "global_rank": 0,
            "country_rank": 0,
            "profile_pp": 0.0,
            "from_api": False,
        },
    }

    rep: Optional[Replay] = None
    if replay_path and Path(replay_path).is_file():
        try:
            rep = parse_osr(replay_path, key_count=10)
            result["has_replay"] = True
            result["mode"] = int(rep.mode)
            result["mode_name"] = _mode_name(int(rep.mode))
            result["md5_replay"] = rep.beatmap_md5
            result["player_name"] = rep.player_name
            result["mod_badges"] = rep.mods.badges()
            result["rate_multiplier"] = rep.mods.rate_multiplier()
            result["accuracy"] = compute_replay_accuracy(rep)
            result["total_score"] = rep.total_score
            result["max_combo"] = rep.max_combo
            result["counts"] = {
                "300g": rep.count_geki,
                "300": rep.count_300,
                "200": rep.count_katu,
                "100": rep.count_100,
                "50": rep.count_50,
                "miss": rep.count_miss,
            }
            if rep.player_name:
                prof = fetch_player_profile(
                    rep.player_name, offline=offline, env_root=repo_root, fetch_images=False
                )
                result["player_profile"] = prof.to_dict()
        except Exception as exc:
            result["ok"] = False
            result["error"] = f"Failed to parse replay: {exc}"
            return result

    resolved_map = map_path
    needs_lookup = not resolved_map or not Path(resolved_map).is_file()
    if not needs_lookup and rep is not None and songs_dir and rep.beatmap_md5:
        try:
            cur_md5 = hashlib.md5(Path(resolved_map).read_bytes()).hexdigest().lower()
            if cur_md5 != rep.beatmap_md5.lower():
                needs_lookup = True
        except OSError:
            needs_lookup = True

    if needs_lookup and rep is not None and songs_dir:
        found = find_beatmap_by_md5(songs_dir, rep.beatmap_md5, cancel_event=cancel_event)
        if found is not None:
            resolved_map = str(found)
            result["auto_matched_map"] = resolved_map
            result["map_path"] = resolved_map
        elif resolved_map and Path(resolved_map).is_file():
            # Old map didn't match the new replay's MD5 and no match found in Songs/
            resolved_map = ""
            result["map_path"] = ""
            result["ok"] = False
            result["error"] = f"Beatmap not found in Songs directory for replay MD5 ({rep.beatmap_md5}). Please select the .osu file manually."

    if resolved_map and Path(resolved_map).is_file():
        try:
            bm = parse_osu(resolved_map)
            result["has_map"] = True
            result["md5_map"] = bm.md5_hash
            result["key_count"] = bm.key_count
            result["od"] = bm.overall_difficulty
            result["hp"] = bm.hp_drain
            result["object_count"] = len(bm.hit_objects)
            rate = rep.mods.rate_multiplier() if rep else 1.0
            dur_ms = max(0.0, bm.last_object_time - min(0.0, bm.first_object_time))
            result["duration_sec"] = round((dur_ms / rate) / 1000.0, 1)

            if rep is not None:
                result["md5_match"] = bm.md5_hash.lower() == rep.beatmap_md5.lower()
                meta: ResolvedMetadata = resolve_metadata_and_pp(
                    bm, rep, offline=offline, env_root=repo_root
                )
                result["title_unicode"] = meta.title_unicode
                result["artist_unicode"] = meta.artist_unicode
                result["creator"] = meta.creator
                result["version"] = meta.version
                result["star_rating"] = meta.star_rating
                result["pp_achieved"] = meta.pp_achieved
                result["from_api"] = meta.from_api
            else:
                result["title_unicode"] = bm.display_title()
                result["artist_unicode"] = bm.display_artist()
                result["creator"] = bm.creator or "Unknown"
                result["version"] = bm.version or "Normal"
                result["star_rating"] = estimate_mania_star_rating(bm, rate=1.0)
        except Exception as exc:
            result["ok"] = False
            result["error"] = f"Failed to parse beatmap: {exc}"
            return result

    return result


def kill_process_tree(pid: int) -> None:
    """Cleanly terminate a process and all descendant processes (e.g. ffmpeg.exe) without orphans."""
    try:
        parent = psutil.Process(pid)
    except (psutil.NoSuchProcess, psutil.AccessDenied):
        return
    children = parent.children(recursive=True)
    for ch in children:
        try:
            ch.terminate()
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass
    try:
        parent.terminate()
    except (psutil.NoSuchProcess, psutil.AccessDenied):
        pass
    gone, alive = psutil.wait_procs(children + [parent], timeout=2.5)
    for p in alive:
        try:
            p.kill()
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass
