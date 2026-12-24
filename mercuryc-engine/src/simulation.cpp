#include "simulation.hpp"

#include <algorithm>
#include <cmath>

namespace mc {

namespace {

double difficulty_range(double od, double min_val, double mid_val, double max_val) {
    if (od > 5.0) return mid_val + (max_val - mid_val) * (od - 5.0) / 5.0;
    if (od < 5.0) return mid_val + (mid_val - min_val) * (od - 5.0) / 5.0;
    return mid_val;
}

HitWindows compute_hit_windows(double od, uint32_t mods, double rate, bool lazer_windows) {
    double diff_mult = 1.0;
    if (mods & ModEasy) diff_mult = 1.0 / 1.4;
    else if (mods & ModHardRock) diff_mult = 1.4;
    if (rate <= 0.0) rate = 1.0;
    double total_mult = rate / diff_mult;
    auto w = [total_mult](double base) { return std::floor(base * total_mult) + 0.5; };
    if (lazer_windows) {
        return HitWindows{
            w(difficulty_range(od, 22.4, 19.4, 13.9)),
            w(64.0 - 3.0 * od),
            w(97.0 - 3.0 * od),
            w(127.0 - 3.0 * od),
            w(151.0 - 3.0 * od),
            w(188.0 - 3.0 * od),
        };
    }
    double inv_od = std::clamp(10.0 - od, 0.0, 10.0);
    return HitWindows{
        w(16.0),
        w(34.0 + 3.0 * inv_od),
        w(67.0 + 3.0 * inv_od),
        w(97.0 + 3.0 * inv_od),
        w(121.0 + 3.0 * inv_od),
        w(158.0 + 3.0 * inv_od),
    };
}

std::string judge_error(double abs_err, const HitWindows& hw) {
    if (abs_err <= hw.w300g) return "300g";
    if (abs_err <= hw.w300) return "300";
    if (abs_err <= hw.w200) return "200";
    if (abs_err <= hw.w100) return "100";
    if (abs_err <= hw.w50) return "50";
    return "0";
}

} // namespace

uint32_t SimTimeline::key_mask_at(double t_map_ms) const {
    if (frame_times.empty()) return 0;
    auto it = std::upper_bound(frame_times.begin(), frame_times.end(), t_map_ms);
    if (it == frame_times.begin()) return 0;
    return frame_masks[static_cast<size_t>((it - frame_times.begin()) - 1)];
}

void SimTimeline::stats_at(double t_map_ms, int& combo, int& score, double& acc, const HitEvent*& last_ev) const {
    if (event_times.empty()) {
        combo = 0; score = 0; acc = 100.0; last_ev = nullptr;
        return;
    }
    auto it = std::upper_bound(event_times.begin(), event_times.end(), t_map_ms);
    if (it == event_times.begin()) {
        combo = 0; score = 0; acc = 100.0; last_ev = nullptr;
        return;
    }
    size_t idx = static_cast<size_t>((it - event_times.begin()) - 1);
    combo = cum_combo[idx];
    score = cum_score[idx];
    acc = cum_acc[idx];
    last_ev = &hit_events[idx];
}

void SimTimeline::extended_stats_at(double t_map_ms, std::array<int, 6>& counts, double& hp) const {
    if (event_times.empty()) {
        counts = {0, 0, 0, 0, 0, 0};
        hp = 1.0;
        return;
    }
    auto it = std::upper_bound(event_times.begin(), event_times.end(), t_map_ms);
    if (it == event_times.begin()) {
        counts = {0, 0, 0, 0, 0, 0};
        hp = 1.0;
        return;
    }
    size_t idx = static_cast<size_t>((it - event_times.begin()) - 1);
    counts = cum_counts[idx];
    hp = cum_hp[idx];
}

int SimTimeline::max_combo_at(double t_map_ms) const {
    if (event_times.empty()) return 0;
    auto it = std::upper_bound(event_times.begin(), event_times.end(), t_map_ms);
    if (it == event_times.begin()) return 0;
    size_t idx = static_cast<size_t>((it - event_times.begin()) - 1);
    return cum_max_combo[idx];
}

void SimTimeline::early_late_at(double t_map_ms, int& early, int& late) const {
    if (event_times.empty()) {
        early = 0; late = 0;
        return;
    }
    auto it = std::upper_bound(event_times.begin(), event_times.end(), t_map_ms);
    if (it == event_times.begin()) {
        early = 0; late = 0;
        return;
    }
    size_t idx = static_cast<size_t>((it - event_times.begin()) - 1);
    early = cum_early[idx];
    late = cum_late[idx];
}

double SimTimeline::last_release_before(int col, double t_map_ms) const {
    if (col < 0 || static_cast<size_t>(col) >= col_release_times.size()) return -1e9;
    const auto& rts = col_release_times[col];
    if (rts.empty()) return -1e9;
    auto it = std::upper_bound(rts.begin(), rts.end(), t_map_ms);
    if (it == rts.begin()) return -1e9;
    return *(it - 1);
}

void SimTimeline::combo_anim_at(double t_map_ms, double& last_combo_t, double& last_break_t) const {
    if (event_times.empty()) {
        last_combo_t = -1e9; last_break_t = -1e9;
        return;
    }
    auto it = std::upper_bound(event_times.begin(), event_times.end(), t_map_ms);
    if (it == event_times.begin()) {
        last_combo_t = -1e9; last_break_t = -1e9;
        return;
    }
    size_t idx = static_cast<size_t>((it - event_times.begin()) - 1);
    last_combo_t = cum_last_combo_time[idx];
    last_break_t = cum_last_break_time[idx];
}

int SimTimeline::kps_at(double t_map_ms, double rate) const {
    if (press_times.empty()) return 0;
    double win_ms = 1000.0 * std::max(0.25, rate);
    auto lo = std::lower_bound(press_times.begin(), press_times.end(), t_map_ms - win_ms);
    auto hi = std::upper_bound(press_times.begin(), press_times.end(), t_map_ms);
    return static_cast<int>(hi - lo);
}

std::vector<HitEvent> SimTimeline::recent_hit_events(double t_map_ms, double window_ms, size_t max_items) const {
    std::vector<HitEvent> out;
    if (event_times.empty()) return out;
    auto hi = std::upper_bound(event_times.begin(), event_times.end(), t_map_ms);
    auto lo = std::lower_bound(event_times.begin(), hi, t_map_ms - window_ms);
    size_t start = static_cast<size_t>(lo - event_times.begin());
    size_t end = static_cast<size_t>(hi - event_times.begin());
    if (end - start > max_items) start = end - max_items;
    out.assign(hit_events.begin() + start, hit_events.begin() + end);
    return out;
}

SimTimeline simulate_replay(const Beatmap& bm, const Replay& rep, bool lazer_windows, const std::string& score_mode) {
    std::string mode_init = score_mode;
    for (auto& ch : mode_init) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (mode_init != "v1" && mode_init != "v2" && mode_init != "lazer") {
        if (lazer_windows) mode_init = "lazer";
        else if (rep.mods & ModScoreV2) mode_init = "v2";
        else mode_init = "v1";
    }
    const bool is_split_ln_sim = (mode_init == "v2" || mode_init == "lazer");
    SimTimeline sim;
    // ManiaHitWindows.cs: ScoreV2 uses OD-dependent 300g window (same as Lazer); Classic fixed 16.5ms is V1-only
    sim.hit_windows = compute_hit_windows(bm.overall_difficulty, rep.mods, rep.rate_multiplier(), lazer_windows || is_split_ln_sim);
    const HitWindows& hw = sim.hit_windows;
    const size_t n_objs = bm.hit_objects.size();
    sim.object_states.resize(n_objs);

    std::vector<std::vector<size_t>> col_objs(std::max(1, bm.key_count));
    for (size_t i = 0; i < n_objs; ++i) {
        int col = std::clamp(bm.hit_objects[i].column, 0, bm.key_count - 1);
        col_objs[col].push_back(i);
    }

    sim.frame_times.reserve(rep.frames.size());
    sim.frame_masks.reserve(rep.frames.size());

    struct PressEv { double t; int col; };
    struct RelEv { double t; int col; };
    std::vector<std::vector<double>> col_presses(bm.key_count);
    std::vector<std::vector<double>> col_releases(bm.key_count);

    uint32_t prev_mask = 0;
    for (const auto& fr : rep.frames) {
        sim.frame_times.push_back(fr.time_ms);
        sim.frame_masks.push_back(fr.key_mask);
        uint32_t pressed = fr.key_mask & (~prev_mask);
        uint32_t released = prev_mask & (~fr.key_mask);
        for (int c = 0; c < bm.key_count; ++c) {
            if (pressed & (1U << c)) {
                col_presses[c].push_back(fr.time_ms);
                sim.press_times.push_back(fr.time_ms);
                sim.audio_event_times.push_back(fr.time_ms);
            }
            if (released & (1U << c)) {
                col_releases[c].push_back(fr.time_ms);
            }
        }
        prev_mask = fr.key_mask;
    }
    sim.col_release_times = col_releases;

    for (int col = 0; col < bm.key_count; ++col) {
        const auto& objs = col_objs[col];
        const auto& presses = col_presses[col];
        const auto& releases = col_releases[col];
        size_t pi = 0;

        for (size_t k_idx = 0; k_idx < objs.size(); ++k_idx) {
            size_t oi = objs[k_idx];
            const auto& obj = bm.hit_objects[oi];
            ObjectState& st = sim.object_states[oi];

            while (pi < presses.size() && presses[pi] < obj.start_time - hw.wmiss) {
                ++pi;
            }
            if (pi >= presses.size() || presses[pi] > obj.start_time + hw.wmiss) {
                st.missed = true;
                st.dropped = true;
                st.has_hit_time = true;
                st.hit_time = obj.start_time + hw.wmiss;
                st.has_missing_time = true;
                st.missing_start_time = st.hit_time;
                sim.hit_events.push_back(HitEvent{st.hit_time, col, "0", hw.wmiss, false});
                if (is_split_ln_sim && obj.is_hold) {
                    sim.hit_events.push_back(HitEvent{std::max(st.hit_time, obj.end_time), col, "0", hw.wmiss, true});
                }
                continue;
            }
            if (k_idx + 1 < objs.size()) {
                const auto& next_obj = bm.hit_objects[objs[k_idx + 1]];
                // OrderedHitPolicy: note is not hittable once press_time >= next_obj.start_time
                if (presses[pi] >= next_obj.start_time) {
                    st.missed = true;
                    st.dropped = true;
                    st.has_hit_time = true;
                    st.hit_time = presses[pi];
                    st.has_missing_time = true;
                    st.missing_start_time = presses[pi];
                    sim.hit_events.push_back(HitEvent{presses[pi], col, "0", presses[pi] - obj.start_time, false});
                    if (is_split_ln_sim && obj.is_hold) {
                        sim.hit_events.push_back(HitEvent{std::max(presses[pi], obj.end_time), col, "0", presses[pi] - obj.end_time, true});
                    }
                    continue;
                }
            }

            double pt = presses[pi++];
            double err = pt - obj.start_time;
            std::string j = judge_error(std::abs(err), hw);
            st.has_press_time = true;
            st.press_time = pt;
            st.has_hit_time = true;
            st.hit_time = pt;

            if (!obj.is_hold) {
                if (j == "0") st.missed = true;
                sim.hit_events.push_back(HitEvent{pt, col, j, err, false});
            } else {
                // Find first release >= pt (1 combined judgement per LN matching osu!stable)
                auto rit = std::lower_bound(releases.begin(), releases.end(), pt);
                double rel_t = (rit != releases.end()) ? *rit : (obj.end_time + hw.wmiss * 1.5 + 100.0);
                double rel_err = rel_t - obj.end_time;
                st.has_release_time = true;
                st.release_time = std::min(rel_t, obj.end_time + hw.wmiss * 1.5);

                double over_lim = is_split_ln_sim ? (hw.w50 * 1.5) : (hw.wmiss * 1.5);
                if (j == "0") {
                    st.missed = true;
                    st.dropped = true;
                    st.has_missing_time = true;
                    st.missing_start_time = pt;
                    sim.hit_events.push_back(HitEvent{pt, col, "0", err, false});
                    if (is_split_ln_sim) {
                        if (rel_t > obj.end_time + over_lim) {
                            double over_t = obj.end_time + over_lim;
                            st.hit_time = over_t;
                            st.release_time = over_t;
                            sim.hit_events.push_back(HitEvent{over_t, col, "0", over_lim, true});
                        } else if (rel_t >= obj.end_time - hw.wmiss * 1.5) {
                            st.hit_time = rel_t;
                            st.release_time = rel_t;
                            sim.hit_events.push_back(HitEvent{rel_t, col, "50", rel_err, true});
                        } else {
                            sim.hit_events.push_back(HitEvent{rel_t, col, "0", rel_err, true});
                        }
                    }
                } else {
                    if (is_split_ln_sim) {
                        sim.hit_events.push_back(HitEvent{pt, col, j, err, false});
                    }
                    if (rel_t > obj.end_time + over_lim) {
                        double over_t = obj.end_time + over_lim;
                        st.hit_time = over_t;
                        st.release_time = over_t;
                        sim.hit_events.push_back(HitEvent{over_t, col, is_split_ln_sim ? "0" : "50", over_lim, true});
                    } else if (rel_t >= obj.end_time - hw.wmiss * 1.5) {
                        std::string cj = is_split_ln_sim
                            ? judge_error(std::abs(rel_err) / 1.5, hw)
                            : judge_error((std::abs(err) + std::abs(rel_err)) * 0.5, hw);
                        st.hit_time = rel_t;
                        st.release_time = rel_t;
                        sim.hit_events.push_back(HitEvent{rel_t, col, cj, rel_err, true});
                    } else if (!is_split_ln_sim && rel_t >= obj.end_time - hw.wmiss * 2.0) {
                        st.dropped = true;
                        st.has_missing_time = true;
                        st.missing_start_time = rel_t;
                        st.hit_time = rel_t;
                        st.release_time = rel_t;
                        sim.hit_events.push_back(HitEvent{rel_t, col, "50", rel_err, true});
                    } else {
                        st.dropped = true;
                        st.missed = true;
                        st.has_missing_time = true;
                        st.missing_start_time = rel_t;
                        st.hit_time = rel_t;
                        st.release_time = rel_t;
                        sim.hit_events.push_back(HitEvent{rel_t, col, "0", rel_err, true});
                    }
                }
            }
        }
    }

    std::sort(sim.hit_events.begin(), sim.hit_events.end(), [](const HitEvent& a, const HitEvent& b) {
        return a.time_ms < b.time_ms;
    });

    int combo = 0;
    int max_combo = 0;
    double bonus = 100.0;
    std::string mode = score_mode;
    for (auto& ch : mode) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    if (mode != "v1" && mode != "v2" && mode != "lazer") {
        if (lazer_windows) mode = "lazer";
        else if (rep.mods & ModScoreV2) mode = "v2";
        else mode = "v1";
    }
    bool is_split_ln = (mode == "v2" || mode == "lazer");
    sim.score_mode = mode;

    size_t total_judgements = 0;
    for (const auto& o : bm.hit_objects) total_judgements += (is_split_ln && o.is_hold) ? 2 : 1;
    double total_notes = static_cast<double>(std::max<size_t>(1, total_judgements));
    double mod_mult = 1.0;
    if (rep.mods & ModEasy) mod_mult *= 0.5;
    if (rep.mods & 1U) mod_mult *= 0.5;        // NoFail
    if (rep.mods & (256U | (1U << 31))) mod_mult *= 0.5; // HalfTime | Daycore
    double log4_max = std::log(400.0) / std::log(4.0);
    double max_combo_score_total = 0.0;
    for (size_t idx_n = 1; idx_n <= std::max<size_t>(1, total_judgements); ++idx_n) {
        double lv = std::clamp(std::log(static_cast<double>(idx_n)) / std::log(4.0), 0.5, log4_max);
        max_combo_score_total += 300.0 * lv;
    }
    if (max_combo_score_total <= 0.0) max_combo_score_total = 1.0;
    double cum_combo_score_v2 = 0.0;
    double score_f = 0.0;
    std::array<int, 6> counts{0, 0, 0, 0, 0, 0};
    int early_cnt = 0;
    int late_cnt = 0;
    double hp = 1.0;

    sim.event_times.reserve(sim.hit_events.size());
    sim.cum_combo.reserve(sim.hit_events.size());
    sim.cum_max_combo.reserve(sim.hit_events.size());
    sim.cum_score.reserve(sim.hit_events.size());
    sim.cum_acc.reserve(sim.hit_events.size());
    sim.cum_counts.reserve(sim.hit_events.size());
    sim.cum_hp.reserve(sim.hit_events.size());
    sim.cum_early.reserve(sim.hit_events.size());
    sim.cum_late.reserve(sim.hit_events.size());
    sim.cum_last_combo_time.reserve(sim.hit_events.size());
    sim.cum_last_break_time.reserve(sim.hit_events.size());
    double last_combo_t = -1e9;
    double last_break_t = -1e9;

    for (const auto& ev : sim.hit_events) {
        double hv = 0.0, hbv = 0.0, hb = 0.0, hpun = 0.0;
        if (ev.judgement == "300g") { counts[0]++; combo++; last_combo_t = ev.time_ms; hv = 320.0; hbv = 32.0; hb = 2.0; hpun = 0.0; hp += 0.015; }
        else if (ev.judgement == "300") { counts[1]++; combo++; last_combo_t = ev.time_ms; hv = 300.0; hbv = 32.0; hb = 1.0; hpun = 0.0; hp += 0.010; }
        else if (ev.judgement == "200") { counts[2]++; combo++; last_combo_t = ev.time_ms; hv = 200.0; hbv = 16.0; hb = 0.0; hpun = 8.0; hp += 0.004; }
        else if (ev.judgement == "100") { counts[3]++; combo++; last_combo_t = ev.time_ms; hv = 100.0; hbv = 8.0; hb = 0.0; hpun = 24.0; hp -= 0.012; }
        else if (ev.judgement == "50") { counts[4]++; combo++; last_combo_t = ev.time_ms; hv = 50.0; hbv = 4.0; hb = 0.0; hpun = 44.0; hp -= 0.035; }
        else { if (combo > 0) last_break_t = ev.time_ms; counts[5]++; combo = 0; hv = 0.0; hbv = 0.0; hb = 0.0; hpun = 100.0; hp -= 0.085; }

        if (ev.judgement == "100" || ev.judgement == "50") {
            if (ev.error_ms < 0.0) ++early_cnt;
            else if (ev.error_ms > 0.0) ++late_cnt;
        }

        hp = std::clamp(hp, 0.05, 1.0);
        int total_h = counts[0] + counts[1] + counts[2] + counts[3] + counts[4] + counts[5];
        double acc = 100.0;
        int live_score = 0;
        if (is_split_ln) {
            double acc_norm = (total_h > 0)
                ? (305.0 * counts[0] + 300.0 * counts[1] + 200.0 * counts[2] + 100.0 * counts[3] + 50.0 * counts[4]) / (305.0 * total_h)
                : 1.0;
            acc = acc_norm * 100.0;
            if (ev.judgement != "0") {
                double base_c = std::min(300.0, hv);
                double lv = std::clamp(std::log(std::max(1.0, static_cast<double>(combo))) / std::log(4.0), 0.5, log4_max);
                cum_combo_score_v2 += base_c * lv;
            }
            double combo_prog = cum_combo_score_v2 / max_combo_score_total;
            double acc_prog = static_cast<double>(total_h) / total_notes;
            double w_combo = (mode == "lazer") ? 150000.0 : 200000.0;
            double w_acc   = (mode == "lazer") ? 850000.0 : 800000.0;
            live_score = static_cast<int>(std::llround((w_combo * combo_prog + w_acc * std::pow(acc_norm, 2.0 + 2.0 * acc_norm) * acc_prog) * mod_mult));
        } else {
            if (combo > 0 && combo % 384 == 0) bonus = 100.0;
            bonus = std::clamp(bonus + hb - hpun, 0.0, 100.0);
            score_f += (500000.0 * mod_mult / total_notes) * (hv / 320.0) +
                       (500000.0 * mod_mult / total_notes) * (hbv * std::sqrt(bonus) / 320.0);
            live_score = static_cast<int>(std::llround(score_f));
            if (total_h > 0) {
                double num = 300.0 * (counts[0] + counts[1]) + 200.0 * counts[2] + 100.0 * counts[3] + 50.0 * counts[4];
                acc = (num / (300.0 * total_h)) * 100.0;
            }
        }
        sim.final_score = live_score;
        sim.final_acc = acc;

        if (combo > max_combo) max_combo = combo;
        sim.event_times.push_back(ev.time_ms);
        sim.cum_combo.push_back(combo);
        sim.cum_max_combo.push_back(max_combo);
        sim.cum_score.push_back(live_score);
        sim.cum_acc.push_back(acc);
        sim.cum_counts.push_back(counts);
        sim.cum_hp.push_back(hp);
        sim.cum_early.push_back(early_cnt);
        sim.cum_late.push_back(late_cnt);
        sim.cum_last_combo_time.push_back(last_combo_t);
        sim.cum_last_break_time.push_back(last_break_t);
    }

    return sim;
}

} // namespace mc
