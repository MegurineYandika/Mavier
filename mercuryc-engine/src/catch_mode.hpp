#pragma once

#include "beatmap.hpp"
#include "config.hpp"
#include "difficulty.hpp"
#include "osuapi.hpp"
#include "renderer.hpp"
#include "replay.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace mc {
namespace catch_mode {

constexpr double kPlayfieldW = 512.0;
constexpr double kPlayfieldH = 384.0;
constexpr double kCatcherY = 340.0;
constexpr double kSpawnY = -100.0;
constexpr double kCatcherBaseSize = 106.75;
constexpr double kAllowedCatchRange = 0.8;
constexpr double kBaseDashSpeed = 1.0;
constexpr double kBaseWalkSpeed = 0.5;
constexpr int kRngSeed = 1337;

class LegacyRandom {
public:
    explicit LegacyRandom(int seed = kRngSeed);
    uint32_t next_uint();
    int next();
    double next_double();
    int next_range(int lower, int upper);

private:
    uint32_t x_, y_, z_, w_;
};

struct Vec2 {
    double x = 0.0;
    double y = 0.0;
};

struct SliderPath {
    std::vector<Vec2> points;
    std::vector<double> cum_length;
    double total_length = 0.0;
    double expected_len = 0.0;

    Vec2 position_at(double progress) const;
};

SliderPath build_slider_path(
    char curve_type,
    Vec2 start,
    const std::vector<std::pair<double, double>>& ctrl,
    double expected_len
);

enum class ObjectKind {
    Fruit = 0,
    Droplet,
    TinyDroplet,
    Banana,
};

struct HitObject {
    int index = 0;
    ObjectKind kind = ObjectKind::Fruit;
    double start_time = 0.0;
    double original_x = 0.0;
    double x_offset = 0.0;
    double effective_x = 0.0;
    int combo_idx = 0;
    int fruit_visual = 0; // 0=pear, 1=grapes, 2=apple, 3=orange, 4=banana
    bool hyper_dash = false;
    double hyper_target_x = 0.0;
    double dist_to_hyper_dash = 0.0;
    int hit_sound = 0;
    int sample_set = 1;
    double volume = 1.0;
};

struct CatchBeatmap {
    const Beatmap* source = nullptr;
    std::vector<HitObject> objects;
    double cs = 4.0;
    double ar = 5.0;
    double hp = 5.0;
    double scale = 0.5;
    double catch_width = 85.4;
    double time_preempt = 1200.0;
    double first_object_time = 0.0;
    double last_object_time = 0.0;
};

struct ObjectResult {
    bool judged = false;
    bool caught = false;
    double catch_time = 0.0;
    double plate_off_x = 0.0;
};

struct StateSnapshot {
    double time_ms = 0.0;
    int score = 0;
    int combo = 0;
    int max_combo = 0;
    double accuracy = 100.0;
    double hp = 1.0;
    int fruits = 0;
    int droplets = 0;
    int tiny_drops = 0;
    int tiny_miss = 0;
    int miss = 0;
    int bananas = 0;
    bool hyper_active = false;
    double hyper_target = 0.0;
};

struct PlateFruit {
    double catch_time = 0.0;
    double clear_time = 1e18;
    double off_x = 0.0;
    double stack_y = 0.0;
    int fruit_visual = 0;
    int combo_idx = 0;
    ObjectKind kind = ObjectKind::Fruit;
};

struct SimTimeline {
    const CatchBeatmap* beatmap = nullptr;
    const Replay* replay = nullptr;
    std::vector<ObjectResult> results;
    std::vector<StateSnapshot> states;
    std::vector<double> state_times;
    std::vector<PlateFruit> plate_fruits;
    std::vector<double> audio_event_times;
    int final_score = 0;
    double final_acc = 100.0;
    int max_combo = 0;
    int fruits = 0;
    int droplets = 0;
    int tiny_drops = 0;
    int tiny_miss = 0;
    int miss = 0;
    int bananas = 0;

    void catcher_state_at(double time_ms, double& out_x, bool& out_dashing, int& out_facing) const;
    StateSnapshot state_at(double time_ms) const;
};

CatchBeatmap convert(const Beatmap& bm, uint32_t mods);
SimTimeline simulate(const CatchBeatmap& cb, const Replay& rep);

bool render_catch_video(
    const CatchBeatmap& cb,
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

} // namespace catch_mode
} // namespace mc
