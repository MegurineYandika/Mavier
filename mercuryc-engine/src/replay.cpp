#include "replay.hpp"
#include "lzma_mini.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>

namespace mc {

namespace {

class BinReader {
    const uint8_t* p_;
    size_t n_;
    size_t off_ = 0;
public:
    BinReader(const uint8_t* p, size_t n) : p_(p), n_(n) {}
    uint8_t u8() { return off_ < n_ ? p_[off_++] : 0; }
    uint16_t u16() {
        uint16_t v = u8();
        v |= uint16_t(u8()) << 8;
        return v;
    }
    uint32_t u32() {
        uint32_t v = u8();
        v |= uint32_t(u8()) << 8;
        v |= uint32_t(u8()) << 16;
        v |= uint32_t(u8()) << 24;
        return v;
    }
    int32_t i32() { return static_cast<int32_t>(u32()); }
    uint64_t u64() {
        uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= uint64_t(u8()) << (8 * i);
        return v;
    }
    uint32_t uleb128() {
        uint32_t res = 0, shift = 0;
        while (off_ < n_) {
            uint8_t b = u8();
            res |= uint32_t(b & 0x7F) << shift;
            if ((b & 0x80) == 0) break;
            shift += 7;
        }
        return res;
    }
    std::string osu_str() {
        uint8_t ind = u8();
        if (ind != 0x0B) return "";
        uint32_t len = uleb128();
        if (off_ + len > n_) len = static_cast<uint32_t>(n_ - off_);
        std::string s(reinterpret_cast<const char*>(p_ + off_), len);
        off_ += len;
        return s;
    }
    std::vector<uint8_t> bytes(size_t len) {
        if (off_ + len > n_) len = n_ - off_;
        std::vector<uint8_t> out(p_ + off_, p_ + off_ + len);
        off_ += len;
        return out;
    }
};

} // namespace

std::string ruleset_slug(int mode) {
    switch (mode) {
        case 1: return "taiko";
        case 2: return "fruits";
        case 3: return "mania";
        default: return "osu";
    }
}

std::vector<std::string> Replay::mod_badges() const {
    std::vector<std::string> b;
    if (mods & ModNightcore) b.push_back("NC");
    else if (mods & ModDoubleTime) b.push_back("DT");
    if (mods & ModHalfTime) b.push_back("HT");
    if (mods & ModHardRock) b.push_back("HR");
    if (mods & ModEasy) b.push_back("EZ");
    if (mods & ModNoFail) b.push_back("NF");
    if (mods & ModHidden) b.push_back("HD");
    if (mods & ModFadeIn) b.push_back("FI");
    if (mods & ModMirror) b.push_back("MR");
    if (mods & ModRandom) b.push_back("RD");
    if (b.empty()) b.push_back("NM");
    return b;
}

std::string Replay::date_string() const {
    constexpr int64_t dotnet_unix_diff = 621355968000000000LL;
    if (timestamp_ticks == 0) return "";
    int64_t unix_sec = (static_cast<int64_t>(timestamp_ticks) - dotnet_unix_diff) / 10000000LL;
    if (unix_sec < 0) return "";
    std::time_t tt = static_cast<std::time_t>(unix_sec);
    std::tm gm{};
    gmtime_s(&gm, &tt);
    static const char* months[12] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%d %s %04d", gm.tm_mday, months[gm.tm_mon % 12], gm.tm_year + 1900);
    return buf;
}

bool parse_osr(const std::string& file_path, int key_count, Replay& out, std::string& err) {
    std::ifstream ifs(file_path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        err = "Failed to open .osr file: " + file_path;
        return false;
    }
    size_t sz = static_cast<size_t>(ifs.tellg());
    ifs.seekg(0);
    std::vector<uint8_t> raw(sz);
    ifs.read(reinterpret_cast<char*>(raw.data()), static_cast<std::streamsize>(sz));

    out = Replay{};
    BinReader br(raw.data(), raw.size());
    out.mode = br.u8();
    out.version = br.i32();
    out.beatmap_md5 = br.osu_str();
    out.player_name = br.osu_str();
    out.replay_md5 = br.osu_str();
    out.count_300 = br.u16();
    out.count_100 = br.u16();
    out.count_50 = br.u16();
    out.count_geki = br.u16();
    out.count_katu = br.u16();
    out.count_miss = br.u16();
    out.total_score = br.u32();
    out.max_combo = br.u16();
    out.perfect = (br.u8() != 0);
    out.mods = br.u32();
    (void)br.osu_str(); // life bar graph
    out.timestamp_ticks = br.u64(); // timestamp
    uint32_t comp_len = br.u32();
    auto comp = br.bytes(comp_len);

    if (comp.empty()) return true;

    std::vector<uint8_t> decomp;
    try {
        decomp = lzma::decompress_osr_lzma(comp.data(), comp.size());
    } catch (const std::exception& ex) {
        err = std::string("LZMA decode failed: ") + ex.what();
        return false;
    }

    std::string text(decomp.begin(), decomp.end());
    double cur_t = 0.0;
    uint32_t col_mask_limit = (key_count >= 1 && key_count <= 10) ? ((1U << key_count) - 1U) : 0x3FFU;

    size_t pos = 0;
    while (pos < text.size()) {
        size_t comma = text.find(',', pos);
        std::string tok = (comma == std::string::npos) ? text.substr(pos) : text.substr(pos, comma - pos);
        pos = (comma == std::string::npos) ? text.size() : comma + 1;
        if (tok.empty()) continue;

        size_t p1 = tok.find('|');
        if (p1 == std::string::npos) continue;
        size_t p2 = tok.find('|', p1 + 1);
        if (p2 == std::string::npos) continue;
        size_t p3 = tok.find('|', p2 + 1);

        int64_t dt = std::strtoll(tok.substr(0, p1).c_str(), nullptr, 10);
        double x_val = std::strtod(tok.substr(p1 + 1, p2 - p1 - 1).c_str(), nullptr);
        double y_val = (p3 == std::string::npos)
                           ? std::strtod(tok.substr(p2 + 1).c_str(), nullptr)
                           : std::strtod(tok.substr(p2 + 1, p3 - p2 - 1).c_str(), nullptr);
        double z_val = (p3 == std::string::npos) ? 0.0 : std::strtod(tok.substr(p3 + 1).c_str(), nullptr);

        if (dt == -12345) {
            out.rng_seed = static_cast<int>(std::llround(z_val));
            continue;
        }

        cur_t += static_cast<double>(dt);
        if (out.mode != 3 && std::fabs(y_val + 500.0) < 1e-3) continue;

        uint32_t key_mask = static_cast<uint32_t>(std::llround(x_val)) & col_mask_limit;
        ReplayFrame rf;
        rf.time_ms = cur_t;
        rf.key_mask = key_mask;
        rf.x = static_cast<float>(x_val);
        rf.y = static_cast<float>(y_val);
        rf.buttons = static_cast<int>(std::llround(z_val));
        rf.rng_seed = out.rng_seed;
        out.frames.push_back(rf);
    }
    return true;
}

} // namespace mc
