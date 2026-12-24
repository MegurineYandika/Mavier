#include "catch_mode.hpp"
#include "mode_gl.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace mc {
namespace catch_mode {

namespace {

constexpr uint32_t kLegacyY = 842502087u;
constexpr uint32_t kLegacyZ = 3579807591u;
constexpr uint32_t kLegacyW = 273326509u;
constexpr double kRealUnitInt = 1.0 / 2147483648.0;
constexpr uint32_t kLegacyIntMask = 0x7FFFFFFFu;
constexpr double kPi = 3.14159265358979323846;

inline double clamp_d(double v, double lo, double hi) {
    return std::max(lo, std::min(hi, v));
}

inline double vec_dist(Vec2 a, Vec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

double difficulty_range_int(double diff, double min_v, double mid_v, double max_v) {
    if (diff > 5.0) return std::round(mid_v + (max_v - mid_v) * (diff - 5.0) / 5.0);
    if (diff < 5.0) return std::round(mid_v - (mid_v - min_v) * (5.0 - diff) / 5.0);
    return mid_v;
}

std::vector<Vec2> approximate_bezier_segment(const std::vector<Vec2>& pts) {
    size_t n = pts.size();
    if (n <= 2) return pts;
    double chord = 0.0;
    for (size_t i = 1; i < n; ++i) chord += vec_dist(pts[i], pts[i - 1]);
    int steps = std::clamp(static_cast<int>(std::ceil(chord / 4.0)), 8, 512);
    std::vector<Vec2> buf(n);
    std::vector<Vec2> out;
    out.reserve(steps + 1);
    for (int s = 0; s <= steps; ++s) {
        double t = static_cast<double>(s) / steps;
        buf = pts;
        for (size_t k = n - 1; k >= 1; --k) {
            for (size_t i = 0; i < k; ++i) {
                buf[i].x += (buf[i + 1].x - buf[i].x) * t;
                buf[i].y += (buf[i + 1].y - buf[i].y) * t;
            }
        }
        out.push_back(buf[0]);
    }
    return out;
}

std::vector<Vec2> approximate_multi_bezier(const std::vector<Vec2>& pts) {
    std::vector<Vec2> out;
    size_t start = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        bool is_last = (i + 1 == pts.size());
        bool is_dup = !is_last && vec_dist(pts[i], pts[i + 1]) < 1e-4;
        if (is_dup || is_last) {
            std::vector<Vec2> seg(pts.begin() + start, pts.begin() + i + 1);
            auto sub = approximate_bezier_segment(seg);
            size_t off = (!out.empty() && !sub.empty()) ? 1 : 0;
            out.insert(out.end(), sub.begin() + off, sub.end());
            start = i + 1;
        }
    }
    return out;
}

bool approximate_circular_arc(Vec2 a, Vec2 b, Vec2 c, std::vector<Vec2>& out) {
    double a_sq = (b.x - c.x) * (b.x - c.x) + (b.y - c.y) * (b.y - c.y);
    double b_sq = (a.x - c.x) * (a.x - c.x) + (a.y - c.y) * (a.y - c.y);
    double c_sq = (a.x - b.x) * (a.x - b.x) + (a.y - b.y) * (a.y - b.y);
    if (a_sq < 1e-6 || b_sq < 1e-6 || c_sq < 1e-6) return false;
    double s = a_sq * (b_sq + c_sq - a_sq);
    double t = b_sq * (a_sq + c_sq - b_sq);
    double u = c_sq * (a_sq + b_sq - c_sq);
    double sum = s + t + u;
    if (std::fabs(sum) < 1e-6) return false;
    Vec2 center{(s * a.x + t * b.x + u * c.x) / sum, (s * a.y + t * b.y + u * c.y) / sum};
    Vec2 da{a.x - center.x, a.y - center.y};
    Vec2 dc{c.x - center.x, c.y - center.y};
    double r = std::hypot(da.x, da.y);
    if (r < 1e-3 || r > 1e6) return false;
    double theta_start = std::atan2(da.y, da.x);
    double theta_end = std::atan2(dc.y, dc.x);
    while (theta_end < theta_start) theta_end += 2.0 * kPi;
    double dir = 1.0;
    double theta_range = theta_end - theta_start;
    Vec2 ortho{c.y - a.y, -(c.x - a.x)};
    if (ortho.x * (b.x - a.x) + ortho.y * (b.y - a.y) < 0.0) {
        dir = -1.0;
        theta_range = 2.0 * kPi - theta_range;
    }
    int steps = std::clamp(static_cast<int>(std::ceil(theta_range * r / 4.0)), 8, 512);
    out.clear();
    out.reserve(steps + 1);
    for (int i = 0; i <= steps; ++i) {
        double ang = theta_start + dir * (static_cast<double>(i) / steps) * theta_range;
        out.push_back(Vec2{center.x + std::cos(ang) * r, center.y + std::sin(ang) * r});
    }
    return true;
}

Vec2 catmull_point(Vec2 v1, Vec2 v2, Vec2 v3, Vec2 v4, double t) {
    double t2 = t * t;
    double t3 = t2 * t;
    return Vec2{
        0.5 * (2 * v2.x + (-v1.x + v3.x) * t + (2 * v1.x - 5 * v2.x + 4 * v3.x - v4.x) * t2 + (-v1.x + 3 * v2.x - 3 * v3.x + v4.x) * t3),
        0.5 * (2 * v2.y + (-v1.y + v3.y) * t + (2 * v1.y - 5 * v2.y + 4 * v3.y - v4.y) * t2 + (-v1.y + 3 * v2.y - 3 * v3.y + v4.y) * t3)
    };
}

std::vector<Vec2> approximate_catmull(const std::vector<Vec2>& pts) {
    if (pts.size() < 2) return pts;
    constexpr int detail = 24;
    std::vector<Vec2> out;
    for (size_t i = 0; i + 1 < pts.size(); ++i) {
        Vec2 v1 = (i > 0) ? pts[i - 1] : pts[i];
        Vec2 v2 = pts[i];
        Vec2 v3 = pts[i + 1];
        Vec2 v4 = (i + 2 < pts.size()) ? pts[i + 2] : v3;
        for (int s = 0; s < detail; ++s) {
            out.push_back(catmull_point(v1, v2, v3, v4, static_cast<double>(s) / detail));
        }
    }
    out.push_back(pts.back());
    return out;
}

void initialise_hyper_dash(std::vector<HitObject>& objs, double catch_width) {
    double half_catcher_w = catch_width / 2.0 / kAllowedCatchRange;
    std::vector<size_t> indices;
    for (size_t i = 0; i < objs.size(); ++i) {
        if (objs[i].kind == ObjectKind::Fruit || objs[i].kind == ObjectKind::Droplet) {
            indices.push_back(i);
        }
    }
    if (indices.size() < 2) return;

    int last_dir = 0;
    double last_excess = half_catcher_w;
    constexpr double grace_ms = 1000.0 / 60.0 / 4.0;

    for (size_t k = 0; k + 1 < indices.size(); ++k) {
        auto& curr = objs[indices[k]];
        const auto& next = objs[indices[k + 1]];

        int this_dir = 0;
        if (next.effective_x > curr.effective_x) this_dir = 1;
        else if (next.effective_x < curr.effective_x) this_dir = -1;

        double time_to_next = static_cast<double>(static_cast<int>(next.start_time) - static_cast<int>(curr.start_time)) - grace_ms;
        double edge = (last_dir == this_dir) ? last_excess : half_catcher_w;
        double dist_to_next = std::fabs(next.effective_x - curr.effective_x) - edge;
        double dist_to_hyper = time_to_next * kBaseDashSpeed - dist_to_next;

        if (dist_to_hyper < 0.0) {
            curr.hyper_dash = true;
            curr.hyper_target_x = next.effective_x;
            curr.dist_to_hyper_dash = 0.0;
            last_excess = half_catcher_w;
        } else {
            curr.dist_to_hyper_dash = dist_to_hyper;
            last_excess = clamp_d(dist_to_hyper, 0.0, half_catcher_w);
        }
        last_dir = this_dir;
    }
}

} // namespace

LegacyRandom::LegacyRandom(int seed)
    : x_(static_cast<uint32_t>(seed)), y_(kLegacyY), z_(kLegacyZ), w_(kLegacyW) {}

uint32_t LegacyRandom::next_uint() {
    uint32_t t = x_ ^ (x_ << 11);
    x_ = y_;
    y_ = z_;
    z_ = w_;
    w_ = w_ ^ (w_ >> 19) ^ t ^ (t >> 8);
    return w_;
}

int LegacyRandom::next() {
    return static_cast<int>(next_uint() & kLegacyIntMask);
}

double LegacyRandom::next_double() {
    return kRealUnitInt * static_cast<double>(next());
}

int LegacyRandom::next_range(int lower, int upper) {
    if (lower >= upper) return lower;
    return lower + static_cast<int>(next_double() * static_cast<double>(upper - lower));
}

SliderPath build_slider_path(
    char curve_type,
    Vec2 start,
    const std::vector<std::pair<double, double>>& ctrl,
    double expected_len
) {
    std::vector<Vec2> pts;
    pts.reserve(ctrl.size() + 1);
    pts.push_back(start);
    for (const auto& c : ctrl) pts.push_back(Vec2{c.first, c.second});

    std::vector<Vec2> poly;
    if (curve_type == 'L') {
        poly = pts;
    } else if (curve_type == 'P') {
        if (pts.size() != 3 || !approximate_circular_arc(pts[0], pts[1], pts[2], poly)) {
            poly = approximate_multi_bezier(pts);
        }
    } else if (curve_type == 'C') {
        poly = approximate_catmull(pts);
    } else {
        poly = approximate_multi_bezier(pts);
    }
    if (poly.empty()) poly.push_back(start);

    SliderPath sp;
    sp.points = std::move(poly);
    sp.cum_length.resize(sp.points.size(), 0.0);
    double total = 0.0;
    for (size_t i = 1; i < sp.points.size(); ++i) {
        total += vec_dist(sp.points[i], sp.points[i - 1]);
        sp.cum_length[i] = total;
    }
    sp.total_length = total;
    sp.expected_len = expected_len > 0.0 ? expected_len : total;
    return sp;
}

Vec2 SliderPath::position_at(double progress) const {
    if (points.empty()) return Vec2{};
    if (points.size() == 1 || total_length <= 1e-6) return points.front();
    progress = clamp_d(progress, 0.0, 1.0);
    double d = progress * expected_len;
    if (d >= total_length) return points.back();
    auto it = std::lower_bound(cum_length.begin(), cum_length.end(), d);
    size_t idx = static_cast<size_t>(it - cum_length.begin());
    if (idx == 0) return points.front();
    double l0 = cum_length[idx - 1];
    double l1 = cum_length[idx];
    double seg = l1 - l0;
    if (seg <= 1e-9) return points[idx];
    double t = (d - l0) / seg;
    return Vec2{points[idx - 1].x + (points[idx].x - points[idx - 1].x) * t,
                points[idx - 1].y + (points[idx].y - points[idx - 1].y) * t};
}

CatchBeatmap convert(const Beatmap& bm, uint32_t mods) {
    double cs = static_cast<double>(bm.circle_size);
    double ar = static_cast<double>(bm.approach_rate);
    double hp = bm.hp_drain;
    bool is_hr = (mods & ModHardRock) != 0;
    if ((mods & ModEasy) != 0) {
        cs *= 0.5;
        ar *= 0.5;
        hp *= 0.5;
    } else if (is_hr) {
        cs = std::min(10.0, cs * 1.3);
        ar = std::min(10.0, ar * 1.4);
        hp = std::min(10.0, hp * 1.4);
    }

    double scale = std::max(0.1, (1.0 - 0.7 * (cs - 5.0) / 5.0) / 2.0);
    double catcher_scale = scale * 2.0;
    double catch_width = kCatcherBaseSize * catcher_scale * kAllowedCatchRange;
    double time_preempt = difficulty_range_int(ar, 1800.0, 1200.0, 450.0);

    CatchBeatmap cb;
    cb.source = &bm;
    cb.cs = cs;
    cb.ar = ar;
    cb.hp = hp;
    cb.scale = scale;
    cb.catch_width = catch_width;
    cb.time_preempt = time_preempt;

    LegacyRandom rng(kRngSeed);
    int combo_idx = 0;
    int fruit_visual = 0;
    std::vector<HitObject> all;

    double slider_mult = bm.slider_multiplier > 0.0 ? bm.slider_multiplier : 1.4;
    double tick_rate = bm.slider_tick_rate > 0.0f ? static_cast<double>(bm.slider_tick_rate) : 1.0;

    for (const auto& o : bm.hit_objects) {
        if (o.new_combo) ++combo_idx;
        TimingPoint tp = bm.timing_at(o.start_time);
        double bl = tp.base_beat_length > 0.0 ? tp.base_beat_length : 500.0;
        double sv = clamp_d(tp.sv_multiplier, 0.01, 10.0);
        double vol = o.volume > 0.0 ? o.volume : (tp.volume > 0 ? tp.volume / 100.0 : 1.0);
        if (vol <= 0.0) vol = 1.0;
        int sset = o.sample_set != 0 ? o.sample_set : tp.sample_set;
        if (sset == 0) sset = 1;

        if ((o.type & 8) != 0) { // Spinner -> BananaShower
            double dur = std::max(1.0, o.end_time - o.start_time);
            double spacing = dur;
            while (spacing > 100.0) spacing /= 2.0;
            if (spacing <= 0.0) continue;
            for (double t = o.start_time; t <= o.end_time + 1e-3; t += spacing) {
                double x_off = rng.next_double() * kPlayfieldW;
                (void)rng.next();
                (void)rng.next();
                (void)rng.next();
                HitObject ho;
                ho.kind = ObjectKind::Banana;
                ho.start_time = t;
                ho.original_x = 0.0;
                ho.x_offset = x_off;
                ho.effective_x = clamp_d(x_off, 0.0, kPlayfieldW);
                ho.combo_idx = combo_idx;
                ho.fruit_visual = 4;
                ho.hit_sound = o.hit_sound;
                ho.sample_set = sset;
                ho.volume = vol;
                all.push_back(ho);
            }
            continue;
        }

        if ((o.type & 2) != 0) { // Slider -> JuiceStream
            int slides = std::max(1, o.slides);
            double vel = 100.0 * slider_mult * sv;
            if (vel <= 1e-3) vel = 140.0;
            double span_dur = std::max(1.0, (o.pixel_length / vel) * bl);
            double total_dur = span_dur * slides;
            double legacy_end = std::max(o.start_time + total_dur / 2.0, o.start_time + total_dur - 36.0);

            SliderPath path = build_slider_path(o.curve_type, Vec2{o.raw_x, o.raw_y}, o.curve_points, o.pixel_length);
            auto pos_at_time = [&](double t) -> double {
                double elapsed = clamp_d(t - o.start_time, 0.0, total_dur);
                int span_idx = std::min(slides - 1, static_cast<int>(elapsed / span_dur));
                double frac = (elapsed - span_idx * span_dur) / span_dur;
                if ((span_idx % 2) == 1) frac = 1.0 - frac;
                return clamp_d(path.position_at(frac).x, 0.0, kPlayfieldW);
            };

            struct StreamEv {
                double t;
                ObjectKind kind;
                double x;
            };
            std::vector<StreamEv> evs;
            evs.push_back(StreamEv{o.start_time, ObjectKind::Fruit, clamp_d(o.raw_x, 0.0, kPlayfieldW)});

            double tick_dist = (100.0 * slider_mult * sv) / tick_rate;
            if (tick_dist < 1.0) tick_dist = 100.0;
            for (int span = 0; span < slides; ++span) {
                double span_start = o.start_time + span * span_dur;
                for (double d = tick_dist; d < o.pixel_length - 10.0; d += tick_dist) {
                    double frac = d / o.pixel_length;
                    if ((span % 2) == 1) frac = 1.0 - frac;
                    double tt = span_start + (d / o.pixel_length) * span_dur;
                    if (tt < legacy_end - 10.0) {
                        evs.push_back(StreamEv{tt, ObjectKind::Droplet, clamp_d(path.position_at(frac).x, 0.0, kPlayfieldW)});
                    }
                }
                if (span < slides - 1) {
                    double rep_t = o.start_time + (span + 1) * span_dur;
                    evs.push_back(StreamEv{rep_t, ObjectKind::Fruit, pos_at_time(rep_t)});
                }
            }
            evs.push_back(StreamEv{legacy_end, ObjectKind::Fruit, pos_at_time(legacy_end)});

            std::stable_sort(evs.begin(), evs.end(), [](const StreamEv& a, const StreamEv& b) { return a.t < b.t; });

            for (size_t i = 0; i < evs.size(); ++i) {
                const auto& ev = evs[i];
                if (ev.kind == ObjectKind::Fruit) {
                    int fv = fruit_visual % 4;
                    ++fruit_visual;
                    HitObject ho;
                    ho.kind = ObjectKind::Fruit;
                    ho.start_time = ev.t;
                    ho.original_x = ev.x;
                    ho.effective_x = ev.x;
                    ho.combo_idx = combo_idx;
                    ho.fruit_visual = fv;
                    ho.hit_sound = o.hit_sound;
                    ho.sample_set = sset;
                    ho.volume = vol;
                    all.push_back(ho);
                } else {
                    (void)rng.next(); // Exact osu!lazer dummy RNG call for non-tiny Droplet
                    HitObject ho;
                    ho.kind = ObjectKind::Droplet;
                    ho.start_time = ev.t;
                    ho.original_x = ev.x;
                    ho.effective_x = ev.x;
                    ho.combo_idx = combo_idx;
                    ho.hit_sound = o.hit_sound;
                    ho.sample_set = sset;
                    ho.volume = vol;
                    all.push_back(ho);
                }

                if (i + 1 < evs.size()) {
                    double gap = evs[i + 1].t - ev.t;
                    if (gap > 80.0) {
                        double tiny_spacing = gap;
                        while (tiny_spacing > 100.0) tiny_spacing /= 2.0;
                        for (double tt = ev.t + tiny_spacing; tt < evs[i + 1].t - 10.0; tt += tiny_spacing) {
                            double tx = pos_at_time(tt);
                            double x_off = clamp_d(static_cast<double>(rng.next_range(-20, 20)), -tx, kPlayfieldW - tx);
                            HitObject ho;
                            ho.kind = ObjectKind::TinyDroplet;
                            ho.start_time = tt;
                            ho.original_x = tx;
                            ho.x_offset = x_off;
                            ho.effective_x = clamp_d(tx + x_off, 0.0, kPlayfieldW);
                            ho.combo_idx = combo_idx;
                            ho.sample_set = sset;
                            ho.volume = vol * 0.5;
                            all.push_back(ho);
                        }
                    }
                }
            }
            continue;
        }

        // Standard Circle -> Fruit
        double ox = clamp_d(o.raw_x, 0.0, kPlayfieldW);
        int fv = fruit_visual % 4;
        ++fruit_visual;
        HitObject ho;
        ho.kind = ObjectKind::Fruit;
        ho.start_time = o.start_time;
        ho.original_x = ox;
        ho.effective_x = ox;
        ho.combo_idx = combo_idx;
        ho.fruit_visual = fv;
        ho.hit_sound = o.hit_sound;
        ho.sample_set = sset;
        ho.volume = vol;
        all.push_back(ho);
    }

    // Step 2: HardRock deterministic horizontal offset
    if (is_hr) {
        double last_pos = -1.0;
        double last_start = 0.0;
        for (auto& ho : all) {
            if (ho.kind != ObjectKind::Fruit) continue;
            if (last_pos < 0.0) {
                last_pos = ho.original_x;
                last_start = ho.start_time;
                continue;
            }
            double pos_diff = ho.original_x - last_pos;
            int time_diff = static_cast<int>(ho.start_time - last_start);
            if (time_diff > 1000) {
                last_pos = ho.original_x;
                last_start = ho.start_time;
                continue;
            }
            if (pos_diff == 0.0) {
                double offset = static_cast<double>(rng.next_range(-20, 20));
                ho.x_offset += offset;
                ho.effective_x = clamp_d(ho.original_x + ho.x_offset, 0.0, kPlayfieldW);
            }
            last_pos = ho.effective_x;
            last_start = ho.start_time;
        }
    }

    std::stable_sort(all.begin(), all.end(), [](const HitObject& a, const HitObject& b) {
        return a.start_time < b.start_time;
    });
    for (size_t i = 0; i < all.size(); ++i) {
        all[i].index = static_cast<int>(i);
        if (all[i].start_time > cb.last_object_time) cb.last_object_time = all[i].start_time;
    }
    if (!all.empty()) cb.first_object_time = all.front().start_time;

    // Step 3: Exact HyperDash initialization
    initialise_hyper_dash(all, catch_width);

    cb.objects = std::move(all);
    return cb;
}

void SimTimeline::catcher_state_at(double time_ms, double& out_x, bool& out_dashing, int& out_facing) const {
    if (!replay || replay->frames.empty()) {
        out_x = kPlayfieldW * 0.5;
        out_dashing = false;
        out_facing = 1;
        return;
    }
    const auto& frames = replay->frames;
    auto it = std::upper_bound(frames.begin(), frames.end(), time_ms, [](double t, const ReplayFrame& f) {
        return t < f.time_ms;
    });
    if (it == frames.begin()) {
        out_x = clamp_d(frames.front().x, 0.0, kPlayfieldW);
        out_dashing = (frames.front().buttons & 1) != 0;
        out_facing = 1;
        return;
    }
    if (it == frames.end()) {
        out_x = clamp_d(frames.back().x, 0.0, kPlayfieldW);
        out_dashing = (frames.back().buttons & 1) != 0;
        out_facing = 1;
        return;
    }
    const auto& f0 = *std::prev(it);
    const auto& f1 = *it;
    double dt = f1.time_ms - f0.time_ms;
    double frac = dt > 1e-6 ? clamp_d((time_ms - f0.time_ms) / dt, 0.0, 1.0) : 0.0;
    out_x = clamp_d(f0.x + (f1.x - f0.x) * frac, 0.0, kPlayfieldW);
    out_dashing = (f0.buttons & 1) != 0;
    out_facing = (f1.x < f0.x - 0.5f) ? -1 : 1;
}

StateSnapshot SimTimeline::state_at(double time_ms) const {
    if (states.empty()) {
        StateSnapshot def;
        def.accuracy = 100.0;
        def.hp = 1.0;
        return def;
    }
    auto it = std::upper_bound(state_times.begin(), state_times.end(), time_ms);
    if (it == state_times.begin()) return states.front();
    return states[static_cast<size_t>((it - state_times.begin()) - 1)];
}

SimTimeline simulate(const CatchBeatmap& cb, const Replay& rep) {
    SimTimeline st;
    st.beatmap = &cb;
    st.replay = &rep;
    st.results.resize(cb.objects.size());

    int total_acc_objs = 0;
    for (const auto& o : cb.objects) {
        if (o.kind != ObjectKind::Banana) ++total_acc_objs;
    }
    if (total_acc_objs < 1) total_acc_objs = 1;

    double half_w = cb.catch_width * 0.5;
    int fruits = 0, droplets = 0, tiny_drops = 0, tiny_miss = 0, miss = 0, bananas = 0;
    int combo = 0, max_combo = 0;
    double hp = 1.0;
    bool hyper_active = false;
    double hyper_target = 0.0;

    double max_combo_score_sum = 0.0;
    for (int i = 1; i <= total_acc_objs; ++i) max_combo_score_sum += std::sqrt(static_cast<double>(i));
    if (max_combo_score_sum < 1.0) max_combo_score_sum = 1.0;
    double combo_score_sum = 0.0;

    std::vector<size_t> active_plate;

    auto compute_score = [&](int& out_sc, double& out_acc) {
        int caught = fruits + droplets + tiny_drops;
        int total = caught + tiny_miss + miss;
        out_acc = total > 0 ? (static_cast<double>(caught) / total) * 100.0 : 100.0;
        double acc_portion = static_cast<double>(caught) / total_acc_objs;
        double combo_portion = combo_score_sum / max_combo_score_sum;
        out_sc = static_cast<int>(std::llround(600000.0 * acc_portion + 400000.0 * combo_portion + bananas * 1100.0));
    };

    auto push_snap = [&](double t) {
        int sc = 0;
        double acc = 100.0;
        compute_score(sc, acc);
        st.states.push_back(StateSnapshot{t, sc, combo, max_combo, acc, hp, fruits, droplets, tiny_drops, tiny_miss, miss, bananas, hyper_active, hyper_target});
        st.state_times.push_back(t);
    };
    push_snap(-1e9);

    for (size_t i = 0; i < cb.objects.size(); ++i) {
        const auto& o = cb.objects[i];
        double cx = 0.0;
        bool dashing = false;
        int facing = 1;
        st.catcher_state_at(o.start_time, cx, dashing, facing);
        double dx = o.effective_x - cx;
        bool caught = std::fabs(dx) <= half_w;

        if (hyper_active && std::fabs(cx - hyper_target) <= half_w) {
            hyper_active = false;
        }

        st.results[i] = ObjectResult{true, caught, o.start_time, dx};

        if (caught) {
            if (o.kind == ObjectKind::Fruit) {
                ++fruits;
                ++combo;
                if (combo > max_combo) max_combo = combo;
                combo_score_sum += std::sqrt(static_cast<double>(combo));
                hp = clamp_d(hp + 0.04, 0.0, 1.0);
                if (o.hyper_dash) {
                    hyper_active = true;
                    hyper_target = o.hyper_target_x;
                }
                double stack_y = static_cast<double>(active_plate.size() % 10) * 8.0;
                size_t p_idx = st.plate_fruits.size();
                st.plate_fruits.push_back(PlateFruit{
                    o.start_time, 1e18, clamp_d(dx, -half_w * 0.85, half_w * 0.85), stack_y, o.fruit_visual, o.combo_idx, o.kind
                });
                active_plate.push_back(p_idx);
                if (active_plate.size() > 18) {
                    st.plate_fruits[active_plate.front()].clear_time = o.start_time;
                    active_plate.erase(active_plate.begin());
                }
                st.audio_event_times.push_back(o.start_time);
            } else if (o.kind == ObjectKind::Droplet) {
                ++droplets;
                ++combo;
                if (combo > max_combo) max_combo = combo;
                combo_score_sum += std::sqrt(static_cast<double>(combo));
                hp = clamp_d(hp + 0.02, 0.0, 1.0);
                if (o.hyper_dash) {
                    hyper_active = true;
                    hyper_target = o.hyper_target_x;
                }
                st.audio_event_times.push_back(o.start_time);
            } else if (o.kind == ObjectKind::TinyDroplet) {
                ++tiny_drops;
                hp = clamp_d(hp + 0.005, 0.0, 1.0);
            } else if (o.kind == ObjectKind::Banana) {
                ++bananas;
                st.audio_event_times.push_back(o.start_time);
            }
        } else {
            if (o.kind == ObjectKind::Fruit || o.kind == ObjectKind::Droplet) {
                ++miss;
                combo = 0;
                hyper_active = false;
                hp = clamp_d(hp - 0.08, 0.0, 1.0);
                for (size_t pi : active_plate) st.plate_fruits[pi].clear_time = o.start_time;
                active_plate.clear();
            } else if (o.kind == ObjectKind::TinyDroplet) {
                ++tiny_miss;
            }
        }

        push_snap(o.start_time);
    }

    int sc = 0;
    double acc = 100.0;
    compute_score(sc, acc);
    st.final_score = sc;
    st.final_acc = acc;
    st.max_combo = max_combo;
    st.fruits = fruits;
    st.droplets = droplets;
    st.tiny_drops = tiny_drops;
    st.tiny_miss = tiny_miss;
    st.miss = miss;
    st.bananas = bananas;
    return st;
}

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
) {
    auto t_start = std::chrono::steady_clock::now();
    const Beatmap& bm = *cb.source;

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

    const std::array<ColorRGBA, 4> fruit_cols = {{
        ColorRGBA{132, 224, 92, 255},
        ColorRGBA{178, 108, 245, 255},
        ColorRGBA{240, 78, 92, 255},
        ColorRGBA{252, 165, 58, 255},
    }};
    const std::array<std::string, 4> fruit_names = {"fruit-pear", "fruit-grapes", "fruit-apple", "fruit-orange"};
    std::array<UVRect, 4> fruit_uvs;
    for (int i = 0; i < 4; ++i) {
        RGBAImage img = mode_gl::load_optional_skin_sprite(skin_path, {fruit_names[i]}, 192);
        if (img.width <= 0) img = mode_gl::make_disc_rgba(160, fruit_cols[i], ColorRGBA{255, 255, 255, 230}, 0.10);
        fruit_uvs[i] = atlas.add("fruit_" + std::to_string(i), img, false);
    }
    UVRect drop_uv = atlas.add("drop", mode_gl::make_disc_rgba(96, ColorRGBA{110, 210, 255, 255}, ColorRGBA{255, 255, 255, 220}, 0.12), false);
    UVRect banana_uv = atlas.add("banana", mode_gl::make_disc_rgba(128, ColorRGBA{255, 228, 72, 255}, ColorRGBA{255, 252, 215, 240}, 0.10), false);
    UVRect glow_uv = atlas.add("glow", mode_gl::make_soft_glow_rgba(192, ColorRGBA{255, 52, 52, 255}), false);

    RGBAImage catcher_img = mode_gl::load_optional_skin_sprite(skin_path, {"fruit-catcher-idle"}, 256);
    if (catcher_img.width <= 0) catcher_img = mode_gl::make_catcher_plate_rgba(220, 180);
    UVRect catcher_uv = atlas.add("catcher", catcher_img, false);

    mode_gl::ModeGLSession sess;
    if (!sess.init(bm, atlas, g_atlas, glyph_uv, white_uv, audio_wav_path, out_mp4, cfg, out_stats, err)) {
        return false;
    }

    const float W = static_cast<float>(cfg.width);
    const float H = static_cast<float>(cfg.height);
    const float hud_scale = H / 1080.0f;

    // Exact osu!lazer CatchPlayfieldAdjustmentContainer.cs 1024x768*0.8 scaling
    constexpr double playfield_size_adjust = 0.8;
    float game_scale = H / 768.0f;
    double aspect = static_cast<double>(cfg.width) / static_cast<double>(cfg.height);
    if (aspect < 1024.0 / 768.0) game_scale = W / 1024.0f;
    const float pf_w = static_cast<float>(1024.0 * playfield_size_adjust) * game_scale;
    const float pf_scale = pf_w / static_cast<float>(kPlayfieldW);
    const float pf_x0 = (W - pf_w) * 0.5f;
    const float pf_y0 = static_cast<float>(768.0 * ((1.0 - playfield_size_adjust) / 4.0 * 3.0)) * game_scale;

    auto to_screen_x = [&](double ox) -> float { return pf_x0 + static_cast<float>(ox) * pf_scale; };
    auto to_screen_y = [&](double oy) -> float { return pf_y0 + static_cast<float>(oy) * pf_scale; };

    const float fruit_d = static_cast<float>((128.0 / 1.1) * cb.scale) * pf_scale;
    const float drop_d = static_cast<float>(32.0 * cb.scale) * pf_scale;
    const float tiny_d = static_cast<float>(16.0 * cb.scale) * pf_scale;
    const float banana_d = static_cast<float>(76.8 * cb.scale) * pf_scale;
    const float catcher_w = static_cast<float>(cb.catch_width / kAllowedCatchRange) * pf_scale;
    const float catcher_h = catcher_w * 0.82f;
    const float catcher_screen_y = to_screen_y(kCatcherY);

    std::vector<double> obj_times(cb.objects.size());
    for (size_t i = 0; i < cb.objects.size(); ++i) obj_times[i] = cb.objects[i].start_time;

    const double rate = rep.rate_multiplier();
    const int total_frames = std::max(1, static_cast<int>(std::llround(total_video_sec * cfg.fps)));

    auto draw_playfield = [&](double map_time_ms) {
        sess.push_rect(pf_x0 - 2 * hud_scale, 0, pf_w + 4 * hud_scale, H, 0.04f, 0.05f, 0.07f, 0.42f);
        sess.push_rect(pf_x0 - 2 * hud_scale, 0, 2 * hud_scale, H, 1, 1, 1, 0.14f);
        sess.push_rect(pf_x0 + pf_w, 0, 2 * hud_scale, H, 1, 1, 1, 0.14f);

        StateSnapshot st = sim.state_at(map_time_ms);
        double cx = 0.0;
        bool dashing = false;
        int facing = 1;
        sim.catcher_state_at(map_time_ms, cx, dashing, facing);
        float catcher_sx = to_screen_x(cx);

        if (dashing || st.hyper_active) {
            float tr = st.hyper_active ? 1.0f : 0.55f;
            float tg = st.hyper_active ? 0.25f : 0.85f;
            float tb_c = st.hyper_active ? 0.25f : 1.0f;
            for (int k = 1; k <= 5; ++k) {
                double px = 0.0;
                bool pd = false;
                int pf_dir = 1;
                sim.catcher_state_at(map_time_ms - k * 18.0, px, pd, pf_dir);
                float psx = to_screen_x(px);
                float a = static_cast<float>(0.32 - k * 0.055);
                sess.push(psx - catcher_w * 0.5f, catcher_screen_y - 10 * pf_scale, catcher_w, catcher_h, catcher_uv, tr, tg, tb_c, a);
            }
        }

        float cr = 1.0f, cg = 1.0f, cb_c = 1.0f;
        if (st.hyper_active) {
            cr = 1.0f; cg = 0.36f; cb_c = 0.36f;
            sess.push(catcher_sx - catcher_w * 0.75f, catcher_screen_y - catcher_h * 0.25f, catcher_w * 1.5f, catcher_h * 1.2f, glow_uv, 1, 0.2f, 0.2f, 0.35f);
        }
        sess.push(catcher_sx - catcher_w * 0.5f, catcher_screen_y - 10 * pf_scale, catcher_w, catcher_h, catcher_uv, cr, cg, cb_c, 1.0f);

        float plate_fruit_d = fruit_d * 0.5f;
        for (const auto& pf : sim.plate_fruits) {
            if (pf.catch_time > map_time_ms || pf.clear_time <= map_time_ms) continue;
            float fx = catcher_sx + static_cast<float>(pf.off_x) * pf_scale;
            float fy = catcher_screen_y - static_cast<float>(pf.stack_y) * pf_scale * 0.6f - plate_fruit_d * 0.42f;
            sess.push(fx - plate_fruit_d * 0.5f, fy - plate_fruit_d * 0.5f, plate_fruit_d, plate_fruit_d, fruit_uvs[pf.fruit_visual % 4], 1, 1, 1, 0.95f);
        }

        auto lo_it = std::lower_bound(obj_times.begin(), obj_times.end(), map_time_ms - 140.0);
        auto hi_it = std::upper_bound(obj_times.begin(), obj_times.end(), map_time_ms + cb.time_preempt + 50.0);
        size_t lo = static_cast<size_t>(lo_it - obj_times.begin());
        size_t hi = static_cast<size_t>(hi_it - obj_times.begin());
        for (size_t i = lo; i < hi; ++i) {
            const auto& o = cb.objects[i];
            const auto& res = sim.results[i];
            if (res.judged && res.caught && map_time_ms >= res.catch_time) continue;
            double prog = 1.0 - (o.start_time - map_time_ms) / cb.time_preempt;
            if (prog < -0.05 || prog > 1.35) continue;
            double oy = kSpawnY + prog * (kCatcherY - kSpawnY);
            float sx = to_screen_x(o.effective_x);
            float sy = to_screen_y(oy);
            float alpha = prog > 1.0 ? static_cast<float>(std::max(0.0, 1.0 - (prog - 1.0) / 0.35)) : 1.0f;

            float d = fruit_d;
            UVRect uv = fruit_uvs[0];
            if (o.kind == ObjectKind::Fruit) { d = fruit_d; uv = fruit_uvs[o.fruit_visual % 4]; }
            else if (o.kind == ObjectKind::Droplet) { d = drop_d; uv = drop_uv; }
            else if (o.kind == ObjectKind::TinyDroplet) { d = tiny_d; uv = drop_uv; }
            else if (o.kind == ObjectKind::Banana) { d = banana_d; uv = banana_uv; }

            if (o.hyper_dash) {
                float hd = d * 1.48f;
                sess.push(sx - hd * 0.5f, sy - hd * 0.5f, hd, hd, glow_uv, 1.0f, 0.16f, 0.16f, 0.85f * alpha);
            }
            sess.push(sx - d * 0.5f, sy - d * 0.5f, d, d, uv, 1, 1, 1, alpha);
        }
    };

    auto draw_hud = [&](double map_time_ms, double video_sec) {
        StateSnapshot st = sim.state_at(map_time_ms);
        double cx = 0.0;
        bool dashing = false;
        int facing = 1;
        sim.catcher_state_at(map_time_ms, cx, dashing, facing);
        float catcher_sx = to_screen_x(cx);

        sess.push(24 * hud_scale, 18 * hud_scale, header_img.width * hud_scale * 0.85f, header_img.height * hud_scale * 0.85f, header_uv, 1, 1, 1, 0.95f);

        if (cfg.show_score_acc) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%07d", st.score);
            sess.push_text(buf, W - 28 * hud_scale, 20 * hud_scale, 0.95f * hud_scale, true, 1, 1, 1, 0.98f);
            std::snprintf(buf, sizeof(buf), "%.2f%%", st.accuracy);
            sess.push_text(buf, W - 28 * hud_scale, 76 * hud_scale, 0.60f * hud_scale, true, 0.68f, 0.92f, 1.0f, 0.95f);
            sess.push_text("CATCH LAZER", W - 28 * hud_scale, 114 * hud_scale, 0.34f * hud_scale, true, 0.52f, 0.94f, 0.68f, 0.90f);
        }

        if (st.combo > 0) {
            std::string c_str = std::to_string(st.combo) + "x";
            float c_sc = 0.72f * hud_scale;
            float cw = sess.measure_text(c_str, c_sc);
            sess.push_text(c_str, catcher_sx - cw * 0.5f, catcher_screen_y - 95 * pf_scale, c_sc, false, 1, 1, 1, 0.92f);
        }

        if (cfg.show_hp_bar) {
            float hp_w = pf_w * 0.55f;
            float hp_h = 10 * hud_scale;
            float hp_x = (W - hp_w) * 0.5f;
            float hp_y = 22 * hud_scale;
            sess.push_rect(hp_x, hp_y, hp_w, hp_h, 0.14f, 0.16f, 0.20f, 0.82f);
            sess.push_rect(hp_x, hp_y, hp_w * static_cast<float>(st.hp), hp_h, 0.42f, 0.92f, 0.64f, 0.95f);
        }

        if (cfg.show_judgement_counter) {
            float jx = W - 260 * hud_scale;
            float jy = H - 185 * hud_scale;
            sess.push_rect(jx - 16 * hud_scale, jy - 12 * hud_scale, 250 * hud_scale, 165 * hud_scale, 0.08f, 0.09f, 0.12f, 0.78f);
            float row_s = 0.40f * hud_scale;
            sess.push_text("FRUIT", jx, jy, row_s, false, 0.55f, 0.95f, 0.52f, 0.95f);
            sess.push_text(std::to_string(st.fruits), W - 34 * hud_scale, jy, row_s, true, 1, 1, 1, 0.95f);
            sess.push_text("DROP", jx, jy + 34 * hud_scale, row_s, false, 0.45f, 0.85f, 1.0f, 0.95f);
            sess.push_text(std::to_string(st.droplets), W - 34 * hud_scale, jy + 34 * hud_scale, row_s, true, 1, 1, 1, 0.95f);
            sess.push_text("TINY", jx, jy + 68 * hud_scale, row_s, false, 0.82f, 0.86f, 0.96f, 0.95f);
            sess.push_text(std::to_string(st.tiny_drops), W - 34 * hud_scale, jy + 68 * hud_scale, row_s, true, 1, 1, 1, 0.95f);
            sess.push_text("MISS", jx, jy + 102 * hud_scale, row_s, false, 0.95f, 0.28f, 0.28f, 0.95f);
            sess.push_text(std::to_string(st.miss), W - 34 * hud_scale, jy + 102 * hud_scale, row_s, true, 1, 1, 1, 0.95f);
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

} // namespace catch_mode
} // namespace mc
