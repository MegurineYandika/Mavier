#include "dual_ending.hpp"

#include <windows.h>
#include <gdiplus.h>
#include <objidl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;

namespace mc {

namespace {

constexpr int DE_W = 1920;
constexpr int DE_H = 1080;

void de_ensure_gdiplus() {
    static struct Init {
        ULONG_PTR tok = 0;
        Init() {
            Gdiplus::GdiplusStartupInput in;
            Gdiplus::GdiplusStartup(&tok, &in, nullptr);
        }
        ~Init() {
            if (tok) Gdiplus::GdiplusShutdown(tok);
        }
    } init;
}

std::wstring w_utf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

Gdiplus::Color gp_col(ColorRGBA c, uint8_t a_override = 255, bool use_override = false) {
    return Gdiplus::Color(use_override ? a_override : c.a, c.r, c.g, c.b);
}

Gdiplus::Color gp(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return Gdiplus::Color(a, r, g, b);
}

std::unique_ptr<Gdiplus::Bitmap> bitmap_from_bytes(const std::vector<uint8_t>& bytes) {
    if (bytes.empty()) return nullptr;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    if (!hMem) return nullptr;
    void* p = GlobalLock(hMem);
    std::memcpy(p, bytes.data(), bytes.size());
    GlobalUnlock(hMem);
    IStream* strm = nullptr;
    if (CreateStreamOnHGlobal(hMem, TRUE, &strm) != S_OK) {
        GlobalFree(hMem);
        return nullptr;
    }
    auto bmp = std::make_unique<Gdiplus::Bitmap>(strm);
    strm->Release();
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;
    return bmp;
}

std::unique_ptr<Gdiplus::Bitmap> bitmap_from_file(const std::string& path) {
    if (path.empty()) return nullptr;
    std::error_code ec;
    if (!fs::exists(fs::u8path(path), ec)) return nullptr;
    auto bmp = std::make_unique<Gdiplus::Bitmap>(w_utf8(path).c_str());
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return nullptr;
    return bmp;
}

void add_rounded_rect_path(Gdiplus::GraphicsPath& path, float x, float y, float w, float h, float r) {
    r = std::min(r, std::min(w, h) * 0.5f);
    if (r <= 0.5f) {
        path.AddRectangle(Gdiplus::RectF(x, y, w, h));
        return;
    }
    float d = r * 2.0f;
    path.AddArc(x, y, d, d, 180.0f, 90.0f);
    path.AddArc(x + w - d, y, d, d, 270.0f, 90.0f);
    path.AddArc(x + w - d, y + h - d, d, d, 0.0f, 90.0f);
    path.AddArc(x, y + h - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
}

void draw_round_box(
    Gdiplus::Graphics& g,
    float x0, float y0, float x1, float y1, float r,
    Gdiplus::Color fill, Gdiplus::Color border = Gdiplus::Color(0, 0, 0, 0), float bw = 0.0f
) {
    float w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) return;
    Gdiplus::GraphicsPath path;
    add_rounded_rect_path(path, x0, y0, w, h, r);
    if (fill.GetA() > 0) {
        Gdiplus::SolidBrush br(fill);
        g.FillPath(&br, &path);
    }
    if (bw > 0.0f && border.GetA() > 0) {
        Gdiplus::Pen pen(border, bw);
        g.DrawPath(&pen, &path);
    }
}

void draw_glow(Gdiplus::Graphics& g, float cx, float cy, float r, Gdiplus::Color c) {
    Gdiplus::GraphicsPath p;
    p.AddEllipse(cx - r, cy - r, r * 2.0f, r * 2.0f);
    Gdiplus::PathGradientBrush pgb(&p);
    pgb.SetCenterColor(c);
    Gdiplus::Color edge(0, c.GetR(), c.GetG(), c.GetB());
    int cnt = 1;
    pgb.SetSurroundColors(&edge, &cnt);
    g.FillPath(&pgb, &p);
}

void draw_text_l(Gdiplus::Graphics& g, const std::string& txt, float x, float y, float sz, bool bold, Gdiplus::Color col) {
    if (txt.empty()) return;
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f(&ff, sz, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush br(col);
    g.DrawString(w_utf8(txt).c_str(), -1, &f, Gdiplus::PointF(x, y), &br);
}

void draw_text_c(Gdiplus::Graphics& g, const std::string& txt, float cx, float cy, float sz, bool bold, Gdiplus::Color col) {
    if (txt.empty()) return;
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f(&ff, sz, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush br(col);
    g.DrawString(w_utf8(txt).c_str(), -1, &f, Gdiplus::RectF(cx - 560, cy - sz, 1120, sz * 2.0f), &sf, &br);
}

void draw_text_r(Gdiplus::Graphics& g, const std::string& txt, float rx, float y, float sz, bool bold, Gdiplus::Color col) {
    if (txt.empty()) return;
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f(&ff, sz, bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentFar);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush br(col);
    g.DrawString(w_utf8(txt).c_str(), -1, &f, Gdiplus::RectF(rx - 900, y, 900, sz * 1.6f), &sf, &br);
}

void draw_avatar(Gdiplus::Graphics& g, const PlayerProfile& prof, const std::string& initials, float cx, float cy, float r, Gdiplus::Color ring_col, float rw = 3.5f) {
    auto bmp = bitmap_from_bytes(prof.avatar_bytes);
    Gdiplus::GraphicsPath clip;
    clip.AddEllipse(cx - r, cy - r, r * 2, r * 2);
    auto st = g.Save();
    g.SetClip(&clip);
    if (bmp) {
        int bw = static_cast<int>(bmp->GetWidth()), bh = static_cast<int>(bmp->GetHeight());
        int side = std::min(bw, bh);
        int ox = (bw - side) / 2, oy = (bh - side) / 2;
        g.DrawImage(bmp.get(), Gdiplus::RectF(cx - r, cy - r, r * 2, r * 2), static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(side), static_cast<float>(side), Gdiplus::UnitPixel);
    } else {
        Gdiplus::SolidBrush bg(gp(24, 30, 48, 255));
        g.FillEllipse(&bg, cx - r, cy - r, r * 2, r * 2);
        draw_text_c(g, initials, cx, cy, r * 0.72f, true, gp(248, 250, 255, 255));
    }
    g.Restore(st);
    Gdiplus::Pen pen(ring_col, rw);
    g.DrawEllipse(&pen, cx - r, cy - r, r * 2, r * 2);
}

void draw_flag(Gdiplus::Graphics& g, const PlayerProfile& prof, float x, float y, float w = 32.0f, float h = 20.0f) {
    auto bmp = bitmap_from_bytes(prof.flag_bytes);
    if (!bmp) return;
    Gdiplus::GraphicsPath p;
    add_rounded_rect_path(p, x, y, w, h, 4.0f);
    auto st = g.Save();
    g.SetClip(&p);
    g.DrawImage(bmp.get(), Gdiplus::RectF(x, y, w, h));
    g.Restore(st);
    Gdiplus::Pen pen(gp(255, 255, 255, 70), 1.0f);
    g.DrawPath(&pen, &p);
}

void draw_grade_ring(Gdiplus::Graphics& g, float cx, float cy, float r, float w, const std::string& grade, double acc, ColorRGBA gcol) {
    Gdiplus::Pen trk(gp(45, 55, 82, 215), w);
    g.DrawEllipse(&trk, cx - r, cy - r, r * 2, r * 2);
    Gdiplus::Pen fg(gp_col(gcol), w);
    fg.SetStartCap(Gdiplus::LineCapRound);
    fg.SetEndCap(Gdiplus::LineCapRound);
    g.DrawArc(&fg, cx - r, cy - r, r * 2, r * 2, -90.0f, static_cast<float>(std::clamp(acc / 100.0, 0.0, 1.0) * 360.0));
    draw_text_c(g, grade, cx, cy, r * 0.90f, true, gp_col(gcol));
}

void draw_cover_crop(Gdiplus::Graphics& g, Gdiplus::Bitmap* cover, float x, float y, float w, float h, float rad, bool square_crop) {
    Gdiplus::GraphicsPath p;
    add_rounded_rect_path(p, x, y, w, h, rad);
    if (!cover) {
        Gdiplus::SolidBrush br(gp(22, 28, 44, 255));
        g.FillPath(&br, &p);
        return;
    }
    float sw = static_cast<float>(cover->GetWidth()), sh = static_cast<float>(cover->GetHeight());
    float sx = 0, sy = 0, scw = sw, sch = sh;
    if (square_crop) {
        float side = std::min(sw, sh);
        sx = (sw - side) * 0.5f;
        sy = (sh - side) * 0.5f;
        scw = sch = side;
    } else {
        float t_asp = w / std::max(1.0f, h);
        float s_asp = sw / std::max(1.0f, sh);
        if (s_asp > t_asp) {
            scw = sh * t_asp;
            sx = (sw - scw) * 0.5f;
        } else {
            sch = sw / t_asp;
            sy = (sh - sch) * 0.5f;
        }
    }
    auto st = g.Save();
    g.SetClip(&p);
    g.DrawImage(cover, Gdiplus::RectF(x, y, w, h), sx, sy, scw, sch, Gdiplus::UnitPixel);
    g.Restore(st);
}

void draw_strain_area(Gdiplus::Graphics& g, const std::vector<double>& strains, float gx0, float gx1, float gy0, float gy1, Gdiplus::Color fill, Gdiplus::Color line) {
    std::vector<double> d = strains;
    if (d.size() < 2) {
        d.resize(64);
        for (size_t i = 0; i < d.size(); ++i) d[i] = 0.5 + 0.35 * std::sin(i * 0.4);
    }
    double mx = 1e-4;
    for (double v : d) mx = std::max(mx, v);
    std::vector<Gdiplus::PointF> pts;
    pts.reserve(d.size() + 2);
    pts.push_back(Gdiplus::PointF(gx0, gy1));
    for (size_t i = 0; i < d.size(); ++i) {
        float px = gx0 + (static_cast<float>(i) / (d.size() - 1)) * (gx1 - gx0);
        float py = gy1 - static_cast<float>(d[i] / mx) * (gy1 - gy0);
        pts.push_back(Gdiplus::PointF(px, py));
    }
    pts.push_back(Gdiplus::PointF(gx1, gy1));
    Gdiplus::SolidBrush fbr(fill);
    g.FillPolygon(&fbr, pts.data(), static_cast<int>(pts.size()));
    Gdiplus::Pen lpen(line, 2.4f);
    g.DrawLines(&lpen, pts.data() + 1, static_cast<int>(d.size()));
}

const Gdiplus::Color C_EMERALD = gp(74, 234, 178, 255);
const Gdiplus::Color C_CYAN    = gp(56, 210, 255, 255);
const Gdiplus::Color C_AMBER   = gp(255, 198, 68, 255);
const Gdiplus::Color C_CORAL   = gp(255, 99, 132, 255);
const Gdiplus::Color C_VIOLET  = gp(167, 139, 250, 255);
const Gdiplus::Color C_SLATE   = gp(148, 163, 184, 255);
const Gdiplus::Color C_WHITE   = gp(248, 250, 255, 255);

const std::array<const char*, 6> J_LBL = {"MA", "PR", "GR", "GD", "BD", "MS"};
const std::array<Gdiplus::Color, 6> J_COL = {
    gp(96, 232, 255), gp(255, 216, 77), gp(82, 232, 134),
    gp(96, 165, 250), gp(196, 132, 255), gp(251, 86, 106)
};

std::string fmt_rank(const PlayerEndStats& p) {
    if (p.profile.global_rank > 0 && !p.profile.country_code.empty()) {
        if (p.profile.country_rank > 0) {
            return "#" + format_with_commas(p.profile.global_rank) + " GLB  •  " + p.profile.country_code + " #" + format_with_commas(p.profile.country_rank);
        }
        return "#" + format_with_commas(p.profile.global_rank) + " GLB  •  " + p.profile.country_code;
    }
    if (p.profile.global_rank > 0) return "#" + format_with_commas(p.profile.global_rank) + " Global";
    return p.date;
}

std::string rank_upset_text(const DualEndingData& d, bool p1_win) {
    const auto& w = p1_win ? d.p1 : d.p2;
    const auto& l = p1_win ? d.p2 : d.p1;
    if (w.profile.global_rank > 0 && l.profile.global_rank > 0 && w.profile.global_rank > l.profile.global_rank) {
        return "RANK UPSET!  #" + format_with_commas(w.profile.global_rank) + " defeats #" + format_with_commas(l.profile.global_rank);
    }
    return "";
}

void draw_design_tag(Gdiplus::Graphics& g, const std::string& t) {
    draw_round_box(g, 24, DE_H - 46, 610, DE_H - 14, 8, gp(8, 12, 22, 215), gp(110, 231, 183, 130), 1.0f);
    draw_text_l(g, t, 38, DE_H - 40, 15, true, C_EMERALD);
}

// ==============================================================================
// Design Implementations N1..N12
// ==============================================================================
void draw_n1(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    { Gdiplus::SolidBrush tb(gp(10, 13, 22, 205)); g.FillRectangle(&tb, 0, 0, DE_W, 108); }
    draw_avatar(g, d.p1.profile, d.p1.initials, 64, 54, 38, C_EMERALD, 3.0f);
    draw_flag(g, d.p1.profile, 118, 22, 32, 20);
    draw_text_l(g, d.p1.name, d.p1.profile.flag_bytes.empty() ? 118.0f : 158.0f, 16, 28, true, C_WHITE);
    draw_text_l(g, fmt_rank(d.p1), 118, 56, 15, true, C_CYAN);

    draw_avatar(g, d.p2.profile, d.p2.initials, DE_W - 64, 54, 38, C_WHITE, 3.0f);
    draw_flag(g, d.p2.profile, DE_W - 150, 22, 32, 20);
    draw_text_r(g, d.p2.name, d.p2.profile.flag_bytes.empty() ? static_cast<float>(DE_W - 118) : static_cast<float>(DE_W - 158), 16, 28, true, C_WHITE);
    draw_text_r(g, fmt_rank(d.p2), static_cast<float>(DE_W - 118), 56, 15, true, C_CYAN);

    {
        Gdiplus::PointF tp[4] = {{670, 6}, {1250, 6}, {1218, 102}, {702, 102}};
        Gdiplus::SolidBrush tbr(gp(12, 16, 26, 238));
        g.FillPolygon(&tbr, tp, 4);
    }
    draw_text_c(g, "FINAL RESULTS  •  " + d.map_title, DE_W * 0.5f, 34, 20, true, C_WHITE);
    char msub[128];
    std::snprintf(msub, sizeof(msub), "[%s]  •  ★ %.2f  •  %dK", d.map_version.c_str(), d.sr, d.keys);
    draw_text_c(g, msub, DE_W * 0.5f, 72, 16, false, gp(185, 205, 235, 240));

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 70.0f : 1010.0f, x1 = x0 + 840.0f;
        draw_round_box(g, x0, 146, x1, 932, 18, gp(14, 18, 30, 225), win ? C_EMERALD : gp(100, 116, 145, 160), win ? 2.0f : 1.0f);
        if (win) {
            draw_round_box(g, x0 + 28, 164, x0 + 210, 198, 8, gp(16, 185, 129, 55), C_EMERALD, 1.0f);
            draw_text_c(g, "WINNER  +" + format_with_commas(sdiff), x0 + 119, 181, 13, true, C_EMERALD);
        } else {
            draw_round_box(g, x0 + 28, 164, x0 + 170, 198, 8, gp(51, 65, 85, 90), C_SLATE, 1.0f);
            draw_text_c(g, "-" + format_with_commas(sdiff), x0 + 99, 181, 14, true, C_CORAL);
        }
        draw_text_r(g, p.date, x1 - 28, 170, 15, false, C_SLATE);
        draw_grade_ring(g, x0 + 140, 315, 76, 12, p.grade, p.acc, p.grade_col);
        draw_text_l(g, format_with_commas(p.score), x0 + 250, 240, 60, true, C_WHITE);
        char accb[32], combob[64];
        std::snprintf(accb, sizeof(accb), "%.2f%%", p.acc);
        std::snprintf(combob, sizeof(combob), "%dx  •  %dpp", p.max_combo, p.pp);
        draw_text_l(g, accb, x0 + 254, 322, 34, true, win ? C_EMERALD : gp(210, 225, 245));
        draw_text_l(g, combob, x0 + 420, 330, 24, true, gp(255, 218, 110));

        { Gdiplus::Pen lp(gp(255, 255, 255, 35), 2.0f); g.DrawLine(&lp, x0 + 32, 428.0f, x1 - 32, 428.0f); }
        for (int ji = 0; ji < 6; ++ji) {
            float ry = 456.0f + ji * 68.0f;
            draw_round_box(g, x0 + 42, ry + 8, x0 + 48, ry + 44, 3, J_COL[ji]);
            draw_text_l(g, J_LBL[ji], x0 + 68, ry + 8, 24, true, J_COL[ji]);
            draw_text_r(g, format_with_commas(p.counts[ji]), x0 + 380, ry + 6, 28, true, C_WHITE);
        }
        float rx0 = x0 + 440;
        char urb[32], rtb[32], ppb[32];
        std::snprintf(rtb, sizeof(rtb), "%.2f", p.ratio);
        std::snprintf(urb, sizeof(urb), "%.2f UR", p.ur);
        std::snprintf(ppb, sizeof(ppb), "%d pp", p.pp);
        struct { const char* l; std::string v; Gdiplus::Color c; } ext[5] = {
            {"EARLY", std::to_string(p.early), gp(97, 166, 250)},
            {"LATE", std::to_string(p.late), gp(250, 145, 61)},
            {"RATIO (MA:PA)", rtb, C_EMERALD},
            {"UNSTABLE RATE", urb, gp(220, 230, 248)},
            {"PERFORMANCE", ppb, C_EMERALD},
        };
        for (int ei = 0; ei < 5; ++ei) {
            float ry = 456.0f + ei * 78.0f;
            draw_round_box(g, rx0, ry, x1 - 36, ry + 62, 10, gp(22, 28, 44, 210), gp(55, 68, 98, 120), 1.0f);
            draw_text_l(g, ext[ei].l, rx0 + 18, ry + 18, 15, true, C_SLATE);
            draw_text_r(g, ext[ei].v, x1 - 54, ry + 12, 24, true, ext[ei].c);
        }
    }
    { Gdiplus::SolidBrush bb(gp(10, 13, 22, 222)); g.FillRectangle(&bb, 0, 960, DE_W, DE_H - 960); }
    {
        Gdiplus::SolidBrush eb(gp(16, 22, 34, 255));
        Gdiplus::Pen ep(gp(240, 245, 255, 255), 3.0f);
        g.FillEllipse(&eb, DE_W * 0.5f - 48, 966.0f, 96.0f, 96.0f);
        g.DrawEllipse(&ep, DE_W * 0.5f - 48, 966.0f, 96.0f, 96.0f);
        draw_text_c(g, "Mavier", DE_W * 0.5f, 1014, 18, true, C_WHITE);
    }
    draw_design_tag(g, "N1 — Zseiki Arena Dual Cards");
}

void draw_n2(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    double adiff = std::abs(d.p1.acc - d.p2.acc);
    draw_round_box(g, 380, 28, DE_W - 380, 114, 20, gp(14, 18, 30, 228), gp(75, 110, 165, 150), 1.0f);
    draw_text_c(g, d.map_artist + " - " + d.map_title, DE_W * 0.5f, 56, 24, true, C_WHITE);
    char msub[196];
    std::snprintf(msub, sizeof(msub), "[%s]  •  Mapped by %s  •  ★ %.2f  •  %s", d.map_version.c_str(), d.map_creator.c_str(), d.sr, d.score_mode.c_str());
    draw_text_c(g, msub, DE_W * 0.5f, 90, 15, false, C_CYAN);

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 86.0f : 1076.0f, x1 = x0 + 758.0f;
        Gdiplus::Color ac = win ? C_EMERALD : gp(160, 174, 200);
        draw_round_box(g, x0, 156, x1, 996, 24, gp(16, 20, 34, 232), ac, 2.0f);
        draw_round_box(g, x0 + 2, 156, x1 - 2, 165, 6, ac);
        draw_avatar(g, p.profile, p.initials, x0 + 78, 226, 36, ac, 3.0f);
        draw_flag(g, p.profile, x0 + 130, 198, 28, 18);
        draw_text_l(g, p.name, p.profile.flag_bytes.empty() ? x0 + 130 : x0 + 166, 192, 26, true, C_WHITE);
        draw_text_l(g, fmt_rank(p), x0 + 130, 228, 14, false, C_CYAN);
        if (win) {
            draw_round_box(g, x1 - 148, 200, x1 - 32, 234, 10, gp(16, 185, 129, 200), C_EMERALD, 1.0f);
            draw_text_c(g, "WINNER", x1 - 90, 217, 14, true, gp(8, 18, 14));
        }
        draw_grade_ring(g, x0 + 379, 342, 82, 12, p.grade, p.acc, p.grade_col);
        draw_text_c(g, format_with_commas(p.score), x0 + 379, 482, 54, true, C_WHITE);

        draw_round_box(g, x0 + 34, 546, x1 - 34, 642, 14, gp(26, 32, 50, 225), gp(70, 86, 120, 120), 1.0f);
        char accb[32], cb[32], pb[32];
        std::snprintf(accb, sizeof(accb), "%.2f%%", p.acc);
        std::snprintf(cb, sizeof(cb), "%dx", p.max_combo);
        std::snprintf(pb, sizeof(pb), "%dpp", p.pp);
        struct { const char* l; const char* v; Gdiplus::Color c; } top3[3] = {
            {"ACCURACY", accb, C_CYAN}, {"MAX COMBO", cb, C_AMBER}, {"PERFORMANCE", pb, C_EMERALD}
        };
        float cw = (x1 - x0 - 68.0f) / 3.0f;
        for (int i = 0; i < 3; ++i) {
            float cx = x0 + 34 + (i + 0.5f) * cw;
            draw_text_c(g, top3[i].l, cx, 574, 13, true, C_SLATE);
            draw_text_c(g, top3[i].v, cx, 610, 25, true, top3[i].c);
        }
        float cell_w = (x1 - x0 - 68.0f - 24.0f) / 3.0f;
        for (int ji = 0; ji < 6; ++ji) {
            int r = ji / 3, c = ji % 3;
            float bx0 = x0 + 34 + c * (cell_w + 12), by0 = 664 + r * 106.0f;
            Gdiplus::Color jc = J_COL[ji];
            draw_round_box(g, bx0, by0, bx0 + cell_w, by0 + 92, 12, gp(24, 30, 46, 220), gp(jc.GetR(), jc.GetG(), jc.GetB(), 110), 1.0f);
            draw_round_box(g, bx0 + 16, by0 + 10, bx0 + cell_w - 16, by0 + 14, 2, jc);
            draw_text_c(g, J_LBL[ji], bx0 + cell_w * 0.5f, by0 + 34, 14, true, jc);
            draw_text_c(g, format_with_commas(p.counts[ji]), bx0 + cell_w * 0.5f, by0 + 64, 26, true, C_WHITE);
        }
        char fb[128];
        std::snprintf(fb, sizeof(fb), "RATIO %.2f   •   EARLY %d / LATE %d   •   %.2f UR", p.ratio, p.early, p.late, p.ur);
        draw_text_c(g, fb, x0 + 379, 926, 17, true, C_SLATE);
    }
    draw_round_box(g, DE_W * 0.5f - 88, 412, DE_W * 0.5f + 88, 560, 18, gp(16, 22, 36, 240), C_EMERALD, 2.0f);
    draw_text_c(g, "VS", DE_W * 0.5f, 456, 26, true, C_WHITE);
    draw_text_c(g, "+" + format_with_commas(sdiff), DE_W * 0.5f, 496, 20, true, C_EMERALD);
    char adb[32]; std::snprintf(adb, sizeof(adb), "+%.2f%% acc", adiff);
    draw_text_c(g, adb, DE_W * 0.5f, 526, 14, false, C_SLATE);
    draw_design_tag(g, "N2 — osu!lazer Split Glass Cards");
}

void draw_n3(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    draw_text_c(g, d.map_artist + " - " + d.map_title + " - [" + d.map_version + "]", DE_W * 0.5f, 44, 26, true, C_WHITE);
    char msb[128];
    std::snprintf(msb, sizeof(msb), "★ %.2f  •  %dK  •  BPM %d  •  %s  •  %s", d.sr, d.keys, d.bpm, d.length_str.c_str(), d.score_mode.c_str());
    draw_text_c(g, msb, DE_W * 0.5f, 80, 15, false, C_SLATE);

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 96.0f : 1044.0f, x1 = x0 + 780.0f;
        Gdiplus::Color bd = win ? C_EMERALD : gp(95, 110, 140, 160);
        draw_round_box(g, x0, 118, x1, 272, 18, gp(14, 18, 30, 232), bd, 2.0f);
        char sb[96], rb[128];
        std::snprintf(sb, sizeof(sb), "%s  •  %.2f%%", format_with_commas(p.score).c_str(), p.acc);
        std::snprintf(rb, sizeof(rb), "%s  •  %dpp  •  %dx", fmt_rank(p).c_str(), p.pp, p.max_combo);
        if (side == 0) {
            draw_avatar(g, p.profile, p.initials, x0 + 72, 195, 48, bd);
            draw_flag(g, p.profile, x0 + 142, 140, 28, 18);
            draw_text_l(g, p.name, x0 + 178, 134, 28, true, C_WHITE);
            draw_text_l(g, sb, x0 + 142, 178, 24, true, C_EMERALD);
            draw_text_l(g, rb, x0 + 142, 216, 15, true, C_AMBER);
            draw_grade_ring(g, x1 - 82, 195, 46, 9, p.grade, p.acc, p.grade_col);
        } else {
            draw_avatar(g, p.profile, p.initials, x1 - 72, 195, 48, bd);
            draw_flag(g, p.profile, x1 - 170, 140, 28, 18);
            draw_text_r(g, p.name, x1 - 178, 134, 28, true, C_WHITE);
            draw_text_r(g, sb, x1 - 142, 178, 24, true, C_SLATE);
            draw_text_r(g, rb, x1 - 142, 216, 15, true, C_SLATE);
            draw_grade_ring(g, x0 + 82, 195, 46, 9, p.grade, p.acc, p.grade_col);
        }
    }
    draw_text_c(g, "VS", DE_W * 0.5f, 195, 28, true, C_EMERALD);
    draw_round_box(g, 140, 304, DE_W - 140, 996, 22, gp(12, 16, 28, 232), gp(70, 88, 125, 130), 1.0f);

    auto fmt_pct = [](double v) { char b[32]; std::snprintf(b, sizeof(b), "%.2f%%", v); return std::string(b); };
    auto fmt_rt = [](double v) { char b[32]; std::snprintf(b, sizeof(b), "%.2f", v); return std::string(b); };
    auto fmt_ur = [](double v) { char b[32]; std::snprintf(b, sizeof(b), "%.2f UR", v); return std::string(b); };
    struct MRow { const char* l; std::string s1, s2; double v1, v2; bool low; };
    MRow rows[10] = {
        {"SCORE", format_with_commas(d.p1.score), format_with_commas(d.p2.score), (double)d.p1.score, (double)d.p2.score, false},
        {"ACCURACY", fmt_pct(d.p1.acc), fmt_pct(d.p2.acc), d.p1.acc, d.p2.acc, false},
        {"PERFORMANCE", std::to_string(d.p1.pp) + " pp", std::to_string(d.p2.pp) + " pp", (double)d.p1.pp, (double)d.p2.pp, false},
        {"MAX COMBO", std::to_string(d.p1.max_combo) + "x", std::to_string(d.p2.max_combo) + "x", (double)d.p1.max_combo, (double)d.p2.max_combo, false},
        {"MA : PA RATIO", fmt_rt(d.p1.ratio), fmt_rt(d.p2.ratio), d.p1.ratio, d.p2.ratio, false},
        {"UNSTABLE RATE", fmt_ur(d.p1.ur), fmt_ur(d.p2.ur), d.p1.ur, d.p2.ur, true},
        {"MARVELOUS (MA)", format_with_commas(d.p1.counts[0]), format_with_commas(d.p2.counts[0]), (double)d.p1.counts[0], (double)d.p2.counts[0], false},
        {"PERFECT (PR)", format_with_commas(d.p1.counts[1]), format_with_commas(d.p2.counts[1]), (double)d.p1.counts[1], (double)d.p2.counts[1], false},
        {"GREAT / GOOD", format_with_commas(d.p1.counts[2] + d.p1.counts[3]), format_with_commas(d.p2.counts[2] + d.p2.counts[3]), (double)(d.p1.counts[2] + d.p1.counts[3]), (double)(d.p2.counts[2] + d.p2.counts[3]), true},
        {"MISSES (MS)", format_with_commas(d.p1.counts[5]), format_with_commas(d.p2.counts[5]), (double)d.p1.counts[5], (double)d.p2.counts[5], true},
    };
    for (int i = 0; i < 10; ++i) {
        float ry = 334.0f + i * 64.0f;
        const auto& m = rows[i];
        bool p1b = (!m.low && m.v1 >= m.v2) || (m.low && m.v1 <= m.v2);
        draw_text_l(g, m.s1, 200, ry + 8, 22, true, p1b ? C_EMERALD : C_WHITE);
        draw_text_r(g, m.s2, DE_W - 200.0f, ry + 8, 22, true, !p1b ? C_CYAN : C_WHITE);
        draw_text_c(g, m.l, DE_W * 0.5f, ry + 6, 14, true, C_SLATE);
        double denom = std::max(1e-4, std::abs(m.v1) + std::abs(m.v2));
        float f1 = static_cast<float>(std::clamp(m.v1 / denom, 0.10, 0.90));
        float f2 = static_cast<float>(std::clamp(m.v2 / denom, 0.10, 0.90));
        draw_round_box(g, DE_W * 0.5f - 340, ry + 24, DE_W * 0.5f - 18, ry + 34, 4, gp(38, 46, 68, 220));
        draw_round_box(g, DE_W * 0.5f + 18, ry + 24, DE_W * 0.5f + 340, ry + 34, 4, gp(38, 46, 68, 220));
        draw_round_box(g, DE_W * 0.5f - 18 - 322 * f1, ry + 24, DE_W * 0.5f - 18, ry + 34, 4, p1b ? C_EMERALD : gp(120, 140, 175, 220));
        draw_round_box(g, DE_W * 0.5f + 18, ry + 24, DE_W * 0.5f + 18 + 322 * f2, ry + 34, 4, !p1b ? C_CYAN : gp(120, 140, 175, 220));
    }
    draw_design_tag(g, "N3 — Esports Matchup VS Bars");
}

void draw_n4(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    draw_text_c(g, d.map_artist + " - " + d.map_title, DE_W * 0.5f, 54, 30, true, C_WHITE);
    char sub[196];
    std::snprintf(sub, sizeof(sub), "[%s]  •  mapped by %s  •  ★ %.2f  •  %dK %s", d.map_version.c_str(), d.map_creator.c_str(), d.sr, d.keys, d.score_mode.c_str());
    draw_text_c(g, sub, DE_W * 0.5f, 96, 17, true, C_EMERALD);
    { Gdiplus::Pen lp(gp(255, 255, 255, 70), 2.0f); g.DrawLine(&lp, DE_W * 0.5f, 150.0f, DE_W * 0.5f, 830.0f); }

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float bx = (side == 0) ? 150.0f : 1090.0f;
        draw_flag(g, p.profile, bx, 176, 30, 19);
        draw_text_l(g, win ? (p.name + "  ★ WINNER") : p.name, p.profile.flag_bytes.empty() ? bx : bx + 40, 168, 28, true, win ? C_EMERALD : C_SLATE);
        draw_text_l(g, fmt_rank(p), bx, 206, 15, true, C_CYAN);
        draw_text_l(g, format_with_commas(p.score), bx, 240, 74, true, C_WHITE);
        char sline[96]; std::snprintf(sline, sizeof(sline), "%.2f%%  •  %dpp  •  %dx", p.acc, p.pp, p.max_combo);
        draw_text_l(g, sline, bx + 4, 328, 26, true, win ? C_EMERALD : C_SLATE);
        draw_grade_ring(g, bx + 610, 290, 56, 10, p.grade, p.acc, p.grade_col);

        for (int ji = 0; ji < 6; ++ji) {
            float ry = 424.0f + ji * 54.0f;
            { Gdiplus::SolidBrush jb(J_COL[ji]); g.FillRectangle(&jb, bx + 4, ry + 4, 6.0f, 26.0f); }
            draw_text_l(g, J_LBL[ji], bx + 26, ry + 2, 22, true, J_COL[ji]);
            draw_text_r(g, format_with_commas(p.counts[ji]), bx + 290, ry + 2, 24, true, C_WHITE);
        }
        char rb[32], urb[32];
        std::snprintf(rb, sizeof(rb), "RATIO %.2f", p.ratio);
        std::snprintf(urb, sizeof(urb), "UR   %.2f", p.ur);
        draw_text_l(g, rb, bx + 370, 426, 26, true, C_EMERALD);
        draw_text_l(g, urb, bx + 370, 478, 24, true, C_WHITE);
        draw_text_l(g, "EARLY " + std::to_string(p.early), bx + 370, 530, 22, true, gp(97, 166, 250));
        draw_text_l(g, "LATE  " + std::to_string(p.late), bx + 370, 576, 22, true, gp(250, 145, 61));
    }
    draw_strain_area(g, d.strains, 120, DE_W - 120.0f, 886, 1004, gp(110, 231, 183, 72), C_EMERALD);
    draw_text_c(g, "FULL MAP STRAIN TIMELINE (" + d.length_str + ")", DE_W * 0.5f, 1026, 15, true, C_SLATE);
    draw_design_tag(g, "N4 — Minimalist Emerald Telemetry");
}

void draw_n5(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    draw_text_c(g, d.map_artist + " - " + d.map_title + " - [" + d.map_version + "]", DE_W * 0.5f, 48, 28, true, C_WHITE);
    for (int idx = 0; idx < 2; ++idx) {
        const auto& p = (idx == 0) ? d.p1 : d.p2;
        bool win = (idx == 0) ? p1w : !p1w;
        float y0 = 104.0f + idx * 464.0f, y1 = y0 + 404.0f;
        Gdiplus::Color bd = win ? C_EMERALD : gp(100, 116, 145, 160);
        draw_round_box(g, 80, y0, DE_W - 80, y1, 22, gp(14, 18, 30, 232), bd, win ? 2.0f : 1.0f);
        draw_avatar(g, p.profile, p.initials, 174, y0 + 78, 46, bd);
        draw_flag(g, p.profile, 244, y0 + 40, 30, 19);
        draw_text_l(g, p.name, 284, y0 + 34, 32, true, C_WHITE);
        std::string stxt = (win ? ("WINNER (+" + format_with_commas(sdiff) + ")") : ("RUNNER-UP (-" + format_with_commas(sdiff) + ")")) + "  •  " + fmt_rank(p);
        draw_text_l(g, stxt, 244, y0 + 78, 16, true, win ? C_EMERALD : C_SLATE);
        draw_grade_ring(g, 634, y0 + 78, 48, 10, p.grade, p.acc, p.grade_col);
        draw_text_l(g, format_with_commas(p.score), 728, y0 + 40, 60, true, C_WHITE);
        char accb[32], info[96];
        std::snprintf(accb, sizeof(accb), "%.2f%%", p.acc);
        std::snprintf(info, sizeof(info), "%dpp  •  %dx  •  RATIO %.2f  •  %.2f UR", p.pp, p.max_combo, p.ratio, p.ur);
        draw_text_r(g, accb, DE_W - 120.0f, y0 + 32, 40, true, win ? C_EMERALD : gp(220, 230, 248));
        draw_text_r(g, info, DE_W - 120.0f, y0 + 84, 19, true, C_AMBER);

        int tot = 0; for (int v : p.counts) tot += v;
        if (tot < 1) tot = 1;
        float bar_x0 = 120, bar_x1 = DE_W - 120.0f, bar_w = bar_x1 - bar_x0, cur = bar_x0;
        for (int ji = 0; ji < 6; ++ji) {
            float seg = (ji == 5) ? (bar_x1 - cur) : (static_cast<float>(p.counts[ji]) / tot * bar_w);
            if (seg > 0.5f) {
                Gdiplus::SolidBrush sb(J_COL[ji]);
                g.FillRectangle(&sb, cur, y0 + 156, seg, 40.0f);
                cur += seg;
            }
        }
        for (int ji = 0; ji < 6; ++ji) {
            float cx = 120.0f + (ji + 0.5f) * bar_w / 6.0f;
            draw_text_c(g, J_LBL[ji], cx, y0 + 236, 18, true, J_COL[ji]);
            draw_text_c(g, format_with_commas(p.counts[ji]), cx, y0 + 276, 30, true, C_WHITE);
            char pct[16]; std::snprintf(pct, sizeof(pct), "%.1f%%", p.counts[ji] * 100.0 / tot);
            draw_text_c(g, pct, cx, y0 + 314, 15, false, C_SLATE);
        }
        char fbuf[128];
        std::snprintf(fbuf, sizeof(fbuf), "EARLY: %d   |   LATE: %d   |   TOTAL NOTES: %s   |   %s", p.early, p.late, format_with_commas(tot).c_str(), p.date.c_str());
        draw_text_c(g, fbuf, DE_W * 0.5f, y0 + 362, 16, true, C_SLATE);
    }
    draw_design_tag(g, "N5 — Horizontal Stacked Distribution");
}

void draw_n6(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    {
        Gdiplus::PointF lp[4] = {{0, 0}, {1040, 0}, {880, DE_H}, {0, DE_H}};
        Gdiplus::PointF rp[4] = {{1040, 0}, {DE_W, 0}, {DE_W, DE_H}, {880, DE_H}};
        Gdiplus::SolidBrush lb(gp(10, 14, 24, 185)), rb(gp(16, 18, 28, 165));
        g.FillPolygon(&lb, lp, 4); g.FillPolygon(&rb, rp, 4);
        Gdiplus::Pen dp(C_EMERALD, 4.0f); g.DrawLine(&dp, 1040.0f, 0.0f, 880.0f, static_cast<float>(DE_H));
    }
    draw_round_box(g, 540, 26, DE_W - 540, 108, 14, gp(10, 13, 22, 232), gp(255, 255, 255, 65), 1.0f);
    draw_text_c(g, d.map_artist + " - " + d.map_title, DE_W * 0.5f, 54, 22, true, C_WHITE);
    char msub[128]; std::snprintf(msub, sizeof(msub), "[%s]  •  ★ %.2f  •  %s", d.map_version.c_str(), d.sr, d.score_mode.c_str());
    draw_text_c(g, msub, DE_W * 0.5f, 86, 15, false, C_EMERALD);

    // P1 Left
    draw_avatar(g, d.p1.profile, d.p1.initials, 130, 170, 46, C_EMERALD);
    draw_flag(g, d.p1.profile, 196, 144, 30, 19);
    draw_text_l(g, d.p1.name, d.p1.profile.flag_bytes.empty() ? 196.0f : 234.0f, 134, 36, true, C_WHITE);
    draw_text_l(g, p1w ? ("WINNER  •  " + fmt_rank(d.p1)) : fmt_rank(d.p1), 196, 184, 17, true, p1w ? C_EMERALD : C_CORAL);
    draw_text_l(g, d.p1.grade, 90, 240, 190, true, gp(255, 214, 70, 245));
    draw_text_l(g, format_with_commas(d.p1.score), 250, 290, 70, true, C_WHITE);
    char s1b[96]; std::snprintf(s1b, sizeof(s1b), "%.2f%%   •   %dpp   •   %dx", d.p1.acc, d.p1.pp, d.p1.max_combo);
    draw_text_l(g, s1b, 254, 378, 30, true, C_EMERALD);
    for (int ji = 0; ji < 6; ++ji) {
        float ry = 510.0f + ji * 64.0f;
        Gdiplus::SolidBrush jb(J_COL[ji]); g.FillRectangle(&jb, 100.0f, ry + 8, 8.0f, 34.0f);
        draw_text_l(g, J_LBL[ji], 128, ry + 6, 26, true, J_COL[ji]);
        draw_text_r(g, format_with_commas(d.p1.counts[ji]), 460, ry + 4, 30, true, C_WHITE);
    }
    char f1[96]; std::snprintf(f1, sizeof(f1), "RATIO %.2f   •   EARLY %d / LATE %d   •   %.1fUR", d.p1.ratio, d.p1.early, d.p1.late, d.p1.ur);
    draw_text_l(g, f1, 100, 916, 20, true, C_SLATE);

    // P2 Right
    draw_avatar(g, d.p2.profile, d.p2.initials, DE_W - 130, 170, 46, C_SLATE);
    draw_flag(g, d.p2.profile, DE_W - 226, 144, 30, 19);
    draw_text_r(g, d.p2.name, d.p2.profile.flag_bytes.empty() ? DE_W - 196.0f : DE_W - 234.0f, 134, 36, true, C_WHITE);
    draw_text_r(g, !p1w ? ("WINNER  •  " + fmt_rank(d.p2)) : ("-" + format_with_commas(sdiff) + "  •  " + fmt_rank(d.p2)), DE_W - 196.0f, 184, 17, false, !p1w ? C_EMERALD : C_CORAL);
    draw_text_r(g, d.p2.grade, DE_W - 90.0f, 240, 190, true, gp(255, 214, 70, 245));
    draw_text_r(g, format_with_commas(d.p2.score), DE_W - 250.0f, 290, 70, true, C_WHITE);
    char s2b[96]; std::snprintf(s2b, sizeof(s2b), "%.2f%%   •   %dpp   •   %dx", d.p2.acc, d.p2.pp, d.p2.max_combo);
    draw_text_r(g, s2b, DE_W - 254.0f, 378, 30, true, gp(210, 225, 245));
    for (int ji = 0; ji < 6; ++ji) {
        float ry = 510.0f + ji * 64.0f;
        Gdiplus::SolidBrush jb(J_COL[ji]); g.FillRectangle(&jb, DE_W - 108.0f, ry + 8, 8.0f, 34.0f);
        draw_text_r(g, J_LBL[ji], DE_W - 128.0f, ry + 6, 26, true, J_COL[ji]);
        draw_text_l(g, format_with_commas(d.p2.counts[ji]), DE_W - 460.0f, ry + 4, 30, true, C_WHITE);
    }
    char f2[96]; std::snprintf(f2, sizeof(f2), "RATIO %.2f   •   EARLY %d / LATE %d   •   %.1fUR", d.p2.ratio, d.p2.early, d.p2.late, d.p2.ur);
    draw_text_r(g, f2, DE_W - 100.0f, 916, 20, true, C_SLATE);

    {
        Gdiplus::SolidBrush mb(gp(12, 16, 26, 250));
        Gdiplus::Pen mp(C_EMERALD, 3.0f);
        g.FillEllipse(&mb, DE_W * 0.5f - 64, DE_H * 0.5f - 64, 128.0f, 128.0f);
        g.DrawEllipse(&mp, DE_W * 0.5f - 64, DE_H * 0.5f - 64, 128.0f, 128.0f);
        draw_text_c(g, "WIN", DE_W * 0.5f, DE_H * 0.5f - 14, 26, true, C_EMERALD);
        draw_text_c(g, p1w ? "P1" : "P2", DE_W * 0.5f, DE_H * 0.5f + 20, 22, true, C_WHITE);
    }
    draw_design_tag(g, "N6 — Cinematic Diagonal Split Poster");
}

void draw_n7(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    double adiff = std::abs(d.p1.acc - d.p2.acc);
    int ppdiff = (p1w ? d.p1.pp - d.p2.pp : d.p2.pp - d.p1.pp);
    double urdiff = (p1w ? d.p1.ur - d.p2.ur : d.p2.ur - d.p1.ur);

    draw_glow(g, 380, 260, 420, gp(56, 210, 255, 42));
    draw_glow(g, DE_W - 380, 260, 420, gp(255, 99, 132, 34));
    {
        Gdiplus::SolidBrush hb(gp(12, 16, 28, 232)); g.FillRectangle(&hb, 0, 0, DE_W, 88);
        Gdiplus::PointF tp[4] = {{580, 0}, {1340, 0}, {1296, 98}, {624, 98}};
        Gdiplus::SolidBrush tbr(gp(18, 24, 42, 250));
        Gdiplus::Pen tpen(gp(56, 210, 255, 170), 2.0f);
        g.FillPolygon(&tbr, tp, 4); g.DrawPolygon(&tpen, tp, 4);
        Gdiplus::SolidBrush ln(gp(56, 210, 255, 140)); g.FillRectangle(&ln, 0, 86, DE_W, 3);
    }
    draw_text_c(g, d.map_artist + " — " + d.map_title, DE_W * 0.5f, 34, 21, true, C_WHITE);
    char sub[128]; std::snprintf(sub, sizeof(sub), "[%s]  //  ★ %.2f  •  %dK  •  %s", d.map_version.c_str(), d.sr, d.keys, d.score_mode.c_str());
    draw_text_c(g, sub, DE_W * 0.5f, 68, 14, true, C_CYAN);

    draw_avatar(g, d.p1.profile, d.p1.initials, 68, 44, 34, C_CYAN, 3.0f);
    draw_flag(g, d.p1.profile, 130, 50, 30, 19);
    draw_text_l(g, d.p1.name, 130, 14, 28, true, C_WHITE);
    draw_text_l(g, fmt_rank(d.p1), 170, 50, 15, true, C_EMERALD);

    draw_avatar(g, d.p2.profile, d.p2.initials, DE_W - 68, 44, 34, C_CORAL, 3.0f);
    draw_flag(g, d.p2.profile, DE_W - 160, 50, 30, 19);
    draw_text_r(g, d.p2.name, DE_W - 130.0f, 14, 28, true, C_WHITE);
    draw_text_r(g, fmt_rank(d.p2), DE_W - 170.0f, 50, 15, true, C_CORAL);

    draw_round_box(g, 54, 130, 668, 976, 16, gp(13, 17, 29, 226), C_CYAN, 2.0f);
    draw_round_box(g, DE_W - 668, 130, DE_W - 54, 976, 16, gp(13, 17, 29, 226), gp(100, 116, 148, 160), 1.0f);

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 54.0f : DE_W - 668.0f;
        Gdiplus::Color ac = (side == 0) ? C_CYAN : C_CORAL;
        if (side == 0) {
            Gdiplus::PointF pts[4] = {{54, 130}, {360, 130}, {326, 172}, {54, 172}};
            Gdiplus::SolidBrush br(win ? gp(16, 185, 129, 230) : gp(255, 99, 132, 60));
            g.FillPolygon(&br, pts, 4);
            draw_text_l(g, (win ? "MATCH WINNER  ▲ +" : "CHALLENGER  ▼ -") + format_with_commas(sdiff), 74, 140, 15, true, win ? gp(6, 16, 14) : C_CORAL);
        } else {
            Gdiplus::PointF pts[4] = {{DE_W - 360.0f, 130}, {DE_W - 54.0f, 130}, {DE_W - 54.0f, 172}, {DE_W - 326.0f, 172}};
            Gdiplus::SolidBrush br(win ? gp(16, 185, 129, 230) : gp(255, 99, 132, 60));
            g.FillPolygon(&br, pts, 4);
            draw_text_r(g, (win ? "MATCH WINNER  ▲ +" : "CHALLENGER  ▼ -") + format_with_commas(sdiff), DE_W - 74.0f, 140, 15, true, win ? gp(6, 16, 14) : C_CORAL);
        }
        draw_text_l(g, format_with_commas(p.score), x0 + 36, 198, 60, true, C_WHITE);
        draw_grade_ring(g, x0 + 516, 244, 58, 10, p.grade, p.acc, p.grade_col);
        char sb[96]; std::snprintf(sb, sizeof(sb), "%.2f%% ACC  •  %d PP  •  %dx", p.acc, p.pp, p.max_combo);
        draw_text_l(g, sb, x0 + 38, 278, 19, true, ac);
        int mx = 1; for (int v : p.counts) mx = std::max(mx, v);
        { Gdiplus::Pen lp(gp(255, 255, 255, 35), 1.0f); g.DrawLine(&lp, x0 + 36, 336.0f, x0 + 578, 336.0f); }
        for (int ji = 0; ji < 6; ++ji) {
            float ry = 360.0f + ji * 68.0f;
            draw_text_l(g, J_LBL[ji], x0 + 38, ry, 22, true, J_COL[ji]);
            draw_text_r(g, format_with_commas(p.counts[ji]), x0 + 578, ry, 24, true, C_WHITE);
            float bw = (static_cast<float>(p.counts[ji]) / mx) * 420.0f;
            draw_round_box(g, x0 + 110, ry + 34, x0 + 578, ry + 44, 4, gp(30, 38, 58, 220));
            if (bw > 4.0f) draw_round_box(g, x0 + 110, ry + 34, x0 + 110 + bw, ry + 44, 4, J_COL[ji]);
        }
        char rt[16], ur[16]; std::snprintf(rt, sizeof(rt), "%.2f", p.ratio); std::snprintf(ur, sizeof(ur), "%.1f", p.ur);
        struct { const char* l; std::string v; } st[4] = {{"RATIO", rt}, {"UR", ur}, {"EARLY", std::to_string(p.early)}, {"LATE", std::to_string(p.late)}};
        for (int si = 0; si < 4; ++si) {
            float sx = x0 + 34 + si * 138.0f;
            draw_round_box(g, sx, 804, sx + 128, 938, 12, gp(20, 26, 44, 230), gp(65, 82, 118, 120), 1.0f);
            draw_text_c(g, st[si].l, sx + 64, 836, 13, true, C_SLATE);
            draw_text_c(g, st[si].v, sx + 64, 892, 24, true, (si < 2) ? ac : C_WHITE);
        }
    }

    // Center Skill Radar
    float rcx = DE_W * 0.5f, rcy = 495.0f, rrad = 190.0f;
    draw_round_box(g, 698, 130, 1222, 976, 16, gp(11, 15, 26, 232), gp(80, 102, 142, 150), 1.0f);
    draw_text_c(g, "PERFORMANCE TELEMETRY RADAR", rcx, 168, 16, true, C_SLATE);
    std::string up = rank_upset_text(d, p1w);
    if (!up.empty()) draw_text_c(g, up, rcx, 200, 15, true, C_AMBER);
    const char* axes[5] = {"SCORE", "ACCURACY", "MA:PA RATIO", "STABILITY", "MAX COMBO"};
    for (float ring : {0.25f, 0.5f, 0.75f, 1.0f}) {
        Gdiplus::PointF pts[5];
        for (int i = 0; i < 5; ++i) {
            float a = -1.5707963f + i * 1.256637f;
            pts[i] = Gdiplus::PointF(rcx + std::cos(a) * rrad * ring, rcy + std::sin(a) * rrad * ring);
        }
        Gdiplus::Pen rp(gp(100, 120, 160, ring > 0.99f ? 190 : 110), 1.5f);
        g.DrawPolygon(&rp, pts, 5);
    }
    for (int i = 0; i < 5; ++i) {
        float a = -1.5707963f + i * 1.256637f;
        Gdiplus::Pen ap(gp(100, 120, 160, 95), 1.2f);
        g.DrawLine(&ap, rcx, rcy, rcx + std::cos(a) * rrad, rcy + std::sin(a) * rrad);
        draw_text_c(g, axes[i], rcx + std::cos(a) * (rrad + 34), rcy + std::sin(a) * (rrad + 26), 13, true, C_WHITE);
    }
    auto norm_p = [](double a, double b, bool low) -> std::pair<float, float> {
        if (low) {
            double mn = std::max(1e-4, std::min(a, b));
            return {static_cast<float>(std::clamp(mn / std::max(1e-4, a), 0.35, 0.96)),
                    static_cast<float>(std::clamp(mn / std::max(1e-4, b), 0.35, 0.96))};
        }
        double mx = std::max(1e-4, std::max(a, b));
        return {static_cast<float>(std::clamp(a / mx * 0.95, 0.35, 0.96)),
                static_cast<float>(std::clamp(b / mx * 0.95, 0.35, 0.96))};
    };
    auto [s1, s2] = norm_p(d.p1.score, d.p2.score, false);
    float a1 = static_cast<float>(std::clamp((d.p1.acc - 70.0) / 30.0, 0.35, 0.96));
    float a2 = static_cast<float>(std::clamp((d.p2.acc - 70.0) / 30.0, 0.35, 0.96));
    auto [r1, r2] = norm_p(d.p1.ratio, d.p2.ratio, false);
    auto [u1, u2] = norm_p(d.p1.ur, d.p2.ur, true);
    auto [c1, c2] = norm_p(d.p1.max_combo, d.p2.max_combo, false);
    float pv1[5] = {s1, a1, r1, u1, c1}, pv2[5] = {s2, a2, r2, u2, c2};
    auto draw_poly_rad = [&](const float vals[5], Gdiplus::Color fill, Gdiplus::Color line) {
        Gdiplus::PointF pts[5];
        for (int i = 0; i < 5; ++i) {
            float a = -1.5707963f + i * 1.256637f;
            pts[i] = Gdiplus::PointF(rcx + std::cos(a) * rrad * vals[i], rcy + std::sin(a) * rrad * vals[i]);
        }
        Gdiplus::SolidBrush fbr(fill); g.FillPolygon(&fbr, pts, 5);
        Gdiplus::Pen lpen(line, 2.5f); g.DrawPolygon(&lpen, pts, 5);
    };
    draw_poly_rad(pv2, gp(255, 99, 132, 72), C_CORAL);
    draw_poly_rad(pv1, gp(56, 210, 255, 90), C_CYAN);

    draw_round_box(g, 740, 745, 946, 785, 8, gp(56, 210, 255, 35), C_CYAN, 1.0f);
    draw_text_c(g, "● " + d.p1.name, 843, 765, 14, true, C_CYAN);
    draw_round_box(g, 974, 745, 1180, 785, 8, gp(255, 99, 132, 35), C_CORAL, 1.0f);
    draw_text_c(g, "● " + d.p2.name, 1077, 765, 14, true, C_CORAL);
    draw_round_box(g, 740, 808, 1180, 942, 12, gp(18, 24, 40, 240), gp(65, 85, 125, 130), 1.0f);
    draw_text_c(g, "+" + format_with_commas(sdiff) + " SCORE LEAD", rcx, 848, 28, true, C_EMERALD);
    char ds[96]; std::snprintf(ds, sizeof(ds), "+%.2f%% Acc  •  +%d pp  •  %.1fms UR", adiff, ppdiff, urdiff);
    draw_text_c(g, ds, rcx, 898, 15, true, C_SLATE);
    draw_design_tag(g, "N7 — Cyber-Broadcast HUD + Skill Radar");
}

void draw_n8(Gdiplus::Graphics& g, const DualEndingData& d, Gdiplus::Bitmap* cover) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    // Vinyl disc
    float vx = 470, vy = 260, vr = 178;
    {
        Gdiplus::SolidBrush vb(gp(14, 16, 22, 255)); Gdiplus::Pen vp(gp(90, 102, 130, 200), 3.0f);
        g.FillEllipse(&vb, vx - vr, vy - vr, vr * 2, vr * 2); g.DrawEllipse(&vp, vx - vr, vy - vr, vr * 2, vr * 2);
        Gdiplus::Pen gr(gp(255, 255, 255, 26), 1.2f);
        for (float rr : {156.0f, 136.0f, 114.0f, 92.0f}) g.DrawEllipse(&gr, vx - rr, vy - rr, rr * 2, rr * 2);
        Gdiplus::SolidBrush lb(C_AMBER); Gdiplus::Pen lp(C_WHITE, 2.0f);
        g.FillEllipse(&lb, vx - 58, vy - 58, 116.0f, 116.0f); g.DrawEllipse(&lp, vx - 58, vy - 58, 116.0f, 116.0f);
        Gdiplus::SolidBrush hb(gp(14, 16, 22, 255)); g.FillEllipse(&hb, vx - 12, vy - 12, 24.0f, 24.0f);
    }
    draw_cover_crop(g, cover, 74, 78, 364, 364, 18, true);
    draw_round_box(g, 74, 78, 74 + 364, 78 + 364, 18, gp(0, 0, 0, 0), gp(255, 255, 255, 130), 2.0f);
    draw_text_l(g, d.map_title, 74, 466, 27, true, C_WHITE);
    draw_text_l(g, d.map_artist + "  •  [" + d.map_version + "]", 74, 504, 18, false, C_CYAN);
    char mi[128]; std::snprintf(mi, sizeof(mi), "Mapped by %s  •  ★ %.2f  •  %d BPM  •  %s", d.map_creator.c_str(), d.sr, d.bpm, d.length_str.c_str());
    draw_text_l(g, mi, 74, 534, 15, false, C_SLATE);

    draw_round_box(g, 74, 582, 650, 992, 20, gp(14, 18, 30, 228), gp(72, 92, 132, 140), 1.0f);
    draw_text_l(g, "HEAD-TO-HEAD METRIC DELTA (P1 vs P2)", 102, 608, 15, true, C_SLATE);
    { Gdiplus::Pen mp(gp(255, 255, 255, 55), 2.0f); g.DrawLine(&mp, 398.0f, 656.0f, 398.0f, 960.0f); }
    struct Dl { const char* l; std::string v; double frac; bool pos; };
    auto fm = [](const char* f, double v) { char b[32]; std::snprintf(b, sizeof(b), f, v); return std::string(b); };
    Dl dls[5] = {
        {"ACCURACY", fm("%+.2f%%", d.p1.acc - d.p2.acc), std::clamp((d.p1.acc - d.p2.acc) / 3.0, -0.95, 0.95), d.p1.acc >= d.p2.acc},
        {"PERFORMANCE", fm("%+.0f pp", (double)(d.p1.pp - d.p2.pp)), std::clamp((d.p1.pp - d.p2.pp) / 60.0, -0.95, 0.95), d.p1.pp >= d.p2.pp},
        {"MA : PA RATIO", fm("%+.2f", d.p1.ratio - d.p2.ratio), std::clamp((d.p1.ratio - d.p2.ratio) / 0.4, -0.95, 0.95), d.p1.ratio >= d.p2.ratio},
        {"UNSTABLE RATE", fm("%+.2f ms", d.p1.ur - d.p2.ur), std::clamp((d.p2.ur - d.p1.ur) / 25.0, -0.95, 0.95), d.p1.ur <= d.p2.ur},
        {"MAX COMBO", fm("%+.0fx", (double)(d.p1.max_combo - d.p2.max_combo)), std::clamp((d.p1.max_combo - d.p2.max_combo) / 500.0, -0.95, 0.95), d.p1.max_combo >= d.p2.max_combo},
    };
    for (int di = 0; di < 5; ++di) {
        float ry = 682.0f + di * 58.0f, ex = 398.0f + static_cast<float>(dls[di].frac * 135.0);
        Gdiplus::Color c = dls[di].pos ? C_EMERALD : C_VIOLET;
        draw_text_l(g, dls[di].l, 102, ry - 10, 14, true, C_WHITE);
        Gdiplus::Pen lp(c, 4.0f); g.DrawLine(&lp, 398.0f, ry, ex, ry);
        Gdiplus::SolidBrush eb(c); Gdiplus::Pen ep(C_WHITE, 1.0f);
        g.FillEllipse(&eb, ex - 7, ry - 7, 14.0f, 14.0f); g.DrawEllipse(&ep, ex - 7, ry - 7, 14.0f, 14.0f);
        draw_text_r(g, dls[di].v, 622, ry - 10, 16, true, c);
    }

    for (int idx = 0; idx < 2; ++idx) {
        const auto& p = (idx == 0) ? d.p1 : d.p2;
        bool win = (idx == 0) ? p1w : !p1w;
        float x0 = 696, x1 = DE_W - 64.0f, y0 = 78.0f + idx * 478.0f, y1 = y0 + 436.0f;
        Gdiplus::Color ac = win ? C_EMERALD : C_VIOLET;
        draw_round_box(g, x0, y0, x1, y1, 22, gp(14, 18, 30, 232), ac, 2.0f);
        draw_round_box(g, x0 + 28, y0 + 24, x0 + 240, y0 + 54, 12, gp(ac.GetR(), ac.GetG(), ac.GetB(), 42), ac, 1.0f);
        draw_text_c(g, (win ? "WINNER  +" : "RUNNER-UP  -") + format_with_commas(sdiff), x0 + 134, y0 + 39, 13, true, ac);
        draw_text_r(g, "Played " + p.date + "  •  " + d.score_mode, x1 - 30, y0 + 30, 14, false, C_SLATE);
        draw_avatar(g, p.profile, p.initials, x0 + 74, y0 + 126, 44, ac);
        draw_flag(g, p.profile, x0 + 146, y0 + 128, 30, 19);
        draw_text_l(g, p.name, x0 + 146, y0 + 82, 34, true, C_WHITE);
        draw_text_l(g, fmt_rank(p), p.profile.flag_bytes.empty() ? x0 + 146 : x0 + 186, y0 + 128, 15, true, ac);
        draw_grade_ring(g, x1 - 92, y0 + 126, 48, 10, p.grade, p.acc, p.grade_col);
        draw_text_r(g, format_with_commas(p.score), x1 - 166, y0 + 84, 54, true, C_WHITE);
        char sb[64]; std::snprintf(sb, sizeof(sb), "%.2f%%  •  %dx  •  %dpp", p.acc, p.max_combo, p.pp);
        draw_text_r(g, sb, x1 - 166, y0 + 150, 20, true, C_AMBER);
        { Gdiplus::Pen lp(gp(255, 255, 255, 32), 1.0f); g.DrawLine(&lp, x0 + 28, y0 + 206, x1 - 28, y0 + 206); }
        float cw = (x1 - x0 - 56 - 60) / 6.0f;
        for (int ji = 0; ji < 6; ++ji) {
            float cx0 = x0 + 28 + ji * (cw + 12);
            Gdiplus::Color jc = J_COL[ji];
            draw_round_box(g, cx0, y0 + 226, cx0 + cw, y0 + 344, 14, gp(22, 28, 46, 235), gp(jc.GetR(), jc.GetG(), jc.GetB(), 100), 1.0f);
            draw_round_box(g, cx0 + 16, y0 + 236, cx0 + cw - 16, y0 + 241, 2, jc);
            draw_text_c(g, J_LBL[ji], cx0 + cw * 0.5f, y0 + 266, 16, true, jc);
            draw_text_c(g, format_with_commas(p.counts[ji]), cx0 + cw * 0.5f, y0 + 308, 28, true, C_WHITE);
        }
        char fb[128]; std::snprintf(fb, sizeof(fb), "MA:PA RATIO %.2f   •   UNSTABLE RATE %.2f   •   EARLY %d / LATE %d", p.ratio, p.ur, p.early, p.late);
        draw_text_c(g, fb, (x0 + x1) * 0.5f, y0 + 394, 16, true, C_SLATE);
    }
    draw_design_tag(g, "N8 — Vinyl Jacket & Studio Delta Monitor");
}

void draw_n9(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    draw_round_box(g, 48, 34, DE_W - 48, 306, 18, gp(10, 14, 24, 234), gp(72, 92, 134, 145), 1.0f);
    draw_text_l(g, d.map_artist + " — " + d.map_title + "  [" + d.map_version + "]", 78, 54, 24, true, C_WHITE);
    char mi[128]; std::snprintf(mi, sizeof(mi), "Mapped by %s  •  ★ %.2f  •  %dK  •  %s  •  %s", d.map_creator.c_str(), d.sr, d.keys, d.length_str.c_str(), d.score_mode.c_str());
    draw_text_r(g, mi, DE_W - 78.0f, 60, 16, true, C_CYAN);

    float gx0 = 78, gx1 = DE_W - 78.0f, gy0 = 112, gy1 = 266, midY = (gy0 + gy1) * 0.5f + 10;
    draw_round_box(g, gx0, gy0, gx1, gy1, 12, gp(16, 22, 36, 220), gp(48, 62, 92, 140), 1.0f);
    { Gdiplus::Pen mp(gp(255, 255, 255, 55), 1.0f); g.DrawLine(&mp, gx0 + 12, midY, gx1 - 12, midY); }
    draw_strain_area(g, d.strains, gx0 + 14, gx1 - 14, gy0 + 12, midY, gp(74, 234, 178, 68), C_EMERALD);
    draw_strain_area(g, d.strains, gx0 + 14, gx1 - 14, midY + 2, gy1 - 8, gp(255, 99, 132, 46), C_CORAL);
    draw_round_box(g, gx0 + 12, gy0 + 6, gx0 + 320, gy0 + 30, 6, gp(10, 14, 24, 215));
    draw_text_l(g, "▲ " + d.p1.name + " STRAIN TRACE", gx0 + 20, gy0 + 10, 12, true, C_EMERALD);
    draw_round_box(g, gx0 + 12, gy1 - 30, gx0 + 320, gy1 - 6, 6, gp(10, 14, 24, 215));
    draw_text_l(g, "▼ " + d.p2.name + " COMPARISON", gx0 + 20, gy1 - 26, 12, true, C_CORAL);
    draw_text_l(g, "0:00", gx0, 276, 13, true, C_SLATE);
    draw_text_c(g, "FULL BEATMAP INTENSITY TIMELINE", DE_W * 0.5f, 282, 13, true, C_SLATE);
    draw_text_r(g, d.length_str, gx1, 276, 13, true, C_SLATE);

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 48.0f : 1004.0f, x1 = x0 + 868.0f;
        Gdiplus::Color ac = (side == 0) ? C_EMERALD : C_CORAL;
        draw_round_box(g, x0, 334, x1, 996, 18, gp(10, 14, 24, 236), win ? C_EMERALD : gp(90, 104, 138, 150), 2.0f);
        draw_avatar(g, p.profile, p.initials, x0 + 78, 402, 46, ac);
        draw_flag(g, p.profile, x0 + 148, 410, 30, 19);
        draw_text_l(g, p.name, x0 + 148, 362, 34, true, C_WHITE);
        draw_text_l(g, fmt_rank(p), p.profile.flag_bytes.empty() ? x0 + 148 : x0 + 188, 408, 16, true, ac);
        draw_grade_ring(g, x1 - 78, 402, 46, 10, p.grade, p.acc, p.grade_col);

        draw_round_box(g, x0 + 28, 466, x1 - 28, 566, 12, gp(18, 24, 38, 245));
        char scb[32], acb[32], cb[64];
        std::snprintf(scb, sizeof(scb), "%07d", p.score);
        std::snprintf(acb, sizeof(acb), "%.2f%%", p.acc);
        std::snprintf(cb, sizeof(cb), "%dx MAX COMBO  •  %d PP", p.max_combo, p.pp);
        draw_text_l(g, scb, x0 + 48, 482, 58, true, C_WHITE);
        draw_text_r(g, acb, x1 - 48, 482, 40, true, ac);
        draw_text_r(g, cb, x1 - 48, 532, 16, true, C_AMBER);

        for (int ji = 0; ji < 6; ++ji) {
            int ci = ji % 2, ri = ji / 2;
            float bx0 = x0 + 28 + ci * 412.0f, by0 = 588.0f + ri * 78.0f;
            Gdiplus::Color jc = J_COL[ji];
            draw_round_box(g, bx0, by0, bx0 + 398, by0 + 66, 10, gp(20, 26, 42, 230), gp(jc.GetR(), jc.GetG(), jc.GetB(), 90), 1.0f);
            Gdiplus::SolidBrush jb(jc); g.FillRectangle(&jb, bx0 + 14, by0 + 14, 6.0f, 38.0f);
            draw_text_l(g, J_LBL[ji], bx0 + 34, by0 + 17, 24, true, jc);
            draw_text_r(g, format_with_commas(p.counts[ji]), bx0 + 378, by0 + 15, 28, true, C_WHITE);
        }
        int tel = std::max(1, p.early + p.late);
        float efrac = static_cast<float>(p.early) / tel;
        float bx0 = x0 + 28, bx1 = x1 - 28, spx = bx0 + (bx1 - bx0) * efrac;
        draw_text_l(g, "◀ EARLY " + std::to_string(p.early), bx0, 814, 15, true, gp(96, 165, 250));
        draw_text_c(g, "TIMING BIAS", (bx0 + bx1) * 0.5f, 822, 13, true, C_SLATE);
        draw_text_r(g, "LATE " + std::to_string(p.late) + " ▶", bx1, 814, 15, true, C_AMBER);
        if (spx > bx0 + 8) draw_round_box(g, bx0, 840, spx - 2, 868, 6, gp(96, 165, 250, 225));
        if (bx1 > spx + 8) draw_round_box(g, spx + 2, 840, bx1, 868, 6, C_AMBER);

        draw_round_box(g, x0 + 28, 892, x0 + 426, 970, 10, gp(20, 26, 42, 230));
        draw_text_l(g, "MA:PA RATIO", x0 + 48, 918, 15, true, C_SLATE);
        char rtb[16], urb[24]; std::snprintf(rtb, sizeof(rtb), "%.2f", p.ratio); std::snprintf(urb, sizeof(urb), "%.2f UR", p.ur);
        draw_text_r(g, rtb, x0 + 406, 910, 30, true, C_EMERALD);
        draw_round_box(g, x0 + 442, 892, x1 - 28, 970, 10, gp(20, 26, 42, 230));
        draw_text_l(g, "UNSTABLE RATE", x0 + 462, 918, 15, true, C_SLATE);
        draw_text_r(g, urb, x1 - 48, 910, 28, true, C_CYAN);
    }
    draw_round_box(g, 932, 468, 988, 868, 14, gp(14, 20, 34, 240), gp(90, 120, 170, 120), 1.0f);
    draw_text_c(g, "VS", DE_W * 0.5f, 668, 24, true, C_WHITE);
    draw_design_tag(g, "N9 — Telemetry + Strain Lead & Early/Late Tug-of-War");
}

void draw_n10(Gdiplus::Graphics& g, const DualEndingData& d) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    double adiff = std::abs(d.p1.acc - d.p2.acc);
    draw_glow(g, 490, 440, 480, gp(74, 234, 178, 52));
    draw_glow(g, DE_W - 490, 440, 420, gp(167, 139, 250, 36));
    {
        Gdiplus::SolidBrush hb(gp(8, 10, 18, 228)); g.FillRectangle(&hb, 0, 0, DE_W, 114);
        Gdiplus::PointF e1[4] = {{0, 114}, {1020, 114}, {960, 134}, {0, 134}};
        Gdiplus::PointF e2[4] = {{1020, 114}, {DE_W, 114}, {DE_W, 128}, {960, 128}};
        Gdiplus::SolidBrush b1(C_EMERALD), b2(gp(100, 116, 150, 170));
        g.FillPolygon(&b1, e1, 4); g.FillPolygon(&b2, e2, 4);
    }
    draw_text_l(g, d.map_artist + " - " + d.map_title, 64, 26, 30, true, C_WHITE);
    char msub[128]; std::snprintf(msub, sizeof(msub), "[%s]   •   Mapped by %s   •   ★ %.2f   •   %dK", d.map_version.c_str(), d.map_creator.c_str(), d.sr, d.keys);
    draw_text_l(g, msub, 64, 68, 17, false, C_CYAN);
    std::string up = rank_upset_text(d, p1w);
    if (!up.empty()) {
        draw_round_box(g, DE_W - 520, 26, DE_W - 56, 86, 12, gp(255, 198, 68, 36), C_AMBER, 2.0f);
        draw_text_c(g, "★  " + up + "  ★", DE_W - 288.0f, 56, 18, true, C_AMBER);
    }
    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 56.0f : 984.0f, x1 = x0 + 880.0f;
        float topY = win ? 168.0f : 192.0f;
        Gdiplus::Color ac = win ? C_EMERALD : C_VIOLET;
        draw_round_box(g, x0, topY, x1, 994, 22, gp(11, 16, 28, 234), ac, 2.0f);
        if (win) {
            Gdiplus::PointF tp[4] = {{x0, topY}, {x0 + 464, topY}, {x0 + 428, topY + 56}, {x0, topY + 56}};
            Gdiplus::SolidBrush br(C_EMERALD); g.FillPolygon(&br, tp, 4);
            draw_text_l(g, "SET WINNER   //   1 - 0", x0 + 28, topY + 14, 20, true, gp(6, 18, 16));
        } else {
            Gdiplus::PointF tp[4] = {{x1 - 428, topY}, {x1, topY}, {x1, topY + 52}, {x1 - 392, topY + 52}};
            Gdiplus::SolidBrush br(gp(58, 70, 96, 200)); g.FillPolygon(&br, tp, 4);
            draw_text_r(g, "RUNNER-UP   //   -" + format_with_commas(sdiff), x1 - 28, topY + 13, 18, true, C_CORAL);
        }
        draw_avatar(g, p.profile, p.initials, x0 + 116, topY + 126, 62, ac, 4.0f);
        draw_flag(g, p.profile, x0 + 210, topY + 135, 32, 21);
        draw_text_l(g, p.name, x0 + 210, topY + 82, 38, true, C_WHITE);
        draw_text_l(g, fmt_rank(p), p.profile.flag_bytes.empty() ? x0 + 210 : x0 + 252, topY + 134, 18, true, ac);
        draw_grade_ring(g, x1 - 92, topY + 134, 54, 11, p.grade, p.acc, p.grade_col);

        draw_round_box(g, x0 + 36, topY + 212, x1 - 36, topY + 332, 14, gp(20, 26, 44, 240), gp(ac.GetR(), ac.GetG(), ac.GetB(), 120), 1.0f);
        draw_text_l(g, format_with_commas(p.score), x0 + 60, topY + 228, 66, true, C_WHITE);
        char acb[32], cb[64]; std::snprintf(acb, sizeof(acb), "%.2f%%", p.acc); std::snprintf(cb, sizeof(cb), "%d PP  •  %dx COMBO", p.pp, p.max_combo);
        draw_text_r(g, acb, x1 - 60, topY + 230, 42, true, ac);
        draw_text_r(g, cb, x1 - 60, topY + 286, 18, true, C_AMBER);

        float baseJ = topY + 360;
        for (int ji = 0; ji < 6; ++ji) {
            float ry = baseJ + ji * 58.0f;
            draw_round_box(g, x0 + 36, ry, x0 + 460, ry + 46, 8, gp(22, 28, 46, 225));
            { Gdiplus::SolidBrush jb(J_COL[ji]); g.FillRectangle(&jb, x0 + 36, ry, 8.0f, 46.0f); }
            draw_text_l(g, J_LBL[ji], x0 + 64, ry + 8, 24, true, J_COL[ji]);
            draw_text_r(g, format_with_commas(p.counts[ji]), x0 + 440, ry + 6, 28, true, C_WHITE);
        }
        float rx0 = x0 + 484;
        char rb[16], ub[16]; std::snprintf(rb, sizeof(rb), "%.2f", p.ratio); std::snprintf(ub, sizeof(ub), "%.2f", p.ur);
        struct { const char* l; std::string v; Gdiplus::Color c; } it[4] = {
            {"MA : PA RATIO", rb, C_EMERALD}, {"UNSTABLE RATE", ub, C_CYAN},
            {"EARLY HITS", std::to_string(p.early), gp(96, 165, 250)}, {"LATE HITS", std::to_string(p.late), C_AMBER},
        };
        for (int ii = 0; ii < 4; ++ii) {
            float iy = baseJ + ii * 88.0f;
            draw_round_box(g, rx0, iy, x1 - 36, iy + 74, 10, gp(22, 28, 46, 225), gp(65, 82, 118, 110), 1.0f);
            draw_text_l(g, it[ii].l, rx0 + 18, iy + 12, 13, true, C_SLATE);
            draw_text_l(g, it[ii].v, rx0 + 18, iy + 34, 26, true, it[ii].c);
        }
    }
    draw_round_box(g, DE_W * 0.5f - 58, 520, DE_W * 0.5f + 58, 636, 24, gp(10, 14, 24, 252), C_AMBER, 3.0f);
    draw_text_c(g, "K.O.", DE_W * 0.5f, 560, 30, true, C_AMBER);
    char kb[24]; std::snprintf(kb, sizeof(kb), "+%.2f%%", adiff);
    draw_text_c(g, kb, DE_W * 0.5f, 604, 16, true, C_EMERALD);
    draw_design_tag(g, "N10 — Fighting Game KO Verdict + Rank Upset");
}

void draw_n11(Gdiplus::Graphics& g, const DualEndingData& d, Gdiplus::Bitmap* cover) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    double adiff = std::abs(d.p1.acc - d.p2.acc);
    int ppdiff = (p1w ? d.p1.pp - d.p2.pp : d.p2.pp - d.p1.pp);

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 48.0f : 1252.0f, x1 = x0 + 620.0f;
        Gdiplus::Color ac = win ? C_EMERALD : C_CORAL;
        draw_round_box(g, x0, 44, x1, 566, 24, gp(14, 18, 30, 232), win ? C_EMERALD : gp(90, 108, 148, 150), win ? 2.0f : 1.0f);
        draw_round_box(g, x0 + 28, 72, x0 + 210, 102, 12, gp(ac.GetR(), ac.GetG(), ac.GetB(), 38), ac, 1.0f);
        draw_text_c(g, "P" + std::to_string(side + 1) + (win ? "  •  WINNER" : "  •  -" + format_with_commas(sdiff)), x0 + 119, 87, 13, true, ac);
        draw_avatar(g, p.profile, p.initials, x0 + 76, 166, 48, ac);
        draw_flag(g, p.profile, x0 + 148, 174, 30, 19);
        draw_text_l(g, p.name, x0 + 148, 128, 32, true, C_WHITE);
        draw_text_l(g, fmt_rank(p), p.profile.flag_bytes.empty() ? x0 + 148 : x0 + 188, 174, 15, true, ac);
        draw_grade_ring(g, x1 - 82, 166, 46, 10, p.grade, p.acc, p.grade_col);
        draw_text_l(g, format_with_commas(p.score), x0 + 28, 256, 68, true, C_WHITE);
        char acb[48]; std::snprintf(acb, sizeof(acb), "%.2f%% Accuracy", p.acc);
        draw_text_l(g, acb, x0 + 30, 344, 28, true, win ? C_EMERALD : gp(205, 218, 240));
        char ub[16], rb[16]; std::snprintf(ub, sizeof(ub), "%.1f", p.ur); std::snprintf(rb, sizeof(rb), "%.2f", p.ratio);
        struct { const char* l; std::string v; } q[4] = {{"PP", std::to_string(p.pp) + "pp"}, {"COMBO", std::to_string(p.max_combo) + "x"}, {"UR", ub}, {"RATIO", rb}};
        for (int si = 0; si < 4; ++si) {
            float sx = x0 + 28 + si * 144.0f;
            draw_round_box(g, sx, 412, sx + 132, 534, 16, gp(22, 28, 46, 235));
            draw_text_c(g, q[si].l, sx + 66, 442, 13, true, C_SLATE);
            draw_text_c(g, q[si].v, sx + 66, 494, 25, true, (si == 0) ? C_AMBER : C_WHITE);
        }
    }
    draw_round_box(g, 688, 44, 1232, 566, 24, gp(14, 18, 30, 232), gp(82, 100, 138, 150), 1.0f);
    draw_cover_crop(g, cover, 706, 62, 508, 196, 16, false);
    draw_round_box(g, 706, 62, 1214, 258, 16, gp(8, 12, 22, 175));
    draw_text_c(g, d.map_title, DE_W * 0.5f, 138, 22, true, C_WHITE);
    draw_text_c(g, d.map_artist + "  •  [" + d.map_version + "]", DE_W * 0.5f, 178, 16, true, C_CYAN);
    char mc[128]; std::snprintf(mc, sizeof(mc), "★ %.2f  •  %dK  •  Mapped by %s", d.sr, d.keys, d.map_creator.c_str());
    draw_text_c(g, mc, DE_W * 0.5f, 214, 14, false, C_WHITE);
    draw_text_c(g, "WINNING MARGIN", DE_W * 0.5f, 304, 13, true, C_SLATE);
    draw_text_c(g, "+" + format_with_commas(sdiff), DE_W * 0.5f, 354, 54, true, C_EMERALD);
    char mg[64]; std::snprintf(mg, sizeof(mg), "+%.2f%% ACC   •   +%d PP", adiff, ppdiff);
    draw_text_c(g, mg, DE_W * 0.5f, 408, 18, true, C_WHITE);
    draw_round_box(g, 718, 444, 1202, 536, 16, gp(22, 28, 46, 235));
    if (d.p1.profile.global_rank > 0 && d.p2.profile.global_rank > 0) {
        draw_text_c(g, "GLOBAL RANKS", 816, 474, 13, true, C_AMBER);
        draw_text_c(g, "#" + format_with_commas(d.p1.profile.global_rank) + " vs #" + format_with_commas(d.p2.profile.global_rank), 816, 504, 16, true, C_WHITE);
    } else {
        draw_text_c(g, "PLAYERS", 816, 474, 13, true, C_AMBER);
        draw_text_c(g, "P1 vs P2", 816, 504, 16, true, C_WHITE);
    }
    { Gdiplus::Pen dp(gp(255, 255, 255, 35), 1.0f); g.DrawLine(&dp, 934.0f, 458.0f, 934.0f, 522.0f); }
    draw_text_c(g, "RULESET", 1070, 474, 13, true, C_SLATE);
    char rls[64]; std::snprintf(rls, sizeof(rls), "%s • %s • %d BPM", d.score_mode.c_str(), d.length_str.c_str(), d.bpm);
    draw_text_c(g, rls, 1070, 504, 15, true, C_CYAN);

    draw_round_box(g, 48, 586, 1232, 1016, 24, gp(14, 18, 30, 232), gp(64, 78, 110, 130), 1.0f);
    draw_text_l(g, "JUDGEMENT COMPARISON MATRIX", 78, 610, 16, true, C_SLATE);
    draw_text_r(g, d.p1.name + "  vs  " + d.p2.name, 1202, 612, 15, true, C_EMERALD);
    float cwM = (1184 - 60 - 70) / 6.0f;
    for (int ji = 0; ji < 6; ++ji) {
        float bx0 = 78 + ji * (cwM + 14);
        Gdiplus::Color jc = J_COL[ji];
        draw_round_box(g, bx0, 650, bx0 + cwM, 988, 16, gp(20, 26, 44, 235), gp(jc.GetR(), jc.GetG(), jc.GetB(), 100), 1.0f);
        draw_round_box(g, bx0 + 18, 666, bx0 + cwM - 18, 672, 3, jc);
        draw_text_c(g, J_LBL[ji], bx0 + cwM * 0.5f, 704, 20, true, jc);
        draw_text_c(g, "P1", bx0 + cwM * 0.5f, 746, 12, true, C_EMERALD);
        draw_text_c(g, format_with_commas(d.p1.counts[ji]), bx0 + cwM * 0.5f, 782, 30, true, C_WHITE);
        { Gdiplus::Pen dp(gp(255, 255, 255, 30), 1.0f); g.DrawLine(&dp, bx0 + 24, 830.0f, bx0 + cwM - 24, 830.0f); }
        draw_text_c(g, "P2", bx0 + cwM * 0.5f, 862, 12, true, C_CORAL);
        draw_text_c(g, format_with_commas(d.p2.counts[ji]), bx0 + cwM * 0.5f, 898, 30, true, gp(200, 214, 236));
        int df = d.p1.counts[ji] - d.p2.counts[ji];
        char dfb[24]; std::snprintf(dfb, sizeof(dfb), "%+d", df);
        draw_text_c(g, dfb, bx0 + cwM * 0.5f, 950, 15, true, ((ji < 2 && df > 0) || (ji == 5 && df < 0)) ? C_EMERALD : C_SLATE);
    }

    draw_round_box(g, 1252, 586, 1872, 1016, 24, gp(14, 18, 30, 232), gp(64, 78, 110, 130), 1.0f);
    draw_text_l(g, "TIMING & CONSISTENCY BENTO", 1282, 610, 16, true, C_SLATE);
    char el1[32], el2[32], urv[32], r1s[24], r2s[24], urd[32];
    std::snprintf(el1, sizeof(el1), "%d  /  %d", d.p1.early, d.p1.late);
    std::snprintf(el2, sizeof(el2), "%d  /  %d", d.p2.early, d.p2.late);
    std::snprintf(urv, sizeof(urv), "%.2f UR", std::min(d.p1.ur, d.p2.ur));
    std::snprintf(r1s, sizeof(r1s), "Ratio %.2f", d.p1.ratio);
    std::snprintf(r2s, sizeof(r2s), "Ratio %.2f", d.p2.ratio);
    std::snprintf(urd, sizeof(urd), "%.2f UR Delta", std::abs(d.p1.ur - d.p2.ur));
    int mcw = std::max(d.p1.max_combo, d.p2.max_combo);
    struct { const char* l; std::string v, s; Gdiplus::Color c; } bxs[4] = {
        {"P1 EARLY / LATE", el1, r1s, C_CYAN}, {"P2 EARLY / LATE", el2, r2s, C_CORAL},
        {"UR ADVANTAGE", urv, urd, C_EMERALD}, {"HIGHEST COMBO", std::to_string(mcw) + "x", (d.p2.max_combo > d.p1.max_combo) ? "P2 Combo Lead" : "P1 Combo Lead", C_AMBER},
    };
    for (int bi = 0; bi < 4; ++bi) {
        float bx0 = 1282 + (bi % 2) * 288.0f, by0 = 650 + (bi / 2) * 176.0f;
        draw_round_box(g, bx0, by0, bx0 + 272, by0 + 158, 16, gp(20, 26, 44, 235), gp(bxs[bi].c.GetR(), bxs[bi].c.GetG(), bxs[bi].c.GetB(), 95), 1.0f);
        draw_text_l(g, bxs[bi].l, bx0 + 20, by0 + 20, 13, true, C_SLATE);
        draw_text_l(g, bxs[bi].v, bx0 + 20, by0 + 56, 30, true, bxs[bi].c);
        draw_text_l(g, bxs[bi].s, bx0 + 20, by0 + 112, 14, false, C_WHITE);
    }
    draw_design_tag(g, "N11 — Modular Bento Grid Dashboard");
}

void draw_n12(Gdiplus::Graphics& g, const DualEndingData& d, Gdiplus::Bitmap* cover) {
    bool p1w = d.p1.score >= d.p2.score;
    int sdiff = std::abs(d.p1.score - d.p2.score);
    draw_glow(g, 560, 480, 440, gp(56, 210, 255, 52));
    draw_glow(g, DE_W - 560, 500, 420, gp(167, 139, 250, 44));
    draw_round_box(g, 390, 28, DE_W - 390, 104, 38, gp(10, 14, 24, 236), gp(110, 231, 183, 180), 2.0f);
    draw_text_c(g, "▶  " + d.map_artist + " - " + d.map_title + "  [" + d.map_version + "]", DE_W * 0.5f, 52, 20, true, C_WHITE);
    char wb[196]; std::snprintf(wb, sizeof(wb), "★ %.2f  •  %dK  •  Mapped by %s  •  WINNER: %s (+%s)", d.sr, d.keys, d.map_creator.c_str(), (p1w ? d.p1.name : d.p2.name).c_str(), format_with_commas(sdiff).c_str());
    draw_text_c(g, wb, DE_W * 0.5f, 82, 14, true, C_EMERALD);

    for (int side = 0; side < 2; ++side) {
        const auto& p = (side == 0) ? d.p1 : d.p2;
        bool win = (side == 0) ? p1w : !p1w;
        float x0 = (side == 0) ? 270.0f : 1040.0f, y0 = win ? 134.0f : 158.0f;
        float cw = 610, ch = 818, x1 = x0 + cw, y1 = y0 + ch;
        Gdiplus::Color e1 = win ? C_CYAN : C_VIOLET, e2 = win ? C_EMERALD : C_CORAL;
        draw_round_box(g, x0 + 12, y0 + 16, x1 + 12, y1 + 16, 28, gp(0, 0, 0, 155));
        draw_round_box(g, x0, y0, x1, y1, 26, gp(12, 16, 28, 242), e1, win ? 3.0f : 2.0f);
        draw_round_box(g, x0 + 18, y0 + 16, x1 - 18, y0 + 28, 6, e1);
        draw_cover_crop(g, cover, x0 + 18, y0 + 40, cw - 36, 164, 18, false);
        draw_round_box(g, x0 + 18, y0 + 40, x1 - 18, y0 + 204, 18, gp(10, 14, 24, 155));
        draw_round_box(g, x0 + 34, y0 + 54, x0 + 200, y0 + 80, 10, gp(10, 14, 24, 210), e2, 1.0f);
        draw_text_c(g, win ? "CHAMPION FOIL" : "CHALLENGER FOIL", x0 + 117, y0 + 67, 12, true, e2);
        if (p.profile.global_rank > 0) draw_text_r(g, "RANK #" + format_with_commas(p.profile.global_rank), x1 - 36, y0 + 56, 16, true, C_AMBER);
        draw_avatar(g, p.profile, p.initials, x0 + 84, y0 + 142, 48, e1);
        draw_flag(g, p.profile, x0 + 150, y0 + 156, 28, 18);
        draw_text_l(g, p.name, x0 + 150, y0 + 114, 30, true, C_WHITE);
        draw_text_l(g, fmt_rank(p), p.profile.flag_bytes.empty() ? x0 + 150 : x0 + 188, y0 + 156, 14, true, e2);

        draw_round_box(g, x0 + 24, y0 + 224, x1 - 24, y0 + 356, 18, gp(20, 26, 44, 236), gp(e1.GetR(), e1.GetG(), e1.GetB(), 125), 1.0f);
        draw_text_l(g, "FINAL SCORE", x0 + 46, y0 + 236, 12, true, C_SLATE);
        draw_text_l(g, format_with_commas(p.score), x0 + 46, y0 + 258, 56, true, C_WHITE);
        draw_grade_ring(g, x1 - 84, y0 + 290, 44, 9, p.grade, p.acc, p.grade_col);

        char ab[24]; std::snprintf(ab, sizeof(ab), "%.2f%%", p.acc);
        struct { const char* l; std::string v; Gdiplus::Color c; } pills[3] = {
            {"ACCURACY", ab, e2}, {"MAX COMBO", std::to_string(p.max_combo) + "x", C_AMBER}, {"PERFORMANCE", std::to_string(p.pp) + " pp", C_CYAN}
        };
        float pw = (cw - 48 - 20) / 3.0f;
        for (int pi = 0; pi < 3; ++pi) {
            float px0 = x0 + 24 + pi * (pw + 10);
            draw_round_box(g, px0, y0 + 372, px0 + pw, y0 + 452, 14, gp(20, 26, 44, 230));
            draw_text_c(g, pills[pi].l, px0 + pw * 0.5f, y0 + 394, 12, true, C_SLATE);
            draw_text_c(g, pills[pi].v, px0 + pw * 0.5f, y0 + 426, 23, true, pills[pi].c);
        }
        int tot = 0; for (int v : p.counts) tot += v;
        if (tot < 1) tot = 1;
        for (int ji = 0; ji < 6; ++ji) {
            float ry = y0 + 474 + ji * 40.0f;
            float bw = std::max(8.0f, static_cast<float>(p.counts[ji]) / tot * 330.0f);
            draw_text_l(g, J_LBL[ji], x0 + 30, ry, 18, true, J_COL[ji]);
            draw_round_box(g, x0 + 90, ry + 8, x0 + 440, ry + 20, 5, gp(28, 36, 56, 220));
            draw_round_box(g, x0 + 90, ry + 8, x0 + 90 + bw, ry + 20, 5, J_COL[ji]);
            draw_text_r(g, format_with_commas(p.counts[ji]), x1 - 30, ry, 19, true, C_WHITE);
        }
        { Gdiplus::Pen dp(gp(255, 255, 255, 35), 1.0f); g.DrawLine(&dp, x0 + 28, y1 - 92, x1 - 28, y1 - 92); }
        char fb[96]; std::snprintf(fb, sizeof(fb), "RATIO %.2f   •   %.2f UR   •   EARLY %d / LATE %d", p.ratio, p.ur, p.early, p.late);
        draw_text_c(g, fb, x0 + cw * 0.5f, y1 - 62, 15, true, e2);
        draw_text_c(g, "RECORDED " + p.date + "   •   MAVIER FOIL EDITION", x0 + cw * 0.5f, y1 - 30, 12, true, C_SLATE);
    }
    {
        Gdiplus::SolidBrush vb(gp(10, 14, 24, 250)); Gdiplus::Pen vp(C_AMBER, 3.0f);
        g.FillEllipse(&vb, DE_W * 0.5f - 54, 486.0f, 108.0f, 108.0f);
        g.DrawEllipse(&vp, DE_W * 0.5f - 54, 486.0f, 108.0f, 108.0f);
        draw_text_c(g, "VS", DE_W * 0.5f, 540, 28, true, C_AMBER);
    }
    draw_design_tag(g, "N12 — Holographic Trading Card Duel");
}

PlayerEndStats build_player_stats(
    const Replay& rep, const ResolvedMetadata& meta, const PlayerProfile& prof, const SimTimeline& sim, double end_ms
) {
    PlayerEndStats p;
    p.name = rep.player_name.empty() ? "Player" : rep.player_name;
    p.initials = p.name.substr(0, std::min<size_t>(2, p.name.size()));
    for (auto& c : p.initials) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    p.date = rep.date_string();
    if (p.date.empty()) p.date = "Recorded";
    p.profile = prof;
    int tot = rep.count_geki + rep.count_300 + rep.count_katu + rep.count_100 + rep.count_50 + rep.count_miss;
    if (tot > 0) {
        p.counts[0] = rep.count_geki; p.counts[1] = rep.count_300; p.counts[2] = rep.count_katu;
        p.counts[3] = rep.count_100; p.counts[4] = rep.count_50; p.counts[5] = rep.count_miss;
        p.score = static_cast<int>(rep.total_score);
        p.max_combo = static_cast<int>(rep.max_combo);
        p.acc = 100.0 * (300.0 * (p.counts[0] + p.counts[1]) + 200.0 * p.counts[2] + 100.0 * p.counts[3] + 50.0 * p.counts[4]) / (300.0 * tot);
    } else {
        std::array<int, 6> ex{};
        double hp_tmp = 1.0;
        sim.extended_stats_at(end_ms, ex, hp_tmp);
        for (int i = 0; i < 6; ++i) p.counts[i] = ex[i];
        p.score = sim.final_score;
        p.acc = sim.final_acc;
        p.max_combo = sim.max_combo_at(end_ms);
    }
    sim.early_late_at(end_ms, p.early, p.late);
    p.pp = static_cast<int>(std::llround(meta.pp_achieved));
    p.ratio = (p.counts[1] > 0) ? (static_cast<double>(p.counts[0]) / p.counts[1]) : (p.counts[0] > 0 ? 99.99 : 0.0);

    // Full-map UR
    auto evs = sim.recent_hit_events(end_ms, 1e12, 1000000);
    double sum = 0.0, sum_sq = 0.0; int cnt = 0;
    for (const auto& ev : evs) {
        if (ev.judgement == "0") continue;
        sum += ev.error_ms; sum_sq += ev.error_ms * ev.error_ms; ++cnt;
    }
    if (cnt >= 2) {
        double mean = sum / cnt;
        p.ur = 10.0 * std::sqrt(std::max(0.0, sum_sq / cnt - mean * mean));
    }

    bool silver = (rep.mods & (ModHidden | ModFlashlight | ModFadeIn)) != 0;
    if (p.acc >= 99.999) { p.grade = "SS"; p.grade_col = silver ? ColorRGBA{232, 240, 255, 255} : ColorRGBA{255, 215, 64, 255}; }
    else if (p.acc >= 95.0) { p.grade = "S"; p.grade_col = silver ? ColorRGBA{226, 236, 252, 255} : ColorRGBA{255, 210, 60, 255}; }
    else if (p.acc >= 90.0) { p.grade = "A"; p.grade_col = {74, 222, 128, 255}; }
    else if (p.acc >= 80.0) { p.grade = "B"; p.grade_col = {56, 189, 248, 255}; }
    else if (p.acc >= 70.0) { p.grade = "C"; p.grade_col = {192, 132, 252, 255}; }
    else { p.grade = "D"; p.grade_col = {248, 113, 113, 255}; }
    return p;
}

} // namespace

DualEndingData build_dual_ending_data(
    const Beatmap& bm, const Replay& rep1, const Replay& rep2,
    const ResolvedMetadata& meta1, const ResolvedMetadata& meta2,
    const PlayerProfile& prof1, const PlayerProfile& prof2,
    const SimTimeline& sim1, const SimTimeline& sim2, const std::vector<double>& strains
) {
    DualEndingData d;
    d.map_title = meta1.title_unicode;
    d.map_artist = meta1.artist_unicode;
    d.map_version = meta1.version;
    d.map_creator = meta1.creator;
    d.keys = bm.key_count;
    d.sr = meta1.star_rating;
    d.hp = bm.hp_drain;
    d.od = bm.overall_difficulty;
    double bpm = 0.0;
    for (const auto& tp : bm.timing_points) {
        if (tp.uninherited && tp.beat_length > 0.0) bpm = std::max(bpm, 60000.0 / tp.beat_length);
    }
    d.bpm = static_cast<int>(std::llround(bpm));
    int ls = std::max(0, static_cast<int>((bm.last_object_time - bm.first_object_time) / 1000.0));
    char lb[16]; std::snprintf(lb, sizeof(lb), "%d:%02d", ls / 60, ls % 60);
    d.length_str = lb;
    d.score_mode = (sim1.score_mode == "v2") ? "ScoreV2" : ((sim1.score_mode == "lazer") ? "Lazer" : "ScoreV1");
    d.strains = strains;
    if (!bm.bg_filename.empty() && !bm.directory.empty()) {
        auto u8s = (fs::u8path(bm.directory) / fs::u8path(bm.bg_filename)).u8string();
        d.cover_path.assign(reinterpret_cast<const char*>(u8s.data()), u8s.size());
    }
    double end_ms = bm.last_object_time + 5000.0;
    d.p1 = build_player_stats(rep1, meta1, prof1, sim1, end_ms);
    d.p2 = build_player_stats(rep2, meta2, prof2, sim2, end_ms);
    return d;
}

RGBAImage render_dual_ending_screen(const std::string& design, const DualEndingData& data) {
    de_ensure_gdiplus();
    Gdiplus::Bitmap bmp(DE_W, DE_H, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(gp(8, 10, 18, 148));

    auto cover = bitmap_from_file(data.cover_path);
    if (design == "n2") draw_n2(g, data);
    else if (design == "n3") draw_n3(g, data);
    else if (design == "n4") draw_n4(g, data);
    else if (design == "n5") draw_n5(g, data);
    else if (design == "n6") draw_n6(g, data);
    else if (design == "n7") draw_n7(g, data);
    else if (design == "n8") draw_n8(g, data, cover.get());
    else if (design == "n9") draw_n9(g, data);
    else if (design == "n10") draw_n10(g, data);
    else if (design == "n11") draw_n11(g, data, cover.get());
    else if (design == "n12") draw_n12(g, data, cover.get());
    else draw_n1(g, data);

    RGBAImage out{DE_W, DE_H, std::vector<uint8_t>(static_cast<size_t>(DE_W) * DE_H * 4)};
    Gdiplus::BitmapData bd;
    Gdiplus::Rect rc(0, 0, DE_W, DE_H);
    if (bmp.LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) != Gdiplus::Ok) return {};
    for (int y = 0; y < DE_H; ++y) {
        const uint8_t* src = static_cast<const uint8_t*>(bd.Scan0) + y * bd.Stride;
        uint8_t* dst = &out.pixels[static_cast<size_t>(y) * DE_W * 4];
        for (int x = 0; x < DE_W; ++x) {
            dst[x * 4 + 0] = src[x * 4 + 2];
            dst[x * 4 + 1] = src[x * 4 + 1];
            dst[x * 4 + 2] = src[x * 4 + 0];
            dst[x * 4 + 3] = src[x * 4 + 3];
        }
    }
    bmp.UnlockBits(&bd);
    return out;
}

} // namespace mc
