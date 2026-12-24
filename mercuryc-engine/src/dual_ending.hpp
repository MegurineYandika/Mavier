#pragma once

#include "beatmap.hpp"
#include "difficulty.hpp"
#include "osuapi.hpp"
#include "replay.hpp"
#include "simulation.hpp"
#include "skin.hpp"

#include <string>
#include <vector>

namespace mc {

struct PlayerEndStats {
    std::string name;
    std::string initials;
    std::string date;
    int score = 0;
    double acc = 100.0;
    int max_combo = 0;
    int pp = 0;
    double ur = 0.0;
    std::string grade = "S";
    ColorRGBA grade_col{255, 214, 70, 255};
    int counts[6] = {0, 0, 0, 0, 0, 0}; // MA, PR, GR, GD, BD, MS
    int early = 0;
    int late = 0;
    double ratio = 0.0;
    PlayerProfile profile;
};

struct DualEndingData {
    std::string map_title;
    std::string map_artist;
    std::string map_version;
    std::string map_creator;
    int keys = 4;
    double sr = 0.5;
    double hp = 5.0;
    double od = 8.0;
    int bpm = 120;
    std::string length_str = "0:00";
    std::string score_mode = "ScoreV1";
    std::vector<double> strains;
    std::string cover_path;
    PlayerEndStats p1;
    PlayerEndStats p2;
};

DualEndingData build_dual_ending_data(
    const Beatmap& bm,
    const Replay& rep1,
    const Replay& rep2,
    const ResolvedMetadata& meta1,
    const ResolvedMetadata& meta2,
    const PlayerProfile& prof1,
    const PlayerProfile& prof2,
    const SimTimeline& sim1,
    const SimTimeline& sim2,
    const std::vector<double>& strains
);

RGBAImage render_dual_ending_screen(const std::string& design, const DualEndingData& data);

} // namespace mc
