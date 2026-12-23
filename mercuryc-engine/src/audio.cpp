#include "audio.hpp"
#include "zip_mini.hpp"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;

namespace mc {

namespace {

constexpr int SR = 44100;

std::vector<float> decode_audio_ffmpeg(const std::string& path, double rate, bool preserve_pitch) {
    std::vector<float> pcm;
    if (path.empty()) return pcm;
    std::error_code ec;
    if (!fs::is_regular_file(fs::path(path), ec)) return pcm;

    std::ostringstream cmd;
    cmd << "ffmpeg -v error -i \"" << path << "\" ";
    if (std::abs(rate - 1.0) > 1e-3) {
        if (preserve_pitch) {
            cmd << "-af \"atempo=" << rate << "\" ";
        } else {
            int new_sr = static_cast<int>(std::llround(SR * rate));
            cmd << "-af \"asetrate=" << new_sr << ",aresample=" << SR << "\" ";
        }
    }
    cmd << "-f f32le -ac 2 -ar " << SR << " -";

    FILE* pipe = _popen(cmd.str().c_str(), "rb");
    if (!pipe) return pcm;
    float buf[4096];
    while (true) {
        size_t n = fread(buf, sizeof(float), 4096, pipe);
        if (n == 0) break;
        pcm.insert(pcm.end(), buf, buf + n);
    }
    _pclose(pipe);
    return pcm;
}

std::vector<float> synthesize_click_hitsound() {
    int len = static_cast<int>(SR * 0.045);
    std::vector<float> hs(len * 2, 0.0f);
    for (int i = 0; i < len; ++i) {
        double t = static_cast<double>(i) / SR;
        double env = std::exp(-t * 95.0);
        float s = static_cast<float>((std::sin(2.0 * 3.14159265 * 1150.0 * t) * 0.45 +
                                      std::sin(2.0 * 3.14159265 * 2400.0 * t) * 0.25) * env);
        hs[i * 2 + 0] = s;
        hs[i * 2 + 1] = s;
    }
    return hs;
}

std::vector<float> load_hitsound(const std::string& skin_path) {
    if (!skin_path.empty()) {
        std::error_code ec;
        fs::path sp = fs::u8path(skin_path);
        const char* names[] = {"soft-hitnormal.wav", "soft-hitnormal.ogg", "normal-hitnormal.wav", "normal-hitnormal.ogg"};
        if (fs::is_directory(sp, ec)) {
            for (const char* nm : names) {
                fs::path cand = sp / nm;
                if (fs::is_regular_file(cand, ec)) {
                    auto pcm = decode_audio_ffmpeg(cand.string(), 1.0, true);
                    if (!pcm.empty()) return pcm;
                }
            }
        } else if (fs::is_regular_file(sp, ec)) {
            zip::Archive arc;
            if (arc.open(skin_path)) {
                for (const char* nm : names) {
                    std::vector<uint8_t> data;
                    if (arc.read_file(nm, data) && !data.empty()) {
                        fs::path tmp = fs::temp_directory_path() / ("mc_hs_" + std::string(nm));
                        {
                            std::ofstream ofs(tmp, std::ios::binary);
                            ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
                        }
                        auto pcm = decode_audio_ffmpeg(tmp.string(), 1.0, true);
                        fs::remove(tmp, ec);
                        if (!pcm.empty()) return pcm;
                    }
                }
            }
        }
    }
    return synthesize_click_hitsound();
}

} // namespace

std::string build_mixed_audio_wav(
    const Beatmap& bm,
    const std::vector<double>& audio_event_times_ms,
    double video_start_map_ms,
    double total_video_sec,
    double rate,
    bool preserve_pitch,
    const std::string& skin_path
) {
    size_t total_frames = static_cast<size_t>(std::ceil(total_video_sec * SR));
    if (total_frames == 0) return "";
    std::vector<float> mix(total_frames * 2, 0.0f);

    if (!bm.audio_filename.empty()) {
        fs::path audio_p = fs::path(bm.directory) / fs::path(bm.audio_filename);
        auto music = decode_audio_ffmpeg(audio_p.string(), rate, preserve_pitch);
        if (!music.empty()) {
            // video_start_map_ms < 0 means music starts later at -video_start_map_ms / rate
            double music_offset_sec = (-video_start_map_ms / std::max(0.25, rate)) / 1000.0;
            int64_t dst_start = static_cast<int64_t>(std::llround(music_offset_sec * SR));
            size_t music_frames = music.size() / 2;
            for (size_t i = 0; i < music_frames; ++i) {
                int64_t di = dst_start + static_cast<int64_t>(i);
                if (di < 0) continue;
                if (static_cast<size_t>(di) >= total_frames) break;
                mix[di * 2 + 0] += music[i * 2 + 0] * 0.85f;
                mix[di * 2 + 1] += music[i * 2 + 1] * 0.85f;
            }
        }
    }

    auto hs = load_hitsound(skin_path);
    if (!hs.empty()) {
        size_t hs_frames = hs.size() / 2;
        for (double ev_map_ms : audio_event_times_ms) {
            double ev_vid_sec = ((ev_map_ms - video_start_map_ms) / std::max(0.25, rate)) / 1000.0;
            int64_t start_f = static_cast<int64_t>(std::llround(ev_vid_sec * SR));
            if (start_f < 0 || static_cast<size_t>(start_f) >= total_frames) continue;
            size_t copy_n = std::min(hs_frames, total_frames - static_cast<size_t>(start_f));
            for (size_t i = 0; i < copy_n; ++i) {
                mix[(start_f + i) * 2 + 0] += hs[i * 2 + 0] * 0.42f;
                mix[(start_f + i) * 2 + 1] += hs[i * 2 + 1] * 0.42f;
            }
        }
    }

    // Write 16-bit PCM WAV
    fs::path tmp_wav = fs::temp_directory_path() / ("mercuryc_audio_" + std::to_string(GetCurrentProcessId()) + ".wav");
    std::ofstream ofs(tmp_wav, std::ios::binary);
    if (!ofs) return "";

    uint32_t data_bytes = static_cast<uint32_t>(total_frames * 2 * sizeof(int16_t));
    uint32_t riff_sz = 36 + data_bytes;
    uint16_t fmt = 1, ch = 2, blk = 4, bps = 16;
    uint32_t sr = SR, byte_rate = SR * 4, sub1 = 16;

    ofs.write("RIFF", 4);
    ofs.write(reinterpret_cast<const char*>(&riff_sz), 4);
    ofs.write("WAVEfmt ", 8);
    ofs.write(reinterpret_cast<const char*>(&sub1), 4);
    ofs.write(reinterpret_cast<const char*>(&fmt), 2);
    ofs.write(reinterpret_cast<const char*>(&ch), 2);
    ofs.write(reinterpret_cast<const char*>(&sr), 4);
    ofs.write(reinterpret_cast<const char*>(&byte_rate), 4);
    ofs.write(reinterpret_cast<const char*>(&blk), 2);
    ofs.write(reinterpret_cast<const char*>(&bps), 2);
    ofs.write("data", 4);
    ofs.write(reinterpret_cast<const char*>(&data_bytes), 4);

    std::vector<int16_t> pcm16(total_frames * 2);
    for (size_t i = 0; i < pcm16.size(); ++i) {
        float v = std::clamp(mix[i], -1.0f, 1.0f);
        pcm16[i] = static_cast<int16_t>(std::lrint(v * 32767.0f));
    }
    ofs.write(reinterpret_cast<const char*>(pcm16.data()), data_bytes);
    return tmp_wav.string();
}

} // namespace mc
