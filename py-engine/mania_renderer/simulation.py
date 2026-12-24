from __future__ import annotations

import bisect
import math
from dataclasses import dataclass, field
from typing import List, Optional

from .beatmap import Beatmap, HitObject
from .replay import Mods, Replay


@dataclass
class HitEvent:
    time_ms: float
    column: int
    judgement: str  # "300g", "300", "200", "100", "50", "0"
    error_ms: float
    is_hold_end: bool = False


@dataclass
class HitWindows:
    w300g: float
    w300: float
    w200: float
    w100: float
    w50: float
    wmiss: float


def _difficulty_range(od: float, min_val: float, mid_val: float, max_val: float) -> float:
    if od > 5.0:
        return mid_val + (max_val - mid_val) * (od - 5.0) / 5.0
    if od < 5.0:
        return mid_val + (mid_val - min_val) * (od - 5.0) / 5.0
    return mid_val


def compute_hit_windows(od: float, mods: Mods, rate: float = 1.0, lazer_windows: bool = False) -> HitWindows:
    """Official osu!mania Classic (default) and Lazer hit windows with +0.5ms and speedMultiplier."""
    diff_mult = 1.0
    if mods & Mods.EASY:
        diff_mult = 1.0 / 1.4
    elif mods & Mods.HARD_ROCK:
        diff_mult = 1.4
    if rate <= 0.0:
        rate = 1.0
    total_mult = rate / diff_mult

    def w(base: float) -> float:
        return math.floor(base * total_mult) + 0.5

    if lazer_windows:
        return HitWindows(
            w300g=w(_difficulty_range(od, 22.4, 19.4, 13.9)),
            w300=w(64.0 - 3.0 * od),
            w200=w(97.0 - 3.0 * od),
            w100=w(127.0 - 3.0 * od),
            w50=w(151.0 - 3.0 * od),
            wmiss=w(188.0 - 3.0 * od),
        )
    inv_od = max(0.0, min(10.0, 10.0 - od))
    return HitWindows(
        w300g=w(16.0),
        w300=w(34.0 + 3.0 * inv_od),
        w200=w(67.0 + 3.0 * inv_od),
        w100=w(97.0 + 3.0 * inv_od),
        w50=w(121.0 + 3.0 * inv_od),
        wmiss=w(158.0 + 3.0 * inv_od),
    )


def _judge_error(abs_err: float, hw: HitWindows) -> str:
    if abs_err <= hw.w300g:
        return "300g"
    if abs_err <= hw.w300:
        return "300"
    if abs_err <= hw.w200:
        return "200"
    if abs_err <= hw.w100:
        return "100"
    if abs_err <= hw.w50:
        return "50"
    return "0"


@dataclass
class ObjectState:
    hit_time: Optional[float] = None
    press_time: Optional[float] = None
    release_time: Optional[float] = None
    judged: bool = False
    missed: bool = False
    head_missed: bool = False
    holding: bool = False
    dropped: bool = False
    missing_start_time: Optional[float] = None
    head_error: float = 0.0


@dataclass
class KeyPressAudioEvent:
    time_ms: float
    column: int
    hitsound: int
    sample_set: int
    addition_set: int
    custom_index: int
    volume: float
    sample_file: str


@dataclass
class SimTimeline:
    """Pre-simulated deterministic replay timeline for O(log N) frame queries."""
    frame_times: List[float]
    frame_masks: List[int]
    object_states: List[ObjectState]
    hit_events: List[HitEvent]
    hit_event_times: List[float]
    audio_events: List[KeyPressAudioEvent]
    # Precomputed cumulative stats aligned with hit_events
    cum_combo: List[int]
    cum_max_combo: List[int]
    cum_score: List[int]
    cum_acc: List[float]
    cum_counts: List[tuple[int, int, int, int, int, int]]
    cum_hp: List[float]
    cum_early: List[int]
    cum_late: List[int]
    cum_last_combo_time: List[float]
    cum_last_break_time: List[float]
    col_release_times: List[List[float]]
    audio_event_times: List[float]
    hit_windows: HitWindows
    score_mode: str = "v1"
    final_score: int = 0
    final_acc: float = 100.0

    def key_mask_at(self, time_ms: float) -> int:
        if not self.frame_times:
            return 0
        idx = bisect.bisect_right(self.frame_times, time_ms) - 1
        if idx < 0:
            return 0
        return self.frame_masks[idx]

    def stats_at(self, time_ms: float) -> tuple[int, int, float, Optional[HitEvent]]:
        if not self.hit_event_times:
            return 0, 0, 100.0, None
        idx = bisect.bisect_right(self.hit_event_times, time_ms) - 1
        if idx < 0:
            return 0, 0, 100.0, None
        return (
            self.cum_combo[idx],
            self.cum_score[idx],
            self.cum_acc[idx],
            self.hit_events[idx],
        )

    def extended_stats_at(self, time_ms: float) -> tuple[tuple[int, int, int, int, int, int], float]:
        if not self.hit_event_times:
            return (0, 0, 0, 0, 0, 0), 1.0
        idx = bisect.bisect_right(self.hit_event_times, time_ms) - 1
        if idx < 0:
            return (0, 0, 0, 0, 0, 0), 1.0
        return self.cum_counts[idx], self.cum_hp[idx]

    def max_combo_at(self, time_ms: float) -> int:
        if not self.hit_event_times:
            return 0
        idx = bisect.bisect_right(self.hit_event_times, time_ms) - 1
        if idx < 0:
            return 0
        return self.cum_max_combo[idx]

    def early_late_at(self, time_ms: float) -> tuple[int, int]:
        if not self.hit_event_times:
            return 0, 0
        idx = bisect.bisect_right(self.hit_event_times, time_ms) - 1
        if idx < 0:
            return 0, 0
        return self.cum_early[idx], self.cum_late[idx]

    def last_release_before(self, col: int, time_ms: float) -> float:
        if col < 0 or col >= len(self.col_release_times):
            return -1e9
        rts = self.col_release_times[col]
        if not rts:
            return -1e9
        idx = bisect.bisect_right(rts, time_ms) - 1
        if idx < 0:
            return -1e9
        return rts[idx]

    def combo_anim_at(self, time_ms: float) -> tuple[float, float]:
        if not self.hit_event_times:
            return -1e9, -1e9
        idx = bisect.bisect_right(self.hit_event_times, time_ms) - 1
        if idx < 0:
            return -1e9, -1e9
        return self.cum_last_combo_time[idx], self.cum_last_break_time[idx]

    def kps_at(self, time_ms: float, rate: float = 1.0) -> int:
        if not self.audio_event_times:
            return 0
        window_ms = 1000.0 * rate
        hi = bisect.bisect_right(self.audio_event_times, time_ms)
        lo = bisect.bisect_left(self.audio_event_times, time_ms - window_ms)
        return max(0, hi - lo)

    def recent_hit_events(self, time_ms: float, window_ms: float = 2500.0, max_items: int = 28) -> List[HitEvent]:
        if not self.hit_event_times:
            return []
        hi = bisect.bisect_right(self.hit_event_times, time_ms)
        lo = bisect.bisect_left(self.hit_event_times, time_ms - window_ms)
        if hi - lo > max_items:
            lo = hi - max_items
        return self.hit_events[lo:hi]


def resolve_score_mode(mods: Mods, lazer_windows: bool, score_mode: str = "auto") -> str:
    sm = (score_mode or "auto").strip().lower()
    if sm in ("v1", "v2", "lazer"):
        return sm
    if lazer_windows:
        return "lazer"
    if mods & Mods.SCORE_V2:
        return "v2"
    return "v1"


def simulate_replay(bm: Beatmap, replay: Replay, lazer_windows: bool = False, score_mode: str = "auto") -> SimTimeline:
    mode = resolve_score_mode(replay.mods, lazer_windows, score_mode)
    is_split_ln = mode in ("v2", "lazer")
    rate = replay.mods.rate_multiplier()
    # ManiaHitWindows.cs: ScoreV2 uses OD-dependent 300g window (same as Lazer); Classic fixed 16.5ms is V1-only
    hw = compute_hit_windows(bm.overall_difficulty, replay.mods, rate=rate, lazer_windows=(lazer_windows or is_split_ln))
    k = bm.key_count
    objs = bm.hit_objects
    n = len(objs)

    states = [ObjectState() for _ in range(n)]
    col_queues: List[List[int]] = [[] for _ in range(k)]
    col_release_times: List[List[float]] = [[] for _ in range(k)]
    for i, obj in enumerate(objs):
        col_queues[obj.column].append(i)
    col_ptr = [0] * k
    active_hold: List[Optional[int]] = [None] * k

    # Replay frame key transitions
    frames = replay.frames
    frame_times = [f.time_ms for f in frames]
    frame_masks = [f.key_mask for f in frames]

    hit_events: List[HitEvent] = []
    audio_events: List[KeyPressAudioEvent] = []

    def advance_misses(col: int, up_to_time: float) -> None:
        q = col_queues[col]
        while col_ptr[col] < len(q):
            idx = q[col_ptr[col]]
            obj = objs[idx]
            if obj.start_time + hw.wmiss < up_to_time:
                st = states[idx]
                if not st.judged:
                    st.judged = True
                    st.missed = True
                    st.dropped = True
                    st.hit_time = obj.start_time + hw.wmiss
                    st.missing_start_time = st.hit_time
                    hit_events.append(HitEvent(obj.start_time + hw.wmiss, col, "0", hw.wmiss))
                    if is_split_ln and obj.is_hold:
                        hit_events.append(HitEvent(max(obj.start_time + hw.wmiss, obj.end_time), col, "0", hw.wmiss, is_hold_end=True))
                col_ptr[col] += 1
            else:
                break

    def finish_held_ln(col: int, t_now: float, released: bool) -> None:
        idx = active_hold[col]
        if idx is None:
            return
        obj = objs[idx]
        st = states[idx]
        if released:
            if t_now >= obj.end_time - hw.wmiss * 1.5:
                tail_err = abs(t_now - obj.end_time)
                if is_split_ln:
                    # TailNote.RELEASE_WINDOW_LENIENCE = 1.5 (DrawableHoldNoteTail.cs:58-60)
                    j = _judge_error(tail_err / 1.5, hw)
                    if (st.dropped or st.head_missed) and j not in ("0", "50"):
                        j = "50"
                else:
                    # osu!stable ScoreV1 averages raw |head_err| and |tail_err| without /1.5 (verified N=150)
                    combined = (abs(st.head_error) + tail_err) * 0.5
                    j = _judge_error(combined, hw)
                st.judged = True
                if j == "0":
                    st.missed = True
                st.holding = False
                st.hit_time = t_now
                st.release_time = t_now
                hit_events.append(HitEvent(t_now, col, j, t_now - obj.end_time, is_hold_end=True))
            else:
                # Released early
                st.dropped = True
                st.holding = False
                st.release_time = t_now
                st.missing_start_time = t_now
                st.judged = True
                if (not is_split_ln) and t_now >= obj.end_time - hw.wmiss * 2.0:
                    hit_events.append(HitEvent(t_now, col, "50", t_now - obj.end_time, is_hold_end=True))
                else:
                    st.missed = True
                    hit_events.append(HitEvent(t_now, col, "0", t_now - obj.end_time, is_hold_end=True))
            active_hold[col] = None
        else:
            over_lim = (hw.w50 * 1.5) if is_split_ln else (hw.wmiss * 1.5)
            if t_now > obj.end_time + over_lim:
                # Held past release window
                st.judged = True
                st.holding = False
                st.hit_time = obj.end_time + over_lim
                st.release_time = st.hit_time
                oj = "0" if is_split_ln else "50"
                if is_split_ln:
                    st.missed = True
                hit_events.append(HitEvent(st.hit_time, col, oj, over_lim, is_hold_end=True))
                active_hold[col] = None

    prev_mask = 0
    for f in frames:
        t = f.time_ms
        mask = f.key_mask
        for col in range(k):
            bit = 1 << col
            was_down = (prev_mask & bit) != 0
            is_down = (mask & bit) != 0

            if not is_down and was_down:
                col_release_times[col].append(t)

            # Check overdue LN release
            if active_hold[col] is not None:
                finish_held_ln(col, t, released=(not is_down and was_down))

            advance_misses(col, t)

            # Key press edge
            if is_down and not was_down:
                q = col_queues[col]
                # OrderedHitPolicy: a note is not hittable once t >= next_obj.start_time
                while col_ptr[col] + 1 < len(q):
                    i1 = q[col_ptr[col]]
                    i2 = q[col_ptr[col] + 1]
                    if t >= objs[i2].start_time:
                        st1 = states[i1]
                        if not st1.judged:
                            st1.judged = True
                            st1.missed = True
                            st1.dropped = True
                            st1.hit_time = t
                            st1.missing_start_time = t
                            hit_events.append(HitEvent(t, col, "0", t - objs[i1].start_time))
                        col_ptr[col] += 1
                    else:
                        break
                tp_idx = bm.timing_points[max(0, bisect.bisect_right(bm.timing_times, t) - 1)] if bm.timing_times else None
                default_sset = tp_idx.sample_set if tp_idx else bm.sample_set
                default_sidx = tp_idx.sample_index if tp_idx else 0
                default_vol = tp_idx.volume if tp_idx else 1.0

                if col_ptr[col] < len(q):
                    idx = q[col_ptr[col]]
                    obj = objs[idx]
                    dt = t - obj.start_time
                    if abs(dt) <= hw.wmiss:
                        st = states[idx]
                        audio_events.append(
                            KeyPressAudioEvent(
                                time_ms=t,
                                column=col,
                                hitsound=obj.hitsound,
                                sample_set=obj.sample_set or default_sset,
                                addition_set=obj.addition_set or obj.sample_set or default_sset,
                                custom_index=obj.custom_index or default_sidx,
                                volume=obj.volume if obj.volume > 0 else default_vol,
                                sample_file=obj.sample_file,
                            )
                        )
                        if obj.is_hold:
                            st.holding = True
                            st.head_error = dt
                            st.hit_time = t
                            st.press_time = t
                            if is_split_ln:
                                hj = _judge_error(abs(dt), hw)
                                if hj == "0":
                                    st.head_missed = True
                                hit_events.append(HitEvent(t, col, hj, dt))
                            active_hold[col] = idx
                            col_ptr[col] += 1
                        else:
                            j = _judge_error(abs(dt), hw)
                            st.judged = True
                            st.hit_time = t
                            if j == "0":
                                st.missed = True
                            hit_events.append(HitEvent(t, col, j, dt))
                            col_ptr[col] += 1
                    else:
                        audio_events.append(
                            KeyPressAudioEvent(
                                time_ms=t,
                                column=col,
                                hitsound=0,
                                sample_set=default_sset,
                                addition_set=default_sset,
                                custom_index=default_sidx,
                                volume=default_vol * 0.6,
                                sample_file="",
                            )
                        )
                else:
                    audio_events.append(
                        KeyPressAudioEvent(
                            time_ms=t,
                            column=col,
                            hitsound=0,
                            sample_set=default_sset,
                            addition_set=default_sset,
                            custom_index=default_sidx,
                            volume=default_vol * 0.6,
                            sample_file="",
                        )
                    )
        prev_mask = mask

    end_t = bm.last_object_time + 1000.0
    for col in range(k):
        finish_held_ln(col, end_t, released=False)
        advance_misses(col, end_t)

    hit_events.sort(key=lambda e: e.time_ms)
    hit_event_times = [e.time_ms for e in hit_events]

    # Precompute combo, live score (osu!stable ScoreV1 Base + Bonus), accuracy, hp, early/late
    cum_combo: List[int] = []
    cum_max_combo: List[int] = []
    cum_score: List[int] = []
    cum_acc: List[float] = []
    cum_counts: List[tuple[int, int, int, int, int, int]] = []
    cum_hp: List[float] = []
    cum_early: List[int] = []
    cum_late: List[int] = []
    cum_last_combo_time: List[float] = []
    cum_last_break_time: List[float] = []
    last_combo_t = -1e9
    last_break_t = -1e9

    combo = 0
    max_combo = 0
    hp = 1.0
    hp_delta = {
        "300g": 0.015,
        "300": 0.010,
        "200": 0.004,
        "100": -0.012,
        "50": -0.035,
        "0": -0.085,
    }
    c300g = c300 = c200 = c100 = c50 = c0 = 0
    early_cnt = 0
    late_cnt = 0
    total_notes = max(1, sum(2 if (is_split_ln and o.is_hold) else 1 for o in objs))
    mod_mult = 1.0
    if replay.mods & 2:  # EZ
        mod_mult *= 0.5
    if replay.mods & 1:  # NF
        mod_mult *= 0.5
    if replay.mods & (256 | (1 << 31)):  # HT | DC
        mod_mult *= 0.5

    log4_max = math.log(400.0) / math.log(4.0)
    max_combo_score_total = sum(
        300.0 * max(0.5, min(log4_max, math.log(idx_n) / math.log(4.0)))
        for idx_n in range(1, total_notes + 1)
    ) or 1.0
    cum_combo_score_v2 = 0.0
    final_score = 0
    final_acc = 100.0

    bonus = 100.0
    score_f = 0.0
    scorev1_params = {
        "300g": (320.0, 32.0, 2.0, 0.0),
        "300": (300.0, 32.0, 1.0, 0.0),
        "200": (200.0, 16.0, 0.0, 8.0),
        "100": (100.0, 8.0, 0.0, 24.0),
        "50": (50.0, 4.0, 0.0, 44.0),
        "0": (0.0, 0.0, 0.0, 100.0),
    }

    for ev in hit_events:
        if ev.judgement == "0":
            if combo > 0:
                last_break_t = ev.time_ms
            combo = 0
            c0 += 1
        else:
            combo += 1
            last_combo_t = ev.time_ms
            if ev.judgement == "300g":
                c300g += 1
            elif ev.judgement == "300":
                c300 += 1
            elif ev.judgement == "200":
                c200 += 1
            elif ev.judgement == "100":
                c100 += 1
            elif ev.judgement == "50":
                c50 += 1

        if ev.judgement in ("100", "50"):
            if ev.error_ms < 0.0:
                early_cnt += 1
            elif ev.error_ms > 0.0:
                late_cnt += 1

        hv, hbv, hb, hpun = scorev1_params[ev.judgement]
        done = c300g + c300 + c200 + c100 + c50 + c0
        if is_split_ln:
            acc_norm = (305.0 * c300g + 300.0 * c300 + 200.0 * c200 + 100.0 * c100 + 50.0 * c50) / (305.0 * max(1, done))
            acc = acc_norm * 100.0
            if ev.judgement != "0":
                base_c = min(300.0, hv)
                lv = max(0.5, min(log4_max, math.log(max(1, combo)) / math.log(4.0)))
                cum_combo_score_v2 += base_c * lv
            combo_prog = cum_combo_score_v2 / max_combo_score_total
            acc_prog = done / float(total_notes)
            w_combo, w_acc = (150_000.0, 850_000.0) if mode == "lazer" else (200_000.0, 800_000.0)
            live_score = int(round((w_combo * combo_prog + w_acc * (acc_norm ** (2.0 + 2.0 * acc_norm)) * acc_prog) * mod_mult))
        else:
            if combo > 0 and combo % 384 == 0:
                bonus = 100.0
            bonus = max(0.0, min(100.0, bonus + hb - hpun))
            base_part = (500_000.0 * mod_mult / total_notes) * (hv / 320.0)
            bonus_part = (500_000.0 * mod_mult / total_notes) * (hbv * math.sqrt(bonus) / 320.0)
            score_f += base_part + bonus_part
            live_score = int(round(score_f))
            acc = (
                (300.0 * (c300g + c300) + 200.0 * c200 + 100.0 * c100 + 50.0 * c50)
                / (300.0 * max(1, done))
                * 100.0
            )
        final_score = live_score
        final_acc = acc
        hp = max(0.05, min(1.0, hp + hp_delta.get(ev.judgement, 0.0)))
        if combo > max_combo:
            max_combo = combo
        cum_combo.append(combo)
        cum_max_combo.append(max_combo)
        cum_score.append(live_score)
        cum_acc.append(acc)
        cum_counts.append((c300g, c300, c200, c100, c50, c0))
        cum_hp.append(hp)
        cum_early.append(early_cnt)
        cum_late.append(late_cnt)
        cum_last_combo_time.append(last_combo_t)
        cum_last_break_time.append(last_break_t)

    audio_events.sort(key=lambda e: e.time_ms)
    return SimTimeline(
        frame_times=frame_times,
        frame_masks=frame_masks,
        object_states=states,
        hit_events=hit_events,
        hit_event_times=hit_event_times,
        audio_events=audio_events,
        cum_combo=cum_combo,
        cum_max_combo=cum_max_combo,
        cum_score=cum_score,
        cum_acc=cum_acc,
        cum_counts=cum_counts,
        cum_hp=cum_hp,
        cum_early=cum_early,
        cum_late=cum_late,
        cum_last_combo_time=cum_last_combo_time,
        cum_last_break_time=cum_last_break_time,
        col_release_times=col_release_times,
        audio_event_times=[e.time_ms for e in audio_events],
        hit_windows=hw,
        score_mode=mode,
        final_score=final_score,
        final_acc=final_acc,
    )
