#include "audio.hpp"
#include "beatmap.hpp"
#include "catch_mode.hpp"
#include "config.hpp"
#include "difficulty.hpp"
#include "renderer.hpp"
#include "replay.hpp"
#include "simulation.hpp"
#include "skin.hpp"
#include "taiko_mode.hpp"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace fs = std::filesystem;

namespace {

struct CliArgs {
    std::string config_path;
    std::string map_path;
    std::string replay_path;
    std::string replay2_path;
    std::string skin_path;
    std::string skin2_path;
    std::string out_path;
    double max_seconds = 0.0;
    bool offline = false;
    bool no_audio = false;
};

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);
    auto t_total_start = std::chrono::steady_clock::now();

    CliArgs cli;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--config" && i + 1 < argc) cli.config_path = argv[++i];
        else if (a == "--map" && i + 1 < argc) cli.map_path = argv[++i];
        else if (a == "--replay" && i + 1 < argc) cli.replay_path = argv[++i];
        else if (a == "--replay2" && i + 1 < argc) cli.replay2_path = argv[++i];
        else if (a == "--skin" && i + 1 < argc) cli.skin_path = argv[++i];
        else if (a == "--skin2" && i + 1 < argc) cli.skin2_path = argv[++i];
        else if (a == "--out" && i + 1 < argc) cli.out_path = argv[++i];
        else if (a == "--max-seconds" && i + 1 < argc) cli.max_seconds = std::atof(argv[++i]);
        else if (a == "--offline") cli.offline = true;
        else if (a == "--no-audio") cli.no_audio = true;
    }

    if (cli.map_path.empty() || cli.replay_path.empty() || cli.out_path.empty()) {
        std::fprintf(stderr, "Usage: mercuryc-engine --map <file.osu> --replay <file.osr> --out <out.mp4> [--config <profile.json>]\n");
        return 2;
    }

    mc::RenderConfig cfg;
    if (!cli.config_path.empty()) {
        cfg.load_from_file(cli.config_path);
    }

    // Apply CLI overrides (CLI > JSON > Default)
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next_s = [&]() -> std::string { return (i + 1 < argc) ? argv[++i] : ""; };
        if (a == "--width") cfg.width = std::atoi(next_s().c_str());
        else if (a == "--height") cfg.height = std::atoi(next_s().c_str());
        else if (a == "--fps") cfg.fps = std::atoi(next_s().c_str());
        else if (a == "--codec") cfg.codec = next_s();
        else if (a == "--rc") cfg.rc = next_s();
        else if (a == "--bitrate") cfg.bitrate = next_s();
        else if (a == "--maxrate") cfg.maxrate = next_s();
        else if (a == "--cq") cfg.cq = std::atoi(next_s().c_str());
        else if (a == "--audio-bitrate") cfg.audio_bitrate = next_s();
        else if (a == "--mb-enabled") cfg.mb_enabled = true;
        else if (a == "--no-mb-enabled") cfg.mb_enabled = false;
        else if (a == "--mb-samples") cfg.mb_samples = std::atoi(next_s().c_str());
        else if (a == "--mb-intensity") cfg.mb_intensity = std::atof(next_s().c_str());
        else if (a == "--scroll-speed") cfg.scroll_speed = std::atof(next_s().c_str());
        else if (a == "--bg-dim") cfg.bg_dim = std::atof(next_s().c_str());
        else if (a == "--lane-opacity") cfg.lane_opacity = std::atof(next_s().c_str());
        else if (a == "--col-width-override") cfg.col_width_override = std::atoi(next_s().c_str());
        else if (a == "--hit-pos-override") cfg.hit_pos_override = std::atoi(next_s().c_str());
        else if (a == "--playfield-x-offset") cfg.playfield_x_offset = std::atoi(next_s().c_str());
        else if (a == "--upside-down") cfg.upside_down = true;
        else if (a == "--no-upside-down") cfg.upside_down = false;
        else if (a == "--hit-lighting") cfg.hit_lighting = true;
        else if (a == "--no-hit-lighting") cfg.hit_lighting = false;
        else if (a == "--lazer-windows") cfg.lazer_windows = true;
        else if (a == "--no-lazer-windows") cfg.lazer_windows = false;
        else if (a == "--intro-duration") cfg.intro_duration = std::atof(next_s().c_str());
        else if (a == "--ending-duration") cfg.ending_duration = std::atof(next_s().c_str());
        else if (a == "--ending-design") cfg.ending_design = next_s();
        else if (a == "--show-ur-bar") cfg.show_ur_bar = true;
        else if (a == "--no-show-ur-bar") cfg.show_ur_bar = false;
        else if (a == "--show-judgement-counter") cfg.show_judgement_counter = true;
        else if (a == "--no-show-judgement-counter") cfg.show_judgement_counter = false;
        else if (a == "--show-early-late") cfg.show_early_late = true;
        else if (a == "--no-show-early-late") cfg.show_early_late = false;
        else if (a == "--show-key-overlay") cfg.show_key_overlay = true;
        else if (a == "--no-show-key-overlay") cfg.show_key_overlay = false;
        else if (a == "--show-hp-bar") cfg.show_hp_bar = true;
        else if (a == "--no-show-hp-bar") cfg.show_hp_bar = false;
        else if (a == "--show-score-acc") cfg.show_score_acc = true;
        else if (a == "--no-show-score-acc") cfg.show_score_acc = false;
        else if (a == "--show-pp-counter") cfg.show_pp_counter = true;
        else if (a == "--no-show-pp-counter") cfg.show_pp_counter = false;
        else if (a == "--show-strain-graph") cfg.show_strain_graph = true;
        else if (a == "--no-show-strain-graph") cfg.show_strain_graph = false;
        else if (a == "--start-seconds") cfg.start_seconds = mc::RenderConfig::parse_time_spec(next_s());
        else if (a == "--end-seconds") cfg.end_seconds = mc::RenderConfig::parse_time_spec(next_s());
        else if (a == "--score-mode") cfg.score_mode = next_s();
    }
    cfg.clamp();

    auto t_init_start = std::chrono::steady_clock::now();
    std::string err;
    mc::Beatmap bm;
    if (!mc::parse_osu(cli.map_path, cfg.scroll_speed, bm, err)) {
        std::fprintf(stderr, "Beatmap error: %s\n", err.c_str());
        return 1;
    }
    mc::Replay rep;
    if (!mc::parse_osr(cli.replay_path, bm.key_count, rep, err)) {
        std::fprintf(stderr, "Replay error: %s\n", err.c_str());
        return 1;
    }

    mc::TimedDifficulty timed_diff;
    mc::ResolvedMetadata meta = mc::resolve_metadata_and_pp(bm, rep, cli.offline, timed_diff);
    mc::PlayerProfile prof1 = mc::fetch_player_profile(rep.player_name, cli.offline, static_cast<int>(rep.mode));
    if (prof1.from_api) {
        std::printf("[osuapi] P1=%s global_rank=#%d country=%s(#%d) profile_pp=%.0f\n",
                    prof1.username.c_str(), prof1.global_rank, prof1.country_code.c_str(), prof1.country_rank, prof1.profile_pp);
    }

    int effective_mode = static_cast<int>(rep.mode);
    double rate = rep.rate_multiplier();
    bool preserve_pitch = (rep.mods & (mc::ModNightcore)) == 0;

    if (effective_mode == 1) {
        mc::taiko::TaikoBeatmap tb = mc::taiko::convert(bm, rep.mods);
        mc::taiko::SimTimeline tsim = mc::taiko::simulate(tb, rep);
        std::printf("[taiko-lazer] objects=%zu great=%d ok=%d miss=%d max_combo=%d score=%d acc=%.2f%% hp=%.0f%%\n",
                    tb.objects.size(), tsim.great, tsim.ok, tsim.miss, tsim.max_combo, tsim.final_score, tsim.final_acc, tsim.final_hp * 100.0);

        double full_start_map_ms = std::min(-1500.0, tb.first_object_time - 2000.0);
        double full_end_map_ms = tb.last_object_time + 2200.0;
        double video_start_map_ms = full_start_map_ms + cfg.start_seconds * 1000.0 * rate;
        double video_end_map_ms = full_end_map_ms;
        if (cfg.end_seconds > cfg.start_seconds) {
            video_end_map_ms = std::min(full_end_map_ms, full_start_map_ms + cfg.end_seconds * 1000.0 * rate);
        }
        double total_video_sec = std::max(1.0, ((video_end_map_ms - video_start_map_ms) / rate) / 1000.0);
        if (cli.max_seconds > 0.0) total_video_sec = std::min(total_video_sec, cli.max_seconds);

        std::string audio_wav;
        if (!cli.no_audio) {
            audio_wav = mc::build_mixed_audio_wav(bm, tsim.audio_event_times, video_start_map_ms, total_video_sec, rate, preserve_pitch, cli.skin_path);
        }
        double init_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_init_start).count();
        mc::RenderStats stats;
        bool ok = mc::taiko::render_taiko_video(
            tb, rep, tsim, meta, prof1, cli.skin_path, audio_wav, cli.out_path,
            video_start_map_ms, total_video_sec, cfg, stats, err
        );
        if (!audio_wav.empty()) { std::error_code ec; fs::remove(fs::path(audio_wav), ec); }
        if (!ok) {
            std::fprintf(stderr, "Taiko render error: %s\n", err.c_str());
            return 1;
        }
        double total_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_total_start).count();
        std::printf("[mercuryc-engine] TAIKO %s - %s [%s] | %dx%d@%d %s | %s\n",
                    meta.artist_unicode.c_str(), meta.title_unicode.c_str(), meta.version.c_str(),
                    cfg.width, cfg.height, cfg.fps, cfg.codec.c_str(), stats.cuda_mode.c_str());
        std::printf("METRIC init_sec=%.4f\nMETRIC render_sec=%.4f\nMETRIC total_sec=%.4f\nMETRIC frames=%d\nMETRIC avg_fps=%.2f\n",
                    init_sec, stats.render_sec, total_sec, stats.total_frames, stats.avg_fps);
        return 0;
    }

    if (effective_mode == 2) {
        mc::catch_mode::CatchBeatmap cb = mc::catch_mode::convert(bm, rep.mods);
        mc::catch_mode::SimTimeline csim = mc::catch_mode::simulate(cb, rep);
        std::printf("[catch-lazer] objects=%zu fruits=%d drops=%d tiny=%d miss=%d bananas=%d max_combo=%d score=%d acc=%.2f%%\n",
                    cb.objects.size(), csim.fruits, csim.droplets, csim.tiny_drops, csim.miss, csim.bananas, csim.max_combo, csim.final_score, csim.final_acc);

        double full_start_map_ms = std::min(-1500.0, cb.first_object_time - 2000.0);
        double full_end_map_ms = cb.last_object_time + 2200.0;
        double video_start_map_ms = full_start_map_ms + cfg.start_seconds * 1000.0 * rate;
        double video_end_map_ms = full_end_map_ms;
        if (cfg.end_seconds > cfg.start_seconds) {
            video_end_map_ms = std::min(full_end_map_ms, full_start_map_ms + cfg.end_seconds * 1000.0 * rate);
        }
        double total_video_sec = std::max(1.0, ((video_end_map_ms - video_start_map_ms) / rate) / 1000.0);
        if (cli.max_seconds > 0.0) total_video_sec = std::min(total_video_sec, cli.max_seconds);

        std::string audio_wav;
        if (!cli.no_audio) {
            audio_wav = mc::build_mixed_audio_wav(bm, csim.audio_event_times, video_start_map_ms, total_video_sec, rate, preserve_pitch, cli.skin_path);
        }
        double init_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_init_start).count();
        mc::RenderStats stats;
        bool ok = mc::catch_mode::render_catch_video(
            cb, rep, csim, meta, prof1, cli.skin_path, audio_wav, cli.out_path,
            video_start_map_ms, total_video_sec, cfg, stats, err
        );
        if (!audio_wav.empty()) { std::error_code ec; fs::remove(fs::path(audio_wav), ec); }
        if (!ok) {
            std::fprintf(stderr, "Catch render error: %s\n", err.c_str());
            return 1;
        }
        double total_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_total_start).count();
        std::printf("[mercuryc-engine] CATCH %s - %s [%s] | %dx%d@%d %s | %s\n",
                    meta.artist_unicode.c_str(), meta.title_unicode.c_str(), meta.version.c_str(),
                    cfg.width, cfg.height, cfg.fps, cfg.codec.c_str(), stats.cuda_mode.c_str());
        std::printf("METRIC init_sec=%.4f\nMETRIC render_sec=%.4f\nMETRIC total_sec=%.4f\nMETRIC frames=%d\nMETRIC avg_fps=%.2f\n",
                    init_sec, stats.render_sec, total_sec, stats.total_frames, stats.avg_fps);
        return 0;
    }

    mc::SimTimeline sim = mc::simulate_replay(bm, rep, cfg.lazer_windows, cfg.score_mode);
    std::printf("[score-check] mode=%s sim_score=%d osr_score=%u diff=%+d sim_acc=%.2f%%\n",
                sim.score_mode.c_str(), sim.final_score, rep.total_score,
                sim.final_score - static_cast<int>(rep.total_score), sim.final_acc);

    double full_start_map_ms = std::min(-1500.0, bm.first_object_time - 2000.0);
    double full_end_map_ms = bm.last_object_time + 2200.0;
    double video_start_map_ms = full_start_map_ms + cfg.start_seconds * 1000.0 * rate;
    double video_end_map_ms = full_end_map_ms;
    if (cfg.end_seconds > cfg.start_seconds) {
        video_end_map_ms = std::min(full_end_map_ms, full_start_map_ms + cfg.end_seconds * 1000.0 * rate);
    }
    double total_video_sec = std::max(1.0, ((video_end_map_ms - video_start_map_ms) / rate) / 1000.0);
    if (cfg.ending_duration > 0.0 && video_end_map_ms >= bm.last_object_time + 1000.0 &&
        (cli.replay2_path.empty() || cfg.ending_design != "n0")) {
        total_video_sec += cfg.ending_duration;
    }
    if (cli.max_seconds > 0.0) {
        total_video_sec = std::min(total_video_sec, cli.max_seconds);
    }

    mc::SkinTextures skin = mc::load_skin(cli.skin_path, bm.key_count);
    if (!cli.replay2_path.empty()) {
        mc::Replay rep2;
        if (!mc::parse_osr(cli.replay2_path, bm.key_count, rep2, err)) {
            std::fprintf(stderr, "Replay2 error: %s\n", err.c_str());
            return 1;
        }
        mc::TimedDifficulty td2;
        mc::ResolvedMetadata meta2 = mc::resolve_metadata_and_pp(bm, rep2, cli.offline, td2);
        mc::PlayerProfile prof2 = mc::fetch_player_profile(rep2.player_name, cli.offline);
        if (prof2.from_api) {
            std::printf("[osuapi] P2=%s global_rank=#%d country=%s(#%d) profile_pp=%.0f\n",
                        prof2.username.c_str(), prof2.global_rank, prof2.country_code.c_str(), prof2.country_rank, prof2.profile_pp);
        }
        mc::SimTimeline sim2 = mc::simulate_replay(bm, rep2, cfg.lazer_windows, cfg.score_mode);
        std::printf("[score-check] P2 mode=%s sim_score=%d osr_score=%u diff=%+d sim_acc=%.2f%%\n",
                    sim2.score_mode.c_str(), sim2.final_score, rep2.total_score,
                    sim2.final_score - static_cast<int>(rep2.total_score), sim2.final_acc);
        mc::SkinTextures skin2_owned;
        const mc::SkinTextures* sk2_ptr = &skin;
        if (!cli.skin2_path.empty() && cli.skin2_path != cli.skin_path) {
            skin2_owned = mc::load_skin(cli.skin2_path, bm.key_count);
            sk2_ptr = &skin2_owned;
        }
        // Comparison mode: music-only (ZERO hitsounds!)
        std::string audio_wav;
        if (!cli.no_audio) {
            std::vector<double> no_hitsounds;
            audio_wav = mc::build_mixed_audio_wav(bm, no_hitsounds, video_start_map_ms, total_video_sec, rate, preserve_pitch, "");
        }
        double init_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_init_start).count();
        mc::RenderStats stats;
        bool ok = mc::render_compare_video(
            bm, rep, rep2, sim, sim2, skin, *sk2_ptr, meta, meta2, prof1, prof2, timed_diff, td2,
            audio_wav, cli.out_path, video_start_map_ms, total_video_sec, cfg, stats, err
        );
        if (!audio_wav.empty()) {
            std::error_code ec;
            fs::remove(fs::path(audio_wav), ec);
        }
        if (!ok) {
            std::fprintf(stderr, "Compare render error: %s\n", err.c_str());
            return 1;
        }
        double total_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_total_start).count();
        std::printf("[mercuryc-engine] COMPARE %s vs %s | %s [%s] | %dK | %dx%d@%d %s | %s\n",
                    rep.player_name.c_str(), rep2.player_name.c_str(), meta.title_unicode.c_str(), meta.version.c_str(),
                    bm.key_count, cfg.width, cfg.height, cfg.fps, cfg.codec.c_str(), stats.cuda_mode.c_str());
        std::printf("METRIC init_sec=%.4f\nMETRIC render_sec=%.4f\nMETRIC total_sec=%.4f\nMETRIC frames=%d\nMETRIC avg_fps=%.2f\n",
                    init_sec, stats.render_sec, total_sec, stats.total_frames, stats.avg_fps);
        return 0;
    }

    std::string audio_wav;
    if (!cli.no_audio) {
        audio_wav = mc::build_mixed_audio_wav(bm, sim.audio_event_times, video_start_map_ms, total_video_sec, rate, preserve_pitch, cli.skin_path);
    }

    double init_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_init_start).count();

    mc::RenderStats stats;
    bool ok = mc::render_video(bm, rep, sim, skin, meta, prof1, timed_diff, audio_wav, cli.out_path, video_start_map_ms, total_video_sec, cfg, stats, err);
    if (!audio_wav.empty()) {
        std::error_code ec;
        fs::remove(fs::path(audio_wav), ec);
    }
    if (!ok) {
        std::fprintf(stderr, "Render error: %s\n", err.c_str());
        return 1;
    }

    double total_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_total_start).count();
    std::string mods_txt;
    for (const auto& m : meta.mod_badges) {
        if (!mods_txt.empty()) mods_txt += ",";
        mods_txt += m;
    }
    std::printf(
        "[mercuryc-engine] Map=%s - %s [%s] | %dK | SR=%.2f | PP=%.2f | Mods=%s | %dx%d@%d %s | %s\n",
        meta.artist_unicode.c_str(), meta.title_unicode.c_str(), meta.version.c_str(),
        bm.key_count, meta.star_rating, meta.pp_achieved, mods_txt.c_str(),
        cfg.width, cfg.height, cfg.fps, cfg.codec.c_str(), stats.cuda_mode.c_str()
    );
    std::printf("METRIC init_sec=%.4f\n", init_sec);
    std::printf("METRIC render_sec=%.4f\n", stats.render_sec);
    std::printf("METRIC total_sec=%.4f\n", total_sec);
    std::printf("METRIC frames=%d\n", stats.total_frames);
    std::printf("METRIC avg_fps=%.2f\n", stats.avg_fps);
    return 0;
}
