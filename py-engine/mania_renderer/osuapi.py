from __future__ import annotations

import io
import math
import os
import threading
import time
import urllib.parse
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


@dataclass
class PlayerProfile:
    user_id: int = 0
    username: str = ""
    avatar_url: str = ""
    country_code: str = ""
    country_name: str = ""
    flag_url: str = ""
    global_rank: int = 0
    country_rank: int = 0
    profile_pp: float = 0.0
    avatar_bytes: bytes = b""
    flag_bytes: bytes = b""
    from_api: bool = False

    def to_dict(self) -> Dict[str, object]:
        return {
            "user_id": self.user_id,
            "username": self.username,
            "avatar_url": self.avatar_url,
            "country_code": self.country_code,
            "country_name": self.country_name,
            "flag_url": self.flag_url,
            "global_rank": self.global_rank,
            "country_rank": self.country_rank,
            "profile_pp": round(self.profile_pp, 1),
            "from_api": self.from_api,
        }


_TOK_LOCK = threading.Lock()
_CACHED_CID = ""
_CACHED_TOKEN = ""
_CACHED_EXP = 0.0


def _load_env_credentials(env_search_root: Optional[Path] = None) -> tuple[str, str]:
    candidates: List[Path] = []
    if env_search_root is not None:
        candidates.extend([env_search_root / ".env", env_search_root.parent / ".env"])
    candidates.extend([
        Path.cwd() / ".env",
        Path.cwd().parent / ".env",
        Path(__file__).resolve().parents[2] / ".env",
        Path(__file__).resolve().parents[1] / ".env",
    ])
    for p in candidates:
        if p.exists():
            load_dotenv(dotenv_path=p, override=False)
            if os.environ.get("OSU_CLIENT_ID") and os.environ.get("OSU_CLIENT_SECRET"):
                break
    cid = os.environ.get("OSU_CLIENT_ID", "").strip()
    csec = os.environ.get("OSU_CLIENT_SECRET", "").strip()
    return cid, csec


def _get_oauth_token(env_root: Optional[Path] = None) -> str:
    global _CACHED_CID, _CACHED_TOKEN, _CACHED_EXP
    cid, csec = _load_env_credentials(env_root)
    if not cid or not csec or cid == "your_client_id_here":
        return ""
    now = time.monotonic()
    with _TOK_LOCK:
        if _CACHED_TOKEN and _CACHED_CID == cid and now < _CACHED_EXP:
            return _CACHED_TOKEN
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
        if not tok_resp.ok:
            return ""
        j = tok_resp.json()
        token = str(j.get("access_token") or "")
        exp = max(120, int(j.get("expires_in") or 3600))
        if token:
            with _TOK_LOCK:
                _CACHED_CID = cid
                _CACHED_TOKEN = token
                _CACHED_EXP = time.monotonic() + (exp - 60)
        return token
    except requests.RequestException:
        return ""


def _difficulty_mod_acronyms(mods: Mods) -> List[str]:
    out: List[str] = []
    if mods & (Mods.DOUBLE_TIME | Mods.NIGHTCORE):
        out.append("DT")
    elif mods & (Mods.HALF_TIME | Mods.DAYCORE):
        out.append("HT")
    if mods & Mods.EASY:
        out.append("EZ")
    elif mods & Mods.HARD_ROCK:
        out.append("HR")
    return out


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
        token = _get_oauth_token(env_root)
        if token:
            try:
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

                    diff_mods = _difficulty_mod_acronyms(replay.mods)
                    if beatmap_id and diff_mods:
                        attr_resp = requests.post(
                            f"https://osu.ppy.sh/api/v2/beatmaps/{beatmap_id}/attributes",
                            json={
                                "mods": diff_mods,
                                "ruleset": "mania",
                            },
                            headers=headers,
                            timeout=6,
                        )
                        if attr_resp.ok:
                            attrs = attr_resp.json().get("attributes") or {}
                            if attrs.get("star_rating"):
                                star_rating = round(float(attrs["star_rating"]), 2)

                    if star_rating is None and base_sr > 0:
                        if rate > 1.0:
                            star_rating = round(base_sr * math.pow(rate, 0.72), 2)
                        elif rate < 1.0:
                            star_rating = round(base_sr * math.pow(rate, 0.85), 2)
                        else:
                            star_rating = round(base_sr, 2)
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


def fetch_player_profile(
    username: str,
    offline: bool = False,
    env_root: Optional[Path] = None,
    fetch_images: bool = True,
) -> PlayerProfile:
    uname = (username or "").strip()
    prof = PlayerProfile(username=uname)
    if offline or not uname:
        return prof

    token = _get_oauth_token(env_root)
    if not token:
        return prof

    try:
        headers = {"Authorization": f"Bearer {token}"}
        enc = urllib.parse.quote(uname, safe="")
        resp = requests.get(
            f"https://osu.ppy.sh/api/v2/users/{enc}/mania",
            params={"key": "username"},
            headers=headers,
            timeout=6,
        )
        if not resp.ok:
            return prof
        data = resp.json()
        prof.from_api = True
        prof.user_id = int(data.get("id") or 0)
        if data.get("username"):
            prof.username = str(data["username"])
        av_url = str(data.get("avatar_url") or "")
        if av_url.startswith("/"):
            av_url = "https://osu.ppy.sh" + av_url
        prof.avatar_url = av_url

        co = data.get("country") or {}
        cc = str(data.get("country_code") or co.get("code") or "").strip().upper()
        prof.country_code = cc
        prof.country_name = str(co.get("name") or "").strip()
        if len(cc) == 2:
            prof.flag_url = f"https://flagcdn.com/w80/{cc.lower()}.png"

        stats = data.get("statistics") or {}
        prof.global_rank = int(stats.get("global_rank") or 0)
        prof.country_rank = int(stats.get("country_rank") or 0)
        prof.profile_pp = float(stats.get("pp") or 0.0)

        if fetch_images:
            if prof.avatar_url:
                try:
                    ar = requests.get(prof.avatar_url, timeout=6)
                    if ar.ok:
                        prof.avatar_bytes = ar.content
                except requests.RequestException:
                    pass
            if len(cc) == 2:
                for fu in (
                    f"https://flagcdn.com/w80/{cc.lower()}.png",
                    f"https://osu.ppy.sh/images/flags/{cc}.png",
                ):
                    try:
                        fr = requests.get(fu, timeout=6)
                        if fr.ok and fr.content:
                            prof.flag_bytes = fr.content
                            break
                    except requests.RequestException:
                        continue
    except requests.RequestException:
        pass
    return prof
