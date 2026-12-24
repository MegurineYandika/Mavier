#pragma once

#include <string>
#include <utility>
#include <vector>

namespace mc {

struct TimingPoint {
    double time = 0.0;
    double beat_length = 500.0;
    int meter = 4;
    int sample_set = 1;
    int sample_index = 0;
    int volume = 100;
    bool uninherited = true;
    int effects = 0;
    bool kiai = false;
    double base_beat_length = 500.0;
    double sv_multiplier = 1.0;
};

struct HitObject {
    int column = 0;
    double start_time = 0.0;
    double end_time = 0.0;
    bool is_hold = false;
    int hit_sound = 0;
    double start_scroll = 0.0;
    double end_scroll = 0.0;
    // Raw osu! fields for Taiko & Catch conversion
    double raw_x = 0.0;
    double raw_y = 0.0;
    int type = 0;
    bool new_combo = false;
    char curve_type = 0;
    std::vector<std::pair<double, double>> curve_points;
    int slides = 1;
    double pixel_length = 0.0;
    std::vector<int> edge_sounds;
    int sample_set = 0;
    double volume = 0.0;
};

struct ScrollSegment {
    double start_time = 0.0;
    double end_time = 0.0;
    double start_scroll = 0.0;
    double velocity = 0.0; // logical px per ms
};

struct Beatmap {
    std::string path;
    std::string directory;
    std::string md5_hash;
    int format_version = 14;
    int mode = 3;
    std::string audio_filename;
    int preview_time = 0;
    int sample_set = 1;

    std::string title;
    std::string title_unicode;
    std::string artist;
    std::string artist_unicode;
    std::string creator;
    std::string version;

    int key_count = 4;
    float circle_size = 4.0f;
    float approach_rate = 5.0f;
    bool approach_rate_set = false;
    double overall_difficulty = 8.0;
    double hp_drain = 5.0;
    double slider_multiplier = 1.4;
    float slider_tick_rate = 1.0f;
    std::string bg_filename;

    std::vector<TimingPoint> timing_points;
    std::vector<HitObject> hit_objects;
    std::vector<double> prefix_max_end_scroll;
    std::vector<ScrollSegment> scroll_segments;
    std::vector<double> barline_times;
    std::vector<double> barline_scrolls;

    double first_object_time = 0.0;
    double last_object_time = 0.0;

    std::string display_title() const { return title_unicode.empty() ? title : title_unicode; }
    std::string display_artist() const { return artist_unicode.empty() ? artist : artist_unicode; }
    double scroll_at(double time_ms) const;
    TimingPoint timing_at(double time_ms) const;
    std::pair<size_t, size_t> visible_scroll_range(double min_scroll, double max_scroll) const;
};

bool parse_osu(const std::string& file_path, double scroll_speed, Beatmap& out, std::string& err);

} // namespace mc
