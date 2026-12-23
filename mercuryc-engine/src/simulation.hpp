#pragma once

#include "beatmap.hpp"
#include "replay.hpp"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace mc {

struct HitWindows {
    double w300g = 16.0;
    double w300 = 40.0;
    double w200 = 73.0;
    double w100 = 103.0;
    double w50 = 127.0;
    double wmiss = 164.0;
};

struct HitEvent {
    double time_ms = 0.0;
    int column = 0;
    std::string judgement; // "300g","300","200","100","50","0"
    double error_ms = 0.0;
    bool is_hold_end = false;
};

struct ObjectState {
    bool has_hit_time = false;
    double hit_time = 0.0;
    bool has_press_time = false;
    double press_time = 0.0;
    bool has_release_time = false;
    double release_time = 0.0;
    bool missed = false;
    bool dropped = false;
    bool has_missing_time = false;
    double missing_start_time = 0.0;
};

struct SimTimeline {
    HitWindows hit_windows;
    std::vector<ObjectState> object_states;
    std::vector<HitEvent> hit_events;
    std::vector<double> audio_event_times;

    std::vector<double> event_times;
    std::vector<int> cum_combo;
    std::vector<int> cum_max_combo;
    std::vector<int> cum_score;
    std::vector<double> cum_acc;
    std::vector<std::array<int, 6>> cum_counts;
    std::vector<double> cum_hp;
    std::vector<int> cum_early;
    std::vector<int> cum_late;
    std::vector<double> cum_last_combo_time;
    std::vector<double> cum_last_break_time;
    std::vector<std::vector<double>> col_release_times;

    std::vector<double> frame_times;
    std::vector<uint32_t> frame_masks;
    std::vector<double> press_times;
    std::string score_mode = "v1";
    int final_score = 0;
    double final_acc = 100.0;

    uint32_t key_mask_at(double t_map_ms) const;
    void stats_at(double t_map_ms, int& combo, int& score, double& acc, const HitEvent*& last_ev) const;
    void extended_stats_at(double t_map_ms, std::array<int, 6>& counts, double& hp) const;
    void early_late_at(double t_map_ms, int& early, int& late) const;
    int max_combo_at(double t_map_ms) const;
    double last_release_before(int col, double t_map_ms) const;
    void combo_anim_at(double t_map_ms, double& last_combo_t, double& last_break_t) const;
    int kps_at(double t_map_ms, double rate) const;
    std::vector<HitEvent> recent_hit_events(double t_map_ms, double window_ms, size_t max_items) const;
};

SimTimeline simulate_replay(const Beatmap& bm, const Replay& rep, bool lazer_windows = false, const std::string& score_mode = "auto");

} // namespace mc
