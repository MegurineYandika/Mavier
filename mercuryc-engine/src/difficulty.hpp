#pragma once

#include "beatmap.hpp"
#include "replay.hpp"

#include <string>
#include <vector>

namespace mc {

struct ResolvedMetadata {
    std::string title_unicode;
    std::string artist_unicode;
    std::string creator;
    std::string version;
    double star_rating = 0.5;
    double pp_achieved = 0.0;
    std::vector<std::string> mod_badges;
    bool from_api = false;
};

struct TimedDifficulty {
    std::vector<double> times_ms;
    std::vector<double> timed_sr;
    std::vector<double> graph_bins;
    double start_time_ms = 0.0;
    double end_time_ms = 1000.0;
    double final_sr = 0.5;

    double star_rating_at(double t_map_ms) const;
    double progress_at(double t_map_ms) const;
};

double calculate_mania_pp_from_counts(
    double star_rating, int c300g, int c300, int c200, int c100, int c50, int c_miss, uint32_t mods
);

TimedDifficulty compute_timed_difficulty_with_sc(
    const Beatmap& bm,
    const Replay& rep,
    int graph_bin_count,
    double target_sr,
    double& out_final_pp,
    bool& out_used_sc
);

ResolvedMetadata resolve_metadata_and_pp(
    const Beatmap& bm,
    const Replay& rep,
    bool offline,
    TimedDifficulty& out_td
);

} // namespace mc
