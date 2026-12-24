#pragma once

#include "beatmap.hpp"
#include "difficulty.hpp"
#include "osuapi.hpp"
#include "replay.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace mc {

struct RGBAImage {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels; // RGBA8
};

struct ColorRGBA {
    uint8_t r = 255, g = 255, b = 255, a = 255;
};

struct ManiaLayout {
    int keys = 4;
    double hit_position = 402.0;
    double light_position = 413.0;
    double score_position = 300.0;
    double combo_position = 111.0;
    double column_line_width = 2.0;
    bool keys_under_notes = true;
    bool judgement_line = true;
    double barline_height = 1.2;
    double width_for_note_height_scale = 0.0;
    ColorRGBA colour_barline{255, 255, 255, 90};
    std::vector<double> column_widths;
    std::vector<double> column_spacing;
    std::vector<ColorRGBA> column_colors;
};

struct SkinTextures {
    ManiaLayout layout;
    std::vector<RGBAImage> key_up;
    std::vector<RGBAImage> key_down;
    std::vector<double> key_up_logical_h;
    std::vector<double> key_down_logical_h;
    std::vector<RGBAImage> note_normal;
    std::vector<RGBAImage> note_head;
    std::vector<RGBAImage> note_body;
    std::vector<RGBAImage> note_tail;
    std::vector<bool> body_has_top_cap;
    std::map<std::string, RGBAImage> judgements;
    RGBAImage lighting;
    bool has_lighting = false;
    RGBAImage stage_left;
    bool has_stage_left = false;
    RGBAImage stage_right;
    bool has_stage_right = false;
    RGBAImage stage_hint;
    bool has_stage_hint = false;
    RGBAImage stage_light;
    bool has_stage_light = false;
};

struct UVRect {
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    float aspect = 1.0f;
};

class TextureAtlas {
public:
    int width = 4096;
    int height = 4096;
    std::vector<uint8_t> pixels;
    std::map<std::string, UVRect> entries;

    explicit TextureAtlas(int w = 4096, int h = 4096);
    UVRect add(const std::string& name, const RGBAImage& img, bool pad = false);
};

struct GlyphInfo {
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    float advance = 16.0f;
    float width = 16.0f;
};

struct GlyphAtlas {
    RGBAImage image;
    std::map<char, GlyphInfo> glyphs;
    int line_height = 80;
};

SkinTextures load_skin(const std::string& skin_path, int key_count);
RGBAImage load_background(const Beatmap& bm, int width, int height, double bg_dim);
RGBAImage render_intro_card(const ResolvedMetadata& meta, const PlayerProfile& prof = PlayerProfile{});
RGBAImage render_ending_card(const ResolvedMetadata& meta, const Replay& rep);
RGBAImage render_progress_ring_disc(int size = 128);
RGBAImage render_top_left_header(const ResolvedMetadata& meta);
RGBAImage render_player_tag(const std::string& player_name);
RGBAImage render_compare_avatar(const std::string& name, const std::vector<uint8_t>& avatar_bytes = {}, int size = 84);
RGBAImage render_compare_player_tag(const PlayerProfile& prof, const std::string& fallback_name, int w, int h, bool align_right);
RGBAImage render_compare_label(const std::string& txt, int w, int h, float font_size, ColorRGBA col, int align);
RGBAImage render_compare_trapezoid(const ResolvedMetadata& meta);
RGBAImage render_compare_meta_table(const Beatmap& bm, const ResolvedMetadata& meta);
RGBAImage render_mavier_emblem(int size = 112);
void render_fastgraph_sprites(const std::vector<double>& strains, int w, int h, ColorRGBA accent, RGBAImage& out_played, RGBAImage& out_unplayed);
GlyphAtlas build_hud_glyph_atlas(int font_size = 56);
void intro_animation_state(double video_sec, double duration, bool& visible, double& slide_norm, double& alpha);
void ending_animation_state(double video_sec, double start_sec, double duration, bool& visible, double& dim_alpha, double& card_alpha, double& slide_y, double& scale);

} // namespace mc
