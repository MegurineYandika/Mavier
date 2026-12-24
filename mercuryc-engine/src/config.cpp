#include "config.hpp"
#include "json_mini.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace mc {

void RenderConfig::clamp() {
    width = std::max(16, width - (width % 2));
    height = std::max(16, height - (height % 2));
    fps = std::clamp(fps, 1, 10727);
    if (codec != "h264_nvenc" && codec != "hevc_nvenc" && codec != "av1_nvenc") {
        codec = "h264_nvenc";
    }
    if (rc != "vbr" && rc != "cqp") {
        rc = "vbr";
    }
    cq = std::clamp(cq, 1, 51);
    if (bitrate.empty()) bitrate = "16M";
    if (maxrate.empty()) maxrate = "24M";
    if (audio_bitrate.empty()) audio_bitrate = "192k";
    mb_samples = std::clamp(mb_samples, 2, 32);
    mb_intensity = std::clamp(mb_intensity, 0.05, 1.0);
    scroll_speed = std::clamp(scroll_speed, 1.0, 40.0);
    bg_dim = std::clamp(bg_dim, 0.0, 1.0);
    lane_opacity = std::clamp(lane_opacity, 0.0, 1.0);
    col_width_override = std::clamp(col_width_override, 0, 120);
    hit_pos_override = std::clamp(hit_pos_override, 0, 480);
    intro_duration = std::clamp(intro_duration, 0.0, 15.0);
    if (start_seconds < 0.0) start_seconds = 0.0;
    if (end_seconds < 0.0) end_seconds = 0.0;
    if (score_mode != "auto" && score_mode != "v1" && score_mode != "v2" && score_mode != "lazer") {
        score_mode = "auto";
    }
    // Normalize ending_design -> n0..n12
    {
        std::string s = ending_design;
        for (char& ch : s) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        while (!s.empty() && s.front() == ' ') s.erase(s.begin());
        while (!s.empty() && s.back() == ' ') s.pop_back();
        if (s == "off" || s == "none" || s == "0" || s == "n0" || s == "design_0") {
            ending_design = "n0";
        } else {
            if (s.rfind("design_", 0) == 0) s = s.substr(7);
            if (!s.empty() && s[0] == 'n') s = s.substr(1);
            int num = std::atoi(s.c_str());
            if (s == "0") ending_design = "n0";
            else if (num >= 1 && num <= 12) ending_design = "n" + std::to_string(num);
            else ending_design = "n11";
        }
    }
}

double RenderConfig::parse_time_spec(const std::string& s) {
    if (s.empty()) return 0.0;
    if (s.find(':') == std::string::npos) {
        return std::max(0.0, std::atof(s.c_str()));
    }
    double total = 0.0;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find(':', start);
        std::string part = (pos == std::string::npos) ? s.substr(start) : s.substr(start, pos - start);
        total = total * 60.0 + std::atof(part.c_str());
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    return std::max(0.0, total);
}

bool RenderConfig::load_from_file(const std::string& path) {
    if (path.empty()) {
        clamp();
        return true;
    }
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    auto root = json::parse(ss.str());
    if (!root.is_object()) {
        clamp();
        return false;
    }

    auto get_int = [&](const char* k, int& dst) {
        if (const auto* v = root.find(k); v && v->is_number()) dst = v->as_int(dst);
    };
    auto get_dbl = [&](const char* k, double& dst) {
        if (const auto* v = root.find(k); v && v->is_number()) dst = v->as_double(dst);
    };
    auto get_bool = [&](const char* k, bool& dst) {
        if (const auto* v = root.find(k); v && v->is_bool()) dst = v->as_bool(dst);
    };
    auto get_str = [&](const char* k, std::string& dst) {
        if (const auto* v = root.find(k); v && v->is_string()) dst = v->as_string(dst);
    };

    get_int("width", width);
    get_int("height", height);
    get_int("fps", fps);
    get_str("codec", codec);
    get_str("rc", rc);
    get_str("bitrate", bitrate);
    get_str("maxrate", maxrate);
    get_int("cq", cq);
    get_str("audio_bitrate", audio_bitrate);

    get_bool("mb_enabled", mb_enabled);
    get_int("mb_samples", mb_samples);
    get_dbl("mb_intensity", mb_intensity);

    get_dbl("scroll_speed", scroll_speed);
    get_dbl("bg_dim", bg_dim);
    get_dbl("lane_opacity", lane_opacity);
    get_int("col_width_override", col_width_override);
    get_int("hit_pos_override", hit_pos_override);
    get_int("playfield_x_offset", playfield_x_offset);
    get_bool("upside_down", upside_down);
    get_bool("hit_lighting", hit_lighting);
    get_bool("lazer_windows", lazer_windows);

    get_dbl("intro_duration", intro_duration);
    get_dbl("ending_duration", ending_duration);
    get_str("ending_design", ending_design);
    get_dbl("start_seconds", start_seconds);
    get_dbl("end_seconds", end_seconds);
    get_str("score_mode", score_mode);
    get_bool("show_ur_bar", show_ur_bar);
    get_bool("show_judgement_counter", show_judgement_counter);
    get_bool("show_early_late", show_early_late);
    get_bool("show_key_overlay", show_key_overlay);
    get_bool("show_hp_bar", show_hp_bar);
    get_bool("show_score_acc", show_score_acc);
    get_bool("show_pp_counter", show_pp_counter);
    get_bool("show_strain_graph", show_strain_graph);

    clamp();
    return true;
}

} // namespace mc
