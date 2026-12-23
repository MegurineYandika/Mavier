#pragma once

#include "beatmap.hpp"

#include <string>
#include <vector>

namespace mc {

// Decodes map audio + skin hitsounds via FFmpeg, resamples for HT/DT/NC, mixes, and writes a temp WAV.
std::string build_mixed_audio_wav(
    const Beatmap& bm,
    const std::vector<double>& audio_event_times_ms,
    double video_start_map_ms,
    double total_video_sec,
    double rate,
    bool preserve_pitch,
    const std::string& skin_path
);

} // namespace mc
