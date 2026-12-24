#include "osuapi.hpp"
#include "json_mini.hpp"
#include "replay.hpp"

#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace fs = std::filesystem;

namespace mc {

namespace {

std::mutex g_tok_mu;
std::string g_cached_cid;
std::string g_cached_token;
std::chrono::steady_clock::time_point g_cached_exp;

std::string trim_copy(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

std::string unquote_copy(const std::string& s) {
    std::string t = trim_copy(s);
    if (t.size() >= 2 && ((t.front() == '"' && t.back() == '"') || (t.front() == '\'' && t.back() == '\''))) {
        return t.substr(1, t.size() - 2);
    }
    return t;
}

std::string url_encode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

void load_env_credentials(std::string& out_cid, std::string& out_csec) {
    auto read_env_var = [](const char* name) -> std::string {
        const char* val = std::getenv(name);
        return val ? trim_copy(val) : "";
    };
    out_cid = read_env_var("OSU_CLIENT_ID");
    out_csec = read_env_var("OSU_CLIENT_SECRET");
    if (!out_cid.empty() && !out_csec.empty()) return;

    std::vector<fs::path> candidates;
    auto add_dir = [&](const fs::path& p) {
        if (p.empty()) return;
        candidates.push_back(p / ".env");
        candidates.push_back(p / ".." / ".env");
        candidates.push_back(p / ".." / ".." / ".env");
    };
    char exe_buf[MAX_PATH] = {};
    if (GetModuleFileNameA(nullptr, exe_buf, MAX_PATH) > 0) {
        add_dir(fs::path(exe_buf).parent_path());
    }
    std::error_code ec;
    add_dir(fs::current_path(ec));

    for (const auto& p : candidates) {
        if (!fs::exists(p, ec) || !fs::is_regular_file(p, ec)) continue;
        std::ifstream f(p);
        if (!f.is_open()) continue;
        std::string line;
        while (std::getline(f, line)) {
            std::string t = trim_copy(line);
            if (t.empty() || t[0] == '#') continue;
            size_t eq = t.find('=');
            if (eq == std::string::npos) continue;
            std::string k = trim_copy(t.substr(0, eq));
            std::string v = unquote_copy(t.substr(eq + 1));
            if (k == "OSU_CLIENT_ID" && out_cid.empty()) out_cid = v;
            else if (k == "OSU_CLIENT_SECRET" && out_csec.empty()) out_csec = v;
        }
        if (!out_cid.empty() && !out_csec.empty()) break;
    }
}

struct HttpResponse {
    int status = 0;
    std::vector<uint8_t> body;
};

HttpResponse winhttp_request(
    const std::string& method,
    const std::string& url_str,
    const std::string& body_str,
    const std::string& content_type,
    const std::string& bearer_token
) {
    HttpResponse out;
    std::wstring wurl = utf8_to_wide(url_str);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {};
    wchar_t path[2048] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc)) {
        return out;
    }

    HINTERNET hSession = WinHttpOpen(L"Mavier-Renderer/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) return out;

    WinHttpSetTimeouts(hSession, 6000, 6000, 8000, 8000);
    HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        return out;
    }

    std::wstring wmethod = utf8_to_wide(method);
    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConnect, wmethod.c_str(), path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return out;
    }

    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

    std::ostringstream hdrs;
    hdrs << "Accept: application/json\r\n";
    if (!content_type.empty()) hdrs << "Content-Type: " << content_type << "\r\n";
    if (!bearer_token.empty()) hdrs << "Authorization: Bearer " << bearer_token << "\r\n";
    std::wstring whdrs = utf8_to_wide(hdrs.str());

    const void* payload = body_str.empty() ? WINHTTP_NO_REQUEST_DATA : body_str.data();
    DWORD payload_len = static_cast<DWORD>(body_str.size());
    if (!WinHttpSendRequest(hReq, whdrs.c_str(), static_cast<DWORD>(whdrs.size()), const_cast<void*>(payload), payload_len, payload_len, 0)) {
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return out;
    }
    if (!WinHttpReceiveResponse(hReq, nullptr)) {
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return out;
    }

    DWORD status_code = 0;
    DWORD sc_size = sizeof(status_code);
    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status_code, &sc_size, WINHTTP_NO_HEADER_INDEX);
    out.status = static_cast<int>(status_code);

    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
        size_t old_sz = out.body.size();
        out.body.resize(old_sz + avail);
        DWORD read_n = 0;
        if (WinHttpReadData(hReq, out.body.data() + old_sz, avail, &read_n)) {
            out.body.resize(old_sz + read_n);
        } else {
            out.body.resize(old_sz);
            break;
        }
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);
    return out;
}

std::string get_oauth_token() {
    std::string cid, csec;
    load_env_credentials(cid, csec);
    if (cid.empty() || csec.empty() || cid == "your_client_id_here") return "";

    std::lock_guard<std::mutex> lk(g_tok_mu);
    auto now = std::chrono::steady_clock::now();
    if (!g_cached_token.empty() && g_cached_cid == cid && now < g_cached_exp) {
        return g_cached_token;
    }

    std::string form = "client_id=" + url_encode(cid) +
                       "&client_secret=" + url_encode(csec) +
                       "&grant_type=client_credentials&scope=public";
    HttpResponse resp = winhttp_request("POST", "https://osu.ppy.sh/oauth/token", form, "application/x-www-form-urlencoded", "");
    if (resp.status != 200 || resp.body.empty()) return "";

    try {
        std::string text(resp.body.begin(), resp.body.end());
        auto root = json::parse(text);
        std::string tok = root.find("access_token") ? root.find("access_token")->as_string("") : "";
        int expires_in = root.find("expires_in") ? root.find("expires_in")->as_int(3600) : 3600;
        if (!tok.empty()) {
            g_cached_cid = cid;
            g_cached_token = tok;
            g_cached_exp = now + std::chrono::seconds(std::max(60, expires_in - 60));
            return g_cached_token;
        }
    } catch (...) {
    }
    return "";
}

std::vector<std::string> difficulty_mod_acronyms(uint32_t mods) {
    std::vector<std::string> out;
    if (mods & (ModDoubleTime | ModNightcore)) out.push_back("DT");
    else if (mods & (ModHalfTime | (1u << 31))) out.push_back("HT");
    if (mods & ModEasy) out.push_back("EZ");
    else if (mods & ModHardRock) out.push_back("HR");
    return out;
}

} // namespace

std::string format_with_commas(int n) {
    if (n <= 0) return std::to_string(n);
    std::string s = std::to_string(n);
    std::string out;
    out.reserve(s.size() + 4);
    int rem = static_cast<int>(s.size()) % 3;
    for (int i = 0; i < static_cast<int>(s.size()); ++i) {
        if (i > 0 && ((i - rem) % 3 == 0)) out.push_back(',');
        out.push_back(s[i]);
    }
    return out;
}

std::string PlayerProfile::format_subline() const {
    std::string out;
    if (global_rank > 0) {
        out += "#" + format_with_commas(global_rank) + " Global";
    }
    if (!country_code.empty() && country_rank > 0) {
        if (!out.empty()) out += "  \xE2\x80\xA2  ";
        out += country_code + " #" + format_with_commas(country_rank);
    } else if (!country_code.empty()) {
        if (!out.empty()) out += "  \xE2\x80\xA2  ";
        out += country_code;
    }
    return out;
}

ApiBeatmapInfo fetch_beatmap_api_metadata(
    const std::string& md5_checksum,
    uint32_t mods_raw,
    bool offline,
    int mode
) {
    ApiBeatmapInfo info;
    if (offline || md5_checksum.empty()) return info;
    std::string tok = get_oauth_token();
    if (tok.empty()) return info;

    std::string url = "https://osu.ppy.sh/api/v2/beatmaps/lookup?checksum=" + url_encode(md5_checksum);
    HttpResponse resp = winhttp_request("GET", url, "", "", tok);
    if (resp.status != 200 || resp.body.empty()) return info;

    try {
        std::string text(resp.body.begin(), resp.body.end());
        auto root = json::parse(text);
        if (!root.is_object()) return info;
        info.ok = true;
        info.beatmap_id = root.find("id") ? static_cast<long long>(root.find("id")->as_double(0)) : 0;
        if (const auto* v = root.find("version")) info.version = v->as_string("");
        double base_sr = root.find("difficulty_rating") ? root.find("difficulty_rating")->as_double(0.0) : 0.0;
        if (const auto* bs = root.find("beatmapset"); bs && bs->is_object()) {
            std::string tu = bs->find("title_unicode") ? bs->find("title_unicode")->as_string("") : "";
            std::string t = bs->find("title") ? bs->find("title")->as_string("") : "";
            info.title_unicode = !tu.empty() ? tu : t;
            std::string au = bs->find("artist_unicode") ? bs->find("artist_unicode")->as_string("") : "";
            std::string a = bs->find("artist") ? bs->find("artist")->as_string("") : "";
            info.artist_unicode = !au.empty() ? au : a;
            if (const auto* c = bs->find("creator")) info.creator = c->as_string("");
        }

        auto diff_mods = difficulty_mod_acronyms(mods_raw);
        if (info.beatmap_id > 0 && !diff_mods.empty()) {
            std::ostringstream payload;
            payload << "{\"mods\":[";
            for (size_t i = 0; i < diff_mods.size(); ++i) {
                if (i > 0) payload << ",";
                payload << "\"" << diff_mods[i] << "\"";
            }
            payload << "],\"ruleset\":\"" << ruleset_slug(mode) << "\"}";
            std::string aurl = "https://osu.ppy.sh/api/v2/beatmaps/" + std::to_string(info.beatmap_id) + "/attributes";
            HttpResponse aresp = winhttp_request("POST", aurl, payload.str(), "application/json", tok);
            if (aresp.status == 200 && !aresp.body.empty()) {
                try {
                    std::string atext(aresp.body.begin(), aresp.body.end());
                    auto aroot = json::parse(atext);
                    if (const auto* attrs = aroot.find("attributes"); attrs && attrs->is_object()) {
                        double sr = attrs->find("star_rating") ? attrs->find("star_rating")->as_double(0.0) : 0.0;
                        if (sr > 0.0) info.star_rating = std::round(sr * 100.0) / 100.0;
                    }
                } catch (...) {}
            }
        }
        if (info.star_rating <= 0.0 && base_sr > 0.0) {
            info.star_rating = std::round(base_sr * 100.0) / 100.0;
        }
    } catch (...) {
        info.ok = false;
    }
    return info;
}

PlayerProfile fetch_player_profile(const std::string& username, bool offline, int mode) {
    PlayerProfile prof;
    prof.username = trim_copy(username);
    if (offline || prof.username.empty()) return prof;
    std::string tok = get_oauth_token();
    if (tok.empty()) return prof;

    std::string url = "https://osu.ppy.sh/api/v2/users/" + url_encode(prof.username) + "/" + ruleset_slug(mode) + "?key=username";
    HttpResponse resp = winhttp_request("GET", url, "", "", tok);
    if (resp.status != 200 || resp.body.empty()) return prof;

    try {
        std::string text(resp.body.begin(), resp.body.end());
        auto root = json::parse(text);
        if (!root.is_object()) return prof;
        prof.from_api = true;
        if (const auto* idv = root.find("id")) prof.user_id = static_cast<long long>(idv->as_double(0));
        if (const auto* un = root.find("username"); un && !un->as_string("").empty()) prof.username = un->as_string("");
        if (const auto* av = root.find("avatar_url")) {
            prof.avatar_url = av->as_string("");
            if (!prof.avatar_url.empty() && prof.avatar_url[0] == '/') {
                prof.avatar_url = "https://osu.ppy.sh" + prof.avatar_url;
            }
        }
        std::string cc = root.find("country_code") ? trim_copy(root.find("country_code")->as_string("")) : "";
        if (const auto* co = root.find("country"); co && co->is_object()) {
            if (cc.empty() && co->find("code")) cc = trim_copy(co->find("code")->as_string(""));
            if (co->find("name")) prof.country_name = trim_copy(co->find("name")->as_string(""));
        }
        for (char& c : cc) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        prof.country_code = cc;

        if (const auto* st = root.find("statistics"); st && st->is_object()) {
            if (const auto* gr = st->find("global_rank")) prof.global_rank = gr->as_int(0);
            if (const auto* cr = st->find("country_rank")) prof.country_rank = cr->as_int(0);
            if (const auto* pp = st->find("pp")) prof.profile_pp = pp->as_double(0.0);
        }

        if (!prof.avatar_url.empty()) {
            HttpResponse av_resp = winhttp_request("GET", prof.avatar_url, "", "", "");
            if (av_resp.status == 200) prof.avatar_bytes = std::move(av_resp.body);
        }
        if (prof.country_code.size() == 2) {
            std::string cc_lo = prof.country_code;
            for (char& c : cc_lo) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            HttpResponse fl_resp = winhttp_request("GET", "https://flagcdn.com/w80/" + cc_lo + ".png", "", "", "");
            if (fl_resp.status != 200 || fl_resp.body.empty()) {
                fl_resp = winhttp_request("GET", "https://osu.ppy.sh/images/flags/" + prof.country_code + ".png", "", "", "");
            }
            if (fl_resp.status == 200) prof.flag_bytes = std::move(fl_resp.body);
        }
    } catch (...) {
    }
    return prof;
}

} // namespace mc
