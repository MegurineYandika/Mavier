#include "skin.hpp"
#include "zip_mini.hpp"

#include <windows.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace mc {

namespace {

struct GdiPlusInit {
    ULONG_PTR token = 0;
    GdiPlusInit() {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&token, &input, nullptr);
    }
    ~GdiPlusInit() {
        if (token) Gdiplus::GdiplusShutdown(token);
    }
};

void ensure_gdiplus() {
    static GdiPlusInit init;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

std::string to_lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c == '\\') c = '/';
    }
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

RGBAImage decode_bitmap_gdiplus(Gdiplus::Bitmap* bmp, int max_w, int max_h) {
    RGBAImage out;
    if (!bmp || bmp->GetLastStatus() != Gdiplus::Ok) return out;
    int w = static_cast<int>(bmp->GetWidth());
    int h = static_cast<int>(bmp->GetHeight());
    if (w <= 0 || h <= 0) return out;

    int tw = w, th = h;
    if ((max_w > 0 && w > max_w) || (max_h > 0 && h > max_h)) {
        double sx = (max_w > 0) ? (static_cast<double>(max_w) / w) : 1.0;
        double sy = (max_h > 0) ? (static_cast<double>(max_h) / h) : 1.0;
        double sc = std::min(sx, sy);
        tw = std::max(1, static_cast<int>(std::lround(w * sc)));
        th = std::max(1, static_cast<int>(std::lround(h * sc)));
        if (h > w * 8 && max_w > 0 && w <= max_w && max_h > 0) {
            tw = w;
            th = max_h;
        }
    }

    Gdiplus::Bitmap dst(tw, th, PixelFormat32bppARGB);
    {
        Gdiplus::Graphics g(&dst);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
        g.DrawImage(bmp, 0, 0, tw, th);
    }

    Gdiplus::BitmapData bd;
    Gdiplus::Rect rc(0, 0, tw, th);
    if (dst.LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) != Gdiplus::Ok) {
        return out;
    }

    out.width = tw;
    out.height = th;
    out.pixels.resize(static_cast<size_t>(tw) * th * 4);
    for (int y = 0; y < th; ++y) {
        const uint8_t* src = static_cast<const uint8_t*>(bd.Scan0) + y * bd.Stride;
        uint8_t* d = &out.pixels[static_cast<size_t>(y) * tw * 4];
        for (int x = 0; x < tw; ++x) {
            // BGRA -> RGBA
            d[x * 4 + 0] = src[x * 4 + 2];
            d[x * 4 + 1] = src[x * 4 + 1];
            d[x * 4 + 2] = src[x * 4 + 0];
            d[x * 4 + 3] = src[x * 4 + 3];
        }
    }
    dst.UnlockBits(&bd);
    return out;
}

RGBAImage decode_image_bytes(const std::vector<uint8_t>& data, int max_w = 256, int max_h = 256) {
    ensure_gdiplus();
    if (data.empty()) return {};
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, data.size());
    if (!hMem) return {};
    void* pMem = GlobalLock(hMem);
    std::memcpy(pMem, data.data(), data.size());
    GlobalUnlock(hMem);

    IStream* stream = nullptr;
    if (CreateStreamOnHGlobal(hMem, TRUE, &stream) != S_OK) {
        GlobalFree(hMem);
        return {};
    }
    Gdiplus::Bitmap bmp(stream);
    RGBAImage res = decode_bitmap_gdiplus(&bmp, max_w, max_h);
    stream->Release();
    return res;
}

RGBAImage flip_vertical_rgba(const RGBAImage& src) {
    if (src.width <= 0 || src.height <= 0) return {};
    RGBAImage dst{src.width, src.height, std::vector<uint8_t>(src.pixels.size())};
    size_t row = static_cast<size_t>(src.width) * 4;
    for (int y = 0; y < src.height; ++y) {
        std::memcpy(&dst.pixels[static_cast<size_t>(y) * row],
                    &src.pixels[static_cast<size_t>(src.height - 1 - y) * row], row);
    }
    return dst;
}

RGBAImage make_solid_rect(int w, int h, ColorRGBA c, int border = 0) {
    RGBAImage img{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 0)};
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            bool is_b = border > 0 && (x < border || y < border || x >= w - border || y >= h - border);
            uint8_t r = is_b ? 255 : c.r;
            uint8_t g = is_b ? 255 : c.g;
            uint8_t b = is_b ? 255 : c.b;
            size_t idx = (static_cast<size_t>(y) * w + x) * 4;
            img.pixels[idx + 0] = r;
            img.pixels[idx + 1] = g;
            img.pixels[idx + 2] = b;
            img.pixels[idx + 3] = c.a;
        }
    }
    return img;
}

ColorRGBA column_palette_color(int col, int keys) {
    if (keys % 2 == 1 && col == keys / 2) {
        return ColorRGBA{250, 204, 21, 255};
    }
    int dist = std::min(col, keys - 1 - col);
    return (dist % 2 == 0) ? ColorRGBA{240, 244, 252, 255} : ColorRGBA{56, 189, 248, 255};
}

} // namespace

TextureAtlas::TextureAtlas(int w, int h) : width(w), height(h), pixels(static_cast<size_t>(w) * h * 4, 0) {}

UVRect TextureAtlas::add(const std::string& name, const RGBAImage& img, bool pad) {
    if (img.width <= 0 || img.height <= 0) return UVRect{};
    // Simple shelf packer stored in member state via static cursor? Use per-instance scan!
    // Track shelf positions cleanly via static map keyed by this pointer or store on entries:
    static std::map<const TextureAtlas*, std::pair<int, int>> shelf;
    static std::map<const TextureAtlas*, int> row_h;
    auto& cur = shelf[this];
    int& rh = row_h[this];

    int pw = img.width + 2;
    int ph = img.height + 2;
    if (cur.first + pw + 2 > width) {
        cur.first = 0;
        cur.second += rh + 2;
        rh = 0;
    }
    if (cur.second + ph + 2 > height) {
        return UVRect{};
    }
    int ox = cur.first + 1;
    int oy = cur.second + 1;
    for (int y = 0; y < img.height; ++y) {
        uint8_t* dst = &pixels[(static_cast<size_t>(oy + y) * width + ox) * 4];
        const uint8_t* src = &img.pixels[static_cast<size_t>(y) * img.width * 4];
        std::memcpy(dst, src, static_cast<size_t>(img.width) * 4);
        std::memcpy(dst - 4, src, 4);
        std::memcpy(dst + static_cast<size_t>(img.width) * 4, src + static_cast<size_t>(img.width - 1) * 4, 4);
    }
    // Extrude 1px top and bottom rows (with corners) to eliminate bilinear seam at cap/body boundary
    std::memcpy(
        &pixels[(static_cast<size_t>(oy - 1) * width + (ox - 1)) * 4],
        &pixels[(static_cast<size_t>(oy) * width + (ox - 1)) * 4],
        static_cast<size_t>(img.width + 2) * 4
    );
    std::memcpy(
        &pixels[(static_cast<size_t>(oy + img.height) * width + (ox - 1)) * 4],
        &pixels[(static_cast<size_t>(oy + img.height - 1) * width + (ox - 1)) * 4],
        static_cast<size_t>(img.width + 2) * 4
    );
    cur.first += pw + 2;
    rh = std::max(rh, ph);

    float pad_y = (pad && img.height > 2) ? (0.5f / height) : 0.0f;
    UVRect uv{
        (static_cast<float>(ox) + 0.25f) / width,
        (static_cast<float>(oy) + 0.25f) / height + pad_y,
        (static_cast<float>(ox + img.width) - 0.25f) / width,
        (static_cast<float>(oy + img.height) - 0.25f) / height - pad_y,
        static_cast<float>(img.width) / std::max(1, img.height),
    };
    entries[name] = uv;
    return uv;
}

SkinTextures load_skin(const std::string& skin_path, int key_count) {
    SkinTextures sk;
    key_count = std::clamp(key_count, 1, 10);
    sk.layout.keys = key_count;
    double def_w = key_count <= 4 ? 54.0 : (key_count <= 7 ? 42.0 : 34.0);
    sk.layout.column_widths.assign(key_count, def_w);
    sk.layout.column_spacing.assign(std::max(0, key_count - 1), 0.0);
    sk.layout.column_colors.assign(key_count, ColorRGBA{12, 16, 26, 215});

    zip::Archive arc;
    bool is_zip = false;
    bool is_dir = false;
    fs::path dir_path;
    if (!skin_path.empty()) {
        std::error_code ec;
        fs::path sp = fs::path(skin_path);
        if (fs::is_directory(sp, ec)) {
            is_dir = true;
            dir_path = sp;
        } else if (fs::is_regular_file(sp, ec)) {
            is_zip = arc.open(skin_path);
        }
    }

    auto read_skin_file = [&](const std::string& rel, std::vector<uint8_t>& out) -> bool {
        if (is_dir) {
            fs::path p = dir_path / fs::path(rel);
            std::error_code ec;
            if (!fs::is_regular_file(p, ec)) return false;
            std::ifstream ifs(p, std::ios::binary | std::ios::ate);
            if (!ifs) return false;
            size_t sz = static_cast<size_t>(ifs.tellg());
            ifs.seekg(0);
            out.resize(sz);
            ifs.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(sz));
            return true;
        }
        if (is_zip) return arc.read_file(rel, out);
        return false;
    };

    std::map<std::string, std::string> note_img_names, key_up_names, key_dn_names;
    std::map<std::string, std::string> head_names, body_names, tail_names, judge_names;

    std::vector<uint8_t> ini_bytes;
    if (read_skin_file("skin.ini", ini_bytes)) {
        std::string ini_txt(ini_bytes.begin(), ini_bytes.end());
        std::istringstream iss(ini_txt);
        std::string line, section;
        bool in_matching_mania = false;
        while (std::getline(iss, line)) {
            std::string t = trim(line);
            if (t.empty() || t.rfind("//", 0) == 0) continue;
            if (t.front() == '[' && t.back() == ']') {
                section = t.substr(1, t.size() - 2);
                in_matching_mania = false;
                continue;
            }
            if (section != "Mania") continue;
            size_t col = t.find(':');
            if (col == std::string::npos) continue;
            std::string k = trim(t.substr(0, col));
            std::string v = trim(t.substr(col + 1));
            if (k == "Keys") {
                in_matching_mania = (std::atoi(v.c_str()) == key_count);
                continue;
            }
            if (!in_matching_mania) continue;
            if (k == "HitPosition") sk.layout.hit_position = std::clamp(std::atof(v.c_str()), 240.0, 480.0);
            else if (k == "LightPosition") sk.layout.light_position = std::atof(v.c_str());
            else if (k == "ScorePosition") sk.layout.score_position = std::atof(v.c_str());
            else if (k == "ComboPosition") sk.layout.combo_position = std::atof(v.c_str());
            else if (k == "ColumnLineWidth") {
                size_t comma = v.find(',');
                std::string first = (comma == std::string::npos) ? v : v.substr(0, comma);
                double clw = std::atof(first.c_str());
                if (clw >= 0.0) sk.layout.column_line_width = clw;
            }
            else if (k == "KeysUnderNotes") sk.layout.keys_under_notes = (std::atoi(v.c_str()) != 0);
            else if (k == "JudgementLine") sk.layout.judgement_line = (std::atoi(v.c_str()) != 0);
            else if (k == "ColumnWidth") {
                std::istringstream vs(v);
                std::string tok;
                int idx = 0;
                while (std::getline(vs, tok, ',') && idx < key_count) {
                    double w = std::atof(tok.c_str());
                    if (w > 5.0) sk.layout.column_widths[idx] = w;
                    ++idx;
                }
            } else if (k == "ColumnSpacing") {
                std::istringstream vs(v);
                std::string tok;
                int idx = 0;
                while (std::getline(vs, tok, ',') && idx < static_cast<int>(sk.layout.column_spacing.size())) {
                    sk.layout.column_spacing[idx] = std::max(0.0, std::atof(tok.c_str()));
                    ++idx;
                }
            } else if (k == "WidthForNoteHeightScale") {
                sk.layout.width_for_note_height_scale = std::max(0.0, std::atof(v.c_str()));
            } else if (k.rfind("NoteImage", 0) == 0) {
                std::string rest = k.substr(9);
                if (rest.size() >= 2 && rest.back() == 'H') head_names[rest.substr(0, rest.size() - 1)] = v;
                else if (rest.size() >= 2 && rest.back() == 'L') body_names[rest.substr(0, rest.size() - 1)] = v;
                else if (rest.size() >= 2 && rest.back() == 'T') tail_names[rest.substr(0, rest.size() - 1)] = v;
                else note_img_names[rest] = v;
            } else if (k.rfind("KeyImage", 0) == 0) {
                std::string rest = k.substr(8);
                if (rest.size() >= 2 && rest.back() == 'D') key_dn_names[rest.substr(0, rest.size() - 1)] = v;
                else key_up_names[rest] = v;
            } else if (k == "Hit300g" || k == "Hit300" || k == "Hit200" || k == "Hit100" || k == "Hit50" || k == "Hit0") {
                judge_names[to_lower(k)] = v;
            }
        }
    }

    auto load_skin_img_info = [&](const std::string& base_name, int max_w, int max_h, int& out_orig_h, bool& out_2x) -> RGBAImage {
        out_orig_h = 0;
        out_2x = false;
        if (base_name.empty()) return {};
        std::vector<uint8_t> data;
        const struct { const char* suf; bool is2x; } cands[3] = {{"@2x.png", true}, {".png", false}, {".jpg", false}};
        for (const auto& cnd : cands) {
            std::string cand = base_name;
            if (to_lower(cand).find(".png") == std::string::npos) cand += cnd.suf;
            if (read_skin_file(cand, data)) {
                // Read original height before resize
                HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, data.size());
                if (hMem) {
                    void* pMem = GlobalLock(hMem);
                    std::memcpy(pMem, data.data(), data.size());
                    GlobalUnlock(hMem);
                    IStream* stream = nullptr;
                    if (CreateStreamOnHGlobal(hMem, TRUE, &stream) == S_OK) {
                        ensure_gdiplus();
                        Gdiplus::Bitmap bmp(stream);
                        if (bmp.GetLastStatus() == Gdiplus::Ok) {
                            out_orig_h = static_cast<int>(bmp.GetHeight());
                            out_2x = cnd.is2x;
                            auto im = decode_bitmap_gdiplus(&bmp, max_w, max_h);
                            stream->Release();
                            if (im.width > 0) return im;
                        } else {
                            stream->Release();
                        }
                    } else {
                        GlobalFree(hMem);
                    }
                }
            }
        }
        return {};
    };
    auto load_skin_img = [&](const std::string& base_name, int max_w = 256, int max_h = 256) -> RGBAImage {
        int oh = 0; bool is2x = false;
        return load_skin_img_info(base_name, max_w, max_h, oh, is2x);
    };

    sk.key_up.resize(key_count);
    sk.key_down.resize(key_count);
    sk.key_up_logical_h.assign(key_count, std::max(48.0, 480.0 - sk.layout.hit_position));
    sk.key_down_logical_h.assign(key_count, std::max(48.0, 480.0 - sk.layout.hit_position));
    sk.note_normal.resize(key_count);
    sk.note_head.resize(key_count);
    sk.note_body.resize(key_count);
    sk.note_tail.resize(key_count);
    sk.body_has_top_cap.assign(key_count, false);

    for (int c = 0; c < key_count; ++c) {
        std::string cs = std::to_string(c);
        std::string alt = (c % 2 == 0) ? "1" : "2";
        ColorRGBA pal = column_palette_color(c, key_count);

        int ku_oh = 0, kd_oh = 0;
        bool ku_2x = false, kd_2x = false;
        RGBAImage ku = load_skin_img_info(key_up_names[cs], 256, 1024, ku_oh, ku_2x);
        if (ku.width == 0) ku = load_skin_img_info("mania-key" + alt, 256, 1024, ku_oh, ku_2x);
        if (ku.width == 0) {
            ku = make_solid_rect(64, 78, ColorRGBA{24, 30, 44, 230}, 2);
        } else {
            sk.key_up_logical_h[c] = ku_oh * (ku_2x ? 0.3125 : 0.625);
        }
        sk.key_up[c] = std::move(ku);

        RGBAImage kd = load_skin_img_info(key_dn_names[cs], 256, 1024, kd_oh, kd_2x);
        if (kd.width == 0) kd = load_skin_img_info("mania-key" + alt + "D", 256, 1024, kd_oh, kd_2x);
        if (kd.width == 0) {
            kd = make_solid_rect(64, 78, ColorRGBA{pal.r, pal.g, pal.b, 200}, 2);
        } else {
            sk.key_down_logical_h[c] = kd_oh * (kd_2x ? 0.3125 : 0.625);
        }
        sk.key_down[c] = std::move(kd);

        RGBAImage nn = load_skin_img(note_img_names[cs], 256, 256);
        if (nn.width == 0) nn = load_skin_img("mania-note" + alt, 256, 256);
        if (nn.width == 0) nn = make_solid_rect(64, 28, pal, 1);
        sk.note_normal[c] = nn;

        RGBAImage nh = load_skin_img(head_names[cs], 256, 256);
        sk.note_head[c] = (nh.width > 0) ? std::move(nh) : nn;

        int nl_oh = 0; bool nl_2x = false;
        RGBAImage nb = load_skin_img_info(body_names[cs], 256, 512, nl_oh, nl_2x);
        if (nb.width == 0) nb = load_skin_img_info("mania-note" + alt + "L", 256, 512, nl_oh, nl_2x);
        RGBAImage nt = load_skin_img(tail_names[cs], 256, 256);
        if (nt.width == 0) nt = load_skin_img("mania-note" + alt + "T", 256, 256);

        bool tail_from_cap = false;
        if (nb.width > 0 && nl_oh > 2048) {
            std::string raw_nm = body_names[cs].empty() ? ("mania-note" + alt + "L") : body_names[cs];
            std::vector<uint8_t> raw_data;
            for (const char* suf : {"@2x.png", ".png"}) {
                std::string cand = raw_nm;
                if (to_lower(cand).find(".png") == std::string::npos) cand += suf;
                if (read_skin_file(cand, raw_data)) {
                    RGBAImage full_im = decode_image_bytes(raw_data, 0, 0);
                    if (full_im.height > 2048 && full_im.width > 0) {
                        size_t row = static_cast<size_t>(full_im.width) * 4;
                        int ref_y = full_im.height / 2;
                        const uint8_t* ref_ptr = &full_im.pixels[static_cast<size_t>(ref_y) * row];
                        int cap_end_y = std::min(256, full_im.height / 2);
                        int max_scan = std::min(2048, full_im.height - 2);
                        for (int y = 0; y < max_scan; ++y) {
                            const uint8_t* rp = &full_im.pixels[static_cast<size_t>(y) * row];
                            bool same = true;
                            for (size_t xi = 0; xi < row; ++xi) {
                                int d = static_cast<int>(rp[xi]) - static_cast<int>(ref_ptr[xi]);
                                if (d < -2 || d > 2) { same = false; break; }
                            }
                            if (same) { cap_end_y = y; break; }
                        }
                        int cap_h = std::clamp(cap_end_y + 2, 16, full_im.height / 2);
                        int body_h = std::min(64, full_im.height - cap_h);
                        RGBAImage cap_im{full_im.width, cap_h, std::vector<uint8_t>(full_im.pixels.begin(), full_im.pixels.begin() + cap_h * row)};
                        RGBAImage body_im{full_im.width, body_h, std::vector<uint8_t>(full_im.pixels.begin() + cap_h * row, full_im.pixels.begin() + (cap_h + body_h) * row)};
                        nb = std::move(body_im);
                        uint8_t max_a = 0;
                        for (size_t pi = 3; pi < nt.pixels.size(); pi += 4) max_a = std::max(max_a, nt.pixels[pi]);
                        if (nt.width == 0 || max_a < 8) {
                            nt = std::move(cap_im);
                            tail_from_cap = true;
                            sk.body_has_top_cap[c] = true;
                        }
                    }
                    break;
                }
            }
        }
        if (nb.width == 0) nb = make_solid_rect(52, 64, ColorRGBA{pal.r, pal.g, pal.b, 150}, 0);
        sk.note_body[c] = std::move(nb);
        if (nt.width > 0) {
            uint8_t max_a = 0;
            for (size_t pi = 3; pi < nt.pixels.size(); pi += 4) max_a = std::max(max_a, nt.pixels[pi]);
            if (max_a >= 8) {
                sk.note_tail[c] = tail_from_cap ? std::move(nt) : flip_vertical_rgba(nt);
            } else {
                sk.note_tail[c] = flip_vertical_rgba(sk.note_head[c]);
            }
        } else {
            sk.note_tail[c] = flip_vertical_rgba(sk.note_head[c]);
        }
    }

    auto make_judge = [&](const std::string& txt, Gdiplus::Color col) -> RGBAImage {
        ensure_gdiplus();
        int w = 280, h = 68;
        Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
        Gdiplus::Graphics g(&bmp);
        g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
        Gdiplus::FontFamily ff(L"Segoe UI");
        Gdiplus::Font font(&ff, 34, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat sf;
        sf.SetAlignment(Gdiplus::StringAlignmentCenter);
        sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        Gdiplus::RectF rc(0, 0, static_cast<float>(w), static_cast<float>(h));
        Gdiplus::SolidBrush sh(Gdiplus::Color(180, 0, 0, 0));
        Gdiplus::RectF rcs(2, 2, static_cast<float>(w), static_cast<float>(h));
        g.DrawString(utf8_to_wide(txt).c_str(), -1, &font, rcs, &sf, &sh);
        Gdiplus::SolidBrush br(col);
        g.DrawString(utf8_to_wide(txt).c_str(), -1, &font, rc, &sf, &br);
        return decode_bitmap_gdiplus(&bmp, 0, 0);
    };

    auto load_judge = [&](const char* ini_key, const char* def_name, const std::string& fallback_txt, Gdiplus::Color col) -> RGBAImage {
        std::string custom;
        auto it = judge_names.find(ini_key);
        if (it != judge_names.end()) custom = it->second;
        if (!custom.empty()) {
            RGBAImage img = load_skin_img(custom, 512, 256);
            if (img.width > 0) return img;
        }
        RGBAImage img = load_skin_img(def_name, 512, 256);
        if (img.width > 0) return img;
        return make_judge(fallback_txt, col);
    };

    sk.judgements["300g"] = load_judge("hit300g", "mania-hit300g", "MARVELOUS!", Gdiplus::Color(255, 130, 235, 255));
    sk.judgements["300"]  = load_judge("hit300",  "mania-hit300",  "PERFECT",    Gdiplus::Color(255, 255, 220, 90));
    sk.judgements["200"]  = load_judge("hit200",  "mania-hit200",  "GREAT",      Gdiplus::Color(255, 110, 235, 140));
    sk.judgements["100"]  = load_judge("hit100",  "mania-hit100",  "GOOD",       Gdiplus::Color(255, 100, 175, 255));
    sk.judgements["50"]   = load_judge("hit50",   "mania-hit50",   "BAD",        Gdiplus::Color(255, 215, 140, 255));
    sk.judgements["0"]    = load_judge("hit0",    "mania-hit0",    "MISS",       Gdiplus::Color(255, 255, 85, 95));

    sk.stage_left = load_skin_img("mania-stage-left");
    sk.has_stage_left = (sk.stage_left.width > 0);
    sk.stage_right = load_skin_img("mania-stage-right");
    sk.has_stage_right = (sk.stage_right.width > 0);
    sk.stage_hint = load_skin_img("mania-stage-hint");
    sk.has_stage_hint = (sk.stage_hint.width > 0);
    sk.stage_light = load_skin_img("mania-stage-light");
    if (sk.stage_light.width == 0) {
        RGBAImage sl{32, 128, std::vector<uint8_t>(32 * 128 * 4, 0)};
        for (int y = 0; y < 128; ++y) {
            double t = static_cast<double>(y) / 127.0;
            uint8_t a = static_cast<uint8_t>(std::lround(t * t * 140.0));
            for (int x = 0; x < 32; ++x) {
                size_t idx = (static_cast<size_t>(y) * 32 + x) * 4;
                sl.pixels[idx + 0] = 130; sl.pixels[idx + 1] = 215; sl.pixels[idx + 2] = 255; sl.pixels[idx + 3] = a;
            }
        }
        sk.stage_light = std::move(sl);
    }
    sk.has_stage_light = true;

    sk.lighting = load_skin_img("lighting");
    if (sk.lighting.width == 0) {
        sk.lighting = make_solid_rect(96, 96, ColorRGBA{140, 225, 255, 160}, 0);
    }
    sk.has_lighting = true;
    return sk;
}

RGBAImage load_background(const Beatmap& bm, int width, int height, double bg_dim) {
    if (bg_dim >= 0.999) {
        return RGBAImage{};
    }
    ensure_gdiplus();
    RGBAImage bg{width, height, std::vector<uint8_t>(static_cast<size_t>(width) * height * 4, 0)};
    Gdiplus::Bitmap canvas(width, height, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&canvas);
    g.Clear(Gdiplus::Color(255, 12, 14, 22));

    if (!bm.bg_filename.empty()) {
        fs::path p = fs::path(bm.directory) / fs::path(bm.bg_filename);
        std::error_code ec;
        if (fs::is_regular_file(p, ec)) {
            Gdiplus::Bitmap src(utf8_to_wide(p.string()).c_str());
            if (src.GetLastStatus() == Gdiplus::Ok) {
                double sw = static_cast<double>(src.GetWidth());
                double sh = static_cast<double>(src.GetHeight());
                double scale = std::max(width / std::max(1.0, sw), height / std::max(1.0, sh));
                int dw = static_cast<int>(std::lround(sw * scale));
                int dh = static_cast<int>(std::lround(sh * scale));
                int dx = (width - dw) / 2;
                int dy = (height - dh) / 2;
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBilinear);
                g.DrawImage(&src, dx, dy, dw, dh);
            }
        }
    }
    int alpha = static_cast<int>(std::lround(std::clamp(bg_dim, 0.0, 1.0) * 255.0));
    Gdiplus::SolidBrush dim_br(Gdiplus::Color(alpha, 0, 0, 0));
    g.FillRectangle(&dim_br, 0, 0, width, height);
    return decode_bitmap_gdiplus(&canvas, 0, 0);
}

RGBAImage render_intro_card(const ResolvedMetadata& meta, const PlayerProfile& prof) {
    ensure_gdiplus();
    const int w = 860, h = 230;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);

    Gdiplus::SolidBrush bg(Gdiplus::Color(228, 14, 17, 28));
    Gdiplus::Pen border(Gdiplus::Color(190, 110, 205, 255), 2.0f);
    g.FillRectangle(&bg, 4, 4, w - 8, h - 8);
    g.DrawRectangle(&border, 4, 4, w - 8, h - 8);

    Gdiplus::SolidBrush accent(Gdiplus::Color(255, 90, 215, 255));
    g.FillRectangle(&accent, 18, 22, 8, h - 44);

    // Windows CJK-capable fallback font (Meiryo / Yu Gothic UI / Segoe UI)
    Gdiplus::FontFamily ff(L"Yu Gothic UI");
    Gdiplus::Font f_title(&ff, 30, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_sub(&ff, 20, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font f_badge(&ff, 18, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

    Gdiplus::SolidBrush wh(Gdiplus::Color(255, 248, 250, 252));
    Gdiplus::SolidBrush mut(Gdiplus::Color(255, 176, 188, 210));
    Gdiplus::SolidBrush gold(Gdiplus::Color(255, 250, 204, 21));
    Gdiplus::SolidBrush sky(Gdiplus::Color(255, 110, 215, 255));

    g.DrawString(utf8_to_wide(meta.title_unicode).c_str(), -1, &f_title, Gdiplus::PointF(44, 24), &wh);
    g.DrawString(utf8_to_wide(meta.artist_unicode).c_str(), -1, &f_sub, Gdiplus::PointF(44, 72), &mut);
    std::string diff_line = "[" + meta.version + "]  •  Mapped by " + meta.creator;
    g.DrawString(utf8_to_wide(diff_line).c_str(), -1, &f_sub, Gdiplus::PointF(44, 108), &mut);

    char sr_buf[64], pp_buf[64];
    std::snprintf(sr_buf, sizeof(sr_buf), "★ %.2f", meta.star_rating);
    std::snprintf(pp_buf, sizeof(pp_buf), "%d pp", static_cast<int>(std::llround(meta.pp_achieved)));
    g.DrawString(utf8_to_wide(sr_buf).c_str(), -1, &f_badge, Gdiplus::PointF(44, 162), &gold);
    g.DrawString(utf8_to_wide(pp_buf).c_str(), -1, &f_badge, Gdiplus::PointF(150, 162), &sky);

    std::string mods_str;
    for (const auto& m : meta.mod_badges) {
        if (!mods_str.empty()) mods_str += " ";
        mods_str += m;
    }
    g.DrawString(utf8_to_wide(mods_str).c_str(), -1, &f_badge, Gdiplus::PointF(260, 162), &wh);

    if (!prof.username.empty() && (prof.global_rank > 0 || !prof.country_code.empty())) {
        std::string ptxt = prof.username;
        if (prof.global_rank > 0) ptxt += "  #" + format_with_commas(prof.global_rank);
        if (!prof.country_code.empty()) ptxt += " [" + prof.country_code + "]";
        Gdiplus::Font f_sm(&ff, 16, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
        Gdiplus::StringFormat rsf;
        rsf.SetAlignment(Gdiplus::StringAlignmentFar);
        rsf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        rsf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        Gdiplus::SolidBrush pcol(Gdiplus::Color(245, 210, 234, 255));
        float text_right = w - 26.0f;
        RGBAImage flag_img = decode_image_bytes(prof.flag_bytes, 48, 32);
        if (flag_img.width > 0 && flag_img.height > 0) {
            Gdiplus::Bitmap fb(flag_img.width, flag_img.height, PixelFormat32bppARGB);
            Gdiplus::BitmapData fbd;
            Gdiplus::Rect frc(0, 0, flag_img.width, flag_img.height);
            if (fb.LockBits(&frc, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &fbd) == Gdiplus::Ok) {
                for (int y = 0; y < flag_img.height; ++y) {
                    const uint8_t* s = &flag_img.pixels[static_cast<size_t>(y) * flag_img.width * 4];
                    uint8_t* d = static_cast<uint8_t*>(fbd.Scan0) + y * fbd.Stride;
                    for (int x = 0; x < flag_img.width; ++x) {
                        d[x * 4 + 0] = s[x * 4 + 2];
                        d[x * 4 + 1] = s[x * 4 + 1];
                        d[x * 4 + 2] = s[x * 4 + 0];
                        d[x * 4 + 3] = s[x * 4 + 3];
                    }
                }
                fb.UnlockBits(&fbd);
                g.DrawImage(&fb, w - 52.0f, 162.0f, 24.0f, 16.0f);
                text_right = w - 60.0f;
            }
        }
        Gdiplus::RectF prc(430.0f, 152.0f, text_right - 430.0f, 36.0f);
        g.DrawString(utf8_to_wide(ptxt).c_str(), -1, &f_sm, prc, &rsf, &pcol);
    }

    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

GlyphAtlas build_hud_glyph_atlas(int font_size) {
    ensure_gdiplus();
    GlyphAtlas atlas;
    const std::string chars = "0123456789.,%x+-pKPSMAXRU*: ELYTVFGBDINOCHZWQ/";
    int cell_w = font_size;
    int cell_h = static_cast<int>(font_size * 1.45);
    int total_w = cell_w * static_cast<int>(chars.size());
    atlas.line_height = cell_h;

    Gdiplus::Bitmap bmp(total_w, cell_h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font font(&ff, static_cast<float>(font_size), Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::SolidBrush sh(Gdiplus::Color(170, 0, 0, 0));
    Gdiplus::SolidBrush wh(Gdiplus::Color(255, 255, 255, 255));

    for (size_t i = 0; i < chars.size(); ++i) {
        char ch = chars[i];
        int x0 = static_cast<int>(i) * cell_w;
        std::wstring ws(1, static_cast<wchar_t>(ch));
        std::wstring mws = (ch == ' ') ? L"0" : ws;

        Gdiplus::RectF box;
        g.MeasureString(mws.c_str(), 1, &font, Gdiplus::PointF(0, 0), &box);
        float adv = std::max(10.0f, box.Width * 0.72f);
        if (ch != ' ') {
            g.DrawString(ws.c_str(), 1, &font, Gdiplus::PointF(static_cast<float>(x0 + 6), 6.0f), &sh);
            g.DrawString(ws.c_str(), 1, &font, Gdiplus::PointF(static_cast<float>(x0 + 4), 4.0f), &wh);
        }
        float gw = std::clamp(adv + 10.0f, 12.0f, static_cast<float>(cell_w - 2));
        float u0 = static_cast<float>(x0 + 2) / total_w;
        float u1 = static_cast<float>(x0 + 2 + gw) / total_w;
        atlas.glyphs[ch] = GlyphInfo{u0, 0.0f, u1, 1.0f, adv + (ch == '.' || ch == '%' ? 2.0f : 1.0f), gw};
    }

    atlas.image = decode_bitmap_gdiplus(&bmp, 0, 0);
    return atlas;
}

void intro_animation_state(double video_sec, double duration, bool& visible, double& slide_norm, double& alpha) {
    if (duration <= 0.0 || video_sec < 0.0 || video_sec > duration) {
        visible = false; slide_norm = 0.0; alpha = 0.0;
        return;
    }
    double fade = std::min(0.75, duration * 0.25);
    auto ease_out = [](double t) { return 1.0 - std::pow(1.0 - std::clamp(t, 0.0, 1.0), 3.0); };
    if (video_sec < fade) {
        double p = video_sec / std::max(1e-4, fade);
        visible = true;
        slide_norm = 1.0 - ease_out(p);
        alpha = std::min(1.0, p * 1.6);
        return;
    }
    if (video_sec <= duration - fade) {
        visible = true; slide_norm = 0.0; alpha = 1.0;
        return;
    }
    double p = (video_sec - (duration - fade)) / std::max(1e-4, fade);
    double e = p * p * p;
    visible = true;
    slide_norm = -e * 0.6;
    alpha = std::max(0.0, 1.0 - e);
}

void ending_animation_state(double video_sec, double start_sec, double duration, bool& visible, double& dim_alpha, double& card_alpha, double& slide_y, double& scale) {
    if (duration <= 0.0 || video_sec < start_sec) {
        visible = false; dim_alpha = 0.0; card_alpha = 0.0; slide_y = 0.0; scale = 1.0;
        return;
    }
    double age = video_sec - start_sec;
    visible = true;
    dim_alpha = std::min(1.0, age / 0.45) * 0.74;
    double p = std::min(1.0, age / 0.55);
    double e = 1.0 - std::pow(1.0 - p, 5.0);
    card_alpha = std::min(1.0, p * 1.8);
    slide_y = (1.0 - e) * 48.0;
    scale = 0.94 + 0.06 * e;
}

RGBAImage render_ending_card(const ResolvedMetadata& meta, const Replay& rep) {
    ensure_gdiplus();
    const int w = 680, h = 820;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));

    auto add_rrect = [](Gdiplus::GraphicsPath& path, float x, float y, float rw, float rh, float r) {
        float d = r * 2.0f;
        path.AddArc(x, y, d, d, 180, 90);
        path.AddArc(x + rw - d, y, d, d, 270, 90);
        path.AddArc(x + rw - d, y + rh - d, d, d, 0, 90);
        path.AddArc(x, y + rh - d, d, d, 90, 90);
        path.CloseFigure();
    };
    auto fill_rrect = [&](float x, float y, float rw, float rh, float r, Gdiplus::Color fill, Gdiplus::Color border, float bw) {
        Gdiplus::GraphicsPath p;
        add_rrect(p, x, y, rw, rh, r);
        Gdiplus::SolidBrush br(fill);
        g.FillPath(&br, &p);
        if (bw > 0.0f) {
            Gdiplus::Pen pen(border, bw);
            g.DrawPath(&pen, &p);
        }
    };

    fill_rrect(1, 1, w - 2.0f, h - 2.0f, 22.0f, Gdiplus::Color(242, 18, 22, 34), Gdiplus::Color(165, 72, 160, 240), 2.0f);
    fill_rrect(1, 1, w - 2.0f, 8.0f, 4.0f, Gdiplus::Color(255, 56, 189, 248), Gdiplus::Color(0, 0, 0, 0), 0.0f);

    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f_title(&ff, 26, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_artist(&ff, 18, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font f_sub(&ff, 16, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_grade(&ff, 66, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_score(&ff, 44, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_lbl(&ff, 13, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_val(&ff, 23, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

    Gdiplus::StringFormat sf_c, sf_l, sf_r;
    sf_c.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf_c.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf_c.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf_c.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sf_l.SetAlignment(Gdiplus::StringAlignmentNear);
    sf_l.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf_l.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf_l.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sf_r.SetAlignment(Gdiplus::StringAlignmentFar);
    sf_r.SetLineAlignment(Gdiplus::StringAlignmentCenter);

    auto draw_txt = [&](const std::string& s, const Gdiplus::Font& f, float x, float y, float rw, float rh, Gdiplus::Color col, const Gdiplus::StringFormat& sf) {
        Gdiplus::SolidBrush br(col);
        Gdiplus::RectF rc(x, y, rw, rh);
        g.DrawString(utf8_to_wide(s).c_str(), -1, &f, rc, &sf, &br);
    };

    std::string player = rep.player_name.empty() ? "Player" : rep.player_name;
    draw_txt(player, f_sub, 28, 18, 340, 34, Gdiplus::Color(255, 236, 244, 255), sf_l);
    std::string mods_lbl = "NM";
    if (!meta.mod_badges.empty()) {
        mods_lbl.clear();
        for (const auto& m : meta.mod_badges) mods_lbl += m;
    }
    char srbuf[64];
    std::snprintf(srbuf, sizeof(srbuf), "\xE2\x98\x85 %.2f  \xE2\x80\xA2  %s", meta.star_rating, mods_lbl.c_str());
    fill_rrect(w - 220.0f, 18, 196, 34, 10, Gdiplus::Color(235, 30, 40, 62), Gdiplus::Color(120, 56, 189, 248), 1.0f);
    draw_txt(srbuf, f_sub, w - 216.0f, 18, 188, 34, Gdiplus::Color(255, 130, 220, 255), sf_c);

    draw_txt(meta.title_unicode, f_title, 28, 66, w - 56.0f, 36, Gdiplus::Color(255, 255, 255, 255), sf_c);
    draw_txt(meta.artist_unicode, f_artist, 28, 104, w - 56.0f, 26, Gdiplus::Color(255, 176, 192, 220), sf_c);
    draw_txt("[" + meta.version + "]  \xE2\x80\xA2  mapped by " + meta.creator, f_sub, 28, 134, w - 56.0f, 26, Gdiplus::Color(255, 96, 195, 255), sf_c);

    // Accuracy Ring + Grade Badge
    double tot_h = static_cast<double>(rep.count_geki + rep.count_300 + rep.count_katu + rep.count_100 + rep.count_50 + rep.count_miss);
    double acc = (tot_h > 0.0)
        ? ((300.0 * (rep.count_geki + rep.count_300) + 200.0 * rep.count_katu + 100.0 * rep.count_100 + 50.0 * rep.count_50) / (300.0 * tot_h) * 100.0)
        : 100.0;
    bool silver = (rep.mods & (ModHidden | ModFlashlight | ModFadeIn)) != 0;
    std::string grade = "D";
    Gdiplus::Color gcol(255, 248, 113, 113);
    if (acc >= 99.999) { grade = "SS"; gcol = silver ? Gdiplus::Color(255, 232, 240, 255) : Gdiplus::Color(255, 255, 215, 64); }
    else if (acc >= 95.0) { grade = "S"; gcol = silver ? Gdiplus::Color(255, 226, 236, 252) : Gdiplus::Color(255, 255, 210, 60); }
    else if (acc >= 90.0) { grade = "A"; gcol = Gdiplus::Color(255, 74, 222, 128); }
    else if (acc >= 80.0) { grade = "B"; gcol = Gdiplus::Color(255, 56, 189, 248); }
    else if (acc >= 70.0) { grade = "C"; gcol = Gdiplus::Color(255, 192, 132, 252); }

    float rcx = w * 0.5f, rcy = 290.0f, rr = 90.0f;
    Gdiplus::Pen track_pen(Gdiplus::Color(220, 40, 48, 72), 16.0f);
    g.DrawEllipse(&track_pen, rcx - rr, rcy - rr, rr * 2.0f, rr * 2.0f);
    Gdiplus::Pen acc_pen(gcol, 16.0f);
    acc_pen.SetStartCap(Gdiplus::LineCapRound);
    acc_pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawArc(&acc_pen, rcx - rr, rcy - rr, rr * 2.0f, rr * 2.0f, -90.0f, static_cast<float>(std::clamp(acc / 100.0, 0.0, 1.0) * 360.0));
    draw_txt(grade, f_grade, rcx - 90, rcy - 50, 180, 100, gcol, sf_c);

    // Total Score with commas
    std::string raw_s = std::to_string(rep.total_score);
    std::string fmt_s;
    for (size_t i = 0; i < raw_s.size(); ++i) {
        if (i > 0 && (raw_s.size() - i) % 3 == 0) fmt_s.push_back(',');
        fmt_s.push_back(raw_s[i]);
    }
    draw_txt(fmt_s, f_score, 28, 408, w - 56.0f, 56, Gdiplus::Color(255, 255, 255, 255), sf_c);

    // Top 3 stats
    fill_rrect(28, 480, w - 56.0f, 86, 14, Gdiplus::Color(225, 26, 32, 48), Gdiplus::Color(150, 56, 72, 104), 1.0f);
    char abuf[32], cbuf[32], pbuf[32];
    std::snprintf(abuf, sizeof(abuf), "%.2f%%", acc);
    std::snprintf(cbuf, sizeof(cbuf), "%dx", rep.max_combo);
    std::snprintf(pbuf, sizeof(pbuf), "%dpp", static_cast<int>(std::llround(meta.pp_achieved)));
    float cw3 = (w - 56.0f) / 3.0f;
    const struct { const char* lbl; const char* val; Gdiplus::Color col; } top3[3] = {
        {"ACCURACY", abuf, Gdiplus::Color(255, 130, 232, 255)},
        {"MAX COMBO", cbuf, Gdiplus::Color(255, 255, 220, 100)},
        {"PERFORMANCE", pbuf, Gdiplus::Color(255, 178, 148, 255)},
    };
    for (int i = 0; i < 3; ++i) {
        float x0 = 28.0f + i * cw3;
        draw_txt(top3[i].lbl, f_lbl, x0, 492, cw3, 22, Gdiplus::Color(255, 148, 166, 196), sf_c);
        draw_txt(top3[i].val, f_val, x0, 520, cw3, 34, top3[i].col, sf_c);
    }

    // Bottom 2x3 judgements
    const struct { const char* lbl; int val; Gdiplus::Color col; } judges[6] = {
        {"MAX", rep.count_geki, Gdiplus::Color(255, 140, 240, 255)},
        {"300", rep.count_300, Gdiplus::Color(255, 255, 220, 90)},
        {"200", rep.count_katu, Gdiplus::Color(255, 108, 235, 140)},
        {"100", rep.count_100, Gdiplus::Color(255, 102, 174, 255)},
        {"50", rep.count_50, Gdiplus::Color(255, 214, 140, 255)},
        {"MISS", rep.count_miss, Gdiplus::Color(255, 255, 88, 98)},
    };
    float cell_w = (w - 56.0f - 20.0f) / 3.0f, cell_h = 90.0f;
    for (int i = 0; i < 6; ++i) {
        int r = i / 3, c = i % 3;
        float x0 = 28.0f + c * (cell_w + 10.0f), y0 = 588.0f + r * (cell_h + 12.0f);
        fill_rrect(x0, y0, cell_w, cell_h, 12, Gdiplus::Color(225, 24, 30, 45), Gdiplus::Color(110, judges[i].col.GetR(), judges[i].col.GetG(), judges[i].col.GetB()), 1.0f);
        fill_rrect(x0 + 14, y0 + 10, cell_w - 28, 4, 2, judges[i].col, Gdiplus::Color(0, 0, 0, 0), 0.0f);
        draw_txt(judges[i].lbl, f_lbl, x0, y0 + 22, cell_w, 22, judges[i].col, sf_c);
        draw_txt(std::to_string(judges[i].val), f_val, x0, y0 + 48, cell_w, 32, Gdiplus::Color(255, 242, 247, 255), sf_c);
    }

    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

RGBAImage render_progress_ring_disc(int size) {
    RGBAImage img{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4, 0)};
    double cx = size * 0.5, cy = size * 0.5;
    double r_out = size * 0.5 - 2.0;
    double r_in = r_out - size * 0.065;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            double d = std::hypot((x + 0.5) - cx, (y + 0.5) - cy);
            if (d > r_out + 1.0) continue;
            double r = 0, g = 0, b = 0, a = 0;
            if (d <= r_out) {
                double cov = std::min(1.0, r_out - d + 0.5);
                r = 10; g = 14; b = 24; a = 155 * cov;
            }
            if (d >= r_in - 1.0 && d <= r_out + 1.0) {
                double tcov = 1.0;
                if (d < r_in) tcov = std::max(0.0, 1.0 - (r_in - d));
                else if (d > r_out) tcov = std::max(0.0, 1.0 - (d - r_out));
                double sa = 0.22 * tcov, da = a / 255.0, oa = sa + da * (1.0 - sa);
                if (oa > 0.0) {
                    r = (255 * sa + r * da * (1.0 - sa)) / oa;
                    g = (255 * sa + g * da * (1.0 - sa)) / oa;
                    b = (255 * sa + b * da * (1.0 - sa)) / oa;
                    a = oa * 255.0;
                }
            }
            if (a > 0.0) {
                size_t off = (static_cast<size_t>(y) * size + x) * 4;
                img.pixels[off + 0] = static_cast<uint8_t>(std::min(255.0, r));
                img.pixels[off + 1] = static_cast<uint8_t>(std::min(255.0, g));
                img.pixels[off + 2] = static_cast<uint8_t>(std::min(255.0, b));
                img.pixels[off + 3] = static_cast<uint8_t>(std::min(255.0, a));
            }
        }
    }
    return img;
}

RGBAImage render_top_left_header(const ResolvedMetadata& meta) {
    ensure_gdiplus();
    const int w = 500, h = 114;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));

    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f_title(&ff, 30, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f_artist(&ff, 15, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font f_pill(&ff, 13, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);

    Gdiplus::StringFormat sf_l, sf_c;
    sf_l.SetAlignment(Gdiplus::StringAlignmentNear);
    sf_l.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf_l.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf_l.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    sf_c.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf_c.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf_c.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);

    auto draw_sh = [&](const std::string& s, const Gdiplus::Font& f, float x, float y, float rw, float rh, Gdiplus::Color col) {
        Gdiplus::SolidBrush sb(Gdiplus::Color(185, 0, 0, 0));
        Gdiplus::RectF rcs(x + 2, y + 2, rw, rh);
        g.DrawString(utf8_to_wide(s).c_str(), -1, &f, rcs, &sf_l, &sb);
        Gdiplus::SolidBrush br(col);
        Gdiplus::RectF rc(x, y, rw, rh);
        g.DrawString(utf8_to_wide(s).c_str(), -1, &f, rc, &sf_l, &br);
    };

    draw_sh(meta.title_unicode, f_title, 4, 2, w - 12.0f, 38, Gdiplus::Color(255, 255, 255, 255));
    draw_sh(meta.artist_unicode + "  mapped by " + meta.creator, f_artist, 4, 42, w - 12.0f, 24, Gdiplus::Color(240, 210, 224, 244));

    auto add_rrect = [](Gdiplus::GraphicsPath& path, float x, float y, float rw, float rh, float r) {
        float d = r * 2.0f;
        path.AddArc(x, y, d, d, 180, 90);
        path.AddArc(x + rw - d, y, d, d, 270, 90);
        path.AddArc(x + rw - d, y + rh - d, d, d, 0, 90);
        path.AddArc(x, y + rh - d, d, d, 90, 90);
        path.CloseFigure();
    };
    auto draw_pill = [&](float& cx, const std::string& txt, Gdiplus::Color bg, Gdiplus::Color bd, Gdiplus::Color fg) {
        Gdiplus::RectF bound;
        std::wstring wt = utf8_to_wide(txt);
        g.MeasureString(wt.c_str(), -1, &f_pill, Gdiplus::PointF(0, 0), &bound);
        float pw = std::min(220.0f, std::max(44.0f, bound.Width + 22.0f));
        if (cx + pw > w - 4.0f) return;
        Gdiplus::GraphicsPath p;
        add_rrect(p, cx, 72, pw, 26, 13);
        Gdiplus::SolidBrush br(bg); g.FillPath(&br, &p);
        Gdiplus::Pen pen(bd, 1.0f); g.DrawPath(&pen, &p);
        Gdiplus::SolidBrush tbr(fg);
        Gdiplus::RectF rc(cx, 72, pw, 26);
        g.DrawString(wt.c_str(), -1, &f_pill, rc, &sf_c, &tbr);
        cx += pw + 8.0f;
    };

    float cx = 4.0f;
    draw_pill(cx, meta.version, Gdiplus::Color(210, 18, 24, 38), Gdiplus::Color(78, 255, 255, 255), Gdiplus::Color(255, 240, 246, 255));
    char srbuf[32];
    std::snprintf(srbuf, sizeof(srbuf), "\xE2\x98\x85 %.2f", meta.star_rating);
    draw_pill(cx, srbuf, Gdiplus::Color(215, 56, 46, 18), Gdiplus::Color(180, 255, 208, 80), Gdiplus::Color(255, 255, 224, 118));
    if (meta.mod_badges.empty()) {
        draw_pill(cx, "NM", Gdiplus::Color(215, 32, 42, 66), Gdiplus::Color(175, 120, 200, 255), Gdiplus::Color(255, 180, 228, 255));
    } else {
        for (const auto& m : meta.mod_badges) {
            draw_pill(cx, m, Gdiplus::Color(215, 32, 42, 66), Gdiplus::Color(175, 120, 200, 255), Gdiplus::Color(255, 180, 228, 255));
        }
    }
    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

RGBAImage render_player_tag(const std::string& player_name) {
    ensure_gdiplus();
    const int w = 420, h = 34;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f(&ff, 21, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentFar);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    std::wstring wt = utf8_to_wide(player_name.empty() ? "Player" : player_name);
    Gdiplus::SolidBrush sh(Gdiplus::Color(180, 0, 0, 0));
    Gdiplus::RectF rcs(2, 2, w - 6.0f, h - 2.0f);
    g.DrawString(wt.c_str(), -1, &f, rcs, &sf, &sh);
    Gdiplus::SolidBrush br(Gdiplus::Color(245, 242, 246, 255));
    Gdiplus::RectF rc(0, 0, w - 6.0f, h - 2.0f);
    g.DrawString(wt.c_str(), -1, &f, rc, &sf, &br);
    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

void render_fastgraph_sprites(const std::vector<double>& strains, int w, int h, ColorRGBA accent, RGBAImage& out_played, RGBAImage& out_unplayed) {
    out_played = RGBAImage{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 0)};
    out_unplayed = RGBAImage{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 0)};
    if (strains.size() < 2) return;

    const int ss = 2;
    const int sw = w * ss, sh = h * ss;
    const double pad_x = 6.0, pad_top = 8.0, pad_bot = 6.0;
    const double plot_w = w - pad_x * 2.0, plot_h = h - pad_top - pad_bot;
    const double bottom_y = h - pad_bot;

    std::vector<double> d = strains;
    double d_max = 1e-6;
    for (double v : d) if (v > d_max) d_max = v;
    if (d_max < 1e-4) d_max = 1.0;

    // Interpolate short breaks (< 2000ms ~ 5 sections)
    for (size_t i = 0; i < d.size();) {
        if (d[i] > 0.0) { ++i; continue; }
        size_t gs = i;
        while (i < d.size() && d[i] == 0.0) ++i;
        size_t ge = i;
        if ((ge - gs) * 400 < 2000 && gs > 0 && ge < d.size()) {
            double v0 = d[gs - 1], v1 = d[ge], span = static_cast<double>(ge - gs + 1);
            for (size_t k = gs; k < ge; ++k) d[k] = v0 + (v1 - v0) * ((k - gs + 1) / span);
        }
    }

    const size_t max_pts = 300;
    size_t n = std::min(d.size(), max_pts);
    std::vector<double> px(n), py(n);
    for (size_t i = 0; i < n; ++i) {
        size_t idx = (d.size() > max_pts) ? static_cast<size_t>(std::llround(i * (d.size() - 1.0) / (max_pts - 1.0))) : i;
        px[i] = (pad_x + (static_cast<double>(i) / std::max<size_t>(1, n - 1)) * plot_w) * ss;
        py[i] = (h - pad_bot - (d[idx] / d_max) * plot_h) * ss;
    }

    std::vector<double> y_at(sw, sh + 10.0);
    for (size_t i = 0; i + 1 < n; ++i) {
        int ix0 = std::max(0, static_cast<int>(std::floor(px[i])));
        int ix1 = std::min(sw - 1, static_cast<int>(std::ceil(px[i + 1])));
        double dx = px[i + 1] - px[i];
        for (int x = ix0; x <= ix1; ++x) {
            double t = (dx > 1e-6) ? std::clamp((x - px[i]) / dx, 0.0, 1.0) : 0.0;
            y_at[x] = std::min(y_at[x], py[i] + (py[i + 1] - py[i]) * t);
        }
    }

    auto make_layer = [&](ColorRGBA fill, ColorRGBA stroke) -> RGBAImage {
        std::vector<uint8_t> hi(static_cast<size_t>(sw) * sh * 4, 0);
        double bot_s = (bottom_y + 1.0) * ss;
        for (int x = 0; x < sw; ++x) {
            if (y_at[x] > bot_s) continue;
            int ys = std::max(0, static_cast<int>(std::floor(y_at[x])));
            int ye = std::min(sh - 1, static_cast<int>(std::ceil(bot_s)));
            for (int y = ys; y <= ye; ++y) {
                size_t off = (static_cast<size_t>(y) * sw + x) * 4;
                hi[off] = fill.r; hi[off + 1] = fill.g; hi[off + 2] = fill.b; hi[off + 3] = fill.a;
            }
        }
        const double rad = 2.5;
        for (size_t i = 0; i + 1 < n; ++i) {
            int min_x = std::max(0, static_cast<int>(std::floor(std::min(px[i], px[i + 1]) - rad - 1)));
            int max_x = std::min(sw - 1, static_cast<int>(std::ceil(std::max(px[i], px[i + 1]) + rad + 1)));
            int min_y = std::max(0, static_cast<int>(std::floor(std::min(py[i], py[i + 1]) - rad - 1)));
            int max_y = std::min(sh - 1, static_cast<int>(std::ceil(std::max(py[i], py[i + 1]) + rad + 1)));
            double vx = px[i + 1] - px[i], vy = py[i + 1] - py[i], vl2 = vx * vx + vy * vy;
            for (int y = min_y; y <= max_y; ++y) {
                for (int x = min_x; x <= max_x; ++x) {
                    double t = (vl2 > 1e-6) ? std::clamp((((x + 0.5) - px[i]) * vx + ((y + 0.5) - py[i]) * vy) / vl2, 0.0, 1.0) : 0.0;
                    double dist = std::hypot((x + 0.5) - (px[i] + t * vx), (y + 0.5) - (py[i] + t * vy));
                    if (dist <= rad + 0.5) {
                        double cov = std::clamp(rad + 0.5 - dist, 0.0, 1.0);
                        double sa = (stroke.a / 255.0) * cov;
                        size_t off = (static_cast<size_t>(y) * sw + x) * 4;
                        double da = hi[off + 3] / 255.0, oa = sa + da * (1.0 - sa);
                        if (oa > 0.0) {
                            hi[off] = static_cast<uint8_t>((stroke.r * sa + hi[off] * da * (1.0 - sa)) / oa);
                            hi[off + 1] = static_cast<uint8_t>((stroke.g * sa + hi[off + 1] * da * (1.0 - sa)) / oa);
                            hi[off + 2] = static_cast<uint8_t>((stroke.b * sa + hi[off + 2] * da * (1.0 - sa)) / oa);
                            hi[off + 3] = static_cast<uint8_t>(oa * 255.0);
                        }
                    }
                }
            }
        }
        RGBAImage out{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 0)};
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                double sr = 0, sg = 0, sb = 0, sa = 0;
                for (int dy = 0; dy < 2; ++dy) {
                    for (int dx = 0; dx < 2; ++dx) {
                        size_t off = (static_cast<size_t>(y * 2 + dy) * sw + (x * 2 + dx)) * 4;
                        double a = hi[off + 3] / 255.0;
                        sr += hi[off] * a; sg += hi[off + 1] * a; sb += hi[off + 2] * a; sa += a;
                    }
                }
                if (sa > 1e-6) {
                    size_t o = (static_cast<size_t>(y) * w + x) * 4;
                    out.pixels[o] = static_cast<uint8_t>(std::min(255.0, sr / sa));
                    out.pixels[o + 1] = static_cast<uint8_t>(std::min(255.0, sg / sa));
                    out.pixels[o + 2] = static_cast<uint8_t>(std::min(255.0, sb / sa));
                    out.pixels[o + 3] = static_cast<uint8_t>(std::min(255.0, (sa / 4.0) * 255.0));
                }
            }
        }
        return out;
    };

    ColorRGBA pf{static_cast<uint8_t>(accent.r * 0.52), static_cast<uint8_t>(accent.g * 0.52), static_cast<uint8_t>(accent.b * 0.52), 195};
    ColorRGBA ps{accent.r, accent.g, accent.b, 245};
    out_played = make_layer(pf, ps);
    out_unplayed = make_layer(ColorRGBA{24, 29, 42, 165}, ColorRGBA{88, 102, 130, 210});
}

RGBAImage render_compare_label(const std::string& txt, int w, int h, float font_size, ColorRGBA col, int align) {
    ensure_gdiplus();
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f(&ff, font_size, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(align == 1 ? Gdiplus::StringAlignmentCenter : (align == 2 ? Gdiplus::StringAlignmentFar : Gdiplus::StringAlignmentNear));
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    std::wstring wt = utf8_to_wide(txt);
    Gdiplus::SolidBrush sh(Gdiplus::Color(190, 0, 0, 0));
    Gdiplus::RectF rcs(6, 2, static_cast<float>(w - 8), static_cast<float>(h));
    g.DrawString(wt.c_str(), -1, &f, rcs, &sf, &sh);
    Gdiplus::SolidBrush br(Gdiplus::Color(col.a, col.r, col.g, col.b));
    Gdiplus::RectF rc(4, 0, static_cast<float>(w - 8), static_cast<float>(h));
    g.DrawString(wt.c_str(), -1, &f, rc, &sf, &br);
    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

RGBAImage render_compare_avatar(const std::string& name, const std::vector<uint8_t>& avatar_bytes, int size) {
    ensure_gdiplus();
    RGBAImage decoded = decode_image_bytes(avatar_bytes, size, size);
    if (decoded.width > 0 && decoded.height > 0) {
        RGBAImage out{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4, 0)};
        // Center-crop square resample + circular anti-aliased clip + white ring
        int side = std::min(decoded.width, decoded.height);
        int ox = (decoded.width - side) / 2;
        int oy = (decoded.height - side) / 2;
        double cx = size * 0.5, cy = size * 0.5;
        double r_out = cx - 2.0, r_in = r_out - size * 0.05;
        for (int y = 0; y < size; ++y) {
            for (int x = 0; x < size; ++x) {
                double d = std::hypot((x + 0.5) - cx, (y + 0.5) - cy);
                if (d > r_out + 1.0) continue;
                size_t doff = (static_cast<size_t>(y) * size + x) * 4;
                if (d <= r_in) {
                    double sx = ox + ((x + 0.5) / size) * side - 0.5;
                    double sy = oy + ((y + 0.5) / size) * side - 0.5;
                    int ix = std::clamp(static_cast<int>(std::lround(sx)), 0, decoded.width - 1);
                    int iy = std::clamp(static_cast<int>(std::lround(sy)), 0, decoded.height - 1);
                    size_t soff = (static_cast<size_t>(iy) * decoded.width + ix) * 4;
                    out.pixels[doff + 0] = decoded.pixels[soff + 0];
                    out.pixels[doff + 1] = decoded.pixels[soff + 1];
                    out.pixels[doff + 2] = decoded.pixels[soff + 2];
                    out.pixels[doff + 3] = 255;
                } else {
                    double cov = std::clamp(r_out - d + 0.5, 0.0, 1.0);
                    out.pixels[doff + 0] = 245;
                    out.pixels[doff + 1] = 250;
                    out.pixels[doff + 2] = 255;
                    out.pixels[doff + 3] = static_cast<uint8_t>(std::lround(255.0 * cov));
                }
            }
        }
        return out;
    }

    Gdiplus::Bitmap bmp(size, size, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    Gdiplus::SolidBrush bg(Gdiplus::Color(255, 24, 30, 46));
    g.FillEllipse(&bg, 3.0f, 3.0f, static_cast<float>(size - 6), static_cast<float>(size - 6));
    Gdiplus::Pen pen(Gdiplus::Color(255, 245, 250, 255), 3.0f);
    g.DrawEllipse(&pen, 3.0f, 3.0f, static_cast<float>(size - 6), static_cast<float>(size - 6));
    std::string lbl = "P";
    if (!name.empty()) {
        lbl = name.substr(0, std::min<size_t>(2, name.size()));
        for (auto& c : lbl) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f(&ff, size * 0.32f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::SolidBrush br(Gdiplus::Color(255, 245, 250, 255));
    Gdiplus::RectF rc(0, 0, static_cast<float>(size), static_cast<float>(size));
    g.DrawString(utf8_to_wide(lbl).c_str(), -1, &f, rc, &sf, &br);
    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

RGBAImage render_compare_player_tag(const PlayerProfile& prof, const std::string& fallback_name, int w, int h, bool align_right) {
    ensure_gdiplus();
    std::string name = !prof.username.empty() ? prof.username : fallback_name;
    std::string sub = prof.format_subline();
    RGBAImage flag_img = decode_image_bytes(prof.flag_bytes, 64, 44);
    bool has_flag = (flag_img.width > 0 && flag_img.height > 0);
    bool has_sub = !sub.empty();
    const int flag_w = 34, flag_h = 22, gap = 10;

    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));

    float top_y = has_sub ? 8.0f : ((h - 34.0f) * 0.5f);
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font fn(&ff, 26.0f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    std::wstring wname = utf8_to_wide(name);

    float avail = static_cast<float>(w - 8 - (has_flag ? (flag_w + gap) : 0));
    Gdiplus::RectF bound;
    g.MeasureString(wname.c_str(), -1, &fn, Gdiplus::PointF(0, 0), &bound);
    float tw = std::min(avail, bound.Width);

    float tx = align_right ? (w - 4.0f - (has_flag ? (flag_w + gap) : 0.0f) - tw) : (4.0f + (has_flag ? (flag_w + gap) : 0.0f));
    float fx = align_right ? (w - 4.0f - flag_w) : 4.0f;

    if (has_flag) {
        Gdiplus::Bitmap fb(flag_img.width, flag_img.height, PixelFormat32bppARGB);
        Gdiplus::BitmapData fbd;
        Gdiplus::Rect frc(0, 0, flag_img.width, flag_img.height);
        if (fb.LockBits(&frc, Gdiplus::ImageLockModeWrite, PixelFormat32bppARGB, &fbd) == Gdiplus::Ok) {
            for (int y = 0; y < flag_img.height; ++y) {
                const uint8_t* s = &flag_img.pixels[static_cast<size_t>(y) * flag_img.width * 4];
                uint8_t* d = static_cast<uint8_t*>(fbd.Scan0) + y * fbd.Stride;
                for (int x = 0; x < flag_img.width; ++x) {
                    d[x * 4 + 0] = s[x * 4 + 2];
                    d[x * 4 + 1] = s[x * 4 + 1];
                    d[x * 4 + 2] = s[x * 4 + 0];
                    d[x * 4 + 3] = s[x * 4 + 3];
                }
            }
            fb.UnlockBits(&fbd);
            g.DrawImage(&fb, fx, top_y + 6.0f, static_cast<float>(flag_w), static_cast<float>(flag_h));
        }
    }

    Gdiplus::StringFormat nsf;
    nsf.SetAlignment(align_right ? Gdiplus::StringAlignmentFar : Gdiplus::StringAlignmentNear);
    nsf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    nsf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    nsf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush sh(Gdiplus::Color(195, 0, 0, 0));
    Gdiplus::SolidBrush wh(Gdiplus::Color(255, 255, 255, 255));
    float rx0 = align_right ? 4.0f : tx;
    float rw = align_right ? (w - 4.0f - (has_flag ? (flag_w + gap) : 0.0f) - 4.0f) : (w - tx - 4.0f);
    g.DrawString(wname.c_str(), -1, &fn, Gdiplus::RectF(rx0 + 2.0f, top_y + 2.0f, rw, 34.0f), &nsf, &sh);
    g.DrawString(wname.c_str(), -1, &fn, Gdiplus::RectF(rx0, top_y, rw, 34.0f), &nsf, &wh);

    if (has_sub) {
        Gdiplus::Font fs(&ff, 15.0f, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
        Gdiplus::SolidBrush sub_col(Gdiplus::Color(240, 125, 228, 255));
        std::wstring wsub = utf8_to_wide(sub);
        g.DrawString(wsub.c_str(), -1, &fs, Gdiplus::RectF(6.0f, h - 25.0f, w - 8.0f, 22.0f), &nsf, &sh);
        g.DrawString(wsub.c_str(), -1, &fs, Gdiplus::RectF(4.0f, h - 27.0f, w - 8.0f, 22.0f), &nsf, &sub_col);
    }

    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

RGBAImage render_compare_trapezoid(const ResolvedMetadata& meta) {
    ensure_gdiplus();
    const int w = 580, h = 96;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    Gdiplus::PointF pts[4] = {{0, 0}, {static_cast<float>(w), 0}, {static_cast<float>(w - 32), static_cast<float>(h)}, {32, static_cast<float>(h)}};
    Gdiplus::SolidBrush bg(Gdiplus::Color(228, 10, 13, 20));
    g.FillPolygon(&bg, pts, 4);
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f1(&ff, 20, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::Font f2(&ff, 16, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
    sf.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
    Gdiplus::SolidBrush b1(Gdiplus::Color(255, 255, 255, 255));
    Gdiplus::SolidBrush b2(Gdiplus::Color(240, 210, 224, 245));
    Gdiplus::RectF r1(36, 10, w - 72.0f, 40);
    Gdiplus::RectF r2(46, 50, w - 92.0f, 34);
    g.DrawString(utf8_to_wide("\xE2\x96\xB6  " + meta.artist_unicode + " - " + meta.title_unicode).c_str(), -1, &f1, r1, &sf, &b1);
    g.DrawString(utf8_to_wide(meta.version).c_str(), -1, &f2, r2, &sf, &b2);
    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

RGBAImage render_compare_meta_table(const Beatmap& bm, const ResolvedMetadata& meta) {
    ensure_gdiplus();
    const int w = 760, h = 122;
    Gdiplus::Bitmap bmp(w, h, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    Gdiplus::PointF pts[4] = {{56, 0}, {static_cast<float>(w), 0}, {static_cast<float>(w), static_cast<float>(h)}, {0, static_cast<float>(h)}};
    Gdiplus::SolidBrush bg(Gdiplus::Color(226, 10, 13, 20));
    g.FillPolygon(&bg, pts, 4);
    double bpm = 0.0;
    for (const auto& tp : bm.timing_points) {
        if (tp.uninherited && tp.beat_length > 0.0) {
            bpm = std::max(bpm, 60000.0 / tp.beat_length);
        }
    }
    int len_s = std::max(0, static_cast<int>((bm.last_object_time - bm.first_object_time) / 1000.0));
    char b_hp[16], b_bpm[16], b_sr[16], b_od[16], b_len[16];
    std::snprintf(b_hp, sizeof(b_hp), ": %.1f", bm.hp_drain);
    std::snprintf(b_bpm, sizeof(b_bpm), ": %.0f", bpm);
    std::snprintf(b_sr, sizeof(b_sr), ": %.2f", meta.star_rating);
    std::snprintf(b_od, sizeof(b_od), ": %.1f", bm.overall_difficulty);
    std::snprintf(b_len, sizeof(b_len), ": %d:%02d", len_s / 60, len_s % 60);
    struct Cell { const char* lbl; std::string val; int c; int r; };
    Cell cells[6] = {
        {"Key Count", ": " + std::to_string(bm.key_count), 0, 0},
        {"HP Drain", b_hp, 1, 0},
        {"BPM", b_bpm, 2, 0},
        {"Star Rating", b_sr, 0, 1},
        {"Accuracy", b_od, 1, 1},
        {"Length", b_len, 2, 1},
    };
    const float col_x[3] = {66, 300, 520};
    const float row_y[2] = {18, 66};
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font fl(&ff, 16, Gdiplus::FontStyleRegular, Gdiplus::UnitPixel);
    Gdiplus::Font fv(&ff, 18, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentNear);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::SolidBrush bl(Gdiplus::Color(230, 200, 212, 232));
    Gdiplus::SolidBrush bv(Gdiplus::Color(255, 255, 255, 255));
    for (const auto& c : cells) {
        Gdiplus::RectF rl(col_x[c.c], row_y[c.r], 124, 34);
        Gdiplus::RectF rv(col_x[c.c] + 114, row_y[c.r], 116, 34);
        g.DrawString(utf8_to_wide(c.lbl).c_str(), -1, &fl, rl, &sf, &bl);
        g.DrawString(utf8_to_wide(c.val).c_str(), -1, &fv, rv, &sf, &bv);
    }
    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

RGBAImage render_mavier_emblem(int size) {
    ensure_gdiplus();
    Gdiplus::Bitmap bmp(size, size, PixelFormat32bppARGB);
    Gdiplus::Graphics g(&bmp);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(Gdiplus::TextRenderingHintAntiAliasGridFit);
    g.Clear(Gdiplus::Color(0, 0, 0, 0));
    Gdiplus::SolidBrush bg(Gdiplus::Color(240, 16, 22, 34));
    g.FillEllipse(&bg, 4.0f, 4.0f, static_cast<float>(size - 8), static_cast<float>(size - 8));
    Gdiplus::Pen pen(Gdiplus::Color(255, 240, 245, 255), 4.0f);
    g.DrawEllipse(&pen, 4.0f, 4.0f, static_cast<float>(size - 8), static_cast<float>(size - 8));
    Gdiplus::FontFamily ff(L"Segoe UI");
    Gdiplus::Font f(&ff, size * 0.20f, Gdiplus::FontStyleBold, Gdiplus::UnitPixel);
    Gdiplus::StringFormat sf;
    sf.SetAlignment(Gdiplus::StringAlignmentCenter);
    sf.SetLineAlignment(Gdiplus::StringAlignmentCenter);
    Gdiplus::SolidBrush br(Gdiplus::Color(255, 245, 250, 255));
    Gdiplus::RectF rc(0, 0, static_cast<float>(size), static_cast<float>(size));
    g.DrawString(L"Mavier", -1, &f, rc, &sf, &br);
    return decode_bitmap_gdiplus(&bmp, 0, 0);
}

} // namespace mc
