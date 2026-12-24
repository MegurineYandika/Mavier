#pragma once

#include "beatmap.hpp"
#include "config.hpp"
#include "difficulty.hpp"
#include "osuapi.hpp"
#include "renderer.hpp"
#include "replay.hpp"

#include <string>
#include <vector>

namespace mc {
namespace taiko {

constexpr double kVelocityMultiplier = 1.4;
constexpr double kBasePlayfieldH = 200.0;
constexpr double kDefaultNoteSize = 0.475;
constexpr double kStrongNoteScale = 1.0 / 0.65;

enum class ObjectKind {
    Don = 0,
    Kat,
    DrumRoll,
    Swell,
};

struct HitObject {
    int index = 0;
    ObjectKind kind = ObjectKind::Don;
    double start_time = 0.0;
    double end_time = 0.0;
    bool is_strong = false;
    double scroll_multiplier = 1.0;
    double tick_spacing = 0.0;
    std::vector<double> ticks;
    int required_hits = 0;
    int hit_sound = 0;
    int sample_set = 1;
    double volume = 1.0;
};

struct Barline {
    double time = 0.0;
    bool major = false;
    double scroll_multiplier = 1.0;
};

struct TaikoBeatmap {
    const Beatmap* source = nullptr;
    std::vector<HitObject> objects;
    std::vector<Barline> barlines;
    double od = 5.0;
    double hp = 5.0;
    double slider_mult = 1.4;
    double first_object_time = 0.0;
    double last_object_time = 0.0;
};

enum class Judgement {
    None = 0,
    Great,
    Ok,
    Miss,
};

struct HitWindows {
    double great = 34.5;
    double ok = 79.5;
    double miss = 94.5;
};

struct KeyFlash {
    double time_ms = 0.0;
    int key_bit = 0; // 1=LDon, 2=LKat, 4=RDon, 8=RKat
};

struct JudgeEvent {
    double time_ms = 0.0;
    Judgement judge = Judgement::None;
    bool is_strong = false;
    bool is_bonus = false;
    double error_ms = 0.0;
};

struct ObjectState {
    bool judged = false;
    double judge_time = 0.0;
    Judgement judge = Judgement::None;
    bool strong_bonus = false;
    int roll_hits = 0;
    int swell_hits = 0;
    bool swell_done = false;
};

struct StateSnapshot {
    double time_ms = 0.0;
    int score = 0;
    int combo = 0;
    int max_combo = 0;
    double accuracy = 100.0;
    double hp = 0.0;
    int great = 0;
    int ok = 0;
    int miss = 0;
    int bonus_hits = 0;
    double ur = 0.0;
};

struct HitErrorEvent {
    double time_ms = 0.0;
    double error_ms = 0.0;
    Judgement judge = Judgement::None;
};

struct SimTimeline {
    const TaikoBeatmap* beatmap = nullptr;
    HitWindows windows;
    std::vector<ObjectState> objects;
    std::vector<StateSnapshot> states;
    std::vector<double> state_times;
    std::vector<KeyFlash> key_flashes;
    std::vector<JudgeEvent> judge_events;
    std::vector<HitErrorEvent> hit_errors;
    std::vector<double> audio_event_times;
    int final_score = 0;
    double final_acc = 100.0;
    int max_combo = 0;
    double final_hp = 0.0;
    int great = 0;
    int ok = 0;
    int miss = 0;

    StateSnapshot state_at(double time_ms) const;
};

double difficulty_range(double difficulty, double min_v, double mid_v, double max_v);
double time_range(double aspect);
HitWindows compute_hit_windows(double od);
TaikoBeatmap convert(const Beatmap& bm, uint32_t mods);
SimTimeline simulate(const TaikoBeatmap& tb, const Replay& rep);

bool render_taiko_video(
    const TaikoBeatmap& tb,
    const Replay& rep,
    const SimTimeline& sim,
    const ResolvedMetadata& meta,
    const PlayerProfile& prof,
    const std::string& skin_path,
    const std::string& audio_wav_path,
    const std::string& out_mp4,
    double video_start_map_ms,
    double total_video_sec,
    const RenderConfig& cfg,
    RenderStats& out_stats,
    std::string& err
);

} // namespace taiko
} // namespace mc
