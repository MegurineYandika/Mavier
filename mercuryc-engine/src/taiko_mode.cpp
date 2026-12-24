#include "taiko_mode.hpp"
#include "mode_gl.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <map>

namespace mc {
namespace taiko {

namespace {

inline double clamp_d(double v, double lo, double hi) {
    return std::max(lo, std::min(hi, v));
}

} // namespace

double difficulty_range(double difficulty, double min_v, double mid_v, double max_v) {
    if (difficulty > 5.0) return mid_v + (max_v - mid_v) * (difficulty - 5.0) / 5.0;
    if (difficulty < 5.0) return mid_v - (mid_v - min_v) * (5.0 - difficulty) / 5.0;
    return mid_v;
}

double time_range(double aspect) {
    double a = clamp_d(aspect, 5.0 / 4.0, 16.0 / 9.0);
    return (a * 480.0 - 160.0) * 10.0 / kVelocityMultiplier;
}

HitWindows compute_hit_windows(double od) {
    HitWindows w;
    w.great = std::floor(difficulty_range(od, 50.0, 35.0, 20.0)) - 0.5;
    w.ok = std::floor(difficulty_range(od, 120.0, 80.0, 50.0)) - 0.5;
    w.miss = std::floor(difficulty_range(od, 135.0, 95.0, 70.0)) - 0.5;
    return w;
}

TaikoBeatmap convert(const Beatmap& bm, uint32_t mods) {
    double od = bm.overall_difficulty;
    double hp = bm.hp_drain;
    double sm = bm.slider_multiplier;
    if (sm <= 0.0) sm = 1.4;

    if ((mods & ModEasy) != 0) {
        od *= 0.5;
        hp *= 0.5;
        sm *= 0.8;
    } else if ((mods & ModHardRock) != 0) {
        od = std::min(10.0, od * 1.4);
        hp = std::min(10.0, hp * 1.4);
        sm *= 1.4 * (4.0 / 3.0);
    }

    auto scroll_mult_at = [&](double t) -> double {
        TimingPoint tp = bm.timing_at(t);
        double bl = tp.base_beat_length > 0.0 ? tp.base_beat_length : 500.0;
        double sv = clamp_d(tp.sv_multiplier, 0.01, 10.0);
        return sm * sv * (1000.0 / bl);
    };

    TaikoBeatmap tb;
    tb.source = &bm;
    tb.od = od;
    tb.hp = hp;
    tb.slider_mult = sm;

    double tick_rate = (std::fabs(static_cast<double>(bm.slider_tick_rate) - 3.0) < 1e-3) ? 3.0 : 4.0;
    bool is_native = (bm.mode == 1);

    for (const auto& o : bm.hit_objects) {
        TimingPoint tp = bm.timing_at(o.start_time);
        double bl = tp.base_beat_length > 0.0 ? tp.base_beat_length : 500.0;
        double sv = clamp_d(tp.sv_multiplier, 0.01, 10.0);
        double vol = o.volume > 0.0 ? o.volume : (tp.volume > 0 ? tp.volume / 100.0 : 1.0);
        if (vol <= 0.0) vol = 1.0;
        int sset = o.sample_set != 0 ? o.sample_set : tp.sample_set;
        if (sset == 0) sset = 1;
        double s_mult = scroll_mult_at(o.start_time);

        if ((o.type & 8) != 0) { // Spinner -> Swell
            double dur = std::max(1.0, o.end_time - o.start_time);
            int req = static_cast<int>(std::floor((dur / 1000.0) * difficulty_range(od, 3.0, 5.0, 7.5) * 1.65));
            if (req < 1) req = 1;
            HitObject ho;
            ho.kind = ObjectKind::Swell;
            ho.start_time = o.start_time;
            ho.end_time = o.end_time;
            ho.scroll_multiplier = s_mult;
            ho.required_hits = req;
            ho.hit_sound = o.hit_sound;
            ho.sample_set = sset;
            ho.volume = vol;
            tb.objects.push_back(std::move(ho));
            continue;
        }

        if ((o.type & 2) != 0) { // Slider -> DrumRoll (or converted hits)
            int slides = std::max(1, o.slides);
            double base_sm = bm.slider_multiplier > 0.0 ? bm.slider_multiplier : 1.4;
            double distance = o.pixel_length * kVelocityMultiplier * static_cast<double>(slides);
            double taiko_vel = 100.0 * (base_sm * kVelocityMultiplier) * sv;
            if (taiko_vel <= 1e-3) taiko_vel = 140.0;
            double dur = (distance / taiko_vel) * bl;
            double end_t = o.start_time + dur;
            double tick_spacing = std::max(10.0, bl / tick_rate);

            if (is_native || dur >= 2.0 * bl) {
                HitObject ho;
                ho.kind = ObjectKind::DrumRoll;
                ho.start_time = o.start_time;
                ho.end_time = end_t;
                ho.is_strong = (o.hit_sound & 4) != 0;
                ho.scroll_multiplier = s_mult;
                ho.tick_spacing = tick_spacing;
                for (double tt = o.start_time; tt <= end_t + tick_spacing * 0.5 + 1e-3; tt += tick_spacing) {
                    ho.ticks.push_back(tt);
                }
                ho.hit_sound = o.hit_sound;
                ho.sample_set = sset;
                ho.volume = vol;
                tb.objects.push_back(std::move(ho));
            } else {
                double step = tick_spacing;
                size_t idx = 0;
                for (double tt = o.start_time; tt <= end_t + step * 0.125; tt += step) {
                    int hs = (idx < o.edge_sounds.size()) ? o.edge_sounds[idx] : o.hit_sound;
                    HitObject ho;
                    ho.kind = ((hs & (2 | 8)) != 0) ? ObjectKind::Kat : ObjectKind::Don;
                    ho.start_time = tt;
                    ho.end_time = tt;
                    ho.is_strong = (hs & 4) != 0;
                    ho.scroll_multiplier = scroll_mult_at(tt);
                    ho.hit_sound = hs;
                    ho.sample_set = sset;
                    ho.volume = vol;
                    tb.objects.push_back(std::move(ho));
                    ++idx;
                }
            }
            continue;
        }

        // Standard Circle -> Don or Kat
        HitObject ho;
        ho.kind = ((o.hit_sound & (2 | 8)) != 0) ? ObjectKind::Kat : ObjectKind::Don;
        ho.start_time = o.start_time;
        ho.end_time = o.start_time;
        ho.is_strong = (o.hit_sound & 4) != 0;
        ho.scroll_multiplier = s_mult;
        ho.hit_sound = o.hit_sound;
        ho.sample_set = sset;
        ho.volume = vol;
        tb.objects.push_back(std::move(ho));
    }

    std::stable_sort(tb.objects.begin(), tb.objects.end(), [](const HitObject& a, const HitObject& b) {
        return a.start_time < b.start_time;
    });
    for (size_t i = 0; i < tb.objects.size(); ++i) {
        tb.objects[i].index = static_cast<int>(i);
        if (tb.objects[i].end_time > tb.last_object_time) tb.last_object_time = tb.objects[i].end_time;
    }
    if (!tb.objects.empty()) tb.first_object_time = tb.objects.front().start_time;

    for (size_t i = 0; i < bm.barline_times.size(); ++i) {
        double bt = bm.barline_times[i];
        tb.barlines.push_back(Barline{bt, (i % 4) == 0, scroll_mult_at(bt)});
    }
    return tb;
}

StateSnapshot SimTimeline::state_at(double time_ms) const {
    if (states.empty()) {
        StateSnapshot def;
        def.accuracy = 100.0;
        return def;
    }
    auto it = std::upper_bound(state_times.begin(), state_times.end(), time_ms);
    if (it == state_times.begin()) return states.front();
    return states[static_cast<size_t>((it - state_times.begin()) - 1)];
}

SimTimeline simulate(const TaikoBeatmap& tb, const Replay& rep) {
    SimTimeline st;
    st.beatmap = &tb;
    st.windows = compute_hit_windows(tb.od);
    st.objects.resize(tb.objects.size());

    int total_hits = 0;
    for (const auto& o : tb.objects) {
        if (o.kind == ObjectKind::Don || o.kind == ObjectKind::Kat) ++total_hits;
    }
    if (total_hits < 1) total_hits = 1;

    struct PressEv {
        double t;
        int bit;
        bool is_kat;
        int mask;
    };
    std::vector<PressEv> presses;
    int prev_buttons = 0;
    for (const auto& f : rep.frames) {
        int btn = f.buttons & 0x0F;
        int rising = btn & (~prev_buttons);
        if (rising != 0) {
            for (int bit : {1, 2, 4, 8}) {
                if ((rising & bit) != 0) {
                    bool is_kat = (bit == 2) || (bit == 8);
                    presses.push_back(PressEv{f.time_ms, bit, is_kat, btn});
                    st.key_flashes.push_back(KeyFlash{f.time_ms, bit});
                }
            }
        }
        prev_buttons = btn;
    }

    int great = 0, ok_cnt = 0, miss = 0, bonus_hits = 0;
    int combo = 0, max_combo = 0;
    double hp = 0.0;
    double err_sum = 0.0, err_sq_sum = 0.0;
    int err_count = 0;
    double acc_sum = 0.0;
    double combo_score_sum = 0.0;
    double max_combo_score_sum = 0.0;
    for (int i = 1; i <= total_hits; ++i) max_combo_score_sum += std::sqrt(static_cast<double>(i));
    if (max_combo_score_sum < 1.0) max_combo_score_sum = 1.0;

    auto compute_score = [&](int& out_sc, double& out_acc, double& out_ur) {
        int judged = great + ok_cnt + miss;
        out_acc = judged > 0 ? ((great + 0.5 * ok_cnt) / judged) * 100.0 : 100.0;
        double acc_portion = acc_sum / total_hits;
        double combo_portion = combo_score_sum / max_combo_score_sum;
        out_sc = static_cast<int>(std::llround(500000.0 * acc_portion + 500000.0 * combo_portion + bonus_hits * 100.0));
        out_ur = 0.0;
        if (err_count >= 2) {
            double mean = err_sum / err_count;
            double var = std::max(0.0, err_sq_sum / err_count - mean * mean);
            out_ur = std::sqrt(var) * 10.0;
        }
    };

    auto push_snap = [&](double t) {
        int sc = 0;
        double acc = 100.0, ur = 0.0;
        compute_score(sc, acc, ur);
        st.states.push_back(StateSnapshot{t, sc, combo, max_combo, acc, hp, great, ok_cnt, miss, bonus_hits, ur});
        st.state_times.push_back(t);
    };
    push_snap(-1e9);

    int last_strong_idx = -1;
    double last_strong_time = -1e9;
    bool last_strong_kat = false;
    bool last_swell_kat = false;
    bool has_last_swell = false;

    std::map<size_t, std::vector<bool>> roll_tick_used;
    for (size_t i = 0; i < tb.objects.size(); ++i) {
        if (tb.objects[i].kind == ObjectKind::DrumRoll) {
            roll_tick_used[i] = std::vector<bool>(tb.objects[i].ticks.size(), false);
        }
    }

    size_t next_obj = 0;
    auto auto_miss_before = [&](double t) {
        while (next_obj < tb.objects.size()) {
            const auto& o = tb.objects[next_obj];
            if (o.kind == ObjectKind::Don || o.kind == ObjectKind::Kat) {
                if (st.objects[next_obj].judged) {
                    ++next_obj;
                    continue;
                }
                if (o.start_time + st.windows.miss < t) {
                    st.objects[next_obj].judged = true;
                    st.objects[next_obj].judge = Judgement::Miss;
                    st.objects[next_obj].judge_time = o.start_time + st.windows.miss;
                    ++miss;
                    combo = 0;
                    hp = clamp_d(hp - 0.025, 0.0, 1.0);
                    st.judge_events.push_back(JudgeEvent{o.start_time + st.windows.miss, Judgement::Miss, false, false, 0.0});
                    push_snap(o.start_time + st.windows.miss);
                    ++next_obj;
                    continue;
                }
                break;
            } else if (o.end_time < t) {
                st.objects[next_obj].judged = true;
                ++next_obj;
                continue;
            }
            break;
        }
    };

    for (const auto& p : presses) {
        auto_miss_before(p.t);
        st.audio_event_times.push_back(p.t);

        // 30ms Strong double-hit bonus
        if (last_strong_idx >= 0 && !st.objects[last_strong_idx].strong_bonus &&
            p.is_kat == last_strong_kat && (p.t - last_strong_time) <= 30.0) {
            st.objects[last_strong_idx].strong_bonus = true;
            bonus_hits += 3;
            push_snap(p.t);
            continue;
        }

        // 1. Active Swell or DrumRoll
        bool handled_special = false;
        for (size_t i = next_obj; i < tb.objects.size(); ++i) {
            const auto& o = tb.objects[i];
            if (o.start_time - st.windows.miss > p.t) break;
            if (o.kind == ObjectKind::Swell && p.t >= o.start_time && p.t <= o.end_time && !st.objects[i].swell_done) {
                if (!has_last_swell || p.is_kat != last_swell_kat) {
                    has_last_swell = true;
                    last_swell_kat = p.is_kat;
                    ++st.objects[i].swell_hits;
                    ++bonus_hits;
                    if (st.objects[i].swell_hits >= o.required_hits) {
                        st.objects[i].swell_done = true;
                        st.objects[i].judged = true;
                        st.objects[i].judge = Judgement::Great;
                        st.objects[i].judge_time = p.t;
                        bonus_hits += 5;
                        hp = clamp_d(hp + 0.04, 0.0, 1.0);
                        st.judge_events.push_back(JudgeEvent{p.t, Judgement::Great, false, true, 0.0});
                    }
                    push_snap(p.t);
                }
                handled_special = true;
                break;
            }
            if (o.kind == ObjectKind::DrumRoll && p.t >= o.start_time - o.tick_spacing * 0.5 && p.t <= o.end_time + o.tick_spacing * 0.5) {
                auto& used = roll_tick_used[i];
                int best_tick = -1;
                double best_dist = o.tick_spacing * 0.5;
                for (size_t ti = 0; ti < o.ticks.size(); ++ti) {
                    if (used[ti]) continue;
                    double d = std::fabs(p.t - o.ticks[ti]);
                    if (d <= best_dist) {
                        best_dist = d;
                        best_tick = static_cast<int>(ti);
                    }
                }
                if (best_tick >= 0) {
                    used[best_tick] = true;
                    ++st.objects[i].roll_hits;
                    ++bonus_hits;
                    if (o.is_strong) ++bonus_hits;
                    hp = clamp_d(hp + 0.005, 0.0, 1.0);
                    push_snap(p.t);
                }
                handled_special = true;
                break;
            }
        }
        if (handled_special) continue;

        // 2. Nearest unjudged Don/Kat within +/- Miss window
        int target_idx = -1;
        for (size_t i = next_obj; i < tb.objects.size(); ++i) {
            const auto& o = tb.objects[i];
            if (o.start_time - st.windows.miss > p.t) break;
            if (st.objects[i].judged) continue;
            if (o.kind != ObjectKind::Don && o.kind != ObjectKind::Kat) continue;
            if (std::fabs(p.t - o.start_time) <= st.windows.miss) {
                target_idx = static_cast<int>(i);
                break;
            }
        }
        if (target_idx < 0) continue;

        const auto& o = tb.objects[target_idx];
        double dt = p.t - o.start_time;
        double abs_dt = std::fabs(dt);
        bool want_kat = (o.kind == ObjectKind::Kat);

        Judgement j = Judgement::Miss;
        if (p.is_kat != want_kat) j = Judgement::Miss;
        else if (abs_dt <= st.windows.great) j = Judgement::Great;
        else if (abs_dt <= st.windows.ok) j = Judgement::Ok;
        else j = Judgement::Miss;

        st.objects[target_idx].judged = true;
        st.objects[target_idx].judge = j;
        st.objects[target_idx].judge_time = p.t;

        if (j == Judgement::Great) {
            ++great;
            ++combo;
            if (combo > max_combo) max_combo = combo;
            acc_sum += 1.0;
            combo_score_sum += std::sqrt(static_cast<double>(combo));
            hp = clamp_d(hp + 0.015, 0.0, 1.0);
            err_sum += dt;
            err_sq_sum += dt * dt;
            ++err_count;
            st.hit_errors.push_back(HitErrorEvent{p.t, dt, Judgement::Great});
            if (o.is_strong) {
                last_strong_idx = target_idx;
                last_strong_time = p.t;
                last_strong_kat = want_kat;
            }
        } else if (j == Judgement::Ok) {
            ++ok_cnt;
            ++combo;
            if (combo > max_combo) max_combo = combo;
            acc_sum += 0.5;
            combo_score_sum += std::sqrt(static_cast<double>(combo)) * 0.5;
            hp = clamp_d(hp + 0.006, 0.0, 1.0);
            err_sum += dt;
            err_sq_sum += dt * dt;
            ++err_count;
            st.hit_errors.push_back(HitErrorEvent{p.t, dt, Judgement::Ok});
        } else {
            ++miss;
            combo = 0;
            hp = clamp_d(hp - 0.025, 0.0, 1.0);
        }

        st.judge_events.push_back(JudgeEvent{p.t, j, o.is_strong, false, dt});
        push_snap(p.t);
    }

    auto_miss_before(1e18);
    int sc = 0;
    double acc = 100.0, ur = 0.0;
    compute_score(sc, acc, ur);
    st.final_score = sc;
    st.final_acc = acc;
    st.max_combo = max_combo;
    st.final_hp = hp;
    st.great = great;
    st.ok = ok_cnt;
    st.miss = miss;
    return st;
}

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
) {
    auto t_start = std::chrono::steady_clock::now();
    const Beatmap& bm = *tb.source;

    TextureAtlas atlas(4096, 4096);
    UVRect white_uv = atlas.add("white", RGBAImage{4, 4, std::vector<uint8_t>(64, 255)}, true);
    RGBAImage intro_img = render_intro_card(meta, prof);
    UVRect intro_uv = atlas.add("intro", intro_img, false);
    RGBAImage header_img = render_top_left_header(meta);
    UVRect header_uv = atlas.add("header", header_img, false);
    RGBAImage player_tag_img = render_player_tag(rep.player_name);
    UVRect player_tag_uv = atlas.add("player_tag", player_tag_img, false);
    GlyphAtlas g_atlas = build_hud_glyph_atlas(56);
    UVRect glyph_uv = atlas.add("glyphs", g_atlas.image, false);

    RGBAImage don_img = mode_gl::load_optional_skin_sprite(skin_path, {"taikohitcircle"}, 256);
    if (don_img.width <= 0) don_img = mode_gl::make_disc_rgba(192, ColorRGBA{235, 69, 44, 255}, ColorRGBA{250, 250, 252, 255}, 0.14);
    UVRect don_uv = atlas.add("don", don_img, false);
    UVRect kat_uv = atlas.add("kat", mode_gl::make_disc_rgba(192, ColorRGBA{67, 142, 172, 255}, ColorRGBA{250, 250, 252, 255}, 0.14), false);
    UVRect roll_uv = atlas.add("roll", mode_gl::make_disc_rgba(192, ColorRGBA{242, 185, 42, 255}, ColorRGBA{255, 245, 210, 255}, 0.13), false);
    UVRect swell_uv = atlas.add("swell", mode_gl::make_disc_rgba(220, ColorRGBA{255, 168, 38, 255}, ColorRGBA{255, 255, 255, 255}, 0.12), false);
    UVRect ring_uv = atlas.add("target_ring", mode_gl::make_ring_rgba(220, ColorRGBA{230, 235, 245, 215}, 0.10), false);
    UVRect glow_uv = atlas.add("glow", mode_gl::make_soft_glow_rgba(192, ColorRGBA{255, 255, 255, 255}), false);

    mode_gl::ModeGLSession sess;
    if (!sess.init(bm, atlas, g_atlas, glyph_uv, white_uv, audio_wav_path, out_mp4, cfg, out_stats, err)) {
        return false;
    }

    const float W = static_cast<float>(cfg.width);
    const float H = static_cast<float>(cfg.height);
    const float hud_scale = H / 1080.0f;
    const double aspect = static_cast<double>(cfg.width) / static_cast<double>(cfg.height);
    const double tr = time_range(aspect);

    // Exact osu!lazer TaikoPlayfieldAdjustmentContainer.cs H/768 scaling
    constexpr double max_aspect = 16.0 / 9.0;
    constexpr double min_aspect = 5.0 / 4.0;
    const double base_rel_h = kBasePlayfieldH / 768.0;
    double rel_h = base_rel_h;
    if (aspect > max_aspect) rel_h *= aspect / max_aspect;
    else if (aspect < min_aspect) rel_h *= aspect / min_aspect;
    if (rel_h > 1.0 / 3.0) rel_h = 1.0 / 3.0;
    const float scale_y = static_cast<float>((static_cast<double>(cfg.height) / 768.0) * (rel_h / base_rel_h));

    // Exact osu!lazer TaikoPlayfield.cs geometry
    const float pf_y = static_cast<float>(135.0 / 480.0) * H;
    const float pf_h = static_cast<float>(kBasePlayfieldH) * scale_y;
    const float pf_center_y = pf_y + pf_h * 0.5f;
    const float drum_w = 180.0f * scale_y;
    const float target_x = 256.0f * scale_y;
    const float scroll_len = W - target_x;

    const float base_note_d = pf_h * static_cast<float>(kDefaultNoteSize);
    const float strong_note_d = base_note_d * static_cast<float>(kStrongNoteScale);
    const double rate = rep.rate_multiplier();
    const int total_frames = std::max(1, static_cast<int>(std::llround(total_video_sec * cfg.fps)));

    std::vector<double> flash_times(sim.key_flashes.size());
    for (size_t i = 0; i < sim.key_flashes.size(); ++i) flash_times[i] = sim.key_flashes[i].time_ms;
    std::vector<double> judge_times(sim.judge_events.size());
    for (size_t i = 0; i < sim.judge_events.size(); ++i) judge_times[i] = sim.judge_events[i].time_ms;

    auto draw_playfield = [&](double map_time_ms) {
        TimingPoint tp = bm.timing_at(map_time_ms);
        sess.push_rect(0, pf_y - 6 * scale_y, W, pf_h + 12 * scale_y, 0.08f, 0.09f, 0.11f, 0.92f);
        if (tp.kiai) {
            sess.push_rect(drum_w, pf_y, W - drum_w, pf_h, 0.95f, 0.65f, 0.18f, 0.10f);
        }
        sess.push_rect(drum_w, pf_y, W - drum_w, pf_h, 0.06f, 0.07f, 0.09f, 0.85f);
        sess.push_rect(0, pf_y - 3 * scale_y, W, 3 * scale_y, 0.85f, 0.88f, 0.94f, 0.35f);
        sess.push_rect(0, pf_y + pf_h, W, 3 * scale_y, 0.85f, 0.88f, 0.94f, 0.35f);

        // Barlines
        for (const auto& bl : tb.barlines) {
            double dt = bl.time - map_time_ms;
            if (dt < -350.0 || dt > tr * 1.4) continue;
            float bx = target_x + static_cast<float>((dt / tr) * bl.scroll_multiplier) * scroll_len;
            if (bx < drum_w || bx > W + 20.0f) continue;
            float bw = (bl.major ? 3.5f : 2.0f) * scale_y;
            float a = bl.major ? 0.55f : 0.28f;
            sess.push_rect(bx - bw * 0.5f, pf_y, bw, pf_h, 1, 1, 1, a);
        }

        // Target receptor ring
        float ring_d = base_note_d * 1.12f;
        sess.push(target_x - ring_d * 0.5f, pf_center_y - ring_d * 0.5f, ring_d, ring_d, ring_uv, 1, 1, 1, 0.85f);

        // Notes right-to-left (reverse order so earlier notes draw on top)
        for (int i = static_cast<int>(tb.objects.size()) - 1; i >= 0; --i) {
            const auto& o = tb.objects[i];
            const auto& os = sim.objects[i];
            if (o.kind == ObjectKind::Don || o.kind == ObjectKind::Kat) {
                if (os.judged && os.judge != Judgement::Miss && map_time_ms >= os.judge_time) continue;
                double dt = o.start_time - map_time_ms;
                if (dt < -250.0 || dt > tr * 1.5) continue;
                float nx = target_x + static_cast<float>((dt / tr) * o.scroll_multiplier) * scroll_len;
                if (nx < drum_w - strong_note_d || nx > W + strong_note_d) continue;
                float d = o.is_strong ? strong_note_d : base_note_d;
                const UVRect& uv = (o.kind == ObjectKind::Kat) ? kat_uv : don_uv;
                float alpha = (os.judged && os.judge == Judgement::Miss) ? 0.45f : 1.0f;
                sess.push(nx - d * 0.5f, pf_center_y - d * 0.5f, d, d, uv, 1, 1, 1, alpha);
                continue;
            }
            if (o.kind == ObjectKind::DrumRoll) {
                double dt_s = o.start_time - map_time_ms;
                double dt_e = o.end_time - map_time_ms;
                if (dt_e < -300.0 || dt_s > tr * 1.5) continue;
                float x0 = target_x + static_cast<float>((dt_s / tr) * o.scroll_multiplier) * scroll_len;
                float x1 = target_x + static_cast<float>((dt_e / tr) * o.scroll_multiplier) * scroll_len;
                float d = (o.is_strong ? strong_note_d : base_note_d) * 0.88f;
                if (x1 > x0) sess.push_rect(x0, pf_center_y - d * 0.44f, x1 - x0, d * 0.88f, 0.95f, 0.72f, 0.18f, 0.92f);
                sess.push(x1 - d * 0.5f, pf_center_y - d * 0.5f, d, d, roll_uv, 0.95f, 0.78f, 0.25f, 0.95f);
                sess.push(x0 - d * 0.5f, pf_center_y - d * 0.5f, d, d, roll_uv, 1, 1, 1, 1);
                continue;
            }
            if (o.kind == ObjectKind::Swell) {
                if (map_time_ms >= o.start_time - 300.0 && map_time_ms <= o.end_time + 150.0 && !os.swell_done) {
                    float prog = o.required_hits > 0 ? static_cast<float>(std::min(1.0, static_cast<double>(os.swell_hits) / o.required_hits)) : 0.0f;
                    float d = strong_note_d * (1.2f + prog * 0.65f);
                    sess.push(target_x - d * 0.5f, pf_center_y - d * 0.5f, d, d, glow_uv, 1.0f, 0.72f, 0.15f, 0.45f);
                    sess.push(target_x - d * 0.42f, pf_center_y - d * 0.42f, d * 0.84f, d * 0.84f, swell_uv, 1, 1, 1, 0.95f);
                    int rem = std::max(0, o.required_hits - os.swell_hits);
                    std::string r_str = std::to_string(rem);
                    float r_sc = 0.85f * hud_scale;
                    float rw = sess.measure_text(r_str, r_sc);
                    sess.push_text(r_str, target_x - rw * 0.5f, pf_center_y - g_atlas.line_height * r_sc * 0.5f, r_sc, false, 1, 1, 1, 1);
                }
            }
        }

        // Left Input Drum panel
        sess.push_rect(0, pf_y - 6 * scale_y, drum_w, pf_h + 12 * scale_y, 0.12f, 0.13f, 0.16f, 0.98f);
        sess.push_rect(drum_w - 3 * scale_y, pf_y - 6 * scale_y, 3 * scale_y, pf_h + 12 * scale_y, 0.45f, 0.48f, 0.55f, 0.6f);
        float drum_cx = drum_w * 0.52f;
        float drum_d = pf_h * 0.72f;
        sess.push(drum_cx - drum_d * 0.5f, pf_center_y - drum_d * 0.5f, drum_d, drum_d, ring_uv, 0.85f, 0.88f, 0.95f, 0.85f);

        // Key flashes (last 130ms)
        constexpr double flash_dur = 130.0;
        auto fit = std::lower_bound(flash_times.begin(), flash_times.end(), map_time_ms - flash_dur);
        for (size_t fi = static_cast<size_t>(fit - flash_times.begin()); fi < sim.key_flashes.size() && sim.key_flashes[fi].time_ms <= map_time_ms; ++fi) {
            const auto& kf = sim.key_flashes[fi];
            float a = static_cast<float>(std::max(0.0, 1.0 - (map_time_ms - kf.time_ms) / flash_dur));
            bool is_left = (kf.key_bit == 1 || kf.key_bit == 2);
            bool is_kat = (kf.key_bit == 2 || kf.key_bit == 8);
            float fx = drum_cx + (is_left ? -drum_d * 0.22f : drum_d * 0.22f);
            if (is_kat) sess.push(fx - drum_d * 0.24f, pf_center_y - drum_d * 0.36f, drum_d * 0.48f, drum_d * 0.72f, glow_uv, 0.26f, 0.65f, 0.92f, a * 0.95f);
            else sess.push(fx - drum_d * 0.22f, pf_center_y - drum_d * 0.28f, drum_d * 0.44f, drum_d * 0.56f, glow_uv, 0.95f, 0.30f, 0.22f, a * 0.95f);
        }

        // Judgement popups (last 350ms)
        auto jit = std::lower_bound(judge_times.begin(), judge_times.end(), map_time_ms - 350.0);
        for (size_t ji = static_cast<size_t>(jit - judge_times.begin()); ji < sim.judge_events.size() && sim.judge_events[ji].time_ms <= map_time_ms; ++ji) {
            const auto& je = sim.judge_events[ji];
            double age = map_time_ms - je.time_ms;
            float a = static_cast<float>(std::max(0.0, 1.0 - age / 350.0));
            float y_off = static_cast<float>(age / 350.0) * 28.0f * scale_y;
            const char* lbl = "GREAT";
            float cr = 1.0f, cg = 0.78f, cb = 0.22f;
            if (je.judge == Judgement::Ok) { lbl = "OK"; cr = 0.42f; cg = 0.92f; cb = 0.62f; }
            else if (je.judge == Judgement::Miss) { lbl = "MISS"; cr = 0.95f; cg = 0.28f; cb = 0.28f; }
            float j_sc = 0.55f * hud_scale;
            float jw = sess.measure_text(lbl, j_sc);
            sess.push_text(lbl, target_x - jw * 0.5f, pf_y - 24 * scale_y - y_off, j_sc, false, cr, cg, cb, a);
        }
    };

    auto draw_hud = [&](double map_time_ms, double video_sec) {
        StateSnapshot st = sim.state_at(map_time_ms);
        sess.push(24 * hud_scale, 18 * hud_scale, header_img.width * hud_scale * 0.85f, header_img.height * hud_scale * 0.85f, header_uv, 1, 1, 1, 0.95f);

        if (cfg.show_score_acc) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%07d", st.score);
            sess.push_text(buf, W - 28 * hud_scale, 20 * hud_scale, 0.95f * hud_scale, true, 1, 1, 1, 0.98f);
            std::snprintf(buf, sizeof(buf), "%.2f%%", st.accuracy);
            sess.push_text(buf, W - 28 * hud_scale, 76 * hud_scale, 0.60f * hud_scale, true, 0.68f, 0.92f, 1.0f, 0.95f);
            sess.push_text("TAIKO LAZER", W - 28 * hud_scale, 114 * hud_scale, 0.34f * hud_scale, true, 0.95f, 0.55f, 0.38f, 0.90f);
        }

        if (st.combo > 0) {
            std::string c_str = std::to_string(st.combo) + "x";
            float c_sc = 0.80f * hud_scale;
            float cw = sess.measure_text(c_str, c_sc);
            sess.push_text(c_str, drum_w * 0.52f - cw * 0.5f, pf_center_y - g_atlas.line_height * c_sc * 0.5f, c_sc, false, 1, 1, 1, 0.98f);
        }

        if (cfg.show_hp_bar) {
            float hp_x = drum_w;
            float hp_y = pf_y - 46 * scale_y;
            float hp_w = W - drum_w - 36 * hud_scale;
            float hp_h = 10 * scale_y;
            sess.push_rect(hp_x, hp_y, hp_w, hp_h, 0.14f, 0.16f, 0.20f, 0.85f);
            float fill_w = hp_w * static_cast<float>(st.hp);
            if (st.hp >= 0.50) sess.push_rect(hp_x, hp_y, fill_w, hp_h, 0.35f, 0.88f, 0.55f, 0.95f);
            else sess.push_rect(hp_x, hp_y, fill_w, hp_h, 0.92f, 0.45f, 0.28f, 0.95f);
            sess.push_rect(hp_x + hp_w * 0.5f - 1.5f * scale_y, hp_y - 3 * scale_y, 3 * scale_y, hp_h + 6 * scale_y, 1, 1, 1, 0.9f);
        }

        if (cfg.show_judgement_counter) {
            float jx = W - 260 * hud_scale;
            float jy = H - 155 * hud_scale;
            sess.push_rect(jx - 16 * hud_scale, jy - 12 * hud_scale, 250 * hud_scale, 130 * hud_scale, 0.08f, 0.09f, 0.12f, 0.78f);
            float row_s = 0.42f * hud_scale;
            sess.push_text("GREAT", jx, jy, row_s, false, 1.0f, 0.78f, 0.22f, 0.95f);
            sess.push_text(std::to_string(st.great), W - 34 * hud_scale, jy, row_s, true, 1, 1, 1, 0.95f);
            sess.push_text("OK", jx, jy + 34 * hud_scale, row_s, false, 0.42f, 0.92f, 0.62f, 0.95f);
            sess.push_text(std::to_string(st.ok), W - 34 * hud_scale, jy + 34 * hud_scale, row_s, true, 1, 1, 1, 0.95f);
            sess.push_text("MISS", jx, jy + 68 * hud_scale, row_s, false, 0.95f, 0.28f, 0.28f, 0.95f);
            sess.push_text(std::to_string(st.miss), W - 34 * hud_scale, jy + 68 * hud_scale, row_s, true, 1, 1, 1, 0.95f);
        }

        float pw = player_tag_img.width * hud_scale * 0.85f;
        float ph = player_tag_img.height * hud_scale * 0.85f;
        sess.push(24 * hud_scale, H - ph - 22 * hud_scale, pw, ph, player_tag_uv, 1, 1, 1, 0.92f);

        if (cfg.intro_duration > 0.0 && video_sec < cfg.intro_duration) {
            float alpha = 1.0f;
            if (video_sec < 0.45) alpha = static_cast<float>(video_sec / 0.45);
            else if (video_sec > cfg.intro_duration - 0.6) alpha = static_cast<float>(std::max(0.0, (cfg.intro_duration - video_sec) / 0.6));
            float iw = intro_img.width * hud_scale;
            float ih = intro_img.height * hud_scale;
            sess.push((W - iw) * 0.5f, H - ih - 72 * hud_scale, iw, ih, intro_uv, 1, 1, 1, alpha);
        }
    };

    std::printf("STAGE rendering total_frames=%d\n", total_frames);
    std::fflush(stdout);
    for (int f = 0; f < total_frames; ++f) {
        sess.render_frame(f, video_start_map_ms, rate, draw_playfield, draw_hud);
        if ((f + 1) % 60 == 0 || f + 1 == total_frames) {
            double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
            std::printf("PROGRESS frame=%d/%d fps=%.2f\n", f + 1, total_frames, (f + 1) / std::max(1e-6, dt));
            std::fflush(stdout);
        }
    }
    return sess.finish(total_frames, t_start, out_stats, err);
}

} // namespace taiko
} // namespace mc
