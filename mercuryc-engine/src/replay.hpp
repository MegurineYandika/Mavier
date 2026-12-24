#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mc {

enum Mods : uint32_t {
    ModNone = 0,
    ModNoFail = 1 << 0,
    ModEasy = 1 << 1,
    ModHidden = 1 << 3,
    ModHardRock = 1 << 4,
    ModSuddenDeath = 1 << 5,
    ModDoubleTime = 1 << 6,
    ModHalfTime = 1 << 8,
    ModNightcore = 1 << 9,
    ModFlashlight = 1 << 10,
    ModPerfect = 1 << 14,
    ModFadeIn = 1 << 20,
    ModRandom = 1 << 21,
    ModMirror = 1 << 30,
    ModScoreV2 = 1 << 29,
};

struct ReplayFrame {
    double time_ms = 0.0;
    uint32_t key_mask = 0;
    float x = 0.0f;
    float y = 0.0f;
    int buttons = 0;
    int rng_seed = 0;
};

std::string ruleset_slug(int mode);

struct Replay {
    uint8_t mode = 3;
    int32_t version = 0;
    std::string beatmap_md5;
    std::string player_name;
    std::string replay_md5;
    uint16_t count_300 = 0;
    uint16_t count_100 = 0;
    uint16_t count_50 = 0;
    uint16_t count_geki = 0;
    uint16_t count_katu = 0;
    uint16_t count_miss = 0;
    uint32_t total_score = 0;
    uint16_t max_combo = 0;
    bool perfect = false;
    uint32_t mods = 0;
    uint64_t timestamp_ticks = 0;
    int rng_seed = 0;
    std::vector<ReplayFrame> frames;

    std::string date_string() const;

    double rate_multiplier() const {
        if (mods & (ModDoubleTime | ModNightcore)) return 1.5;
        if (mods & ModHalfTime) return 0.75;
        return 1.0;
    }

    std::vector<std::string> mod_badges() const;
};

bool parse_osr(const std::string& file_path, int key_count, Replay& out, std::string& err);

} // namespace mc
