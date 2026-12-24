#pragma once

#include "beatmap.hpp"
#include "config.hpp"
#include "cuda_nv12.hpp"
#include "renderer.hpp"
#include "skin.hpp"

#include <windows.h>
#include <gdiplus.h>
#include <GL/gl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace mc {
namespace mode_gl {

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

constexpr int kWglCtxMajor = 0x2091;
constexpr int kWglCtxMinor = 0x2092;
constexpr int kWglCtxProfileMask = 0x9126;
constexpr int kWglCtxCoreProfileBit = 0x00000001;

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

struct HiddenGLWindow {
    HWND hwnd = nullptr;
    HDC hdc = nullptr;
    HGLRC hglrc = nullptr;

    bool create(std::string& err) {
        WNDCLASSA wc{};
        wc.style = CS_OWNDC;
        wc.lpfnWndProc = DefWindowProcA;
        wc.hInstance = GetModuleHandleA(nullptr);
        wc.lpszClassName = "MercuryCModeOffscreenGL";
        RegisterClassA(&wc);

        hwnd = CreateWindowExA(0, "MercuryCModeOffscreenGL", "mc-mode-gl", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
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
        if (!temp || !wglMakeCurrent(hdc, temp)) { err = "wglCreateContext failed"; return false; }

        using PFNWGLCREATECONTEXTATTRIBSARB = HGLRC (WINAPI*)(HDC, HGLRC, const int*);
        auto fn = reinterpret_cast<PFNWGLCREATECONTEXTATTRIBSARB>(wglGetProcAddress("wglCreateContextAttribsARB"));
        if (fn) {
            const int attrs[] = {
                kWglCtxMajor, 3,
                kWglCtxMinor, 3,
                kWglCtxProfileMask, kWglCtxCoreProfileBit,
                0
            };
            hglrc = fn(hdc, nullptr, attrs);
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

inline RGBAImage make_disc_rgba(int size, ColorRGBA fill, ColorRGBA rim, double rim_frac) {
    RGBAImage img{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4, 0)};
    double cx = (size - 1) * 0.5;
    double cy = (size - 1) * 0.5;
    double r_max = size * 0.5 - 1.5;
    double r_inner = r_max * (1.0 - rim_frac);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            double d = std::hypot(x - cx, y - cy);
            if (d > r_max + 1.0) continue;
            double alpha = 1.0;
            if (d > r_max - 1.0) alpha = std::clamp((r_max + 1.0 - d) * 0.5, 0.0, 1.0);
            ColorRGBA c = fill;
            if (rim_frac > 0.0 && d >= r_inner) {
                double t = std::clamp((d - r_inner) / 1.5, 0.0, 1.0);
                c.r = static_cast<uint8_t>(fill.r * (1.0 - t) + rim.r * t);
                c.g = static_cast<uint8_t>(fill.g * (1.0 - t) + rim.g * t);
                c.b = static_cast<uint8_t>(fill.b * (1.0 - t) + rim.b * t);
                c.a = static_cast<uint8_t>(fill.a * (1.0 - t) + rim.a * t);
            }
            double nx = (x - cx) / std::max(1.0, r_max);
            double ny = (y - cy) / std::max(1.0, r_max);
            double spec = std::max(0.0, 1.0 - std::hypot(nx + 0.28, ny + 0.28) * 1.6);
            uint8_t r = static_cast<uint8_t>(std::min(255.0, c.r + spec * 42.0));
            uint8_t g = static_cast<uint8_t>(std::min(255.0, c.g + spec * 42.0));
            uint8_t b = static_cast<uint8_t>(std::min(255.0, c.b + spec * 42.0));
            uint8_t a = static_cast<uint8_t>(std::lround(c.a * alpha));
            size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = r;
            img.pixels[idx + 1] = g;
            img.pixels[idx + 2] = b;
            img.pixels[idx + 3] = a;
        }
    }
    return img;
}

inline RGBAImage make_ring_rgba(int size, ColorRGBA stroke, double thickness_frac) {
    RGBAImage img{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4, 0)};
    double cx = (size - 1) * 0.5;
    double cy = (size - 1) * 0.5;
    double r_outer = size * 0.5 - 1.5;
    double r_inner = r_outer * (1.0 - thickness_frac);
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            double d = std::hypot(x - cx, y - cy);
            if (d > r_outer + 1.0 || d < r_inner - 1.0) continue;
            double a_out = std::clamp((r_outer + 1.0 - d) * 0.5, 0.0, 1.0);
            double a_in = std::clamp((d - (r_inner - 1.0)) * 0.5, 0.0, 1.0);
            uint8_t a = static_cast<uint8_t>(std::lround(stroke.a * a_out * a_in));
            size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = stroke.r;
            img.pixels[idx + 1] = stroke.g;
            img.pixels[idx + 2] = stroke.b;
            img.pixels[idx + 3] = a;
        }
    }
    return img;
}

inline RGBAImage make_soft_glow_rgba(int size, ColorRGBA col) {
    RGBAImage img{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4, 0)};
    double cx = (size - 1) * 0.5;
    double cy = (size - 1) * 0.5;
    double r_max = size * 0.5;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            double d = std::hypot(x - cx, y - cy) / r_max;
            if (d >= 1.0) continue;
            double a = std::pow(1.0 - d, 1.8);
            size_t idx = (static_cast<size_t>(y) * size + x) * 4;
            img.pixels[idx + 0] = col.r;
            img.pixels[idx + 1] = col.g;
            img.pixels[idx + 2] = col.b;
            img.pixels[idx + 3] = static_cast<uint8_t>(std::lround(col.a * a));
        }
    }
    return img;
}

inline RGBAImage make_catcher_plate_rgba(int w, int h) {
    RGBAImage img{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 0)};
    for (int y = 0; y < h; ++y) {
        double fy = static_cast<double>(y) / std::max(1, h - 1);
        for (int x = 0; x < w; ++x) {
            double fx = (static_cast<double>(x) / std::max(1, w - 1)) * 2.0 - 1.0;
            size_t idx = (static_cast<size_t>(y) * w + x) * 4;
            if (fy < 0.24) {
                double edge = 1.0 - std::fabs(fx);
                if (edge < 0.0) continue;
                uint8_t a = (edge < 0.04) ? static_cast<uint8_t>((edge / 0.04) * 255.0) : 255;
                uint8_t shade = static_cast<uint8_t>(230.0 + 25.0 * (1.0 - fy / 0.24));
                img.pixels[idx + 0] = shade;
                img.pixels[idx + 1] = shade;
                img.pixels[idx + 2] = 255;
                img.pixels[idx + 3] = a;
            } else if (fy < 0.34) {
                if (std::fabs(fx) <= 0.92) {
                    img.pixels[idx + 0] = 110;
                    img.pixels[idx + 1] = 231;
                    img.pixels[idx + 2] = 183;
                    img.pixels[idx + 3] = 240;
                }
            } else {
                double half_body = 0.36 * (1.0 - (fy - 0.34) * 0.45);
                if (std::fabs(fx) <= half_body) {
                    img.pixels[idx + 0] = 215;
                    img.pixels[idx + 1] = 224;
                    img.pixels[idx + 2] = 240;
                    img.pixels[idx + 3] = 210;
                }
            }
        }
    }
    return img;
}

inline RGBAImage load_optional_skin_sprite(const std::string& skin_path, const std::vector<std::string>& names, int max_dim) {
    RGBAImage out;
    if (skin_path.empty()) return out;
    namespace fs = std::filesystem;
    std::error_code ec;
    if (!fs::is_directory(fs::path(skin_path), ec)) return out;

    static ULONG_PTR gdip_tok = 0;
    if (!gdip_tok) {
        Gdiplus::GdiplusStartupInput input;
        Gdiplus::GdiplusStartup(&gdip_tok, &input, nullptr);
    }

    for (const auto& name : names) {
        for (const char* suf : {"@2x.png", ".png"}) {
            fs::path p = fs::path(skin_path) / (name + suf);
            if (!fs::is_regular_file(p, ec)) continue;
            std::wstring wp = p.wstring();
            Gdiplus::Bitmap src(wp.c_str());
            if (src.GetLastStatus() != Gdiplus::Ok) continue;
            int iw = static_cast<int>(src.GetWidth());
            int ih = static_cast<int>(src.GetHeight());
            if (iw <= 0 || ih <= 0) continue;
            double sc = 1.0;
            if (iw > max_dim || ih > max_dim) sc = static_cast<double>(max_dim) / std::max(iw, ih);
            int nw = std::max(1, static_cast<int>(std::lround(iw * sc)));
            int nh = std::max(1, static_cast<int>(std::lround(ih * sc)));
            Gdiplus::Bitmap dst(nw, nh, PixelFormat32bppARGB);
            {
                Gdiplus::Graphics g(&dst);
                g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
                g.DrawImage(&src, 0, 0, nw, nh);
            }
            Gdiplus::BitmapData bd{};
            Gdiplus::Rect rc(0, 0, nw, nh);
            if (dst.LockBits(&rc, Gdiplus::ImageLockModeRead, PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
                out.width = nw;
                out.height = nh;
                out.pixels.resize(static_cast<size_t>(nw) * nh * 4);
                for (int y = 0; y < nh; ++y) {
                    const uint8_t* row = static_cast<const uint8_t*>(bd.Scan0) + y * bd.Stride;
                    for (int x = 0; x < nw; ++x) {
                        size_t d = (static_cast<size_t>(y) * nw + x) * 4;
                        out.pixels[d + 0] = row[x * 4 + 2];
                        out.pixels[d + 1] = row[x * 4 + 1];
                        out.pixels[d + 2] = row[x * 4 + 0];
                        out.pixels[d + 3] = row[x * 4 + 3];
                    }
                }
                dst.UnlockBits(&bd);
                return out;
            }
        }
    }
    return out;
}

class ModeGLSession {
public:
    static constexpr int kMaxInstances = 16384;
    static constexpr int kFloatsPerInst = 12;

    int width = 1920;
    int height = 1080;
    int fps = 60;
    UVRect white_uv;
    UVRect glyph_uv;
    const GlyphAtlas* glyph_atlas = nullptr;

    bool init(
        const Beatmap& bm,
        const TextureAtlas& atlas,
        const GlyphAtlas& g_atlas,
        const UVRect& g_uv,
        const UVRect& w_uv,
        const std::string& audio_wav_path,
        const std::string& out_mp4,
        const RenderConfig& cfg,
        RenderStats& out_stats,
        std::string& err
    ) {
        width = cfg.width;
        height = cfg.height;
        fps = cfg.fps;
        cfg_ = cfg;
        white_uv = w_uv;
        glyph_uv = g_uv;
        glyph_atlas = &g_atlas;

        if (!glw_.create(err)) return false;
        if (!glp_.load()) {
            err = "Failed to load OpenGL 3.3 Core functions";
            return false;
        }

        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

        if (!create_fbo(width, height, GL_RGBA8, GL_UNSIGNED_BYTE, GL_LINEAR, out_fbo_, out_tex_)) {
            err = "Failed to create outFBO";
            return false;
        }
        mb_active_ = cfg.mb_enabled && cfg.mb_samples >= 2;
        if (mb_active_) {
            if (!create_fbo(width, height, GL_RGBA8, GL_UNSIGNED_BYTE, GL_NEAREST, sub_fbo_, sub_tex_) ||
                !create_fbo(width, height, GL_RGBA16F, GL_HALF_FLOAT, GL_NEAREST, accum_fbo_, accum_tex_)) {
                err = "Failed to create Motion Blur FBOs";
                return false;
            }
        }

        static const char* kVS = R"(#version 330 core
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
        static const char* kFS = R"(#version 330 core
uniform sampler2D u_atlas;
in vec2 v_uv;
in vec4 v_color;
out vec4 fragColor;
void main() {
    vec4 texel = texture(u_atlas, v_uv);
    fragColor = texel * v_color;
}
)";
        auto comp = [&](GLenum tp, const char* src) -> GLuint {
            GLuint s = glp_.glCreateShader(tp);
            glp_.glShaderSource(s, 1, &src, nullptr);
            glp_.glCompileShader(s);
            GLint ok = 0;
            glp_.glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
            if (!ok) {
                char log[512]{};
                glp_.glGetShaderInfoLog(s, 512, nullptr, log);
                err = std::string("Shader compile error: ") + log;
                return 0;
            }
            return s;
        };
        GLuint vs = comp(GL_VERTEX_SHADER, kVS);
        if (!vs) return false;
        GLuint fs = comp(GL_FRAGMENT_SHADER, kFS);
        if (!fs) return false;
        prog_ = glp_.glCreateProgram();
        glp_.glAttachShader(prog_, vs);
        glp_.glAttachShader(prog_, fs);
        glp_.glLinkProgram(prog_);
        glp_.glDeleteShader(vs);
        glp_.glDeleteShader(fs);
        glp_.glUseProgram(prog_);
        glp_.glUniform2f(glp_.glGetUniformLocation(prog_, "u_resolution"), static_cast<float>(width), static_cast<float>(height));
        glp_.glUniform1i(glp_.glGetUniformLocation(prog_, "u_atlas"), 0);

        glGenTextures(1, &atlas_tex_);
        glp_.glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, atlas_tex_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, atlas.width, atlas.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, atlas.pixels.data());
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        RGBAImage bg_img = load_background(bm, width, height, cfg.bg_dim);
        if (bg_img.width > 0) {
            glGenTextures(1, &bg_tex_);
            glBindTexture(GL_TEXTURE_2D, bg_tex_);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, bg_img.width, bg_img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE, bg_img.pixels.data());
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glBindTexture(GL_TEXTURE_2D, atlas_tex_);
        }

        inst_cpu_.assign(kMaxInstances * kFloatsPerInst, 0.0f);
        glp_.glGenVertexArrays(1, &vao_);
        glp_.glBindVertexArray(vao_);
        const float quad_verts[8] = {0, 0, 1, 0, 0, 1, 1, 1};
        glp_.glGenBuffers(1, &quad_vbo_);
        glp_.glBindBuffer(GL_ARRAY_BUFFER, quad_vbo_);
        glp_.glBufferData(GL_ARRAY_BUFFER, sizeof(quad_verts), quad_verts, GL_STATIC_DRAW);
        glp_.glEnableVertexAttribArray(0);
        glp_.glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, reinterpret_cast<void*>(0));

        glp_.glGenBuffers(1, &inst_vbo_);
        glp_.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo_);
        glp_.glBufferData(GL_ARRAY_BUFFER, kMaxInstances * kFloatsPerInst * 4, nullptr, GL_DYNAMIC_DRAW);
        GLsizei stride = kFloatsPerInst * 4;
        glp_.glEnableVertexAttribArray(1);
        glp_.glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(0));
        glp_.glVertexAttribDivisor(1, 1);
        glp_.glEnableVertexAttribArray(2);
        glp_.glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(16));
        glp_.glVertexAttribDivisor(2, 1);
        glp_.glEnableVertexAttribArray(3);
        glp_.glVertexAttribPointer(3, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(32));
        glp_.glVertexAttribDivisor(3, 1);

        std::string cuda_mode;
        cuda_nv12_.init(width, height, out_tex_, cuda_mode);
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

        ff_pipe_ = _popen(ff_cmd.str().c_str(), "wb");
        if (!ff_pipe_) {
            err = "Failed to spawn FFmpeg NVENC process";
            return false;
        }

        nv12_bytes_ = cuda_nv12_.nv12_byte_size();
        pool_.assign(4, std::vector<uint8_t>(nv12_bytes_));
        free_slots_ = {0, 1, 2, 3};
        writer_stop_ = false;
        writer_err_ = false;
        writer_thread_ = std::thread([this]() {
            while (true) {
                int slot = -1;
                {
                    std::unique_lock<std::mutex> lk(q_mtx_);
                    q_cv_.wait(lk, [this]() { return !write_queue_.empty() || writer_stop_; });
                    if (write_queue_.empty() && writer_stop_) break;
                    slot = write_queue_.front();
                    write_queue_.pop_front();
                }
                size_t written = std::fwrite(pool_[slot].data(), 1, nv12_bytes_, ff_pipe_);
                if (written != nv12_bytes_) writer_err_ = true;
                {
                    std::lock_guard<std::mutex> lk(q_mtx_);
                    free_slots_.push_back(slot);
                }
                q_cv_.notify_one();
            }
        });
        return true;
    }

    void push(float x, float y, float w, float h, const UVRect& uv, float r, float g, float b, float a) {
        if (n_inst_ >= kMaxInstances || a <= 0.001f || w <= 0.0f || h <= 0.0f) return;
        float* d = &inst_cpu_[static_cast<size_t>(n_inst_) * kFloatsPerInst];
        d[0] = x; d[1] = y; d[2] = w; d[3] = h;
        d[4] = uv.u0; d[5] = uv.v0; d[6] = uv.u1; d[7] = uv.v1;
        d[8] = r; d[9] = g; d[10] = b; d[11] = a;
        ++n_inst_;
    }

    void push_rect(float x, float y, float w, float h, float r, float g, float b, float a) {
        push(x, y, w, h, white_uv, r, g, b, a);
    }

    float measure_text(const std::string& text, float scale) const {
        if (!glyph_atlas) return 0.0f;
        float tw = 0.0f;
        for (char ch : text) {
            auto it = glyph_atlas->glyphs.find(ch);
            tw += (it != glyph_atlas->glyphs.end() ? it->second.advance : 24.0f) * scale;
        }
        return tw;
    }

    void push_text(const std::string& text, float x, float y, float scale, bool align_right, float r, float g, float b, float a) {
        if (!glyph_atlas || text.empty() || a <= 0.001f) return;
        if (align_right) x -= measure_text(text, scale);
        float gh = static_cast<float>(glyph_atlas->line_height) * scale;
        float g_span = glyph_uv.u1 - glyph_uv.u0;
        for (char ch : text) {
            auto it = glyph_atlas->glyphs.find(ch);
            float adv = (it != glyph_atlas->glyphs.end() ? it->second.advance : 24.0f) * scale;
            if (it != glyph_atlas->glyphs.end() && ch != ' ') {
                float u0 = glyph_uv.u0 + it->second.u0 * g_span;
                float u1 = glyph_uv.u0 + it->second.u1 * g_span;
                float gw = it->second.width * scale;
                push(x, y, gw, gh, UVRect{u0, glyph_uv.v0, u1, glyph_uv.v1, 1.0f}, r, g, b, a);
            }
            x += adv;
        }
    }

    void render_frame(
        int frame_idx,
        double video_start_map_ms,
        double rate,
        const std::function<void(double)>& draw_playfield,
        const std::function<void(double, double)>& draw_hud
    ) {
        double video_sec = static_cast<double>(frame_idx) / fps;
        double t_map = video_start_map_ms + video_sec * 1000.0 * rate;
        float bg_quad[12] = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 0, 1, 1, 1, 1, 1, 1};

        auto draw_bg_and_pf = [&](double tm) {
            if (cfg_.bg_dim >= 0.999) glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            else glClearColor(0.03f, 0.04f, 0.06f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            if (bg_tex_) {
                glBindTexture(GL_TEXTURE_2D, bg_tex_);
                glp_.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo_);
                glp_.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(bg_quad), bg_quad);
                glp_.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
                glBindTexture(GL_TEXTURE_2D, atlas_tex_);
            }
            n_inst_ = 0;
            draw_playfield(tm);
            flush();
        };

        if (mb_active_) {
            const double shutter_sec = (1.0 / fps) * cfg_.mb_intensity;
            glp_.glBindFramebuffer(GL_FRAMEBUFFER, accum_fbo_);
            glViewport(0, 0, width, height);
            glClearColor(0, 0, 0, 0);
            glClear(GL_COLOR_BUFFER_BIT);
            float w = 1.0f / cfg_.mb_samples;
            float blit[12] = {0, 0, static_cast<float>(width), static_cast<float>(height), 0, 0, 1, 1, w, w, w, w};
            for (int s = 0; s < cfg_.mb_samples; ++s) {
                double sub_sec = video_sec - shutter_sec * 0.5 + (shutter_sec * s) / (cfg_.mb_samples - 1);
                double t_sub = video_start_map_ms + sub_sec * 1000.0 * rate;
                glp_.glBindFramebuffer(GL_FRAMEBUFFER, sub_fbo_);
                glViewport(0, 0, width, height);
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                draw_bg_and_pf(t_sub);

                glp_.glBindFramebuffer(GL_FRAMEBUFFER, accum_fbo_);
                glViewport(0, 0, width, height);
                glp_.glBlendEquation(GL_FUNC_ADD);
                glBlendFunc(GL_ONE, GL_ONE);
                glBindTexture(GL_TEXTURE_2D, sub_tex_);
                glp_.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo_);
                glp_.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(blit), blit);
                glp_.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
            }
            glp_.glBindFramebuffer(GL_FRAMEBUFFER, out_fbo_);
            glViewport(0, 0, width, height);
            glBlendFunc(GL_ONE, GL_ZERO);
            glBindTexture(GL_TEXTURE_2D, accum_tex_);
            glp_.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo_);
            glp_.glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(bg_quad), bg_quad);
            glp_.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 1);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        } else {
            glp_.glBindFramebuffer(GL_FRAMEBUFFER, out_fbo_);
            glViewport(0, 0, width, height);
            draw_bg_and_pf(t_map);
        }

        glBindTexture(GL_TEXTURE_2D, atlas_tex_);
        n_inst_ = 0;
        draw_hud(t_map, video_sec);
        flush();
        glFinish();

        int slot = -1;
        {
            std::unique_lock<std::mutex> lk(q_mtx_);
            q_cv_.wait(lk, [this]() { return !free_slots_.empty(); });
            slot = free_slots_.front();
            free_slots_.pop_front();
        }
        cuda_nv12_.convert_and_readback(pool_[slot].data());
        {
            std::lock_guard<std::mutex> lk(q_mtx_);
            write_queue_.push_back(slot);
        }
        q_cv_.notify_one();
    }

    bool finish(int total_frames, std::chrono::steady_clock::time_point t_start, RenderStats& out_stats, std::string& err) {
        if (ff_pipe_) {
            {
                std::lock_guard<std::mutex> lk(q_mtx_);
                writer_stop_ = true;
            }
            q_cv_.notify_all();
            if (writer_thread_.joinable()) writer_thread_.join();
            int rc = _pclose(ff_pipe_);
            ff_pipe_ = nullptr;
            double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_start).count();
            out_stats.total_frames = total_frames;
            out_stats.render_sec = sec;
            out_stats.avg_fps = total_frames / std::max(1e-6, sec);
            if (writer_err_ || rc != 0) {
                err = "FFmpeg NVENC pipe failed";
                return false;
            }
        }
        return true;
    }

    ~ModeGLSession() {
        if (ff_pipe_) {
            {
                std::lock_guard<std::mutex> lk(q_mtx_);
                writer_stop_ = true;
            }
            q_cv_.notify_all();
            if (writer_thread_.joinable()) writer_thread_.join();
            _pclose(ff_pipe_);
            ff_pipe_ = nullptr;
        }
    }

private:
    bool create_fbo(int w, int h, GLenum internal_fmt, GLenum type, GLenum filter, GLuint& fbo, GLuint& tex) {
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, internal_fmt, w, h, 0, GL_RGBA, type, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        glp_.glGenFramebuffers(1, &fbo);
        glp_.glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glp_.glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        return glp_.glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    void flush() {
        if (n_inst_ <= 0) return;
        glp_.glBindBuffer(GL_ARRAY_BUFFER, inst_vbo_);
        glp_.glBufferSubData(GL_ARRAY_BUFFER, 0, n_inst_ * kFloatsPerInst * 4, inst_cpu_.data());
        glp_.glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n_inst_);
        n_inst_ = 0;
    }

    HiddenGLWindow glw_;
    GLProcs glp_;
    RenderConfig cfg_;
    GLuint prog_ = 0;
    GLuint vao_ = 0, quad_vbo_ = 0, inst_vbo_ = 0;
    GLuint atlas_tex_ = 0, bg_tex_ = 0;
    GLuint out_fbo_ = 0, out_tex_ = 0;
    GLuint sub_fbo_ = 0, sub_tex_ = 0, accum_fbo_ = 0, accum_tex_ = 0;
    bool mb_active_ = false;
    std::vector<float> inst_cpu_;
    int n_inst_ = 0;

    CudaNV12Converter cuda_nv12_;
    FILE* ff_pipe_ = nullptr;
    size_t nv12_bytes_ = 0;
    std::vector<std::vector<uint8_t>> pool_;
    std::deque<int> free_slots_;
    std::deque<int> write_queue_;
    std::mutex q_mtx_;
    std::condition_variable q_cv_;
    bool writer_stop_ = false;
    bool writer_err_ = false;
    std::thread writer_thread_;
};

} // namespace mode_gl
} // namespace mc
