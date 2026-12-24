#pragma once

#include <string>

namespace mc {

struct RenderConfig {
    // Video & Encoding
    int width = 1920;
    int height = 1080;
    int fps = 60;
    std::string codec = "h264_nvenc";
    std::string rc = "vbr";
    std::string bitrate = "16M";
    std::string maxrate = "24M";
    int cq = 18;
    std::string audio_bitrate = "192k";

    // GPU Sub-Frame Motion Blur
    bool mb_enabled = false;
    int mb_samples = 8;
    double mb_intensity = 0.35;

    // Playfield & Skin Overrides
    double scroll_speed = 24.0;
    double bg_dim = 0.68;
    double lane_opacity = 0.88;
    int col_width_override = 0;
    int hit_pos_override = 0;
    int playfield_x_offset = 0;
    bool upside_down = false;
    bool hit_lighting = false;
    bool lazer_windows = false;

    // Section Renders & Scoring
    double start_seconds = 0.0;
    double end_seconds = 0.0;
    std::string score_mode = "auto";

    // Modular HUD & Intro
    double intro_duration = 4.0;
    double ending_duration = 4.5;
    std::string ending_design = "n11";
    bool show_ur_bar = true;
    bool show_judgement_counter = true;
    bool show_early_late = true;
    bool show_key_overlay = true;
    bool show_hp_bar = true;
    bool show_score_acc = true;
    bool show_pp_counter = true;
    bool show_strain_graph = true;

    static double parse_time_spec(const std::string& s);
    void clamp();
    bool load_from_file(const std::string& path);
};

} // namespace mc
