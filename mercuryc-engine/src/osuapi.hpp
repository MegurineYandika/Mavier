#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mc {

struct PlayerProfile {
    long long user_id = 0;
    std::string username;
    std::string avatar_url;
    std::string country_code;
    std::string country_name;
    int global_rank = 0;
    int country_rank = 0;
    double profile_pp = 0.0;
    std::vector<uint8_t> avatar_bytes;
    std::vector<uint8_t> flag_bytes;
    bool from_api = false;

    std::string format_subline() const;
};

struct ApiBeatmapInfo {
    bool ok = false;
    long long beatmap_id = 0;
    std::string title_unicode;
    std::string artist_unicode;
    std::string creator;
    std::string version;
    double star_rating = 0.0;
};

std::string format_with_commas(int n);

ApiBeatmapInfo fetch_beatmap_api_metadata(
    const std::string& md5_checksum,
    uint32_t mods_raw,
    bool offline,
    int mode = 3
);

PlayerProfile fetch_player_profile(
    const std::string& username,
    bool offline,
    int mode = 3
);

} // namespace mc
