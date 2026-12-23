from __future__ import annotations

import math
import os
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional

import requests
from dotenv import load_dotenv

from .beatmap import Beatmap
from .difficulty import (
    calculate_mania_pp_from_counts,
    compute_timed_difficulty,
    compute_timed_difficulty_with_sc,
)
from .replay import Mods, Replay


@dataclass
class ResolvedMetadata:
    title_unicode: str
    artist_unicode: str
    creator: str
    version: str
    star_rating: float
    pp_achieved: float
    mod_badges: List[str] = field(default_factory=list)
    from_api: bool = False


def _load_env_credentials(env_search_root: Optional[Path] = None) -> tuple[str, str]:
    candidates = []
    if env_search_root is not None:
        candidates.append(env_search_root / ".env")
    candidates.extend([
        Path.cwd() / ".env",
        Path(__file__).resolve().parents[2] / ".env",
        Path(__file__).resolve().parents[1] / ".env",
    ])
    for p in candidates:
        if p.exists():
            load_dotenv(dotenv_path=p, override=False)
            break
    cid = os.environ.get("OSU_CLIENT_ID", "").strip()
    csec = os.environ.get("OSU_CLIENT_SECRET", "").strip()
    return cid, csec


def estimate_mania_star_rating(bm: Beatmap, rate: float = 1.0) -> float:
    """Fallback local osu!mania strain-based Star Rating estimator when offline."""
    return compute_timed_difficulty(bm, rate=rate, target_sr=0.0, graph_bin_count=32).final_sr


def calculate_mania_pp(
    star_rating: float,
    replay: Replay,
    mods: Mods,
) -> float:
    """Compute osu!mania PP (accurate formula incorporating rate-adjusted SR, accuracy, and mods)."""
    pp = calculate_mania_pp_from_counts(
        star_rating,
        replay.count_geki,
        replay.count_300,
        replay.count_katu,
        replay.count_100,
        replay.count_50,
        replay.count_miss,
        mods,
    )
    return round(pp, 2)


def resolve_metadata_and_pp(
    bm: Beatmap,
    replay: Replay,
    offline: bool = False,
    env_root: Optional[Path] = None,
) -> ResolvedMetadata:
    md5_lookup = replay.beatmap_md5 or bm.md5_hash
    rate = replay.mods.rate_multiplier()

    title_unicode = bm.display_title()
    artist_unicode = bm.display_artist()
    creator = bm.creator or "Unknown"
    version = bm.version or "Normal"
    star_rating: Optional[float] = None
    from_api = False

    if not offline and md5_lookup:
        cid, csec = _load_env_credentials(env_root)
        if cid and csec and cid != "your_client_id_here":
            try:
                tok_resp = requests.post(
                    "https://osu.ppy.sh/oauth/token",
                    data={
                        "client_id": cid,
                        "client_secret": csec,
                        "grant_type": "client_credentials",
                        "scope": "public",
                    },
                    timeout=6,
                )
                if tok_resp.ok:
                    token = tok_resp.json().get("access_token", "")
                    if token:
                        headers = {"Authorization": f"Bearer {token}"}
                        bm_resp = requests.get(
                            "https://osu.ppy.sh/api/v2/beatmaps/lookup",
                            params={"checksum": md5_lookup},
                            headers=headers,
                            timeout=6,
                        )
                        if bm_resp.ok:
                            data = bm_resp.json()
                            bset = data.get("beatmapset") or {}
                            title_unicode = (
                                bset.get("title_unicode")
                                or bset.get("title")
                                or title_unicode
                            )
                            artist_unicode = (
                                bset.get("artist_unicode")
                                or bset.get("artist")
                                or artist_unicode
                            )
                            creator = bset.get("creator") or creator
                            version = data.get("version") or version
                            base_sr = float(data.get("difficulty_rating") or 0.0)
                            beatmap_id = data.get("id")
                            from_api = True

                            # Try fetching mod-adjusted attributes (for DT/NC/HT/EZ/HR)
                            if beatmap_id and (replay.mods_raw & (Mods.DOUBLE_TIME | Mods.NIGHTCORE | Mods.HALF_TIME | Mods.EASY | Mods.HARD_ROCK)):
                                attr_resp = requests.post(
                                    f"https://osu.ppy.sh/api/v2/beatmaps/{beatmap_id}/attributes",
                                    json={
                                        "mods": int(replay.mods_raw),
                                        "ruleset": "mania",
                                    },
                                    headers=headers,
                                    timeout=6,
                                )
                                if attr_resp.ok:
                                    attrs = attr_resp.json().get("attributes") or {}
                                    if "star_rating" in attrs:
                                        star_rating = float(attrs["star_rating"])

                            if star_rating is None and base_sr > 0:
                                # Rate adjustment heuristic if /attributes didn't return SR
                                if rate > 1.0:
                                    star_rating = round(base_sr * math.pow(rate, 0.72), 2)
                                elif rate < 1.0:
                                    star_rating = round(base_sr * math.pow(rate, 0.85), 2)
                                else:
                                    star_rating = base_sr
            except requests.RequestException:
                pass

    pp_achieved: Optional[float] = None
    if star_rating is None:
        sc_td, sc_pp, used_sc = compute_timed_difficulty_with_sc(
            bm,
            replay.mods,
            c300g=replay.count_geki,
            c300=replay.count_300,
            c200=replay.count_katu,
            c100=replay.count_100,
            c50=replay.count_50,
            c_miss=replay.count_miss,
            score=replay.total_score,
            graph_bin_count=32,
            repo_root=env_root,
        )
        star_rating = sc_td.final_sr
        if used_sc and sc_pp >= 0.0:
            pp_achieved = sc_pp

    if pp_achieved is None:
        pp_achieved = calculate_mania_pp(star_rating, replay, replay.mods)
    return ResolvedMetadata(
        title_unicode=title_unicode,
        artist_unicode=artist_unicode,
        creator=creator,
        version=version,
        star_rating=star_rating,
        pp_achieved=pp_achieved,
        mod_badges=replay.mods.badges(),
        from_api=from_api,
    )
