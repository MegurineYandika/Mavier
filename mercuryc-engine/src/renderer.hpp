#pragma once

#include "beatmap.hpp"
#include "config.hpp"
#include "difficulty.hpp"
#include "osuapi.hpp"
#include "replay.hpp"
#include "simulation.hpp"
#include "skin.hpp"

#include <string>

namespace mc {

struct RenderStats {
    int total_frames = 0;
    double render_sec = 0.0;
    double avg_fps = 0.0;
    std::string cuda_mode;
};

bool render_video(
    const Beatmap& bm,
    const Replay& rep,
    const SimTimeline& sim,
    const SkinTextures& skin,
    const ResolvedMetadata& meta,
    const PlayerProfile& prof,
    const TimedDifficulty& timed_diff,
    const std::string& audio_wav_path,
    const std::string& out_mp4,
    double video_start_map_ms,
    double total_video_sec,
    const RenderConfig& cfg,
    RenderStats& out_stats,
    std::string& err
);

bool render_compare_video(
    const Beatmap& bm,
    const Replay& rep1,
    const Replay& rep2,
    const SimTimeline& sim1,
    const SimTimeline& sim2,
    const SkinTextures& sk1,
    const SkinTextures& sk2,
    const ResolvedMetadata& meta1,
    const ResolvedMetadata& meta2,
    const PlayerProfile& prof1,
    const PlayerProfile& prof2,
    const TimedDifficulty& td1,
    const TimedDifficulty& td2,
    const std::string& audio_wav_path,
    const std::string& out_mp4,
    double video_start_map_ms,
    double total_video_sec,
    const RenderConfig& cfg,
    RenderStats& out_stats,
    std::string& err
);

} // namespace mc
