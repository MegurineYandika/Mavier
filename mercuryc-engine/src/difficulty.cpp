#include "difficulty.hpp"
#include "json_mini.hpp"
#include "osuapi.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <sstream>

namespace fs = std::filesystem;

namespace mc {

double TimedDifficulty::star_rating_at(double t_map_ms) const {
    if (times_ms.empty()) return final_sr;
    auto it = std::upper_bound(times_ms.begin(), times_ms.end(), t_map_ms);
    if (it == times_ms.begin()) return 0.0;
    size_t idx = static_cast<size_t>((it - times_ms.begin()) - 1);
    if (idx >= timed_sr.size()) return timed_sr.back();
    return timed_sr[idx];
}

double TimedDifficulty::progress_at(double t_map_ms) const {
    double span = std::max(1.0, end_time_ms - start_time_ms);
    return std::clamp((t_map_ms - start_time_ms) / span, 0.0, 1.0);
}

double calculate_mania_pp_from_counts(
    double star_rating, int c300g, int c300, int c200, int c100, int c50, int c_miss, uint32_t mods
) {
    int total = c300g + c300 + c200 + c100 + c50 + c_miss;
    if (total <= 0 || star_rating <= 0.0) return 0.0;
    double weighted = 320.0 * c300g + 300.0 * c300 + 200.0 * c200 + 100.0 * c100 + 50.0 * c50;
    double custom_acc = weighted / (320.0 * total);
    double acc_factor = std::max(0.0, 5.0 * custom_acc - 4.0);
    double diff_val = 8.0 * std::pow(std::max(star_rating - 0.15, 0.05), 2.2) * acc_factor *
                      (1.0 + 0.1 * std::min(1.0, static_cast<double>(total) / 1500.0));
    double mult = 1.0;
    if (mods & ModNoFail) mult *= std::max(0.5, 1.0 - 0.02 * c_miss);
    if (mods & ModEasy) mult *= 0.5;
    return std::max(0.0, diff_val * mult);
}

namespace {

TimedDifficulty compute_native_timed_difficulty(const Beatmap& bm, double rate, double target_sr, int bins) {
    TimedDifficulty td;
    bins = std::max(8, bins);
    const auto& objs = bm.hit_objects;
    if (objs.size() < 2) {
        double sr = target_sr > 0.0 ? target_sr : 0.5;
        td.times_ms = {0.0};
        td.timed_sr = {sr};
        td.graph_bins.assign(bins, 0.1);
        td.final_sr = std::round(sr * 100.0) / 100.0;
        return td;
    }

    rate = std::max(0.25, rate);
    int kc = std::max(1, bm.key_count);
    std::vector<double> ind_strain(kc, 0.0);
    std::vector<double> held_until(kc, -1e9);
    double overall_strain = 1.0;

    constexpr double strain_step = 400.0;
    double first_t = objs.front().start_time / rate;
    double cur_sec_end = std::ceil(first_t / strain_step) * strain_step;
    double max_strain = 0.0;
    std::vector<double> peaks;
    std::vector<double> sec_times;
    double prev_t = first_t;

    for (const auto& obj : objs) {
        double t = obj.start_time / rate;
        double end_t = obj.end_time / rate;
        while (t > cur_sec_end) {
            peaks.push_back(max_strain);
            sec_times.push_back(cur_sec_end * rate);
            double dt_sec = (cur_sec_end - prev_t) / 1000.0;
            if (dt_sec > 0.0) {
                double decay_ind = std::pow(0.125, dt_sec);
                double best_ind = 0.0;
                for (int k = 0; k < kc; ++k) {
                    ind_strain[k] *= decay_ind;
                    if (ind_strain[k] > best_ind) best_ind = ind_strain[k];
                }
                overall_strain *= std::pow(0.30, dt_sec);
                max_strain = best_ind + overall_strain;
            } else {
                max_strain = 0.0;
            }
            cur_sec_end += strain_step;
        }
        double dt = std::max(0.0, t - prev_t) / 1000.0;
        int col = std::clamp(obj.column, 0, kc - 1);
        double hold_factor = 1.0;
        for (int k = 0; k < kc; ++k) {
            if (k != col && held_until[k] > t + 1.0) {
                hold_factor = 1.25;
                break;
            }
        }
        if (dt > 0.001) {
            ind_strain[col] = ind_strain[col] * std::pow(0.125, dt) + 2.0 * hold_factor;
            overall_strain = overall_strain * std::pow(0.30, dt) + hold_factor;
        } else {
            ind_strain[col] += 0.5 * hold_factor;
            overall_strain += 0.25 * hold_factor;
        }
        double cur = ind_strain[col] + overall_strain;
        if (cur > max_strain) max_strain = cur;
        if (end_t > held_until[col]) held_until[col] = end_t;
        prev_t = t;
    }
    peaks.push_back(max_strain);
    sec_times.push_back(objs.back().end_time);

    std::vector<double> sorted_peaks;
    td.times_ms = std::move(sec_times);
    td.timed_sr.reserve(peaks.size());
    for (double p : peaks) {
        auto pos = std::lower_bound(sorted_peaks.begin(), sorted_peaks.end(), p);
        sorted_peaks.insert(pos, p);
        double diff = 0.0, w = 1.0;
        size_t start_i = sorted_peaks.size() > 64 ? sorted_peaks.size() - 64 : 0;
        for (size_t i = sorted_peaks.size(); i-- > start_i;) {
            diff += sorted_peaks[i] * w;
            w *= 0.9;
        }
        td.timed_sr.push_back(std::max(0.1, diff * 0.018 * 0.55));
    }

    double local_sr = td.timed_sr.empty() ? 0.5 : td.timed_sr.back();
    if (target_sr > 0.0 && local_sr > 0.0) {
        double sc = target_sr / local_sr;
        for (double& v : td.timed_sr) v *= sc;
        td.final_sr = std::round(target_sr * 100.0) / 100.0;
    } else {
        td.final_sr = std::round(local_sr * 100.0) / 100.0;
    }

    size_t n_sec = peaks.size();
    std::vector<double> raw_bins(bins, 0.0);
    double peak_max = 1e-6;
    for (int b = 0; b < bins; ++b) {
        size_t i0 = (static_cast<size_t>(b) * n_sec) / bins;
        size_t i1 = std::max(i0 + 1, (static_cast<size_t>(b + 1) * n_sec) / bins);
        i1 = std::min(n_sec, i1);
        double mx = 0.0;
        for (size_t i = i0; i < i1; ++i) mx = std::max(mx, peaks[i]);
        raw_bins[b] = mx;
        peak_max = std::max(peak_max, mx);
    }
    td.graph_bins.resize(bins);
    for (int b = 0; b < bins; ++b) {
        td.graph_bins[b] = std::clamp(raw_bins[b] / peak_max, 0.04, 1.0);
    }
    td.start_time_ms = objs.front().start_time;
    td.end_time_ms = std::max(objs.front().start_time + 1.0, bm.last_object_time);
    return td;
}

std::string find_sc_bridge() {
    char exe_buf[MAX_PATH]{};
    GetModuleFileNameA(nullptr, exe_buf, MAX_PATH);
    fs::path exe_dir = fs::path(exe_buf).parent_path();
    std::vector<fs::path> cands = {
        exe_dir / ".." / "tools" / "sc-pp-bridge" / "bin" / "sc-pp-bridge.exe",
        exe_dir / "tools" / "sc-pp-bridge" / "bin" / "sc-pp-bridge.exe",
        fs::current_path() / "tools" / "sc-pp-bridge" / "bin" / "sc-pp-bridge.exe",
        fs::path("d:/Mavier/tools/sc-pp-bridge/bin/sc-pp-bridge.exe"),
    };
    for (const auto& p : cands) {
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) return fs::weakly_canonical(p, ec).string();
    }
    return "";
}

} // namespace

TimedDifficulty compute_timed_difficulty_with_sc(
    const Beatmap& bm,
    const Replay& rep,
    int graph_bin_count,
    double target_sr,
    double& out_final_pp,
    bool& out_used_sc
) {
    out_used_sc = false;
    std::string bridge = find_sc_bridge();
    if (!bridge.empty() && !bm.path.empty()) {
        std::string mods_csv;
        for (const auto& m : rep.mod_badges()) {
            if (m != "NM") {
                if (!mods_csv.empty()) mods_csv += ",";
                mods_csv += m;
            }
        }
        std::ostringstream cmd;
        cmd << "\"" << bridge << "\""
            << " --map \"" << bm.path << "\""
            << " --mods \"" << mods_csv << "\""
            << " --bins " << std::max(8, graph_bin_count);
        int tot = rep.count_geki + rep.count_300 + rep.count_katu + rep.count_100 + rep.count_50 + rep.count_miss;
        if (tot > 0) {
            cmd << " --geki " << rep.count_geki
                << " --300 " << rep.count_300
                << " --katu " << rep.count_katu
                << " --100 " << rep.count_100
                << " --50 " << rep.count_50
                << " --miss " << rep.count_miss
                << " --score " << rep.total_score;
        }
        SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
        HANDLE hRead = nullptr, hWrite = nullptr;
        if (CreatePipe(&hRead, &hWrite, &sa, 0)) {
            SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOA si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            si.hStdOutput = hWrite;
            si.hStdError = hWrite;
            PROCESS_INFORMATION pi{};
            std::string cmd_mut = cmd.str();
            BOOL ok_proc = CreateProcessA(
                nullptr, cmd_mut.data(), nullptr, nullptr, TRUE,
                CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi
            );
            CloseHandle(hWrite);
            std::string output;
            if (ok_proc) {
                char buf[4096];
                DWORD nr = 0;
                while (ReadFile(hRead, buf, sizeof(buf), &nr, nullptr) && nr > 0) {
                    output.append(buf, nr);
                }
                WaitForSingleObject(pi.hProcess, 15000);
                DWORD exit_code = 1;
                GetExitCodeProcess(pi.hProcess, &exit_code);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
                CloseHandle(hRead);
                if (exit_code == 0 && !output.empty()) {
                    try {
                        auto root = json::parse(output);
                        if (root.is_object() && root.find("ok") && root.find("ok")->as_bool()) {
                            TimedDifficulty td;
                            td.final_sr = std::round(root.find("final_sr")->as_double(0.5) * 100.0) / 100.0;
                            td.start_time_ms = root.find("start_time_ms")->as_double(0.0);
                            td.end_time_ms = root.find("end_time_ms")->as_double(1000.0);
                            if (const auto* arr = root.find("times_ms"); arr && arr->is_array()) {
                                for (const auto& v : arr->arr) td.times_ms.push_back(v.as_double());
                            }
                            if (const auto* arr = root.find("timed_sr"); arr && arr->is_array()) {
                                for (const auto& v : arr->arr) td.timed_sr.push_back(v.as_double());
                            }
                            if (const auto* arr = root.find("graph_bins"); arr && arr->is_array()) {
                                for (const auto& v : arr->arr) td.graph_bins.push_back(v.as_double());
                            }
                            out_final_pp = std::round(root.find("final_pp")->as_double(0.0) * 100.0) / 100.0;
                            out_used_sc = true;
                            return td;
                        }
                    } catch (...) {
                    }
                }
            } else {
                CloseHandle(hRead);
            }
        }
    }

    TimedDifficulty td = compute_native_timed_difficulty(bm, rep.rate_multiplier(), target_sr, graph_bin_count);
    out_final_pp = std::round(calculate_mania_pp_from_counts(
        td.final_sr, rep.count_geki, rep.count_300, rep.count_katu, rep.count_100, rep.count_50, rep.count_miss, rep.mods
    ) * 100.0) / 100.0;
    return td;
}

ResolvedMetadata resolve_metadata_and_pp(
    const Beatmap& bm,
    const Replay& rep,
    bool offline,
    TimedDifficulty& out_td
) {
    ResolvedMetadata meta;
    meta.title_unicode = bm.display_title();
    meta.artist_unicode = bm.display_artist();
    meta.creator = bm.creator.empty() ? "Unknown" : bm.creator;
    meta.version = bm.version.empty() ? "Normal" : bm.version;
    meta.mod_badges = rep.mod_badges();

    double api_sr = 0.0;
    if (!offline) {
        std::string md5 = !rep.beatmap_md5.empty() ? rep.beatmap_md5 : bm.md5_hash;
        ApiBeatmapInfo api = fetch_beatmap_api_metadata(md5, rep.mods, offline, static_cast<int>(rep.mode));
        if (api.ok) {
            if (!api.title_unicode.empty()) meta.title_unicode = api.title_unicode;
            if (!api.artist_unicode.empty()) meta.artist_unicode = api.artist_unicode;
            if (!api.creator.empty()) meta.creator = api.creator;
            if (!api.version.empty()) meta.version = api.version;
            if (api.star_rating > 0.0) api_sr = api.star_rating;
            meta.from_api = true;
        }
    }

    double sc_pp = 0.0;
    bool used_sc = false;
    out_td = compute_timed_difficulty_with_sc(bm, rep, 64, api_sr, sc_pp, used_sc);
    meta.star_rating = (api_sr > 0.0 && !used_sc) ? api_sr : out_td.final_sr;
    if (used_sc && sc_pp >= 0.0) {
        meta.pp_achieved = sc_pp;
    } else {
        meta.pp_achieved = std::round(calculate_mania_pp_from_counts(
            meta.star_rating, rep.count_geki, rep.count_300, rep.count_katu,
            rep.count_100, rep.count_50, rep.count_miss, rep.mods
        ) * 100.0) / 100.0;
    }
    return meta;
}

} // namespace mc
