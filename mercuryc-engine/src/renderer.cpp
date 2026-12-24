#include "renderer.hpp"
#include "cuda_nv12.hpp"
#include "dual_ending.hpp"

#include <windows.h>
#include <GL/gl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <sstream>
#include <thread>
#include <vector>

namespace mc {

namespace {

// Minimal GL 3.3 constants & function pointers loaded via wglGetProcAddress
using GLsizeiptr = ptrdiff_t;
using GLintptr = ptrdiff_t;
using GLchar = char;

#ifndef GL_ARRAY_BUFFER
constexpr GLenum GL_ARRAY_BUFFER = 0x8892;
#endif
#ifndef GL_STATIC_DRAW
constexpr GLenum GL_STATIC_DRAW = 0x88E4;
#endif
#ifndef GL_DYNAMIC_DRAW
constexpr GLenum GL_DYNAMIC_DRAW = 0x88E8;
#endif
#ifndef GL_FRAGMENT_SHADER
constexpr GLenum GL_FRAGMENT_SHADER = 0x8B30;
#endif
#ifndef GL_VERTEX_SHADER
constexpr GLenum GL_VERTEX_SHADER = 0x8B31;
#endif
#ifndef GL_COMPILE_STATUS
constexpr GLenum GL_COMPILE_STATUS = 0x8B81;
#endif
#ifndef GL_LINK_STATUS
constexpr GLenum GL_LINK_STATUS = 0x8B82;
#endif
#ifndef GL_FRAMEBUFFER
constexpr GLenum GL_FRAMEBUFFER = 0x8D40;
#endif
#ifndef GL_COLOR_ATTACHMENT0
constexpr GLenum GL_COLOR_ATTACHMENT0 = 0x8CE0;
#endif
#ifndef GL_FRAMEBUFFER_COMPLETE
constexpr GLenum GL_FRAMEBUFFER_COMPLETE = 0x8CD5;
#endif
#ifndef GL_RGBA8
constexpr GLenum GL_RGBA8 = 0x8058;
#endif
#ifndef GL_RGBA16F
constexpr GLenum GL_RGBA16F = 0x881A;
#endif
#ifndef GL_HALF_FLOAT
constexpr GLenum GL_HALF_FLOAT = 0x140B;
#endif
#ifndef GL_CLAMP_TO_EDGE
constexpr GLenum GL_CLAMP_TO_EDGE = 0x812F;
#endif
#ifndef GL_TEXTURE0
constexpr GLenum GL_TEXTURE0 = 0x84C0;
#endif
#ifndef GL_FUNC_ADD
constexpr GLenum GL_FUNC_ADD = 0x8006;
#endif

constexpr int WGL_CONTEXT_MAJOR_VERSION_ARB = 0x2091;
constexpr int WGL_CONTEXT_MINOR_VERSION_ARB = 0x2092;
constexpr int WGL_CONTEXT_PROFILE_MASK_ARB = 0x9126;
constexpr int WGL_CONTEXT_CORE_PROFILE_BIT_ARB = 0x00000001;

struct GLProcs {
    void (APIENTRY* glGenFramebuffers)(GLsizei, GLuint*) = nullptr;
    void (APIENTRY* glBindFramebuffer)(GLenum, GLuint) = nullptr;
    void (APIENTRY* glFramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint) = nullptr;
    GLenum (APIENTRY* glCheckFramebufferStatus)(GLenum) = nullptr;
    void (APIENTRY* glDeleteFramebuffers)(GLsizei, const GLuint*) = nullptr;

    GLuint (APIENTRY* glCreateShader)(GLenum) = nullptr;
    void (APIENTRY* glShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*) = nullptr;
    void (APIENTRY* glCompileShader)(GLuint) = nullptr;
    void (APIENTRY* glGetShaderiv)(GLuint, GLenum, GLint*) = nullptr;
    void (APIENTRY* glGetShaderInfoLog)(GLuint, GLsizei, GLsizei*, GLchar*) = nullptr;
    GLuint (APIENTRY* glCreateProgram)(void) = nullptr;
    void (APIENTRY* glAttachShader)(GLuint, GLuint) = nullptr;
    void (APIENTRY* glLinkProgram)(GLuint) = nullptr;
    void (APIENTRY* glGetProgramiv)(GLuint, GLenum, GLint*) = nullptr;
    void (APIENTRY* glDeleteShader)(GLuint) = nullptr;
    void (APIENTRY* glUseProgram)(GLuint) = nullptr;
    GLint (APIENTRY* glGetUniformLocation)(GLuint, const GLchar*) = nullptr;
    void (APIENTRY* glUniform2f)(GLint, GLfloat, GLfloat) = nullptr;
    void (APIENTRY* glUniform1i)(GLint, GLint) = nullptr;

    void (APIENTRY* glGenVertexArrays)(GLsizei, GLuint*) = nullptr;
    void (APIENTRY* glBindVertexArray)(GLuint) = nullptr;
    void (APIENTRY* glGenBuffers)(GLsizei, GLuint*) = nullptr;
    void (APIENTRY* glBindBuffer)(GLenum, GLuint) = nullptr;
    void (APIENTRY* glBufferData)(GLenum, GLsizeiptr, const void*, GLenum) = nullptr;
    void (APIENTRY* glBufferSubData)(GLenum, GLintptr, GLsizeiptr, const void*) = nullptr;
    void (APIENTRY* glEnableVertexAttribArray)(GLuint) = nullptr;
    void (APIENTRY* glVertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*) = nullptr;
    void (APIENTRY* glVertexAttribDivisor)(GLuint, GLuint) = nullptr;
    void (APIENTRY* glDrawArraysInstanced)(GLenum, GLint, GLsizei, GLsizei) = nullptr;
    void (APIENTRY* glActiveTexture)(GLenum) = nullptr;
    void (APIENTRY* glBlendEquation)(GLenum) = nullptr;

    bool load() {
        auto gp = [&](auto& fn, const char* nm) -> bool {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(wglGetProcAddress(nm));
            return fn != nullptr;
        };
        return gp(glGenFramebuffers, "glGenFramebuffers") &&
               gp(glBindFramebuffer, "glBindFramebuffer") &&
               gp(glFramebufferTexture2D, "glFramebufferTexture2D") &&
               gp(glCheckFramebufferStatus, "glCheckFramebufferStatus") &&
               gp(glDeleteFramebuffers, "glDeleteFramebuffers") &&
               gp(glCreateShader, "glCreateShader") &&
               gp(glShaderSource, "glShaderSource") &&
               gp(glCompileShader, "glCompileShader") &&
               gp(glGetShaderiv, "glGetShaderiv") &&
               gp(glGetShaderInfoLog, "glGetShaderInfoLog") &&
               gp(glCreateProgram, "glCreateProgram") &&
               gp(glAttachShader, "glAttachShader") &&
               gp(glLinkProgram, "glLinkProgram") &&
               gp(glGetProgramiv, "glGetProgramiv") &&
               gp(glDeleteShader, "glDeleteShader") &&
               gp(glUseProgram, "glUseProgram") &&
               gp(glGetUniformLocation, "glGetUniformLocation") &&
               gp(glUniform2f, "glUniform2f") &&
               gp(glUniform1i, "glUniform1i") &&
               gp(glGenVertexArrays, "glGenVertexArrays") &&
               gp(glBindVertexArray, "glBindVertexArray") &&
               gp(glGenBuffers, "glGenBuffers") &&
               gp(glBindBuffer, "glBindBuffer") &&
               gp(glBufferData, "glBufferData") &&
               gp(glBufferSubData, "glBufferSubData") &&
               gp(glEnableVertexAttribArray, "glEnableVertexAttribArray") &&
               gp(glVertexAttribPointer, "glVertexAttribPointer") &&
               gp(glVertexAttribDivisor, "glVertexAttribDivisor") &&
               gp(glDrawArraysInstanced, "glDrawArraysInstanced") &&
               gp(glActiveTexture, "glActiveTexture") &&
               gp(glBlendEquation, "glBlendEquation");
    }
};

const char* kVertShader = R"(#version 330 core
layout(location = 0) in vec2 in_vert;
layout(location = 1) in vec4 in_rect;
layout(location = 2) in vec4 in_uv;
layout(location = 3) in vec4 in_color;
uniform vec2 u_resolution;
out vec2 v_uv;
out vec4 v_color;
void main() {
    vec2 px = in_rect.xy + in_vert * in_rect.zw;
    vec2 ndc = (px / u_resolution) * 2.0 - 1.0;
    gl_Position = vec4(ndc.x, ndc.y, 0.0, 1.0);
    v_uv = mix(in_uv.xy, in_uv.zw, in_vert);
    v_color = in_color;
}
)";

const char* kFragShader = R"(#version 330 core
uniform sampler2D u_atlas;
in vec2 v_uv;
in vec4 v_color;
out vec4 fragColor;
void main() {
    vec4 texel = texture(u_atlas, v_uv);
    fragColor = texel * v_color;
}
)";

struct HiddenGLWindow {
    HWND hwnd = nullptr;
    HDC hdc = nullptr;
    HGLRC hglrc = nullptr;

    bool create(std::string& err) {
        WNDCLASSA wc{};
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "MercuryCOffscreenGL";
        RegisterClassA(&wc);

        hwnd = CreateWindowExA(0, "MercuryCOffscreenGL", "mc-gl", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
        if (!hwnd) { err = "CreateWindowExA failed"; return false; }
        hdc = GetDC(hwnd);

        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 32;
        int pf = ChoosePixelFormat(hdc, &pfd);
        if (!pf || !SetPixelFormat(hdc, pf, &pfd)) { err = "SetPixelFormat failed"; return false; }

        HGLRC temp = wglCreateContext(hdc);
        if (!temp || !wglMakeCurrent(hdc, temp)) { err = "wglCreateContext temp failed"; return false; }

        using PFNWGLCREATECONTEXTATTRIBSARB = HGLRC (WINAPI*)(HDC, HGLRC, const int*);
        auto wglCreateContextAttribsARB = reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARB>(
            wglGetProcAddress("wglCreateContextAttribsARB")
        );
        if (wglCreateContextAttribsARB) {
            const int attrs[] = {
                WGL_CONTEXT_MAJOR_VERSION_ARB, 3,
                WGL_CONTEXT_MINOR_VERSION_ARB, 3,
                WGL_CONTEXT_PROFILE_MASK_ARB, WGL_CONTEXT_CORE_PROFILE_BIT_ARB,
                0
            };
            hglrc = wglCreateContextAttribsARB(hdc, nullptr, attrs);
            if (hglrc) {
                wglMakeCurrent(nullptr, nullptr);
                wglDeleteContext(temp);
                wglMakeCurrent(hdc, hglrc);
                return true;
            }
        }
        hglrc = temp;
        return true;
    }

    ~HiddenGLWindow() {
        if (hglrc) {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(hglrc);
        }
        if (hwnd && hdc) ReleaseDC(hwnd, hdc);
        if (hwnd) DestroyWindow(hwnd);
    }
};

bool create_fbo(const GLProcs& glp, int w, int h, GLenum internal_fmt, GLenum type, GLenum filter, GLuint& fbo, GLuint& tex) {
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexImage2D(GL_TEXTURE_2D, 0, internal_fmt, w, h, 0, GL_RGBA, type, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glp.glGenFramebuffers(1, &fbo);
    glp.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glp.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
    return glp.glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

GLuint compile_program(const GLProcs& glp, std::string& err) {
    auto comp = [&](GLenum tp, const char* src) -> GLuint {
        GLuint s = glp.glCreateShader(tp);
        glp.glShaderSource(s, 1, &src, nullptr);
        glp.glCompileShader(s);
        GLint ok = 0;
        glp.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[512]{};
            glp.glGetShaderInfoLog(s, 512, nullptr, log);
            err = std::string("Shader compile error: ") + log;
            return 0;
        }
        return s;
    };
    GLuint vs = comp(GL_VERTEX_SHADER, kVertShader);
    if (!vs) return 0;
    GLuint fs = comp(GL_FRAGMENT_SHADER, kFragShader);
    if (!fs) return 0;
    GLuint p = glp.glCreateProgram();
    glp.glAttachShader(p, vs);
    glp.glAttachShader(p, fs);
    glp.glLinkProgram(p);
    glp.glDeleteShader(vs);
    glp.glDeleteShader(fs);
    return p;
}

} // namespace

bool render_video(
    const Beatmap& bm,
    const Replay& rep,
    const SimTimeline& sim,
    const SkinTextures& skin,
    const ResolvedMetadata& meta,
    const PlayerProfile& prof,
    const TimedDifficulty& timed_diff,
    const std::string& audio_wav_path,
    const std::string& out_mp4,
    double video_start_map_ms,
    double total_video_sec,
    const RenderConfig& cfg,
    RenderStats& out_stats,
    std::string& err
) {
    HiddenGLWindow glw;
    if (!glw.create(err)) return false;

    GLProcs glp;
    if (!glp.load()) {
        err = "Failed to load OpenGL 3.3 Core functions";
        return false;
    }

    const int width = cfg.width;
    const int height = cfg.height;
    const int fps = cfg.fps;
    const int k = bm.key_count;
    const float scale_y = static_cast<float>(height) / 480.0f;

    // Build TextureAtlas
    TextureAtlas atlas(4096, 4096);
    UVRect white_uv = atlas.add("white", RGBAImage{4, 4, std::vector<uint8_t>(64, 255)}, true);
    RGBAImage grad_v_img{4, 128, std::vector<uint8_t>(4 * 128 * 4, 0)};
    for (int y = 0; y < 128; ++y) {
        uint8_t a = static_cast<uint8_t>(std::lround((static_cast<double>(y) / 127.0) * 255.0));
        for (int x = 0; x < 4; ++x) grad_v_img.pixels[(static_cast<size_t>(y) * 4 + x) * 4 + 3] = a;
    }
    UVRect grad_v_uv = atlas.add("grad_v", grad_v_img, true);
    RGBAImage intro_img = render_intro_card(meta, prof);
    UVRect intro_uv = atlas.add("intro", intro_img, false);
    RGBAImage ending_img = render_ending_card(meta, rep);
    UVRect ending_uv = atlas.add("ending", ending_img, false);
    RGBAImage ring_disc_img = render_progress_ring_disc(128);
    UVRect ring_disc_uv = atlas.add("ring_disc", ring_disc_img, false);
    RGBAImage header_img = render_top_left_header(meta);
    UVRect header_uv = atlas.add("hud_header", header_img, false);
    RGBAImage player_tag_img = render_player_tag(rep.player_name);
    UVRect player_tag_uv = atlas.add("player_tag", player_tag_img, false);
    RGBAImage fg_played_img, fg_unplayed_img;
    render_fastgraph_sprites(timed_diff.graph_bins, 560, 88, ColorRGBA{110, 231, 183, 255}, fg_played_img, fg_unplayed_img);
    UVRect fg_played_uv = atlas.add("fg_played", fg_played_img, false);
    UVRect fg_unplayed_uv = atlas.add("fg_unplayed", fg_unplayed_img, false);
    GlyphAtlas g_atlas = build_hud_glyph_atlas(56);
    UVRect g_uv = atlas.add("glyphs", g_atlas.image, false);

    std::vector<UVRect> key_up_uvs(k), key_dn_uvs(k), note_uvs(k), head_uvs(k), body_uvs(k), tail_uvs(k);
    for (int i = 0; i < k; ++i) {
        std::string idx = std::to_string(i);
        key_up_uvs[i] = atlas.add("ku_" + idx, skin.key_up[i], false);
        key_dn_uvs[i] = atlas.add("kd_" + idx, skin.key_down[i], false);
        note_uvs[i] = atlas.add("nt_" + idx, skin.note_normal[i], false);
        head_uvs[i] = atlas.add("hd_" + idx, skin.note_head[i], false);
        body_uvs[i] = atlas.add("bd_" + idx, skin.note_body[i], false);
        tail_uvs[i] = atlas.add("tl_" + idx, skin.note_tail[i], false);
    }
    std::map<std::string, UVRect> judge_uvs;
    for (const auto& kv : skin.judgements) {
        judge_uvs[kv.first] = atlas.add("jg_" + kv.first, kv.second, false);
    }
    UVRect light_uv = atlas.add("light", skin.lighting, false);
    UVRect stage_left_uv, stage_right_uv, stage_hint_uv, stage_light_uv;
    bool has_stage_left = skin.has_stage_left, has_stage_right = skin.has_stage_right, has_stage_hint = skin.has_stage_hint, has_stage_light = skin.has_stage_light;
    if (has_stage_left) stage_left_uv = atlas.add("stage_left", skin.stage_left, false);
    if (has_stage_right) stage_right_uv = atlas.add("stage_right", skin.stage_right, false);
    if (has_stage_hint) stage_hint_uv = atlas.add("stage_hint", skin.stage_hint, false);
    if (has_stage_light) stage_light_uv = atlas.add("stage_light", skin.stage_light, false);
    RGBAImage bg_img = load_background(bm, width, height, cfg.bg_dim);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    GLuint out_fbo = 0, out_tex = 0;
    if (!create_fbo(glp, width, height, GL_RGBA8, GL_UNSIGNED_BYTE, GL_LINEAR, out_fbo, out_tex)) {
        err = "Failed to create outFBO";
        return false;
    }

    bool mb_active = cfg.mb_enabled && cfg.mb_samples >= 2;
    GLuint sub_fbo = 0, sub_tex = 0, accum_fbo = 0, accum_tex = 0;
    if (mb_active) {
        if (!create_fbo(glp, width, height, GL_RGBA8, GL_UNSIGNED_BYTE, GL_NEAREST, sub_fbo, sub_tex) ||
            !create_fbo(glp, width, height, GL_RGBA16F, GL_HALF_FLOAT, GL_NEAREST, accum_fbo, accum_tex)) {
            err = "Failed to create Motion Blur FBOs";
            return false;
        }
    }

    GLuint prog = compile_program(glp, err);
    if (!prog) return false;
    glp.glUseProgram(prog);
    glp.glUniform2f(glp.glGetUniformLocation(prog, "u_resolution"), static_cast<float>(width), static_cast<float>(height));
    glp.glUniform1i(glp.glGetUniformLocation(prog, "u_atlas"), 0);

    GLuint atlas_tex = 0, bg_tex = 0;
    glGenTextures(1, &atlas_tex);
    glp.glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, atlas.width, atlas.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas.pixels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    if (bg_img.width > 0) {
        glGenTextures(1, &bg_tex);
        glBindTexture(GL_TEXTURE_2D, bg_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bg_img.width, bg_img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, bg_img.pixels.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glBindTexture(GL_TEXTURE_2D, atlas_tex);
    }

    constexpr int max_instances = 16384;
    constexpr int floats_per_inst = 12;
    std::vector<float> inst_cpu(max_instances * floats_per_inst, 0.0f);

    GLuint vao = 0, quad_vbo = 0, inst_vbo = 0;
    glp.glGenVertexArrays(1, &vao);
    glp.glBindVertexArray(vao);
    const float quad_verts[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    glp.glGenBuffers(1, &quad_vbo);
    glp.glBindBuffer(GL_ARRAY_BUFFER, quad_vbo);
    glp.glBufferData(GL_ARRAY_BUFFER, sizeof(quad_verts), quad_verts, GL_STATIC_DRAW);
    glp.glEnableVertexAttribArray(0);
    glp.glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, reinterpret_cast<void*>(0));

    glp.glGenBuffers(1, &inst_vbo);
    glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
    glp.glBufferData(GL_ARRAY_BUFFER, max_instances * floats_per_inst * 4, nullptr, GL_DYNAMIC_DRAW);
    GLsizei stride = floats_per_inst * 4;
    glp.glEnableVertexAttribArray(1);
    glp.glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
    glp.glVertexAttribDivisor(1, 1);
    glp.glEnableVertexAttribArray(2);
    glp.glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(16));
    glp.glVertexAttribDivisor(2, 1);
    glp.glEnableVertexAttribArray(3);
    glp.glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(32));
    glp.glVertexAttribDivisor(3, 1);

    // Initialize CUDA GL-Interop + PTX BT.709 NV12 Converter
    CudaNV12Converter cuda_nv12;
    std::string cuda_mode;
    cuda_nv12.init(width, height, out_tex, cuda_mode);
    out_stats.cuda_mode = cuda_mode;

    // Launch FFmpeg NVENC receiving raw NV12
    std::ostringstream ff_cmd;
    ff_cmd << "ffmpeg -y -f rawvideo -pix_fmt nv12 -s " << width << "x" << height << " -r " << fps << " -i - ";
    if (!audio_wav_path.empty()) {
        ff_cmd << "-i \"" << audio_wav_path << "\" ";
    }
    ff_cmd << "-c:v " << cfg.codec << " -preset p4 ";
    if (cfg.rc == "cqp") {
        ff_cmd << "-rc constqp -qp " << cfg.cq << " ";
    } else {
        ff_cmd << "-rc vbr -cq " << cfg.cq << " -b:v " << cfg.bitrate << " -maxrate " << cfg.maxrate << " ";
    }
    ff_cmd << "-pix_fmt nv12 -movflags +faststart ";
    if (!audio_wav_path.empty()) {
        ff_cmd << "-c:a aac -b:a " << cfg.audio_bitrate << " -shortest ";
    } else {
        ff_cmd << "-an ";
    }
    ff_cmd << "\"" << out_mp4 << "\" 2>nul";

    FILE* ff_pipe = _popen(ff_cmd.str().c_str(), "wb");
    if (!ff_pipe) {
        err = "Failed to spawn FFmpeg NVENC process";
        return false;
    }

    // 4-slot NV12 ring buffer + writer thread
    const size_t nv12_bytes = cuda_nv12.nv12_byte_size();
    std::vector<std::vector<uint8_t>> pool(4, std::vector<uint8_t>(nv12_bytes));
    std::deque<int> free_slots{0, 1, 2, 3};
    std::deque<int> write_queue;
    std::mutex q_mtx;
    std::condition_variable q_cv;
    bool writer_stop = false;
    bool writer_err = false;

    std::thread writer_thread([&]() {
        while (true) {
            int slot = -1;
            {
                std::unique_lock<std::mutex> lk(q_mtx);
                q_cv.wait(lk, [&]() { return !write_queue.empty() || writer_stop; });
                if (write_queue.empty() && writer_stop) break;
                slot = write_queue.front();
                write_queue.pop_front();
            }
            size_t written = fwrite(pool[slot].data(), 1, nv12_bytes, ff_pipe);
            if (written != nv12_bytes) writer_err = true;
            {
                std::lock_guard<std::mutex> lk(q_mtx);
                free_slots.push_back(slot);
            }
            q_cv.notify_one();
        }
    });

    // Playfield geometry with faithful skin.ini spacing & native aspect ratios
    std::vector<float> col_widths(k), col_spacings(std::max(0, k - 1), 0.0f);
    std::vector<float> key_up_heights(k), key_dn_heights(k), note_heights(k), head_heights(k), tail_heights(k);
    float total_pf_w = 0.0f;
    for (int i = 0; i < k; ++i) {
        float lw = cfg.col_width_override > 0 ? static_cast<float>(cfg.col_width_override) : static_cast<float>(skin.layout.column_widths[i]);
        col_widths[i] = lw * scale_y;
        total_pf_w += col_widths[i];
        if (i < static_cast<int>(col_spacings.size()) && i < static_cast<int>(skin.layout.column_spacing.size())) {
            col_spacings[i] = static_cast<float>(skin.layout.column_spacing[i]) * scale_y;
            total_pf_w += col_spacings[i];
        }
        float h_scale_w = skin.layout.width_for_note_height_scale > 0.0
                              ? static_cast<float>(skin.layout.width_for_note_height_scale) * scale_y
                              : col_widths[i];
        key_up_heights[i] = std::max(1.0f, static_cast<float>(skin.key_up_logical_h[i]) * scale_y);
        key_dn_heights[i] = std::max(1.0f, static_cast<float>(skin.key_down_logical_h[i]) * scale_y);
        note_heights[i] = std::max(8.0f, h_scale_w / std::max(0.15f, note_uvs[i].aspect));
        head_heights[i] = std::max(8.0f, h_scale_w / std::max(0.15f, head_uvs[i].aspect));
        tail_heights[i] = std::max(8.0f, h_scale_w / std::max(0.15f, tail_uvs[i].aspect));
    }
    float pf_x0 = (static_cast<float>(width) - total_pf_w) * 0.5f + static_cast<float>(cfg.playfield_x_offset);
    std::vector<float> col_xs(k);
    float cx = pf_x0;
    for (int i = 0; i < k; ++i) {
        col_xs[i] = cx;
        cx += col_widths[i];
        if (i < static_cast<int>(col_spacings.size())) cx += col_spacings[i];
    }

    float logical_hit_y = cfg.hit_pos_override > 0 ? static_cast<float>(cfg.hit_pos_override) : static_cast<float>(skin.layout.hit_position);
    float hit_y = cfg.upside_down ? (static_cast<float>(height) - logical_hit_y * scale_y) : (logical_hit_y * scale_y);
    float scroll_dir = cfg.upside_down ? -1.0f : 1.0f;
    double rep_rate = std::max(0.25, rep.rate_multiplier());
    float scroll_scale = scale_y / static_cast<float>(rep_rate);

    auto push_inst = [&](int idx, float x, float y, float w, float h, const UVRect& uv, float r, float g, float b, float a) -> int {
        if (idx >= max_instances) return idx;
        float* d = &inst_cpu[static_cast<size_t>(idx) * floats_per_inst];
        d[0] = x; d[1] = y; d[2] = w; d[3] = h;
        d[4] = uv.u0; d[5] = uv.v0; d[6] = uv.u1; d[7] = uv.v1;
        d[8] = r; d[9] = g; d[10] = b; d[11] = a;
        return idx + 1;
    };

    auto push_text = [&](int idx, const std::string& text, float x, float y, float scale, float r, float g, float b, float a, bool align_right) -> int {
        if (align_right) {
            float tw = 0.0f;
            for (char ch : text) {
                auto it = g_atlas.glyphs.find(ch);
                tw += (it != g_atlas.glyphs.end() ? it->second.advance : 24.0f) * scale;
            }
            x -= tw;
        }
        float gh = static_cast<float>(g_atlas.line_height) * scale;
        float g_span = g_uv.u1 - g_uv.u0;
        for (char ch : text) {
            auto it = g_atlas.glyphs.find(ch);
            float adv = (it != g_atlas.glyphs.end() ? it->second.advance : 24.0f) * scale;
            if (it != g_atlas.glyphs.end() && ch != ' ') {
                float u0 = g_uv.u0 + it->second.u0 * g_span;
                float u1 = g_uv.u0 + it->second.u1 * g_span;
                float gw = it->second.width * scale;
                idx = push_inst(idx, x, y, gw, gh, UVRect{u0, g_uv.v0, u1, g_uv.v1, 1.0f}, r, g, b, a);
            }
            x += adv;
        }
        return idx;
    };

    float max_span_y = std::max(hit_y, static_cast<float>(height) - hit_y);
    double max_vis_scroll = (max_span_y / scale_y) + 80.0;
    double min_vis_scroll = -(max_span_y / scale_y) - 60.0;
    float lane_alpha = static_cast<float>(cfg.lane_opacity);

    float bg_quad[12] = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 0, 1, 1, 1, 1, 1, 1};

    auto render_playfield = [&](double t_map) {
        if (cfg.bg_dim >= 0.999) glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        else glClearColor(0.03f, 0.04f, 0.06f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        if (bg_tex) {
            glBindTexture(GL_TEXTURE_2D, bg_tex);
            glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
            glp.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(bg_quad), bg_quad);
            glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
            glBindTexture(GL_TEXTURE_2D, atlas_tex);
        }

        int n_inst = 0;
        n_inst = push_inst(n_inst, pf_x0 - 6 * scale_y, 0, total_pf_w + 12 * scale_y, static_cast<float>(height), white_uv, 0.04f, 0.05f, 0.08f, lane_alpha * 0.95f);
        for (int col = 0; col < k; ++col) {
            const auto& cc = skin.layout.column_colors[col];
            n_inst = push_inst(n_inst, col_xs[col], 0, col_widths[col], static_cast<float>(height), white_uv,
                               cc.r / 255.0f, cc.g / 255.0f, cc.b / 255.0f, lane_alpha);
        }

        // StageLeft / StageRight + Column Dividers + StageHint + JudgementLine + StageLight
        if (has_stage_left) {
            float sl_w = 12.0f * scale_y;
            n_inst = push_inst(n_inst, pf_x0 - sl_w, 0, sl_w, static_cast<float>(height), stage_left_uv, 1, 1, 1, 0.95f);
        }
        if (has_stage_right) {
            float sr_w = 12.0f * scale_y;
            n_inst = push_inst(n_inst, pf_x0 + total_pf_w, 0, sr_w, static_cast<float>(height), stage_right_uv, 1, 1, 1, 0.95f);
        }
        if (skin.layout.column_line_width > 0.0) {
            float clw = std::max(1.0f, static_cast<float>(skin.layout.column_line_width) * 0.74f * scale_y);
            for (int col = 1; col < k; ++col) {
                n_inst = push_inst(n_inst, col_xs[col] - clw * 0.5f, 0, clw, static_cast<float>(height), white_uv, 1, 1, 1, 0.22f);
            }
        }
        if (has_stage_hint) {
            float sh_h = std::max(24.0f * scale_y, total_pf_w / std::max(0.5f, stage_hint_uv.aspect) * 0.25f * 1.44225f);
            n_inst = push_inst(n_inst, pf_x0, hit_y - sh_h * 0.5f, total_pf_w, sh_h, stage_hint_uv, 1, 1, 1, 0.92f);
        }
        if (skin.layout.judgement_line || !has_stage_hint) {
            n_inst = push_inst(n_inst, pf_x0, hit_y - 1.5f * scale_y, total_pf_w, 3.0f * scale_y, white_uv, 0.92f, 0.96f, 1.0f, 0.85f);
        }

        uint32_t key_mask = sim.key_mask_at(t_map);
        if (has_stage_light) {
            float light_y = static_cast<float>(skin.layout.light_position) * scale_y;
            if (cfg.upside_down) light_y = static_cast<float>(height) - light_y;
            float light_max_h = static_cast<float>(height) * 0.42f;
            for (int col = 0; col < k; ++col) {
                bool pressed = (key_mask & (1U << col)) != 0;
                float f = 0.0f;
                if (pressed) f = 1.0f;
                else {
                    double rel_age = t_map - sim.last_release_before(col, t_map);
                    if (rel_age >= 0.0 && rel_age < 250.0) f = static_cast<float>(1.0 - rel_age / 250.0);
                }
                if (f > 0.01f) {
                    float lh = light_max_h * f;
                    float ly = cfg.upside_down ? light_y : (light_y - lh);
                    n_inst = push_inst(n_inst, col_xs[col], ly, col_widths[col], lh, stage_light_uv, 1, 1, 1, f * 0.82f);
                }
            }
        }

        double cur_scroll = bm.scroll_at(t_map);
        if (!bm.barline_scrolls.empty()) {
            double min_s = cur_scroll + min_vis_scroll * rep_rate;
            double max_s = cur_scroll + max_vis_scroll * rep_rate;
            auto lo = std::lower_bound(bm.barline_scrolls.begin(), bm.barline_scrolls.end(), min_s);
            auto hi = std::upper_bound(bm.barline_scrolls.begin(), bm.barline_scrolls.end(), max_s);
            float bh = std::max(1.0f, static_cast<float>(skin.layout.barline_height) * scale_y);
            for (auto it = lo; it != hi; ++it) {
                double ds = *it - cur_scroll;
                float by = hit_y - static_cast<float>(ds) * scroll_scale * scroll_dir;
                if (by >= -4 && by <= height + 4) {
                    float ba = 0.35f;
                    if (ds < 0.0) ba *= static_cast<float>(std::max(0.0, 1.0 + ds / (std::max(0.01, (402.0 * cfg.scroll_speed) / 11485.0) * 150.0)));
                    if (ba > 0.01f) n_inst = push_inst(n_inst, pf_x0, by - bh * 0.5f, total_pf_w, bh, white_uv, 1.0f, 1.0f, 1.0f, ba);
                }
            }
        }

        if (skin.layout.keys_under_notes) {
            for (int col = 0; col < k; ++col) {
                double rel_age = t_map - sim.last_release_before(col, t_map);
                bool vis_pressed = ((key_mask & (1U << col)) != 0) || (rel_age >= 0.0 && rel_age < 80.0);
                const UVRect& uv = vis_pressed ? key_dn_uvs[col] : key_up_uvs[col];
                float kh = vis_pressed ? key_dn_heights[col] : key_up_heights[col];
                float ky = cfg.upside_down ? 0.0f : (static_cast<float>(height) - kh);
                n_inst = push_inst(n_inst, col_xs[col], ky, col_widths[col], kh, uv, 1, 1, 1, 1);
            }
        }

        auto [lo_i, hi_i] = bm.visible_scroll_range(cur_scroll + min_vis_scroll * rep_rate, cur_scroll + max_vis_scroll * rep_rate);
        for (size_t oi = lo_i; oi < hi_i; ++oi) {
            const auto& obj = bm.hit_objects[oi];
            const auto& st = sim.object_states[oi];
            int col = obj.column;
            float cx_col = col_xs[col], cw = col_widths[col], nh = note_heights[col];

            if (obj.is_hold) {
                if (st.has_release_time && t_map >= st.release_time && !st.dropped) continue;
                bool is_holding = st.has_press_time && t_map >= st.press_time && (!st.has_release_time || t_map < st.release_time);
                bool is_holding_clamped = is_holding && t_map >= obj.start_time;
                float y_head = hit_y - static_cast<float>(obj.start_scroll - cur_scroll) * scroll_scale * scroll_dir;
                float y_tail = hit_y - static_cast<float>(obj.end_scroll - cur_scroll) * scroll_scale * scroll_dir;
                if (is_holding_clamped) y_head = hit_y;
                float hh = head_heights[col];
                float th = tail_heights[col];
                float tint = 1.0f;
                if (st.has_missing_time && t_map >= st.missing_start_time) {
                    float mt = static_cast<float>(std::min(1.0, (t_map - st.missing_start_time) / 60.0));
                    tint = 1.0f - 0.55f * mt;
                }
                float max_h = std::max(hh, th);

                if (!cfg.upside_down) {
                    float head_top = y_head - hh;
                    float clip_y = hit_y - hh * 0.5f;
                    if (skin.body_has_top_cap[col]) {
                        float body_start_y = y_tail;
                        float body_end_y = y_head - hh * 0.5f;
                        if (is_holding_clamped && body_end_y > clip_y) body_end_y = clip_y;
                        float cap_h = cw / std::max(0.15f, tail_uvs[col].aspect);
                        if (body_start_y > height + hh || y_head < -hh) continue;
                        if (body_end_y > body_start_y) {
                            float split_y = body_start_y + cap_h;
                            if (body_end_y >= split_y) {
                                n_inst = push_inst(n_inst, cx_col, body_start_y, cw, cap_h, tail_uvs[col], tint, tint, tint, 1.0f);
                                n_inst = push_inst(n_inst, cx_col, split_y, cw, body_end_y - split_y, body_uvs[col], tint, tint, tint, 1.0f);
                            } else {
                                float vis_h = body_end_y - body_start_y;
                                UVRect tuv = tail_uvs[col];
                                tuv.v1 = tuv.v0 + (tuv.v1 - tuv.v0) * (vis_h / cap_h);
                                n_inst = push_inst(n_inst, cx_col, body_start_y, cw, vis_h, tuv, tint, tint, tint, 1.0f);
                            }
                        }
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, head_uvs[col], tint, tint, tint, 1.0f);
                    } else {
                        float b_bot = y_head - hh * 0.5f;
                        float b_top = y_tail - th * 0.5f;
                        if (is_holding_clamped && b_bot > clip_y) b_bot = clip_y;
                        if (b_top > height + max_h || y_head < -max_h) continue;
                        if (b_bot > b_top && y_tail < y_head) {
                            n_inst = push_inst(n_inst, cx_col, b_top, cw, b_bot - b_top, body_uvs[col], tint, tint, tint, 1.0f);
                        }
                        float tail_top = y_tail - th;
                        float tail_bot = y_tail;
                        if (is_holding_clamped) {
                            if (tail_top < clip_y) {
                                if (tail_bot > clip_y) {
                                    float vis_h = clip_y - tail_top;
                                    UVRect tuv = tail_uvs[col];
                                    tuv.v1 = tuv.v0 + (tuv.v1 - tuv.v0) * (vis_h / th);
                                    n_inst = push_inst(n_inst, cx_col, tail_top, cw, vis_h, tuv, tint, tint, tint, 1.0f);
                                } else {
                                    n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tail_uvs[col], tint, tint, tint, 1.0f);
                                }
                            }
                        } else if (y_tail < y_head) {
                            n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tail_uvs[col], tint, tint, tint, 1.0f);
                        }
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, head_uvs[col], tint, tint, tint, 1.0f);
                    }
                } else {
                    float head_top = y_head;
                    float clip_y = hit_y + hh * 0.5f;
                    if (skin.body_has_top_cap[col]) {
                        float body_start_y = y_tail;
                        float body_end_y = y_head + hh * 0.5f;
                        if (is_holding_clamped && body_end_y < clip_y) body_end_y = clip_y;
                        float cap_h = cw / std::max(0.15f, tail_uvs[col].aspect);
                        if (y_head > height + hh || body_start_y < -hh) continue;
                        if (body_start_y > body_end_y) {
                            float split_y = body_start_y - cap_h;
                            UVRect tuv = tail_uvs[col];
                            std::swap(tuv.v0, tuv.v1);
                            if (body_end_y <= split_y) {
                                n_inst = push_inst(n_inst, cx_col, split_y, cw, cap_h, tuv, tint, tint, tint, 1.0f);
                                n_inst = push_inst(n_inst, cx_col, body_end_y, cw, split_y - body_end_y, body_uvs[col], tint, tint, tint, 1.0f);
                            } else {
                                float vis_h = body_start_y - body_end_y;
                                tuv.v0 = tuv.v1 - (tuv.v1 - tuv.v0) * (vis_h / cap_h);
                                n_inst = push_inst(n_inst, cx_col, body_end_y, cw, vis_h, tuv, tint, tint, tint, 1.0f);
                            }
                        }
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, head_uvs[col], tint, tint, tint, 1.0f);
                    } else {
                        float b_top = y_head + hh * 0.5f;
                        float b_bot = y_tail + th * 0.5f;
                        if (is_holding_clamped && b_top < clip_y) b_top = clip_y;
                        if (y_head > height + max_h || b_bot < -max_h) continue;
                        if (b_bot > b_top && y_tail > y_head) {
                            n_inst = push_inst(n_inst, cx_col, b_top, cw, b_bot - b_top, body_uvs[col], tint, tint, tint, 1.0f);
                        }
                        float tail_top = y_tail;
                        float tail_bot = y_tail + th;
                        UVRect tuv = tail_uvs[col];
                        std::swap(tuv.v0, tuv.v1);
                        if (is_holding_clamped) {
                            if (tail_bot > clip_y) {
                                if (tail_top < clip_y) {
                                    float vis_h = tail_bot - clip_y;
                                    tuv.v0 = tuv.v1 - (tuv.v1 - tuv.v0) * (vis_h / th);
                                    n_inst = push_inst(n_inst, cx_col, clip_y, cw, vis_h, tuv, tint, tint, tint, 1.0f);
                                } else {
                                    n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tuv, tint, tint, tint, 1.0f);
                                }
                            }
                        } else if (y_tail > y_head) {
                            n_inst = push_inst(n_inst, cx_col, tail_top, cw, th, tuv, tint, tint, tint, 1.0f);
                        }
                        n_inst = push_inst(n_inst, cx_col, head_top, cw, hh, head_uvs[col], tint, tint, tint, 1.0f);
                    }
                }
            } else {
                if (st.has_hit_time && !st.missed && t_map >= st.hit_time) continue;
                float y_note = hit_y - static_cast<float>(obj.start_scroll - cur_scroll) * scroll_scale * scroll_dir;
                float note_top = cfg.upside_down ? y_note : (y_note - nh);
                if (note_top < -nh || note_top > height + nh) continue;
                float tint = 1.0f, alpha = 1.0f;
                if (st.missed && st.has_hit_time && t_map >= st.hit_time) {
                    double age = t_map - st.hit_time;
                    if (age >= 150.0) continue;
                    float mt = static_cast<float>(std::min(1.0, age / 60.0));
                    tint = 1.0f - 0.55f * mt;
                    alpha = static_cast<float>(std::max(0.0, 1.0 - age / 150.0));
                }
                n_inst = push_inst(n_inst, cx_col, note_top, cw, nh, note_uvs[col], tint, tint, tint, alpha);
            }
        }

        if (!skin.layout.keys_under_notes) {
            for (int col = 0; col < k; ++col) {
                double rel_age = t_map - sim.last_release_before(col, t_map);
                bool vis_pressed = ((key_mask & (1U << col)) != 0) || (rel_age >= 0.0 && rel_age < 80.0);
                const UVRect& uv = vis_pressed ? key_dn_uvs[col] : key_up_uvs[col];
                float kh = vis_pressed ? key_dn_heights[col] : key_up_heights[col];
                float ky = cfg.upside_down ? 0.0f : (static_cast<float>(height) - kh);
                n_inst = push_inst(n_inst, col_xs[col], ky, col_widths[col], kh, uv, 1, 1, 1, 1);
            }
        }

        if (cfg.hit_lighting) {
            std::vector<double> last_col(k, -1e9);
            for (const auto& ev : sim.recent_hit_events(t_map, 140.0, 20)) {
                if (ev.judgement != "0" && ev.time_ms > last_col[ev.column]) last_col[ev.column] = ev.time_ms;
            }
            for (int col = 0; col < k; ++col) {
                double age = t_map - last_col[col];
                if (age >= 0.0 && age < 140.0) {
                    float fa = static_cast<float>(1.0 - age / 140.0);
                    float ls = col_widths[col] * 1.45f;
                    n_inst = push_inst(n_inst, col_xs[col] + (col_widths[col] - ls) * 0.5f, hit_y - ls * 0.5f, ls, ls, light_uv, 1, 1, 1, fa * 0.85f);
                }
            }
        }

        // Visual Mod Overlays (osu!mania HD / FI / FL) over playfield, underneath HUD
        bool has_hd = (rep.mods & ModHidden) != 0;
        bool has_fi = (rep.mods & ModFadeIn) != 0;
        bool has_fl = (rep.mods & ModFlashlight) != 0;
        if (has_hd || has_fi || has_fl) {
            int pf_combo = 0, pf_score = 0;
            double pf_acc = 100.0;
            const HitEvent* pf_ev = nullptr;
            sim.stats_at(t_map, pf_combo, pf_score, pf_acc, pf_ev);
            UVRect grad_flip{grad_v_uv.u0, grad_v_uv.v1, grad_v_uv.u1, grad_v_uv.v0, grad_v_uv.aspect};
            if (has_hd) {
                double cov = std::min(400.0, 160.0 + pf_combo * 0.5) / 768.0;
                float cov_h = static_cast<float>(cov) * static_cast<float>(height);
                float grad_h = std::min(cov_h * 0.45f, 56.0f * scale_y);
                if (!cfg.upside_down) {
                    float top_y = hit_y - cov_h;
                    n_inst = push_inst(n_inst, pf_x0, top_y, total_pf_w, grad_h, grad_v_uv, 1, 1, 1, 1);
                    if (cov_h > grad_h) n_inst = push_inst(n_inst, pf_x0, top_y + grad_h, total_pf_w, cov_h - grad_h, white_uv, 0, 0, 0, 1);
                } else {
                    if (cov_h > grad_h) n_inst = push_inst(n_inst, pf_x0, hit_y, total_pf_w, cov_h - grad_h, white_uv, 0, 0, 0, 1);
                    n_inst = push_inst(n_inst, pf_x0, hit_y + cov_h - grad_h, total_pf_w, grad_h, grad_flip, 1, 1, 1, 1);
                }
            }
            if (has_fi) {
                double cov = std::min(400.0, 160.0 + pf_combo * 0.5) / 768.0;
                float cov_h = static_cast<float>(cov) * static_cast<float>(height);
                float grad_h = std::min(cov_h * 0.45f, 56.0f * scale_y);
                if (!cfg.upside_down) {
                    if (cov_h > grad_h) n_inst = push_inst(n_inst, pf_x0, 0, total_pf_w, cov_h - grad_h, white_uv, 0, 0, 0, 1);
                    n_inst = push_inst(n_inst, pf_x0, cov_h - grad_h, total_pf_w, grad_h, grad_flip, 1, 1, 1, 1);
                } else {
                    float top_y = static_cast<float>(height) - cov_h;
                    n_inst = push_inst(n_inst, pf_x0, top_y, total_pf_w, grad_h, grad_v_uv, 1, 1, 1, 1);
                    if (cov_h > grad_h) n_inst = push_inst(n_inst, pf_x0, top_y + grad_h, total_pf_w, cov_h - grad_h, white_uv, 0, 0, 0, 1);
                }
            }
            if (has_fl) {
                double cs = (pf_combo >= 200) ? 0.625 : ((pf_combo >= 100) ? 0.8125 : 1.0);
                float band_half = static_cast<float>(31.25 * cs) * scale_y;
                float grad_h = band_half * 0.70f;
                float mid_y = static_cast<float>(height) * 0.5f;
                float top_c = mid_y - band_half, bot_c = mid_y + band_half;
                if (top_c - grad_h > 0.0f) n_inst = push_inst(n_inst, 0, 0, static_cast<float>(width), top_c - grad_h, white_uv, 0, 0, 0, 1);
                n_inst = push_inst(n_inst, 0, top_c - grad_h, static_cast<float>(width), grad_h, grad_flip, 1, 1, 1, 1);
                n_inst = push_inst(n_inst, 0, bot_c, static_cast<float>(width), grad_h, grad_v_uv, 1, 1, 1, 1);
                if (bot_c + grad_h < static_cast<float>(height)) n_inst = push_inst(n_inst, 0, bot_c + grad_h, static_cast<float>(width), static_cast<float>(height) - (bot_c + grad_h), white_uv, 0, 0, 0, 1);
            }
        }

        if (n_inst > 0) {
            glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
            glp.glBufferSubData(GL_ARRAY_BUFFER, 0, n_inst * floats_per_inst * 4, inst_cpu.data());
            glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n_inst);
        }
    };

    auto render_hud_and_intro = [&](double video_sec, double t_map) {
        glBindTexture(GL_TEXTURE_2D, atlas_tex);
        int n_inst = 0;
        uint32_t key_mask = sim.key_mask_at(t_map);
        int combo = 0, score = 0;
        double acc = 100.0;
        const HitEvent* last_ev = nullptr;
        sim.stats_at(t_map, combo, score, acc, last_ev);
        std::array<int, 6> counts{};
        double hp_val = 1.0;
        sim.extended_stats_at(t_map, counts, hp_val);

        // LegacyManiaComboCounter: 300ms vertical stretch pop at ComboPosition
        if (combo > 0) {
            double last_combo_t = -1e9, last_break_t = -1e9;
            sim.combo_anim_at(t_map, last_combo_t, last_break_t);
            double c_age = t_map - last_combo_t;
            float stretch_y = 1.0f;
            if (c_age >= 0.0 && c_age < 300.0) {
                double t = c_age / 300.0;
                double out = 1.0 - (1.0 - t) * (1.0 - t);
                stretch_y = static_cast<float>(1.4 - 0.4 * out);
            }
            float cs = 0.72f * scale_y * 0.45f;
            std::string cstr = std::to_string(combo);
            float c_total = 0.0f;
            for (char ch : cstr) {
                auto it = g_atlas.glyphs.find(ch);
                c_total += (it != g_atlas.glyphs.end() ? it->second.advance : 24.0f) * cs;
            }
            float combo_y = static_cast<float>(skin.layout.combo_position) * scale_y;
            if (cfg.upside_down) combo_y = static_cast<float>(height) - combo_y;
            float ch_h = static_cast<float>(g_atlas.line_height) * cs * stretch_y;
            float gx = pf_x0 + (total_pf_w - c_total) * 0.5f;
            float gy = combo_y - ch_h * 0.5f;
            for (char ch : cstr) {
                auto it = g_atlas.glyphs.find(ch);
                if (it == g_atlas.glyphs.end()) { gx += 24.0f * cs; continue; }
                const auto& gl = it->second;
                UVRect guv{g_uv.u0 + gl.u0 * (g_uv.u1 - g_uv.u0), g_uv.v0,
                           g_uv.u0 + gl.u1 * (g_uv.u1 - g_uv.u0), g_uv.v1, 1.0f};
                n_inst = push_inst(n_inst, gx, gy, gl.width * cs, ch_h, guv, 1, 1, 1, 0.96f);
                gx += gl.advance * cs;
            }
        }
        // LegacyManiaJudgementPiece: 220ms elastic pop at ScorePosition
        if (last_ev) {
            double age = t_map - last_ev->time_ms;
            if (age >= 0.0 && age < 220.0) {
                auto jit = judge_uvs.find(last_ev->judgement);
                if (jit != judge_uvs.end()) {
                    float a = 1.0f;
                    if (age < 20.0) { double t = age / 20.0; a = static_cast<float>(1.0 - (1.0 - t) * (1.0 - t)); }
                    else if (age >= 180.0) { double t = (age - 180.0) / 40.0; a = static_cast<float>(std::max(0.0, 1.0 - t * t)); }
                    float pop = 0.70f;
                    if (last_ev->judgement == "0") {
                        double t = std::min(1.0, age / 100.0);
                        pop = static_cast<float>(1.2 - 0.2 * (1.0 - (1.0 - t) * (1.0 - t)));
                    } else if (age < 40.0) pop = static_cast<float>(0.8 + 0.2 * (age / 40.0));
                    else if (age < 80.0) pop = static_cast<float>(0.85 - 0.15 * ((age - 40.0) / 40.0));
                    else if (age < 180.0) pop = 0.70f;
                    else { double t = (age - 180.0) / 40.0; pop = static_cast<float>(0.70 - 0.30 * t * t); }
                    float jw = 168.0f * scale_y * pop;
                    float asp = std::max(0.2f, jit->second.aspect);
                    float jh = jw / asp;
                    float jy = static_cast<float>(skin.layout.score_position) * scale_y;
                    if (cfg.upside_down) jy = static_cast<float>(height) - jy;
                    n_inst = push_inst(n_inst, pf_x0 + (total_pf_w - jw) * 0.5f, jy - jh * 0.5f, jw, jh, jit->second, 1, 1, 1, a);
                }
            }
        }

        float s_res = static_cast<float>(height) / 1080.0f;
        float prog_all = static_cast<float>(timed_diff.progress_at(t_map));

        // 0. Top-Left: Circular Progress Ring + Map Header (Design F revised)
        {
            float ring_sz = 82.0f * s_res, rx = 28.0f * s_res, ry = 24.0f * s_res;
            float rcx = rx + ring_sz * 0.5f, rcy = ry + ring_sz * 0.5f;
            n_inst = push_inst(n_inst, rx, ry, ring_sz, ring_sz, ring_disc_uv, 1, 1, 1, 1);
            float arc_r = ring_sz * 0.5f - 3.5f * s_res;
            int arc_segs = static_cast<int>(std::lround(prog_all * 48.0f));
            for (int si = 0; si < arc_segs; ++si) {
                double ang = -1.57079632679 + (si / 48.0) * 6.28318530718;
                float dot = 4.5f * s_res;
                n_inst = push_inst(n_inst, rcx + static_cast<float>(std::cos(ang)) * arc_r - dot * 0.5f,
                                   rcy + static_cast<float>(std::sin(ang)) * arc_r - dot * 0.5f, dot, dot, white_uv, 0.43f, 0.91f, 0.72f, 0.96f);
            }
            int elap = std::max(0, static_cast<int>(std::floor((t_map - video_start_map_ms) / 1000.0 / rep.rate_multiplier())));
            char tbuf[16];
            std::snprintf(tbuf, sizeof(tbuf), "%02d:%02d", elap / 60, elap % 60);
            float ts = 0.25f * scale_y * 0.45f, tw = 0.0f;
            for (char ch : std::string(tbuf)) {
                auto it = g_atlas.glyphs.find(ch);
                tw += (it != g_atlas.glyphs.end() ? it->second.advance : 16.0f) * ts;
            }
            n_inst = push_text(n_inst, tbuf, rcx - tw * 0.5f, rcy - g_atlas.line_height * ts * 0.5f, ts, 1, 1, 1, 0.96f, false);
            n_inst = push_inst(n_inst, rx + ring_sz + 18.0f * s_res, ry - 2.0f * s_res, header_img.width * s_res, header_img.height * s_res, header_uv, 1, 1, 1, 1);
        }

        // 1. Top-Right: Clean floating Score (with commas) + Accuracy
        if (cfg.show_score_acc) {
            std::string raw_s = std::to_string(score);
            std::string fmt_s;
            for (size_t i = 0; i < raw_s.size(); ++i) {
                if (i > 0 && (raw_s.size() - i) % 3 == 0) fmt_s.push_back(',');
                fmt_s.push_back(raw_s[i]);
            }
            char abuf[16];
            std::snprintf(abuf, sizeof(abuf), "%.2f%%", acc);
            float rx_tr = static_cast<float>(width) - 34.0f * s_res;
            float hs = 0.50f * scale_y * 0.45f;
            n_inst = push_text(n_inst, fmt_s, rx_tr, 20.0f * s_res, hs * 1.12f, 1, 1, 1, 0.98f, true);
            n_inst = push_text(n_inst, abuf, rx_tr, 78.0f * s_res, hs * 0.58f, 0.59f, 0.96f, 0.82f, 0.94f, true);
        }

        if (cfg.show_hp_bar) {
            float hp_w = 10.0f * scale_y, hp_h = height * 0.58f;
            float hp_x = pf_x0 + total_pf_w + 14.0f * scale_y;
            float hp_bot = cfg.upside_down ? (height * 0.85f) : hit_y;
            n_inst = push_inst(n_inst, hp_x, hp_bot - hp_h, hp_w, hp_h, white_uv, 0.08f, 0.10f, 0.16f, 0.78f);
            float fh = hp_h * static_cast<float>(std::clamp(hp_val, 0.05, 1.0));
            n_inst = push_inst(n_inst, hp_x + 1, hp_bot - fh, hp_w - 2, fh, white_uv, hp_val < 0.3 ? 0.95f : 0.28f, hp_val < 0.3 ? 0.25f : 0.84f, hp_val < 0.3 ? 0.35f : 1.0f, 0.95f);
        }

        if (cfg.show_ur_bar) {
            float ur_scale = 1.25f * scale_y, ur_w = 180.0f * ur_scale, strip_h = 3.2f * ur_scale, bg_h = strip_h * 4.2f;
            float ur_cx = pf_x0 + total_pf_w * 0.5f, ur_y = height - bg_h * 0.5f - 12.0f * scale_y;
            double max_err = std::max(1.0, sim.hit_windows.w50);
            n_inst = push_inst(n_inst, ur_cx - ur_w * 0.5f - 6 * scale_y, ur_y - bg_h * 0.5f, ur_w + 12 * scale_y, bg_h, white_uv, 0.02f, 0.03f, 0.06f, 0.72f);

            const struct { double w; float r, g, b, a; } zones[5] = {
                {sim.hit_windows.w50, 0.98f, 0.18f, 0.14f, 0.78f},
                {sim.hit_windows.w100, 0.85f, 0.68f, 0.27f, 0.85f},
                {sim.hit_windows.w200, 0.44f, 0.98f, 0.18f, 0.88f},
                {sim.hit_windows.w300, 0.20f, 0.80f, 1.00f, 0.92f},
                {sim.hit_windows.w300g, 0.58f, 0.95f, 1.00f, 0.96f},
            };
            for (const auto& z : zones) {
                float zw = static_cast<float>(z.w / max_err) * ur_w;
                n_inst = push_inst(n_inst, ur_cx - zw * 0.5f, ur_y - strip_h * 0.5f, zw, strip_h, white_uv, z.r, z.g, z.b, z.a);
            }
            n_inst = push_inst(n_inst, ur_cx - scale_y, ur_y - bg_h * 0.46f, 2 * scale_y, bg_h * 0.92f, white_uv, 1, 1, 1, 0.92f);

            double ema_err = 0.0, sum_e = 0.0, sum_sq = 0.0;
            bool has_ema = false;
            int ur_cnt = 0;
            for (const auto& ev : sim.recent_hit_events(t_map, 5000.0, 50)) {
                if (ev.judgement == "0") continue;
                double age = std::max(0.0, t_map - ev.time_ms);
                float ta = 0.0f;
                if (age < 100.0) {
                    double t = age / 100.0;
                    ta = static_cast<float>(0.75 * (1.0 - std::pow(1.0 - t, 5.0)));
                } else {
                    ta = static_cast<float>(std::max(0.0, 1.0 - (age - 100.0) / 4900.0) * 0.75);
                }
                double norm = std::clamp(ev.error_ms / max_err, -1.0, 1.0);
                float tx = ur_cx + static_cast<float>(norm) * (ur_w * 0.5f);
                float tr = 0.58f, tg = 0.95f, tb = 1.0f;
                if (ev.judgement == "300") { tr = 0.20f; tg = 0.80f; tb = 1.0f; }
                else if (ev.judgement == "200") { tr = 0.44f; tg = 0.98f; tb = 0.18f; }
                else if (ev.judgement == "100") { tr = 0.85f; tg = 0.68f; tb = 0.27f; }
                else if (ev.judgement == "50") { tr = 0.98f; tg = 0.18f; tb = 0.14f; }
                n_inst = push_inst(n_inst, tx - 1.1f * scale_y, ur_y - bg_h * 0.41f, 2.2f * scale_y, bg_h * 0.82f, white_uv, tr, tg, tb, ta);
                if (!has_ema) { ema_err = ev.error_ms; has_ema = true; }
                else { ema_err = ema_err * 0.9 + ev.error_ms * 0.1; }
                sum_e += ev.error_ms; sum_sq += ev.error_ms * ev.error_ms; ur_cnt++;
            }
            if (has_ema) {
                float ax = ur_cx + static_cast<float>(std::clamp(ema_err / max_err, -1.0, 1.0)) * (ur_w * 0.5f);
                n_inst = push_inst(n_inst, ax - 3.5f * scale_y, ur_y - bg_h * 0.5f - 5 * scale_y, 7 * scale_y, 4 * scale_y, white_uv, 0, 1, 1, 0.95f);
            }
            if (ur_cnt >= 2) {
                double mean = sum_e / ur_cnt;
                double ur_val = 10.0 * std::sqrt(std::max(0.0, sum_sq / ur_cnt - mean * mean));
                char ubuf[24];
                std::snprintf(ubuf, sizeof(ubuf), "%.1fUR", ur_val);
                n_inst = push_text(n_inst, ubuf, ur_cx + ur_w * 0.5f + 14 * scale_y, ur_y - bg_h * 0.32f, 0.24f * scale_y * 0.45f, 0.82f, 0.90f, 1.0f, 0.88f, false);
            }
        }

        // 4. Judgement Counter (Design B borderless floating list)
        if (cfg.show_judgement_counter) {
            float jc_w = 180.0f * s_res, jc_rh = 38.0f * s_res;
            float jc_x = pf_x0 + total_pf_w + 74.0f * s_res;
            if (jc_x + jc_w > width - 20.0f * s_res) jc_x = width - jc_w - 20.0f * s_res;
            float jc_y = height * 0.352f;
            const char* jlabels[6] = {"MARV", "PF", "GRT", "GD", "BAD", "MISS"};
            const float jcol[6][3] = {{0.49f,0.91f,1},{1,0.85f,0.31f},{0.38f,0.91f,0.52f},{0.38f,0.66f,1},{0.81f,0.52f,1},{1,0.34f,0.38f}};
            float j_lbl = 0.24f * scale_y * 0.45f, j_val = 0.28f * scale_y * 0.45f;
            for (int i = 0; i < 6; ++i) {
                float ry = jc_y + i * jc_rh;
                n_inst = push_inst(n_inst, jc_x, ry + 5.0f * s_res, 4.0f * s_res, 22.0f * s_res, white_uv, jcol[i][0], jcol[i][1], jcol[i][2], 0.96f);
                n_inst = push_text(n_inst, jlabels[i], jc_x + 16.0f * s_res, ry + 4.0f * s_res, j_lbl, jcol[i][0], jcol[i][1], jcol[i][2], 0.96f, false);
                n_inst = push_text(n_inst, std::to_string(counts[i]), jc_x + jc_w, ry + 2.0f * s_res, j_val, 1, 1, 1, 0.98f, true);
            }
            if (cfg.show_early_late) {
                int early_cnt = 0, late_cnt = 0;
                sim.early_late_at(t_map, early_cnt, late_cnt);
                float div_y = jc_y + 6.0f * jc_rh + 4.0f * s_res;
                n_inst = push_inst(n_inst, jc_x, div_y, jc_w, 1.0f * s_res, white_uv, 1, 1, 1, 0.25f);
                float el_s = 0.21f * scale_y * 0.45f;
                n_inst = push_text(n_inst, "EARLY " + std::to_string(early_cnt), jc_x, div_y + 10.0f * s_res, el_s, 0.38f, 0.65f, 0.98f, 0.96f, false);
                n_inst = push_text(n_inst, "LATE " + std::to_string(late_cnt), jc_x + jc_w, div_y + 10.0f * s_res, el_s, 0.98f, 0.57f, 0.24f, 0.96f, true);
            }
        }

        // 5. Bottom-Right: Stacked Player + Standalone PP + Minimal Key Overlay + KPS
        float rx_br = static_cast<float>(width) - 34.0f * s_res;
        if (cfg.show_key_overlay) {
            float ko_box = std::min(26.0f * s_res, (180.0f * s_res) / std::max(1, k));
            float ko_gap = 6.0f * s_res;
            float ko_tw = k * ko_box + std::max(0, k - 1) * ko_gap;
            float ko_y = height - 82.0f * s_res;
            float ko_x = rx_br - ko_tw - 102.0f * s_res;
            for (int col = 0; col < k; ++col) {
                float kx = ko_x + col * (ko_box + ko_gap);
                if (key_mask & (1U << col)) n_inst = push_inst(n_inst, kx, ko_y, ko_box, ko_box, white_uv, 0.43f, 0.91f, 0.72f, 0.95f);
                else n_inst = push_inst(n_inst, kx, ko_y, ko_box, ko_box, white_uv, 1, 1, 1, 0.16f);
            }
            int kps = sim.kps_at(t_map, rep.rate_multiplier());
            n_inst = push_text(n_inst, std::to_string(kps) + " KPS", rx_br, ko_y + 1.0f * s_res, 0.24f * scale_y * 0.45f, 0.59f, 0.96f, 0.82f, 0.94f, true);
        }

        if (cfg.show_pp_counter) {
            double live_sr = timed_diff.star_rating_at(t_map);
            double live_pp = calculate_mania_pp_from_counts(live_sr, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], rep.mods);
            n_inst = push_inst(n_inst, rx_br - player_tag_img.width * s_res, height - 160.0f * s_res, player_tag_img.width * s_res, player_tag_img.height * s_res, player_tag_uv, 1, 1, 1, 1);
            char pbuf[48];
            std::snprintf(pbuf, sizeof(pbuf), "%dpp / %dpp", static_cast<int>(std::llround(live_pp)), static_cast<int>(std::llround(meta.pp_achieved)));
            n_inst = push_text(n_inst, pbuf, rx_br, height - 122.0f * s_res, 0.32f * scale_y * 0.45f, 0.43f, 0.91f, 0.72f, 0.98f, true);
        }

        // 5b. Bottom-Left: Clean "current / maxx" Combo (running peak player combo) + 2x Supersampled FastGraph Strain Graph
        {
            int peak_combo = std::max(combo, sim.max_combo_at(t_map));
            std::string c_cur = std::to_string(combo);
            std::string c_max = "/ " + std::to_string(peak_combo) + "x";
            float cs_big = 0.48f * scale_y * 0.45f, cs_sm = 0.30f * scale_y * 0.45f;
            float bl_x = 34.0f * s_res, bl_y = height - 166.0f * s_res;
            n_inst = push_text(n_inst, c_cur, bl_x, bl_y, cs_big, 1, 1, 1, 0.98f, false);
            float cw_big = 0.0f;
            for (char ch : c_cur) {
                auto it = g_atlas.glyphs.find(ch);
                cw_big += (it != g_atlas.glyphs.end() ? it->second.advance : 22.0f) * cs_big;
            }
            n_inst = push_text(n_inst, c_max, bl_x + cw_big + 10.0f * s_res, bl_y + 14.0f * s_res, cs_sm, 0.80f, 0.86f, 0.95f, 0.88f, false);
        }

        if (cfg.show_strain_graph && !timed_diff.graph_bins.empty()) {
            float sg_w = 560.0f * s_res, sg_h = 88.0f * s_res, sg_x = 28.0f * s_res, sg_y = height - 108.0f * s_res;
            float su = std::clamp(prog_all, 0.0f, 1.0f);
            if (su > 0.001f) {
                UVRect luv = fg_played_uv;
                luv.u1 = fg_played_uv.u0 + (fg_played_uv.u1 - fg_played_uv.u0) * su;
                n_inst = push_inst(n_inst, sg_x, sg_y, sg_w * su, sg_h, luv, 1, 1, 1, 1);
            }
            if (su < 0.999f) {
                UVRect ruv = fg_unplayed_uv;
                ruv.u0 = fg_unplayed_uv.u0 + (fg_unplayed_uv.u1 - fg_unplayed_uv.u0) * su;
                n_inst = push_inst(n_inst, sg_x + sg_w * su, sg_y, sg_w * (1.0f - su), sg_h, ruv, 1, 1, 1, 1);
            }
            n_inst = push_inst(n_inst, sg_x + su * sg_w - 1.0f * s_res, sg_y + 8.0f * s_res, 2.0f * s_res, sg_h - 14.0f * s_res, white_uv, 1, 1, 1, 0.88f);
        }

        if (cfg.intro_duration > 0.0) {
            bool vis = false;
            double sn = 0.0, ia = 0.0;
            intro_animation_state(video_sec, cfg.intro_duration, vis, sn, ia);
            if (vis && ia > 0.01) {
                float iw = intro_img.width * (static_cast<float>(height) / 1080.0f);
                float ih = intro_img.height * (static_cast<float>(height) / 1080.0f);
                float ix = 42.0f * (static_cast<float>(width) / 1920.0f) - static_cast<float>(sn) * 260.0f;
                float iy = height - ih - 42.0f * (static_cast<float>(height) / 1080.0f);
                n_inst = push_inst(n_inst, ix, iy, iw, ih, intro_uv, 1, 1, 1, static_cast<float>(ia));
            }
        }

        if (cfg.ending_duration > 0.0 && t_map >= bm.last_object_time + 1000.0) {
            bool evis = false;
            double dim_a = 0.0, card_a = 0.0, slide_y = 0.0, sc = 1.0;
            ending_animation_state(video_sec, total_video_sec - cfg.ending_duration, cfg.ending_duration, evis, dim_a, card_a, slide_y, sc);
            if (evis && card_a > 0.01) {
                n_inst = push_inst(n_inst, 0, 0, static_cast<float>(width), static_cast<float>(height), white_uv, 0.03f, 0.04f, 0.07f, static_cast<float>(dim_a));
                float s_res = static_cast<float>(height) / 1080.0f;
                float ew = ending_img.width * s_res * static_cast<float>(sc);
                float eh = ending_img.height * s_res * static_cast<float>(sc);
                float ex = (static_cast<float>(width) - ew) * 0.5f;
                float ey = (static_cast<float>(height) - eh) * 0.5f + static_cast<float>(slide_y) * s_res;
                n_inst = push_inst(n_inst, ex, ey, ew, eh, ending_uv, 1, 1, 1, static_cast<float>(card_a));
            }
        }

        if (n_inst > 0) {
            glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
            glp.glBufferSubData(GL_ARRAY_BUFFER, 0, n_inst * floats_per_inst * 4, inst_cpu.data());
            glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n_inst);
        }
    };

    const int total_frames = std::max(1, static_cast<int>(std::ceil(total_video_sec * fps)));
    const double rate = rep.rate_multiplier();
    const double dt_frame_sec = 1.0 / fps;
    const double shutter_sec = dt_frame_sec * cfg.mb_intensity;

    auto t_render_start = std::chrono::steady_clock::now();
    std::printf("STAGE rendering total_frames=%d\n", total_frames);
    std::fflush(stdout);

    for (int f = 0; f < total_frames; ++f) {
        double video_sec = static_cast<double>(f) / fps;
        double t_map = video_start_map_ms + video_sec * 1000.0 * rate;

        if (mb_active) {
            glp.glBindFramebuffer(GL_FRAMEBUFFER, accum_fbo);
            glViewport(0, 0, width, height);
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            float w = 1.0f / cfg.mb_samples;
            float blit[12] = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 0, 1, 1, w, w, w, w};
            for (int s = 0; s < cfg.mb_samples; ++s) {
                double sub_sec = video_sec - shutter_sec * 0.5 + (shutter_sec * s) / (cfg.mb_samples - 1);
                double t_sub = video_start_map_ms + sub_sec * 1000.0 * rate;
                glp.glBindFramebuffer(GL_FRAMEBUFFER, sub_fbo);
                glViewport(0, 0, width, height);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                render_playfield(t_sub);

                glp.glBindFramebuffer(GL_FRAMEBUFFER, accum_fbo);
                glViewport(0, 0, width, height);
                glp.glBlendEquation(GL_FUNC_ADD);
                glBlendFunc(GL_ONE, GL_ONE);
                glBindTexture(GL_TEXTURE_2D, sub_tex);
                glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
                glp.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(blit), blit);
                glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
            }
            glp.glBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
            glViewport(0, 0, width, height);
            glBlendFunc(GL_ONE, GL_ZERO);
            glBindTexture(GL_TEXTURE_2D, accum_tex);
            glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
            glp.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(bg_quad), bg_quad);
            glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            glp.glBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
            glViewport(0, 0, width, height);
            render_playfield(t_map);
        }

        render_hud_and_intro(video_sec, t_map);
        glFinish();

        // Acquire free NV12 slot, run CUDA BT.709 RGBA->NV12 + DMA readback, enqueue to FFmpeg writer
        int slot = -1;
        {
            std::unique_lock<std::mutex> lk(q_mtx);
            q_cv.wait(lk, [&]() { return !free_slots.empty(); });
            slot = free_slots.front();
            free_slots.pop_front();
        }
        cuda_nv12.convert_and_readback(pool[slot].data());
        {
            std::lock_guard<std::mutex> lk(q_mtx);
            write_queue.push_back(slot);
        }
        q_cv.notify_one();

        if ((f + 1) % 15 == 0 || f + 1 == total_frames) {
            double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_render_start).count();
            double cfps = (f + 1) / std::max(1e-6, el);
            double eta = (total_frames - (f + 1)) / std::max(1e-6, cfps);
            std::printf("PROGRESS frame=%d/%d fps=%.2f elapsed=%.2f eta=%.2f\n", f + 1, total_frames, cfps, el, eta);
            std::fflush(stdout);
        }
    }

    {
        std::lock_guard<std::mutex> lk(q_mtx);
        writer_stop = true;
    }
    q_cv.notify_all();
    writer_thread.join();
    int ff_rc = _pclose(ff_pipe);

    double render_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_render_start).count();
    out_stats.total_frames = total_frames;
    out_stats.render_sec = render_sec;
    out_stats.avg_fps = total_frames / std::max(1e-6, render_sec);

    if (writer_err || ff_rc != 0) {
        err = "FFmpeg NVENC pipe failed";
        return false;
    }
    return true;
}

bool render_compare_video(
    const Beatmap& bm,
    const Replay& rep1,
    const Replay& rep2,
    const SimTimeline& sim1,
    const SimTimeline& sim2,
    const SkinTextures& sk1,
    const SkinTextures& sk2,
    const ResolvedMetadata& meta1,
    const ResolvedMetadata& meta2,
    const PlayerProfile& prof1,
    const PlayerProfile& prof2,
    const TimedDifficulty& td1,
    const TimedDifficulty& td2,
    const std::string& audio_wav_path,
    const std::string& out_mp4,
    double video_start_map_ms,
    double total_video_sec,
    const RenderConfig& cfg,
    RenderStats& out_stats,
    std::string& err
) {
    HiddenGLWindow glw;
    if (!glw.create(err)) return false;

    GLProcs glp;
    if (!glp.load()) {
        err = "Failed to load OpenGL 3.3 Core functions";
        return false;
    }

    const int width = cfg.width;
    const int height = cfg.height;
    const int fps = cfg.fps;
    const float s_res = static_cast<float>(height) / 1080.0f;

    TextureAtlas atlas(4096, 4096);
    UVRect white_uv = atlas.add("white", RGBAImage{4, 4, std::vector<uint8_t>(64, 255)}, true);
    GlyphAtlas g_atlas = build_hud_glyph_atlas(56);
    UVRect g_uv = atlas.add("glyphs", g_atlas.image, false);

    UVRect av1_uv = atlas.add("av1", render_compare_avatar(rep1.player_name, prof1.avatar_bytes, 84), false);
    UVRect av2_uv = atlas.add("av2", render_compare_avatar(rep2.player_name, prof2.avatar_bytes, 84), false);
    UVRect p1_tag_uv = atlas.add("p1tag", render_compare_player_tag(prof1, rep1.player_name, 410, 74, false), false);
    UVRect p2_tag_uv = atlas.add("p2tag", render_compare_player_tag(prof2, rep2.player_name, 410, 74, true), false);
    UVRect top_trap_uv = atlas.add("toptrap", render_compare_trapezoid(meta1), false);
    UVRect meta_table_uv = atlas.add("metatable", render_compare_meta_table(bm, meta1), false);
    UVRect emblem_uv = atlas.add("emblem", render_mavier_emblem(112), false);
    UVRect bot_title_uv = atlas.add("bottitle", render_compare_label(meta1.artist_unicode + " - " + meta1.title_unicode, 740, 46, 28, ColorRGBA{255, 255, 255, 255}, 0), false);
    UVRect bot_creator_uv = atlas.add("botcreator", render_compare_label("Beatmap by: " + meta1.creator, 520, 30, 17, ColorRGBA{225, 232, 245, 235}, 0), false);
    std::string d1s = rep1.date_string(); if (d1s.empty()) d1s = "P1";
    std::string d2s = rep2.date_string(); if (d2s.empty()) d2s = "P2";
    UVRect date1_uv = atlas.add("date1", render_compare_label(d1s, 200, 28, 17, ColorRGBA{235, 242, 255, 230}, 0), false);
    UVRect date2_uv = atlas.add("date2", render_compare_label(d2s, 200, 28, 17, ColorRGBA{235, 242, 255, 230}, 2), false);

    auto pack_skin = [&](const std::string& pfx, const SkinTextures& sk) {
        for (int i = 0; i < sk.layout.keys; ++i) {
            std::string id = std::to_string(i);
            atlas.add(pfx + "key_up_" + id, sk.key_up[i], false);
            atlas.add(pfx + "key_dn_" + id, sk.key_down[i], false);
            atlas.add(pfx + "note_" + id, sk.note_normal[i], false);
            atlas.add(pfx + "head_" + id, sk.note_head[i], false);
            atlas.add(pfx + "body_" + id, sk.note_body[i], true);
            atlas.add(pfx + "tail_" + id, sk.note_tail[i], false);
        }
        for (const auto& kv : sk.judgements) {
            atlas.add(pfx + "judge_" + kv.first, kv.second, false);
        }
    };
    pack_skin("p1_", sk1);
    const bool same_skin = (&sk1 == &sk2);
    if (!same_skin) pack_skin("p2_", sk2);

    RGBAImage bg_img = load_background(bm, width, height, std::max(0.25, cfg.bg_dim * 0.75));
    const bool has_bg = (bg_img.width > 0 && bg_img.height > 0);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    GLuint out_fbo = 0, out_tex = 0;
    if (!create_fbo(glp, width, height, GL_RGBA8, GL_UNSIGNED_BYTE, GL_LINEAR, out_fbo, out_tex)) {
        err = "Failed to create compare output FBO";
        return false;
    }

    GLuint prog = compile_program(glp, err);
    if (!prog) return false;
    glp.glUseProgram(prog);
    glp.glUniform2f(glp.glGetUniformLocation(prog, "u_resolution"), static_cast<float>(width), static_cast<float>(height));
    glp.glUniform1i(glp.glGetUniformLocation(prog, "u_atlas"), 0);

    GLuint atlas_tex = 0;
    glGenTextures(1, &atlas_tex);
    glp.glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, atlas_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, atlas.width, atlas.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas.pixels.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    GLuint bg_tex = 0;
    if (has_bg) {
        glGenTextures(1, &bg_tex);
        glBindTexture(GL_TEXTURE_2D, bg_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bg_img.width, bg_img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, bg_img.pixels.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    GLuint dual_end_tex = 0;
    bool has_dual_end = (cfg.ending_duration > 0.0 && cfg.ending_design != "n0");
    if (has_dual_end) {
        DualEndingData end_data = build_dual_ending_data(bm, rep1, rep2, meta1, meta2, prof1, prof2, sim1, sim2, td1.graph_bins);
        RGBAImage end_img = render_dual_ending_screen(cfg.ending_design, end_data);
        if (end_img.width > 0 && end_img.height > 0) {
            glGenTextures(1, &dual_end_tex);
            glBindTexture(GL_TEXTURE_2D, dual_end_tex);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, end_img.width, end_img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, end_img.pixels.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        } else {
            has_dual_end = false;
        }
    }

    constexpr int max_instances = 16384;
    constexpr int floats_per_inst = 12;
    std::vector<float> inst_cpu(max_instances * floats_per_inst, 0.0f);

    GLuint vao = 0, quad_vbo = 0, inst_vbo = 0;
    glp.glGenVertexArrays(1, &vao);
    glp.glBindVertexArray(vao);
    const float quad_verts[8] = {0, 0, 1, 0, 0, 1, 1, 1};
    glp.glGenBuffers(1, &quad_vbo);
    glp.glBindBuffer(GL_ARRAY_BUFFER, quad_vbo);
    glp.glBufferData(GL_ARRAY_BUFFER, sizeof(quad_verts), quad_verts, GL_STATIC_DRAW);
    glp.glEnableVertexAttribArray(0);
    glp.glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, reinterpret_cast<void*>(0));

    glp.glGenBuffers(1, &inst_vbo);
    glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
    glp.glBufferData(GL_ARRAY_BUFFER, max_instances * floats_per_inst * 4, nullptr, GL_DYNAMIC_DRAW);
    GLsizei stride = floats_per_inst * 4;
    glp.glEnableVertexAttribArray(1);
    glp.glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
    glp.glVertexAttribDivisor(1, 1);
    glp.glEnableVertexAttribArray(2);
    glp.glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(16));
    glp.glVertexAttribDivisor(2, 1);
    glp.glEnableVertexAttribArray(3);
    glp.glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(32));
    glp.glVertexAttribDivisor(3, 1);

    CudaNV12Converter cuda_nv12;
    std::string cuda_mode;
    cuda_nv12.init(width, height, out_tex, cuda_mode);
    out_stats.cuda_mode = cuda_mode;

    std::ostringstream ff_cmd;
    ff_cmd << "ffmpeg -y -f rawvideo -pix_fmt nv12 -s " << width << "x" << height << " -r " << fps << " -i - ";
    if (!audio_wav_path.empty()) ff_cmd << "-i \"" << audio_wav_path << "\" ";
    ff_cmd << "-c:v " << cfg.codec << " -preset p4 ";
    if (cfg.rc == "cqp") ff_cmd << "-rc constqp -qp " << cfg.cq << " ";
    else ff_cmd << "-rc vbr -cq " << cfg.cq << " -b:v " << cfg.bitrate << " -maxrate " << cfg.maxrate << " ";
    ff_cmd << "-pix_fmt nv12 -movflags +faststart ";
    if (!audio_wav_path.empty()) ff_cmd << "-c:a aac -b:a " << cfg.audio_bitrate << " -shortest ";
    else ff_cmd << "-an ";
    ff_cmd << "\"" << out_mp4 << "\" 2>nul";

    FILE* ff_pipe = _popen(ff_cmd.str().c_str(), "wb");
    if (!ff_pipe) {
        err = "Failed to spawn FFmpeg NVENC process";
        return false;
    }

    const size_t nv12_bytes = cuda_nv12.nv12_byte_size();
    std::vector<std::vector<uint8_t>> pool(4, std::vector<uint8_t>(nv12_bytes));
    std::deque<int> free_slots{0, 1, 2, 3};
    std::deque<int> write_queue;
    std::mutex q_mtx;
    std::condition_variable q_cv;
    bool writer_stop = false;
    bool writer_err = false;
    std::thread writer_thread([&]() {
        while (true) {
            int slot = -1;
            {
                std::unique_lock<std::mutex> lk(q_mtx);
                q_cv.wait(lk, [&]() { return !write_queue.empty() || writer_stop; });
                if (write_queue.empty() && writer_stop) break;
                slot = write_queue.front();
                write_queue.pop_front();
            }
            if (fwrite(pool[slot].data(), 1, nv12_bytes, ff_pipe) != nv12_bytes) writer_err = true;
            {
                std::lock_guard<std::mutex> lk(q_mtx);
                free_slots.push_back(slot);
            }
            q_cv.notify_one();
        }
    });

    auto push_inst = [&](int idx, float x, float y, float w, float h, const UVRect& uv, float r, float g, float b, float a) -> int {
        if (idx >= max_instances) return idx;
        float* d = &inst_cpu[static_cast<size_t>(idx) * floats_per_inst];
        d[0] = x; d[1] = y; d[2] = w; d[3] = h;
        d[4] = uv.u0; d[5] = uv.v0; d[6] = uv.u1; d[7] = uv.v1;
        d[8] = r; d[9] = g; d[10] = b; d[11] = a;
        return idx + 1;
    };
    const float g_u_span = g_uv.u1 - g_uv.u0;
    auto push_text = [&](int idx, const std::string& text, float x, float y, float sc, float r, float g, float b, float a, bool align_right) -> int {
        if (align_right) {
            float tw = 0.0f;
            for (char ch : text) {
                auto it = g_atlas.glyphs.find(ch);
                tw += (it != g_atlas.glyphs.end() ? it->second.advance : 20.0f) * sc;
            }
            x -= tw;
        }
        float gh = static_cast<float>(g_atlas.line_height) * sc;
        for (char ch : text) {
            auto it = g_atlas.glyphs.find(ch);
            if (it == g_atlas.glyphs.end()) { x += 20.0f * sc; continue; }
            const auto& gp = it->second;
            if (ch != ' ') {
                UVRect uv{g_uv.u0 + gp.u0 * g_u_span, g_uv.v0, g_uv.u0 + gp.u1 * g_u_span, g_uv.v1, 1.0f};
                idx = push_inst(idx, x, y, gp.width * sc, gh, uv, r, g, b, a);
            }
            x += gp.advance * sc;
        }
        return idx;
    };

    const double rate = std::max(0.25, rep1.rate_multiplier());
    const float arena_top = 108.0f * s_res;
    const float arena_bot = 958.0f * s_res;
    const float arena_h = arena_bot - arena_top;
    const float pf_scale_y = arena_h / 480.0f;
    const float scroll_scale = pf_scale_y / static_cast<float>(rate);
    const double vis_scroll_span = (11485.0 / std::max(1.0, cfg.scroll_speed)) * rate;

    auto draw_pane = [&](int idx, const SimTimeline& sim, const Replay& rep, const ResolvedMetadata& meta,
                         const SkinTextures& sk, const std::string& pfx, const TimedDifficulty& td,
                         float pf_cx, float stats_x, bool stats_right, double t_map, float pane_x0, float pane_w) -> int {
        int k = sk.layout.keys;
        std::vector<float> col_w(k);
        float total_w = 0.0f;
        for (int i = 0; i < k; ++i) {
            float lw = cfg.col_width_override > 0 ? static_cast<float>(cfg.col_width_override) : static_cast<float>(sk.layout.column_widths[i]);
            float cw = std::max(24.0f * s_res, lw * pf_scale_y);
            col_w[i] = cw;
            total_w += cw;
        }
        // Uniform fit scale only if playfield exceeds half-screen budget (preserves 1:1 aspect ratio!)
        float fit_scale = 1.0f;
        float max_pfw = 580.0f * s_res;
        if (total_w > max_pfw && total_w > 0.0f) {
            fit_scale = max_pfw / total_w;
            for (auto& cw : col_w) cw *= fit_scale;
            total_w = max_pfw;
        }
        float pf_x0 = pf_cx - total_w * 0.5f;
        std::vector<float> col_x(k);
        float cx = pf_x0;
        for (int i = 0; i < k; ++i) { col_x[i] = cx; cx += col_w[i]; }
        float eff_hit_pos = cfg.hit_pos_override > 0 ? static_cast<float>(cfg.hit_pos_override) : static_cast<float>(sk.layout.hit_position);
        float hit_y = arena_top + eff_hit_pos * pf_scale_y;

        idx = push_inst(idx, pf_x0, arena_top, total_w, arena_h, white_uv, 0.01f, 0.015f, 0.025f, static_cast<float>(cfg.lane_opacity));
        uint32_t km = sim.key_mask_at(t_map);
        for (int i = 0; i < k; ++i) {
            std::string id = std::to_string(i);
            double rel_age = t_map - sim.last_release_before(i, t_map);
            bool vis_pressed = ((km & (1U << i)) != 0) || (rel_age >= 0.0 && rel_age < 80.0);
            const UVRect& kuv = atlas.entries.at(pfx + (vis_pressed ? "key_dn_" : "key_up_") + id);
            float kh = std::max(1.0f, static_cast<float>((vis_pressed ? sk.key_down_logical_h[i] : sk.key_up_logical_h[i]) * pf_scale_y * fit_scale));
            float ky = arena_bot - kh;
            idx = push_inst(idx, col_x[i], ky, col_w[i], kh, kuv, 1, 1, 1, 1.0f);
        }

        double cur_scroll = bm.scroll_at(t_map);
        auto [lo, hi] = bm.visible_scroll_range(cur_scroll - vis_scroll_span * 0.35, cur_scroll + vis_scroll_span * 1.35);
        for (size_t i = lo; i < hi; ++i) {
            const auto& o = bm.hit_objects[i];
            const auto& st = sim.object_states[i];
            int col = o.column;
            if (col < 0 || col >= k) continue;
            std::string id = std::to_string(col);
            if (o.is_hold) {
                if (st.has_release_time && t_map >= st.release_time && !st.dropped) continue;
                bool is_holding = st.has_press_time && t_map >= st.press_time && (!st.has_release_time || t_map < st.release_time);
                bool clamped = is_holding && t_map >= o.start_time;
                float y_head = hit_y - static_cast<float>(o.start_scroll - cur_scroll) * scroll_scale;
                float y_tail = hit_y - static_cast<float>(o.end_scroll - cur_scroll) * scroll_scale;
                if (clamped) y_head = hit_y;
                const UVRect& huv = atlas.entries.at(pfx + "head_" + id);
                const UVRect& buv = atlas.entries.at(pfx + "body_" + id);
                const UVRect& tuv_base = atlas.entries.at(pfx + "tail_" + id);
                float hh = col_w[col] / std::max(0.15f, huv.aspect);
                float th = col_w[col] / std::max(0.15f, tuv_base.aspect);
                float tint = 1.0f;
                if (st.has_missing_time && t_map >= st.missing_start_time) {
                    tint = 1.0f - 0.55f * static_cast<float>(std::min(1.0, (t_map - st.missing_start_time) / 60.0));
                }
                float head_top = y_head - hh;
                float clip_y = hit_y - hh * 0.5f;
                if (sk.body_has_top_cap[col]) {
                    float bs = y_tail, be = y_head - hh * 0.5f;
                    if (clamped && be > clip_y) be = clip_y;
                    if (bs > arena_bot + hh || y_head < arena_top - hh) continue;
                    if (be > bs) {
                        float sp = bs + th;
                        if (be >= sp) {
                            float cT = std::max(bs, arena_top), cB = std::min(sp, arena_bot);
                            if (cB > cT) {
                                UVRect tv = tuv_base;
                                tv.v0 = tuv_base.v0 + (tuv_base.v1 - tuv_base.v0) * ((cT - bs) / th);
                                tv.v1 = tuv_base.v0 + (tuv_base.v1 - tuv_base.v0) * ((cB - bs) / th);
                                idx = push_inst(idx, col_x[col], cT, col_w[col], cB - cT, tv, tint, tint, tint, 1.0f);
                            }
                            float bT = std::max(sp, arena_top), bB = std::min(be, arena_bot);
                            if (bB > bT) idx = push_inst(idx, col_x[col], bT, col_w[col], bB - bT, buv, tint, tint, tint, 1.0f);
                        } else {
                            float cT = std::max(bs, arena_top), cB = std::min(be, arena_bot);
                            if (cB > cT) {
                                UVRect tv = tuv_base;
                                tv.v0 = tuv_base.v0 + (tuv_base.v1 - tuv_base.v0) * ((cT - bs) / th);
                                tv.v1 = tuv_base.v0 + (tuv_base.v1 - tuv_base.v0) * ((cB - bs) / th);
                                idx = push_inst(idx, col_x[col], cT, col_w[col], cB - cT, tv, tint, tint, tint, 1.0f);
                            }
                        }
                    }
                } else {
                    float body_bot = y_head - hh * 0.5f, body_top = y_tail;
                    if (clamped && body_bot > clip_y) body_bot = clip_y;
                    if (body_top - th > arena_bot + std::max(hh, th) || y_head < arena_top - std::max(hh, th)) continue;
                    if (body_bot > body_top && y_tail < y_head) {
                        float bT = std::max(body_top, arena_top), bB = std::min(body_bot, arena_bot);
                        if (bB > bT) idx = push_inst(idx, col_x[col], bT, col_w[col], bB - bT, buv, tint, tint, tint, 1.0f);
                    }
                    float tT = y_tail - th, tB = y_tail;
                    bool draw_t = (!clamped && y_tail < y_head);
                    float cT = tT, cB = tB;
                    if (clamped && tT < clip_y) { draw_t = true; if (tB > clip_y) cB = clip_y; }
                    if (draw_t && cB > arena_top && cT < arena_bot) {
                        cT = std::max(cT, arena_top); cB = std::min(cB, arena_bot);
                        if (cB > cT) {
                            UVRect tv = tuv_base;
                            tv.v0 = tuv_base.v0 + (tuv_base.v1 - tuv_base.v0) * ((cT - tT) / th);
                            tv.v1 = tuv_base.v0 + (tuv_base.v1 - tuv_base.v0) * ((cB - tT) / th);
                            idx = push_inst(idx, col_x[col], cT, col_w[col], cB - cT, tv, tint, tint, tint, 1.0f);
                        }
                    }
                }
                if (head_top < arena_bot && y_head > arena_top) {
                    idx = push_inst(idx, col_x[col], head_top, col_w[col], hh, huv, tint, tint, tint, 1.0f);
                }
            } else {
                if (st.has_hit_time && t_map >= st.hit_time) continue;
                float head_y = hit_y - static_cast<float>(o.start_scroll - cur_scroll) * scroll_scale;
                if (head_y >= arena_top - 60 * s_res && head_y <= arena_bot + 40 * s_res) {
                    const UVRect& nuv = atlas.entries.at(pfx + "note_" + id);
                    float nh = col_w[col] / std::max(0.2f, nuv.aspect);
                    idx = push_inst(idx, col_x[col], head_y - nh * 0.5f, col_w[col], nh, nuv, 1, 1, 1, 1);
                }
            }
        }

        int combo = 0, score = 0; double acc = 100.0; const HitEvent* last_ev = nullptr;
        sim.stats_at(t_map, combo, score, acc, last_ev);
        std::array<int, 6> counts{}; double hp_v = 1.0;
        sim.extended_stats_at(t_map, counts, hp_v);
        int early_cnt = 0, late_cnt = 0;
        sim.early_late_at(t_map, early_cnt, late_cnt);
        int total_hits = counts[0] + counts[1] + counts[2] + counts[3] + counts[4] + counts[5];

        if (combo > 0) {
            std::string cs_str = std::to_string(combo);
            float cs = 0.46f * pf_scale_y * 0.45f, tw = 0.0f;
            for (char ch : cs_str) { auto it = g_atlas.glyphs.find(ch); tw += (it != g_atlas.glyphs.end() ? it->second.advance : 20.0f) * cs; }
            idx = push_text(idx, cs_str, pf_cx - tw * 0.5f, arena_top + static_cast<float>(sk.layout.combo_position) * pf_scale_y + 120 * s_res, cs, 1, 1, 1, 0.96f, false);
        }
        if (last_ev) {
            double age = t_map - last_ev->time_ms;
            if (age >= 0.0 && age < 220.0) {
                auto jit = atlas.entries.find(pfx + "judge_" + last_ev->judgement);
                if (jit != atlas.entries.end()) {
                    float jw = 150.0f * s_res, jh = jw / std::max(0.25f, jit->second.aspect);
                    float jy = arena_top + static_cast<float>(sk.layout.score_position) * pf_scale_y + 190 * s_res;
                    idx = push_inst(idx, pf_cx - jw * 0.5f, jy - jh * 0.5f, jw, jh, jit->second, 1, 1, 1, static_cast<float>(std::max(0.0, 1.0 - age / 220.0)));
                }
            }
        }

        float ur_w = total_w, ur_h = 14.0f * s_res, ur_y = arena_bot - ur_h - 4 * s_res;
        double max_err = std::max(1.0, sim.hit_windows.w50);
        idx = push_inst(idx, pf_x0, ur_y, ur_w, ur_h, white_uv, 0.02f, 0.03f, 0.05f, 0.78f);
        const struct { double w; float r, g, b, a; } zones[5] = {
            {sim.hit_windows.w50, 0.98f, 0.18f, 0.14f, 0.85f}, {sim.hit_windows.w100, 0.85f, 0.68f, 0.27f, 0.90f},
            {sim.hit_windows.w200, 0.44f, 0.98f, 0.18f, 0.92f}, {sim.hit_windows.w300, 0.20f, 0.80f, 1.00f, 0.94f},
            {sim.hit_windows.w300g, 0.58f, 0.95f, 1.00f, 0.96f},
        };
        for (const auto& z : zones) {
            float zw = static_cast<float>(z.w / max_err) * ur_w;
            idx = push_inst(idx, pf_cx - zw * 0.5f, ur_y + ur_h * 0.25f, zw, ur_h * 0.5f, white_uv, z.r, z.g, z.b, z.a);
        }
        idx = push_inst(idx, pf_cx - 1 * s_res, ur_y, 2 * s_res, ur_h, white_uv, 1, 1, 1, 0.95f);
        double sum_e = 0, sum_sq = 0; int ur_cnt = 0;
        for (const auto& ev : sim.recent_hit_events(t_map, 5000.0, 45)) {
            if (ev.judgement == "0") continue;
            float tx = pf_cx + static_cast<float>(std::clamp(ev.error_ms / max_err, -1.0, 1.0)) * ur_w * 0.5f;
            idx = push_inst(idx, tx - 1 * s_res, ur_y + 1 * s_res, 2 * s_res, ur_h - 2 * s_res, white_uv, 0.62f, 0.96f, 1.0f, 0.72f);
            sum_e += ev.error_ms; sum_sq += ev.error_ms * ev.error_ms; ++ur_cnt;
        }
        double ur_val = (ur_cnt >= 2) ? (10.0 * std::sqrt(std::max(0.0, sum_sq / ur_cnt - (sum_e / ur_cnt) * (sum_e / ur_cnt)))) : 0.0;

        char sbuf[32], abuf[32], ubuf[32];
        std::snprintf(sbuf, sizeof(sbuf), "%07d", score);
        std::snprintf(abuf, sizeof(abuf), "%.2f%%", acc);
        std::snprintf(ubuf, sizeof(ubuf), "%.2fUR", ur_val);
        float score_x = stats_right ? (pf_x0 + total_w - 8 * s_res) : (pane_x0 + pane_w - 18 * s_res);
        idx = push_text(idx, sbuf, score_x, arena_top + 12 * s_res, 0.42f * s_res, 1, 1, 1, 0.98f, true);
        idx = push_text(idx, abuf, score_x, arena_top + 52 * s_res, 0.25f * s_res, 0.85f, 0.92f, 1, 0.92f, true);

        float st_w = 256.0f * s_res, st_x = stats_right ? (stats_x - st_w) : stats_x;
        idx = push_inst(idx, st_x - 8 * s_res, arena_top, st_w + 16 * s_res, arena_h, white_uv, 0.03f, 0.04f, 0.08f, 0.58f);
        idx = push_text(idx, abuf, st_x + st_w - 4 * s_res, arena_top + 148 * s_res, 0.34f * s_res, 1, 1, 1, 0.98f, true);
        idx = push_text(idx, ubuf, st_x + st_w - 4 * s_res, arena_top + 184 * s_res, 0.30f * s_res, 0.90f, 0.94f, 1, 0.94f, true);

        const char* jlbl[6] = {"MA", "PR", "GR", "GD", "BD", "MS"};
        const float jcol[6][3] = {{0.49f,0.91f,1},{1,0.85f,0.31f},{0.38f,0.91f,0.52f},{0.38f,0.66f,1},{0.81f,0.52f,1},{1,0.34f,0.38f}};
        float ry0 = arena_top + 240 * s_res, rh = 42.0f * s_res;
        for (int ji = 0; ji < 6; ++ji) {
            float ry = ry0 + ji * rh;
            idx = push_inst(idx, st_x, ry + 4 * s_res, 4 * s_res, 26 * s_res, white_uv, jcol[ji][0], jcol[ji][1], jcol[ji][2], 0.96f);
            idx = push_text(idx, jlbl[ji], st_x + 12 * s_res, ry + 4 * s_res, 0.25f * s_res, jcol[ji][0], jcol[ji][1], jcol[ji][2], 0.96f, false);
            idx = push_text(idx, std::to_string(counts[ji]), st_x + st_w - 4 * s_res, ry + 2 * s_res, 0.27f * s_res, 1, 1, 1, 0.98f, true);
        }
        float dy = ry0 + 6 * rh + 6 * s_res;
        idx = push_inst(idx, st_x, dy, st_w, 1.5f * s_res, white_uv, 1, 1, 1, 0.25f);
        char rbuf[32];
        if (counts[1] > 0) std::snprintf(rbuf, sizeof(rbuf), "%.2f", static_cast<double>(counts[0]) / counts[1]);
        else if (counts[0] > 0) std::snprintf(rbuf, sizeof(rbuf), "MAX");
        else std::snprintf(rbuf, sizeof(rbuf), "0.00");
        struct ERow { const char* l; std::string v; float r, g, b; };
        ERow erows[4] = {
            {"EARLY", std::to_string(early_cnt), 0.38f, 0.65f, 0.98f},
            {"LATE", std::to_string(late_cnt), 0.98f, 0.57f, 0.24f},
            {"TOTAL", std::to_string(total_hits), 0.92f, 0.94f, 0.98f},
            {"RATIO", rbuf, 0.43f, 0.91f, 0.72f},
        };
        for (int ei = 0; ei < 4; ++ei) {
            float ry = dy + 10 * s_res + ei * 36 * s_res;
            idx = push_text(idx, erows[ei].l, st_x + 4 * s_res, ry, 0.23f * s_res, erows[ei].r, erows[ei].g, erows[ei].b, 0.96f, false);
            idx = push_text(idx, erows[ei].v, st_x + st_w - 4 * s_res, ry, 0.25f * s_res, erows[ei].r, erows[ei].g, erows[ei].b, 0.98f, true);
        }
        double live_sr = td.star_rating_at(t_map);
        double live_pp = calculate_mania_pp_from_counts(live_sr, counts[0], counts[1], counts[2], counts[3], counts[4], counts[5], rep.mods);
        char pbuf[48];
        std::snprintf(pbuf, sizeof(pbuf), "%dpp / %dpp", static_cast<int>(std::llround(live_pp)), static_cast<int>(std::llround(meta.pp_achieved)));
        idx = push_text(idx, pbuf, st_x + st_w - 4 * s_res, arena_bot - 68 * s_res, 0.28f * s_res, 0.43f, 0.91f, 0.72f, 0.98f, true);
        return idx;
    };

    const int total_frames = std::max(1, static_cast<int>(std::ceil(total_video_sec * fps)));
    auto t_render_start = std::chrono::steady_clock::now();
    std::printf("STAGE rendering total_frames=%d\n", total_frames);
    std::fflush(stdout);

    const float bg_quad[12] = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 0, 1, 1, 1, 1, 1, 1};
    const float half_w = static_cast<float>(width) * 0.5f;
    const std::string p2_pfx = same_skin ? "p1_" : "p2_";

    for (int f = 0; f < total_frames; ++f) {
        double video_sec = static_cast<double>(f) / fps;
        double t_map = video_start_map_ms + video_sec * 1000.0 * rate;

        glp.glBindFramebuffer(GL_FRAMEBUFFER, out_fbo);
        glViewport(0, 0, width, height);
        glClearColor(0.03f, 0.04f, 0.06f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        if (has_bg) {
            glBindTexture(GL_TEXTURE_2D, bg_tex);
            glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
            glp.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(bg_quad), bg_quad);
            glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
        }

        glBindTexture(GL_TEXTURE_2D, atlas_tex);
        int n = 0;
        n = draw_pane(n, sim1, rep1, meta1, sk1, "p1_", td1, 355 * s_res, half_w - 16 * s_res, true, t_map, 0, half_w);
        n = draw_pane(n, sim2, rep2, meta2, sk2, p2_pfx, td2, static_cast<float>(width) - 355 * s_res, half_w + 16 * s_res, false, t_map, half_w, half_w);
        n = push_inst(n, half_w - 1 * s_res, arena_top, 2 * s_res, arena_h, white_uv, 1, 1, 1, 0.35f);

        n = push_inst(n, 0, 0, static_cast<float>(width), arena_top, white_uv, 0.04f, 0.05f, 0.09f, 0.72f);
        n = push_inst(n, 22 * s_res, 12 * s_res, 84 * s_res, 84 * s_res, av1_uv, 1, 1, 1, 1);
        n = push_inst(n, 118 * s_res, 17 * s_res, 410 * s_res, 74 * s_res, p1_tag_uv, 1, 1, 1, 1);
        n = push_inst(n, static_cast<float>(width) - 106 * s_res, 12 * s_res, 84 * s_res, 84 * s_res, av2_uv, 1, 1, 1, 1);
        n = push_inst(n, static_cast<float>(width) - 528 * s_res, 17 * s_res, 410 * s_res, 74 * s_res, p2_tag_uv, 1, 1, 1, 1);
        n = push_inst(n, half_w - 290 * s_res, 6 * s_res, 580 * s_res, 96 * s_res, top_trap_uv, 1, 1, 1, 1);

        n = push_inst(n, 12 * s_res, arena_bot - 50 * s_res, 200 * s_res, 28 * s_res, date1_uv, 1, 1, 1, 1);
        n = push_inst(n, static_cast<float>(width) - 212 * s_res, arena_bot - 50 * s_res, 200 * s_res, 28 * s_res, date2_uv, 1, 1, 1, 1);

        n = push_inst(n, 0, arena_bot, static_cast<float>(width), static_cast<float>(height) - arena_bot, white_uv, 0.04f, 0.05f, 0.09f, 0.78f);
        n = push_inst(n, 28 * s_res, arena_bot + 18 * s_res, 740 * s_res, 46 * s_res, bot_title_uv, 1, 1, 1, 1);
        n = push_inst(n, 28 * s_res, arena_bot + 70 * s_res, 520 * s_res, 30 * s_res, bot_creator_uv, 1, 1, 1, 1);
        n = push_inst(n, static_cast<float>(width) - 760 * s_res, arena_bot, 760 * s_res, 122 * s_res, meta_table_uv, 1, 1, 1, 1);
        n = push_inst(n, half_w - 56 * s_res, arena_bot + 4 * s_res, 112 * s_res, 112 * s_res, emblem_uv, 1, 1, 1, 1);

        if (n > 0) {
            glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
            glp.glBufferSubData(GL_ARRAY_BUFFER, 0, n * floats_per_inst * 4, inst_cpu.data());
            glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n);
        }
        if (has_dual_end && t_map >= bm.last_object_time + 1000.0) {
            bool evis = false;
            double dim_a = 0.0, card_a = 0.0, slide_y = 0.0, sc = 1.0;
            ending_animation_state(video_sec, total_video_sec - cfg.ending_duration, cfg.ending_duration, evis, dim_a, card_a, slide_y, sc);
            if (evis && card_a > 0.01) {
                int dim_n = push_inst(0, 0, 0, static_cast<float>(width), static_cast<float>(height), white_uv, 0.02f, 0.03f, 0.06f, static_cast<float>(dim_a));
                glp.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo);
                glp.glBufferSubData(GL_ARRAY_BUFFER, 0, dim_n * floats_per_inst * 4, inst_cpu.data());
                glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, dim_n);

                float ew = static_cast<float>(width * sc);
                float eh = static_cast<float>(height * sc);
                float ex = (static_cast<float>(width) - ew) * 0.5f;
                float ey = (static_cast<float>(height) - eh) * 0.5f + static_cast<float>(slide_y) * s_res;
                float end_quad[12] = {ex, ey, ew, eh, 0, 0, 1, 1, 1, 1, 1, static_cast<float>(card_a)};
                glBindTexture(GL_TEXTURE_2D, dual_end_tex);
                glp.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(end_quad), end_quad);
                glp.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
            }
        }
        glFinish();

        int slot = -1;
        {
            std::unique_lock<std::mutex> lk(q_mtx);
            q_cv.wait(lk, [&]() { return !free_slots.empty(); });
            slot = free_slots.front();
            free_slots.pop_front();
        }
        cuda_nv12.convert_and_readback(pool[slot].data());
        {
            std::lock_guard<std::mutex> lk(q_mtx);
            write_queue.push_back(slot);
        }
        q_cv.notify_one();

        if ((f + 1) % 15 == 0 || f + 1 == total_frames) {
            double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_render_start).count();
            double cfps = (f + 1) / std::max(1e-6, el);
            double eta = (total_frames - (f + 1)) / std::max(1e-6, cfps);
            std::printf("PROGRESS frame=%d/%d fps=%.2f elapsed=%.2f eta=%.2f\n", f + 1, total_frames, cfps, el, eta);
            std::fflush(stdout);
        }
    }

    {
        std::lock_guard<std::mutex> lk(q_mtx);
        writer_stop = true;
    }
    q_cv.notify_all();
    writer_thread.join();
    int ff_rc = _pclose(ff_pipe);

    double render_sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_render_start).count();
    out_stats.total_frames = total_frames;
    out_stats.render_sec = render_sec;
    out_stats.avg_fps = total_frames / std::max(1e-6, render_sec);
    if (writer_err || ff_rc != 0) {
        err = "FFmpeg NVENC pipe failed";
        return false;
    }
    return true;
}

} // namespace mc
