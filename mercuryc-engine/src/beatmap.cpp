#include "beatmap.hpp"

#include <windows.h>
#include <wincrypt.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;

namespace mc {

namespace {

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> split_char(const std::string& s, char delim) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t pos = s.find(delim, start);
        if (pos == std::string::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

std::string md5_hex(const std::string& data) {
    HCRYPTPROV hProv = 0;
    HCRYPTHASH hHash = 0;
    std::string hex;
    if (CryptAcquireContextA(&hProv, nullptr, nullptr, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        if (CryptCreateHash(hProv, CALG_MD5, 0, 0, &hHash)) {
            if (CryptHashData(hHash, reinterpret_cast<const BYTE*>(data.data()), static_cast<DWORD>(data.size()), 0)) {
                BYTE rgbHash[16];
                DWORD cbHash = 16;
                if (CryptGetHashParam(hHash, HP_HASHVAL, rgbHash, &cbHash, 0)) {
                    static const char digits[] = "0123456789abcdef";
                    hex.reserve(32);
                    for (DWORD i = 0; i < cbHash; ++i) {
                        hex.push_back(digits[(rgbHash[i] >> 4) & 0xF]);
                        hex.push_back(digits[rgbHash[i] & 0xF]);
                    }
                }
            }
            CryptDestroyHash(hHash);
        }
        CryptReleaseContext(hProv, 0);
    }
    return hex;
}

std::string strip_quotes(std::string s) {
    s = trim(s);
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') {
        return s.substr(1, s.size() - 2);
    }
    return s;
}

} // namespace

double Beatmap::scroll_at(double time_ms) const {
    if (scroll_segments.empty()) return 0.0;
    auto it = std::upper_bound(
        scroll_segments.begin(),
        scroll_segments.end(),
        time_ms,
        [](double t, const ScrollSegment& seg) { return t < seg.start_time; }
    );
    size_t idx = (it == scroll_segments.begin()) ? 0 : static_cast<size_t>((it - scroll_segments.begin()) - 1);
    const auto& seg = scroll_segments[idx];
    return seg.start_scroll + (time_ms - seg.start_time) * seg.velocity;
}

TimingPoint Beatmap::timing_at(double time_ms) const {
    if (timing_points.empty()) {
        TimingPoint def;
        def.base_beat_length = 500.0;
        def.sv_multiplier = 1.0;
        return def;
    }
    auto it = std::upper_bound(
        timing_points.begin(),
        timing_points.end(),
        time_ms,
        [](double t, const TimingPoint& tp) { return t < tp.time; }
    );
    if (it == timing_points.begin()) return timing_points.front();
    return *std::prev(it);
}

std::pair<size_t, size_t> Beatmap::visible_scroll_range(double min_scroll, double max_scroll) const {
    if (hit_objects.empty()) return {0, 0};
    auto lo_it = std::lower_bound(prefix_max_end_scroll.begin(), prefix_max_end_scroll.end(), min_scroll);
    auto hi_it = std::upper_bound(
        hit_objects.begin(),
        hit_objects.end(),
        max_scroll,
        [](double s, const HitObject& o) { return s < o.start_scroll; }
    );
    size_t lo = static_cast<size_t>(lo_it - prefix_max_end_scroll.begin());
    size_t hi = static_cast<size_t>(hi_it - hit_objects.begin());
    if (hi < lo) hi = lo;
    return {lo, hi};
}

bool parse_osu(const std::string& file_path, double scroll_speed, Beatmap& out, std::string& err) {
    std::ifstream ifs(file_path, std::ios::binary);
    if (!ifs) {
        err = "Failed to open .osu file: " + file_path;
        return false;
    }
    std::ostringstream ss;
    ss << ifs.rdbuf();
    std::string raw = ss.str();

    out = Beatmap{};
    out.path = fs::absolute(fs::path(file_path)).string();
    out.directory = fs::path(out.path).parent_path().string();
    out.md5_hash = md5_hex(raw);

    if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
        static_cast<unsigned char>(raw[1]) == 0xBB && static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw = raw.substr(3);
    }

    std::istringstream lines(raw);
    std::string line;
    std::string section;
    while (std::getline(lines, line)) {
        std::string t = trim(line);
        if (t.empty() || t.rfind("//", 0) == 0) continue;
        if (t.rfind("osu file format v", 0) == 0) {
            out.format_version = std::atoi(t.substr(17).c_str());
            continue;
        }
        if (t.front() == '[' && t.back() == ']') {
            section = t.substr(1, t.size() - 2);
            continue;
        }

        if (section == "General" || section == "Metadata" || section == "Difficulty") {
            size_t col = t.find(':');
            if (col == std::string::npos) continue;
            std::string k = trim(t.substr(0, col));
            std::string v = trim(t.substr(col + 1));
            if (section == "General") {
                if (k == "AudioFilename") out.audio_filename = v;
                else if (k == "PreviewTime") out.preview_time = std::atoi(v.c_str());
                else if (k == "Mode") out.mode = std::atoi(v.c_str());
                else if (k == "SampleSet") {
                    if (v == "Soft") out.sample_set = 2;
                    else if (v == "Drum") out.sample_set = 3;
                    else out.sample_set = 1;
                }
            } else if (section == "Metadata") {
                if (k == "Title") out.title = v;
                else if (k == "TitleUnicode") out.title_unicode = v;
                else if (k == "Artist") out.artist = v;
                else if (k == "ArtistUnicode") out.artist_unicode = v;
                else if (k == "Creator") out.creator = v;
                else if (k == "Version") out.version = v;
            } else if (section == "Difficulty") {
                if (k == "CircleSize") {
                    double cs_val = std::atof(v.c_str());
                    out.circle_size = static_cast<float>(std::clamp(cs_val, 0.0, 18.0));
                    out.key_count = std::clamp(static_cast<int>(std::lround(cs_val)), 1, 10);
                }
                else if (k == "OverallDifficulty") out.overall_difficulty = std::atof(v.c_str());
                else if (k == "ApproachRate") {
                    out.approach_rate = static_cast<float>(std::clamp(std::atof(v.c_str()), 0.0, 10.0));
                    out.approach_rate_set = true;
                }
                else if (k == "HPDrainRate") out.hp_drain = std::atof(v.c_str());
                else if (k == "SliderMultiplier") out.slider_multiplier = std::atof(v.c_str());
                else if (k == "SliderTickRate") out.slider_tick_rate = static_cast<float>(std::atof(v.c_str()));
            }
        } else if (section == "Events") {
            auto parts = split_char(t, ',');
            if (parts.size() >= 3 && (parts[0] == "0" || parts[0] == "Background") && out.bg_filename.empty()) {
                out.bg_filename = strip_quotes(parts[2]);
            }
        } else if (section == "TimingPoints") {
            auto parts = split_char(t, ',');
            if (parts.size() < 2) continue;
            TimingPoint tp;
            tp.time = std::atof(parts[0].c_str());
            tp.beat_length = std::atof(parts[1].c_str());
            if (parts.size() > 2) tp.meter = std::max(1, std::atoi(parts[2].c_str()));
            if (parts.size() > 3) tp.sample_set = std::atoi(parts[3].c_str());
            if (parts.size() > 4) tp.sample_index = std::atoi(parts[4].c_str());
            if (parts.size() > 5) tp.volume = std::atoi(parts[5].c_str());
            if (parts.size() > 6) tp.uninherited = (std::atoi(parts[6].c_str()) != 0);
            else tp.uninherited = (tp.beat_length > 0.0);
            if (parts.size() > 7) tp.effects = std::atoi(parts[7].c_str());
            tp.kiai = (tp.effects & 1) != 0;
            out.timing_points.push_back(tp);
        } else if (section == "HitObjects") {
            auto parts = split_char(t, ',');
            if (parts.size() < 5) continue;
            double x = std::atof(parts[0].c_str());
            double y = std::atof(parts[1].c_str());
            double start_t = std::atof(parts[2].c_str());
            int obj_type = std::atoi(parts[3].c_str());
            int hs = std::atoi(parts[4].c_str());
            int col = std::clamp(static_cast<int>(std::floor((x * out.key_count) / 512.0)), 0, out.key_count - 1);
            bool is_slider = (obj_type & 2) != 0;
            bool is_spinner = (obj_type & 8) != 0;
            bool is_hold = (obj_type & 128) != 0;
            double end_t = start_t;

            HitObject ho;
            ho.column = col;
            ho.start_time = start_t;
            ho.is_hold = is_hold;
            ho.hit_sound = hs;
            ho.raw_x = x;
            ho.raw_y = y;
            ho.type = obj_type;
            ho.new_combo = (obj_type & 4) != 0;

            std::string extras_str;
            if (is_hold && parts.size() >= 6) {
                auto colon = parts[5].find(':');
                std::string end_str = (colon == std::string::npos) ? parts[5] : parts[5].substr(0, colon);
                if (colon != std::string::npos) extras_str = parts[5].substr(colon + 1);
                double parsed_end = std::atof(end_str.c_str());
                if (parsed_end > start_t) end_t = parsed_end;
                else ho.is_hold = false;
            } else if (is_spinner && parts.size() >= 6) {
                double parsed_end = std::atof(parts[5].c_str());
                if (parsed_end > start_t) end_t = parsed_end;
                if (parts.size() > 6) extras_str = trim(parts[6]);
            } else if (is_slider && parts.size() >= 8) {
                auto curve_toks = split_char(trim(parts[5]), '|');
                if (!curve_toks.empty() && !curve_toks[0].empty()) {
                    ho.curve_type = curve_toks[0][0];
                }
                for (size_t ci = 1; ci < curve_toks.size(); ++ci) {
                    auto xy = split_char(curve_toks[ci], ':');
                    if (xy.size() >= 2) {
                        ho.curve_points.push_back({std::atof(xy[0].c_str()), std::atof(xy[1].c_str())});
                    }
                }
                int sl = std::atoi(parts[6].c_str());
                ho.slides = std::max(1, sl);
                ho.pixel_length = std::atof(parts[7].c_str());
                if (parts.size() > 8 && !trim(parts[8]).empty()) {
                    for (const auto& es : split_char(trim(parts[8]), '|')) {
                        ho.edge_sounds.push_back(std::atoi(es.c_str()));
                    }
                }
                if (parts.size() > 10) extras_str = trim(parts[10]);
            } else if (parts.size() > 5) {
                extras_str = trim(parts[5]);
            }

            if (!extras_str.empty()) {
                auto ex = split_char(extras_str, ':');
                if (ex.size() > 0 && !ex[0].empty()) ho.sample_set = std::atoi(ex[0].c_str());
                if (ex.size() > 3 && !ex[3].empty()) ho.volume = std::atof(ex[3].c_str()) / 100.0;
            }

            ho.end_time = end_t;
            out.hit_objects.push_back(std::move(ho));
        }
    }

    if (!out.approach_rate_set) {
        out.approach_rate = static_cast<float>(out.overall_difficulty);
    }

    if (out.hit_objects.empty()) {
        err = "No hit objects found in beatmap";
        return false;
    }

    std::sort(out.timing_points.begin(), out.timing_points.end(), [](const TimingPoint& a, const TimingPoint& b) {
        if (a.time != b.time) return a.time < b.time;
        return a.uninherited && !b.uninherited;
    });
    {
        double cur_bl = 500.0;
        for (const auto& tp : out.timing_points) {
            if (tp.uninherited && tp.beat_length > 0.0) {
                cur_bl = tp.beat_length;
                break;
            }
        }
        double cur_sv_tp = 1.0;
        for (auto& tp : out.timing_points) {
            if (tp.uninherited && tp.beat_length > 0.0) {
                cur_bl = tp.beat_length;
                cur_sv_tp = 1.0;
            } else if (!tp.uninherited && tp.beat_length < 0.0) {
                cur_sv_tp = std::clamp(-100.0 / tp.beat_length, 0.01, 10.0);
            } else {
                cur_sv_tp = 1.0;
            }
            tp.base_beat_length = cur_bl;
            tp.sv_multiplier = cur_sv_tp;
        }
    }
    std::sort(out.hit_objects.begin(), out.hit_objects.end(), [](const HitObject& a, const HitObject& b) {
        if (a.start_time != b.start_time) return a.start_time < b.start_time;
        return a.column < b.column;
    });

    out.first_object_time = out.hit_objects.front().start_time;
    out.last_object_time = out.hit_objects.front().end_time;
    for (const auto& o : out.hit_objects) {
        if (o.end_time > out.last_object_time) out.last_object_time = o.end_time;
    }

    // Build cumulative scroll integral segments
    double base_bpm = 120.0;
    double base_beat = 500.0;
    // Compute MostCommonBeatLength (longest duration across uninherited timing points)
    double last_obj_t = out.last_object_time;
    std::vector<std::pair<double, double>> uninh_bl;
    for (const auto& tp : out.timing_points) {
        if (tp.uninherited && tp.beat_length > 0.0) {
            uninh_bl.push_back({tp.time, tp.beat_length});
        }
    }
    if (!uninh_bl.empty()) {
        std::map<int64_t, double> dur_by_bl;
        for (size_t i = 0; i < uninh_bl.size(); ++i) {
            double start = (i == 0) ? 0.0 : uninh_bl[i].first;
            double end = (i + 1 < uninh_bl.size()) ? uninh_bl[i + 1].first : last_obj_t;
            double dur = std::max(0.0, end - start);
            int64_t key = static_cast<int64_t>(std::llround(uninh_bl[i].second * 1000.0));
            dur_by_bl[key] += dur;
        }
        double best_dur = -1.0;
        for (const auto& kv : dur_by_bl) {
            if (kv.second > best_dur) {
                best_dur = kv.second;
                base_beat = static_cast<double>(kv.first) / 1000.0;
            }
        }
        if (base_beat > 0.0) base_bpm = 60000.0 / base_beat;
    }

    // Official osu!lazer formula: ComputeScrollTime(S) = 11485 / S ms over 402 osu!px
    const double base_px_per_ms = (402.0 * std::max(1.0, scroll_speed)) / 11485.0;
    double cur_bpm = base_bpm;
    double cur_sv = 1.0;

    double start_t = std::min(-5000.0, out.first_object_time - 3000.0);
    if (!out.timing_points.empty() && out.timing_points.front().time < start_t) {
        start_t = out.timing_points.front().time - 1000.0;
    }

    struct RawChange { double t; double vel; };
    std::vector<RawChange> changes;
    changes.push_back({start_t, base_px_per_ms});

    for (size_t i = 0; i < out.timing_points.size();) {
        double t = out.timing_points[i].time;
        while (i < out.timing_points.size() && out.timing_points[i].time == t) {
            const auto& tp = out.timing_points[i];
            if (tp.uninherited && tp.beat_length > 0.0) {
                cur_bpm = 60000.0 / tp.beat_length;
                cur_sv = 1.0;
            } else if (!tp.uninherited && tp.beat_length < 0.0) {
                cur_sv = std::clamp(-100.0 / tp.beat_length, 0.01, 10.0);
            }
            ++i;
        }
        double vel = base_px_per_ms * (cur_bpm / base_bpm) * cur_sv;
        changes.push_back({t, vel});
    }

    double accum_scroll = 0.0;
    for (size_t i = 0; i < changes.size(); ++i) {
        double seg_start = changes[i].t;
        double seg_end = (i + 1 < changes.size()) ? changes[i + 1].t : (out.last_object_time + 15000.0);
        if (seg_end < seg_start) seg_end = seg_start;
        out.scroll_segments.push_back(ScrollSegment{seg_start, seg_end, accum_scroll, changes[i].vel});
        accum_scroll += (seg_end - seg_start) * changes[i].vel;
    }

    out.prefix_max_end_scroll.resize(out.hit_objects.size());
    double cur_max_end = -1e18;
    for (size_t i = 0; i < out.hit_objects.size(); ++i) {
        auto& o = out.hit_objects[i];
        o.start_scroll = out.scroll_at(o.start_time);
        o.end_scroll = out.scroll_at(o.end_time);
        if (o.end_scroll > cur_max_end) cur_max_end = o.end_scroll;
        out.prefix_max_end_scroll[i] = cur_max_end;
    }

    // Barlines from uninherited timing points
    std::vector<TimingPoint> uninh;
    for (const auto& tp : out.timing_points) {
        if (tp.uninherited && tp.beat_length > 0.0) uninh.push_back(tp);
    }
    for (size_t i = 0; i < uninh.size(); ++i) {
        double t0 = uninh[i].time;
        double t1 = (i + 1 < uninh.size()) ? uninh[i + 1].time : (out.last_object_time + 4000.0);
        double measure_ms = uninh[i].beat_length * std::max(1, uninh[i].meter);
        if (measure_ms < 50.0) continue;
        for (double bt = t0; bt <= t1 + 1.0; bt += measure_ms) {
            out.barline_times.push_back(bt);
            out.barline_scrolls.push_back(out.scroll_at(bt));
        }
    }
    std::sort(out.barline_times.begin(), out.barline_times.end());
    std::sort(out.barline_scrolls.begin(), out.barline_scrolls.end());

    return true;
}

} // namespace mc
