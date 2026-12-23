#include "cuda_nv12.hpp"

#include <windows.h>
#include <GL/gl.h>

#include <algorithm>
#include <cstring>

namespace mc {

namespace {

using CUresult = int;
using CUdevice = int;
using CUcontext = void*;
using CUmodule = void*;
using CUfunction = void*;
using CUstream = void*;
using CUarray = void*;
using CUgraphicsResource = void*;
using CUdeviceptr = uint64_t;

constexpr CUresult CUDA_SUCCESS = 0;
constexpr unsigned int CU_GRAPHICS_REGISTER_FLAGS_READ_ONLY = 1;
constexpr int CU_MEMORYTYPE_DEVICE = 2;
constexpr int CU_MEMORYTYPE_ARRAY = 3;

struct CUDA_MEMCPY2D_COMPAT {
    size_t srcXInBytes;
    size_t srcY;
    int srcMemoryType;
    const void* srcHost;
    CUdeviceptr srcDevice;
    CUarray srcArray;
    size_t srcPitch;

    size_t dstXInBytes;
    size_t dstY;
    int dstMemoryType;
    void* dstHost;
    CUdeviceptr dstDevice;
    CUarray dstArray;
    size_t dstPitch;

    size_t WidthInBytes;
    size_t Height;
};

// PTX 7.0 (sm_75, JIT-compiled to sm_89 on RTX 4060)
// Kernel: rgba_to_nv12_bt709(const uint8_t* src_rgba, uint8_t* dst_y, uint8_t* dst_uv, int width, int height)
// Grid: ((width/2 + 15)/16, (height/2 + 15)/16), Block: (16, 16, 1)
// Each thread processes a 2x2 pixel block (x2 = tid.x * 2, y2 = tid.y * 2).
static const char* kRgbaToNv12Ptx = R"(
.version 7.0
.target sm_75
.address_size 64

.visible .entry rgba_to_nv12_bt709(
    .param .u64 param_src,
    .param .u64 param_y,
    .param .u64 param_uv,
    .param .s32 param_w,
    .param .s32 param_h
)
{
    .reg .pred %p<4>;
    .reg .b32 %r<44>;
    .reg .b64 %rd<16>;
    .reg .f32 %f<20>;

    ld.param.u64 %rd1, [param_src];
    ld.param.u64 %rd2, [param_y];
    ld.param.u64 %rd3, [param_uv];
    ld.param.s32 %r1, [param_w];
    ld.param.s32 %r2, [param_h];

    mov.u32 %r3, %ctaid.x;
    mov.u32 %r4, %ntid.x;
    mov.u32 %r5, %tid.x;
    mad.lo.s32 %r6, %r3, %r4, %r5; // bx = blockIdx.x * blockDim.x + threadIdx.x

    mov.u32 %r7, %ctaid.y;
    mov.u32 %r8, %ntid.y;
    mov.u32 %r9, %tid.y;
    mad.lo.s32 %r10, %r7, %r8, %r9; // by

    shl.b32 %r11, %r6, 1; // x = bx * 2
    shl.b32 %r12, %r10, 1; // y = by * 2

    setp.ge.s32 %p1, %r11, %r1;
    setp.ge.s32 %p2, %r12, %r2;
    or.pred %p3, %p1, %p2;
    @%p3 bra DONE;

    // Row 0 pixel offsets: idx00 = y * w + x, idx01 = idx00 + 1
    mad.lo.s32 %r13, %r12, %r1, %r11;
    add.s32 %r14, %r13, 1;
    // Row 1 pixel offsets: idx10 = (y+1)*w + x, idx11 = idx10 + 1
    add.s32 %r15, %r13, %r1;
    add.s32 %r16, %r15, 1;

    mul.wide.s32 %rd4, %r13, 4;
    add.u64 %rd5, %rd1, %rd4;
    ld.global.u32 %r20, [%rd5];     // p00 (RGBA LE: R=b0, G=b1, B=b2)
    ld.global.u32 %r21, [%rd5+4];   // p01

    mul.wide.s32 %rd6, %r15, 4;
    add.u64 %rd7, %rd1, %rd6;
    ld.global.u32 %r22, [%rd7];     // p10
    ld.global.u32 %r23, [%rd7+4];   // p11

    // Helper: extract R, G, B and compute BT.709 studio Y = 16 + (0.182586*R + 0.614231*G + 0.062007*B)
    // Pixel 00
    and.b32 %r24, %r20, 255;
    shr.u32 %r25, %r20, 8;
    and.b32 %r25, %r25, 255;
    shr.u32 %r26, %r20, 16;
    and.b32 %r26, %r26, 255;
    cvt.rn.f32.u32 %f1, %r24; // R00
    cvt.rn.f32.u32 %f2, %r25; // G00
    cvt.rn.f32.u32 %f3, %r26; // B00
    mul.f32 %f4, %f1, 0f3E3AFE96; // 0.182612
    fma.rn.f32 %f4, %f2, 0f3F1D3E43, %f4; // 0.614231
    fma.rn.f32 %f4, %f3, 0f3D7DFBE1, %f4; // 0.062008
    add.f32 %f4, %f4, 0f41800000; // + 16.0
    cvt.rni.u32.f32 %r27, %f4;
    min.u32 %r27, %r27, 235;
    max.u32 %r27, %r27, 16;

    // Pixel 01
    and.b32 %r28, %r21, 255;
    shr.u32 %r29, %r21, 8;
    and.b32 %r29, %r29, 255;
    shr.u32 %r30, %r21, 16;
    and.b32 %r30, %r30, 255;
    cvt.rn.f32.u32 %f5, %r28;
    cvt.rn.f32.u32 %f6, %r29;
    cvt.rn.f32.u32 %f7, %r30;
    mul.f32 %f8, %f5, 0f3E3AFE96;
    fma.rn.f32 %f8, %f6, 0f3F1D3E43, %f8;
    fma.rn.f32 %f8, %f7, 0f3D7DFBE1, %f8;
    add.f32 %f8, %f8, 0f41800000;
    cvt.rni.u32.f32 %r31, %f8;
    min.u32 %r31, %r31, 235;
    max.u32 %r31, %r31, 16;

    // Pixel 10
    and.b32 %r32, %r22, 255;
    shr.u32 %r33, %r22, 8;
    and.b32 %r33, %r33, 255;
    shr.u32 %r34, %r22, 16;
    and.b32 %r34, %r34, 255;
    cvt.rn.f32.u32 %f9, %r32;
    cvt.rn.f32.u32 %f10, %r33;
    cvt.rn.f32.u32 %f11, %r34;
    mul.f32 %f12, %f9, 0f3E3AFE96;
    fma.rn.f32 %f12, %f10, 0f3F1D3E43, %f12;
    fma.rn.f32 %f12, %f11, 0f3D7DFBE1, %f12;
    add.f32 %f12, %f12, 0f41800000;
    cvt.rni.u32.f32 %r35, %f12;
    min.u32 %r35, %r35, 235;
    max.u32 %r35, %r35, 16;

    // Pixel 11
    and.b32 %r36, %r23, 255;
    shr.u32 %r37, %r23, 8;
    and.b32 %r37, %r37, 255;
    shr.u32 %r38, %r23, 16;
    and.b32 %r38, %r38, 255;
    cvt.rn.f32.u32 %f13, %r36;
    cvt.rn.f32.u32 %f14, %r37;
    cvt.rn.f32.u32 %f15, %r38;
    mul.f32 %f16, %f13, 0f3E3AFE96;
    fma.rn.f32 %f16, %f14, 0f3F1D3E43, %f16;
    fma.rn.f32 %f16, %f15, 0f3D7DFBE1, %f16;
    add.f32 %f16, %f16, 0f41800000;
    cvt.rni.u32.f32 %r39, %f16;
    min.u32 %r39, %r39, 235;
    max.u32 %r39, %r39, 16;

    // Store Y00, Y01, Y10, Y11
    cvt.s64.s32 %rd8, %r13;
    add.u64 %rd9, %rd2, %rd8;
    st.global.u8 [%rd9], %r27;
    st.global.u8 [%rd9+1], %r31;

    cvt.s64.s32 %rd10, %r15;
    add.u64 %rd11, %rd2, %rd10;
    st.global.u8 [%rd11], %r35;
    st.global.u8 [%rd11+1], %r39;

    // Average RGB over 2x2 block for BT.709 U and V
    add.f32 %f1, %f1, %f5;
    add.f32 %f1, %f1, %f9;
    add.f32 %f1, %f1, %f13;
    mul.f32 %f1, %f1, 0f3E800000; // avg R (*0.25)

    add.f32 %f2, %f2, %f6;
    add.f32 %f2, %f2, %f10;
    add.f32 %f2, %f2, %f14;
    mul.f32 %f2, %f2, 0f3E800000; // avg G

    add.f32 %f3, %f3, %f7;
    add.f32 %f3, %f3, %f11;
    add.f32 %f3, %f3, %f15;
    mul.f32 %f3, %f3, 0f3E800000; // avg B

    // U = 128 - 0.10064*R - 0.33857*G + 0.43922*B
    mul.f32 %f17, %f1, 0fBDCE22DF; // -0.10065
    fma.rn.f32 %f17, %f2, 0fBEAD5978, %f17; // -0.33857
    fma.rn.f32 %f17, %f3, 0f3EE0E105, %f17; // +0.43922
    add.f32 %f17, %f17, 0f43000000; // +128.0
    cvt.rni.u32.f32 %r40, %f17;
    min.u32 %r40, %r40, 240;
    max.u32 %r40, %r40, 16;

    // V = 128 + 0.43922*R - 0.39894*G - 0.04027*B
    mul.f32 %f18, %f1, 0f3EE0E105; // +0.43922
    fma.rn.f32 %f18, %f2, 0fBECC425A, %f18; // -0.39894
    fma.rn.f32 %f18, %f3, 0fBD24F26E, %f18; // -0.04027
    add.f32 %f18, %f18, 0f43000000; // +128.0
    cvt.rni.u32.f32 %r41, %f18;
    min.u32 %r41, %r41, 240;
    max.u32 %r41, %r41, 16;

    // uv_offset = (by * w + x)
    mad.lo.s32 %r42, %r10, %r1, %r11;
    cvt.s64.s32 %rd12, %r42;
    add.u64 %rd13, %rd3, %rd12;
    st.global.u8 [%rd13], %r40;
    st.global.u8 [%rd13+1], %r41;

DONE:
    ret;
}
)";

struct CudaApi {
    CUresult (*cuInit)(unsigned int) = nullptr;
    CUresult (*cuDeviceGet)(CUdevice*, int) = nullptr;
    CUresult (*cuCtxCreate_v2)(CUcontext*, unsigned int, CUdevice) = nullptr;
    CUresult (*cuCtxDestroy_v2)(CUcontext) = nullptr;
    CUresult (*cuStreamCreate)(CUstream*, unsigned int) = nullptr;
    CUresult (*cuStreamDestroy_v2)(CUstream) = nullptr;
    CUresult (*cuStreamSynchronize)(CUstream) = nullptr;
    CUresult (*cuModuleLoadData)(CUmodule*, const void*) = nullptr;
    CUresult (*cuModuleUnload)(CUmodule) = nullptr;
    CUresult (*cuModuleGetFunction)(CUfunction*, CUmodule, const char*) = nullptr;
    CUresult (*cuMemAlloc_v2)(CUdeviceptr*, size_t) = nullptr;
    CUresult (*cuMemFree_v2)(CUdeviceptr) = nullptr;
    CUresult (*cuMemAllocHost_v2)(void**, size_t) = nullptr;
    CUresult (*cuMemFreeHost)(void*) = nullptr;
    CUresult (*cuMemcpyDtoHAsync_v2)(void*, CUdeviceptr, size_t, CUstream) = nullptr;
    CUresult (*cuMemcpy2DAsync_v2)(const CUDA_MEMCPY2D_COMPAT*, CUstream) = nullptr;
    CUresult (*cuGraphicsGLRegisterImage)(CUgraphicsResource*, GLuint, GLenum, unsigned int) = nullptr;
    CUresult (*cuGraphicsUnregisterResource)(CUgraphicsResource) = nullptr;
    CUresult (*cuGraphicsMapResources)(unsigned int, CUgraphicsResource*, CUstream) = nullptr;
    CUresult (*cuGraphicsUnmapResources)(unsigned int, CUgraphicsResource*, CUstream) = nullptr;
    CUresult (*cuGraphicsSubResourceGetMappedArray)(CUarray*, CUgraphicsResource, unsigned int, unsigned int) = nullptr;
    CUresult (*cuLaunchKernel)(CUfunction, unsigned int, unsigned int, unsigned int,
                               unsigned int, unsigned int, unsigned int,
                               unsigned int, CUstream, void**, void**) = nullptr;

    bool load(HMODULE dll) {
        auto gp = [&](auto& fn, const char* nm) -> bool {
            fn = reinterpret_cast<std::decay_t<decltype(fn)>>(GetProcAddress(dll, nm));
            return fn != nullptr;
        };
        return gp(cuInit, "cuInit") &&
               gp(cuDeviceGet, "cuDeviceGet") &&
               gp(cuCtxCreate_v2, "cuCtxCreate_v2") &&
               gp(cuCtxDestroy_v2, "cuCtxDestroy_v2") &&
               gp(cuStreamCreate, "cuStreamCreate") &&
               gp(cuStreamDestroy_v2, "cuStreamDestroy_v2") &&
               gp(cuStreamSynchronize, "cuStreamSynchronize") &&
               gp(cuModuleLoadData, "cuModuleLoadData") &&
               gp(cuModuleUnload, "cuModuleUnload") &&
               gp(cuModuleGetFunction, "cuModuleGetFunction") &&
               gp(cuMemAlloc_v2, "cuMemAlloc_v2") &&
               gp(cuMemFree_v2, "cuMemFree_v2") &&
               gp(cuMemAllocHost_v2, "cuMemAllocHost_v2") &&
               gp(cuMemFreeHost, "cuMemFreeHost") &&
               gp(cuMemcpyDtoHAsync_v2, "cuMemcpyDtoHAsync_v2") &&
               gp(cuMemcpy2DAsync_v2, "cuMemcpy2DAsync_v2") &&
               gp(cuGraphicsGLRegisterImage, "cuGraphicsGLRegisterImage") &&
               gp(cuGraphicsUnregisterResource, "cuGraphicsUnregisterResource") &&
               gp(cuGraphicsMapResources, "cuGraphicsMapResources") &&
               gp(cuGraphicsUnmapResources, "cuGraphicsUnmapResources") &&
               gp(cuGraphicsSubResourceGetMappedArray, "cuGraphicsSubResourceGetMappedArray") &&
               gp(cuLaunchKernel, "cuLaunchKernel");
    }
};

CudaApi g_cu;

} // namespace

void rgba_to_nv12_bt709_cpu(const uint8_t* rgba, uint8_t* nv12, int width, int height) {
    uint8_t* dst_y = nv12;
    uint8_t* dst_uv = nv12 + static_cast<size_t>(width) * height;
    for (int y = 0; y < height; y += 2) {
        for (int x = 0; x < width; x += 2) {
            const uint8_t* p00 = rgba + (static_cast<size_t>(y) * width + x) * 4;
            const uint8_t* p01 = p00 + 4;
            const uint8_t* p10 = p00 + width * 4;
            const uint8_t* p11 = p10 + 4;

            auto y_of = [](const uint8_t* p) -> uint8_t {
                int v = static_cast<int>(16.0f + 0.182612f * p[0] + 0.614231f * p[1] + 0.062008f * p[2] + 0.5f);
                return static_cast<uint8_t>(std::clamp(v, 16, 235));
            };
            dst_y[y * width + x] = y_of(p00);
            dst_y[y * width + x + 1] = y_of(p01);
            dst_y[(y + 1) * width + x] = y_of(p10);
            dst_y[(y + 1) * width + x + 1] = y_of(p11);

            float r = 0.25f * (p00[0] + p01[0] + p10[0] + p11[0]);
            float g = 0.25f * (p00[1] + p01[1] + p10[1] + p11[1]);
            float b = 0.25f * (p00[2] + p01[2] + p10[2] + p11[2]);
            int u = static_cast<int>(128.0f - 0.10065f * r - 0.33857f * g + 0.43922f * b + 0.5f);
            int v = static_cast<int>(128.0f + 0.43922f * r - 0.39894f * g - 0.04027f * b + 0.5f);
            size_t uv_off = static_cast<size_t>(y / 2) * width + x;
            dst_uv[uv_off + 0] = static_cast<uint8_t>(std::clamp(u, 16, 240));
            dst_uv[uv_off + 1] = static_cast<uint8_t>(std::clamp(v, 16, 240));
        }
    }
}

CudaNV12Converter::~CudaNV12Converter() {
    shutdown();
}

bool CudaNV12Converter::init(int width, int height, uint32_t gl_rgba_tex, std::string& out_mode_info) {
    shutdown();
    width_ = width;
    height_ = height;
    gl_tex_ = gl_rgba_tex;
    fallback_rgba_.resize(static_cast<size_t>(width) * height * 4);

    HMODULE dll = LoadLibraryA("nvcuda.dll");
    if (!dll || !g_cu.load(dll)) {
        if (dll) FreeLibrary(dll);
        out_mode_info = "CPU-NV12-Fallback (nvcuda.dll unavailable)";
        return true;
    }
    nvcuda_dll_ = dll;

    CUdevice dev = 0;
    if (g_cu.cuInit(0) != CUDA_SUCCESS ||
        g_cu.cuDeviceGet(&dev, 0) != CUDA_SUCCESS ||
        g_cu.cuCtxCreate_v2(&cu_ctx_, 0, dev) != CUDA_SUCCESS) {
        shutdown();
        out_mode_info = "CPU-NV12-Fallback (CUDA context init failed)";
        return true;
    }

    if (g_cu.cuStreamCreate(&cu_stream_, 1) != CUDA_SUCCESS ||
        g_cu.cuModuleLoadData(&cu_module_, kRgbaToNv12Ptx) != CUDA_SUCCESS ||
        g_cu.cuModuleGetFunction(&cu_func_, cu_module_, "rgba_to_nv12_bt709") != CUDA_SUCCESS) {
        shutdown();
        out_mode_info = "CPU-NV12-Fallback (PTX module load failed)";
        return true;
    }

    size_t rgba_bytes = static_cast<size_t>(width_) * height_ * 4;
    size_t nv12_bytes = nv12_byte_size();
    void* p_host = nullptr;
    if (g_cu.cuMemAlloc_v2(&d_rgba_, rgba_bytes) != CUDA_SUCCESS ||
        g_cu.cuMemAlloc_v2(&d_nv12_, nv12_bytes) != CUDA_SUCCESS ||
        g_cu.cuMemAllocHost_v2(&p_host, nv12_bytes) != CUDA_SUCCESS ||
        g_cu.cuGraphicsGLRegisterImage(&cu_gl_res_, gl_tex_, GL_TEXTURE_2D, CU_GRAPHICS_REGISTER_FLAGS_READ_ONLY) != CUDA_SUCCESS) {
        if (p_host) g_cu.cuMemFreeHost(p_host);
        shutdown();
        out_mode_info = "CPU-NV12-Fallback (GL-CUDA interop registration failed)";
        return true;
    }
    pinned_host_ = static_cast<uint8_t*>(p_host);
    cuda_active_ = true;
    out_mode_info = "CUDA-GL-Interop + PTX-BT709-NV12 + Pinned-DMA";
    return true;
}

bool CudaNV12Converter::convert_and_readback(uint8_t* dst_nv12_host) {
    if (!cuda_active_) {
        glReadPixels(0, 0, width_, height_, GL_RGBA, GL_UNSIGNED_BYTE, fallback_rgba_.data());
        rgba_to_nv12_bt709_cpu(fallback_rgba_.data(), dst_nv12_host, width_, height_);
        return true;
    }

    if (g_cu.cuGraphicsMapResources(1, &cu_gl_res_, cu_stream_) != CUDA_SUCCESS) return false;
    CUarray arr = nullptr;
    if (g_cu.cuGraphicsSubResourceGetMappedArray(&arr, cu_gl_res_, 0, 0) != CUDA_SUCCESS) {
        g_cu.cuGraphicsUnmapResources(1, &cu_gl_res_, cu_stream_);
        return false;
    }

    CUDA_MEMCPY2D_COMPAT cp{};
    cp.srcMemoryType = CU_MEMORYTYPE_ARRAY;
    cp.srcArray = arr;
    cp.dstMemoryType = CU_MEMORYTYPE_DEVICE;
    cp.dstDevice = d_rgba_;
    cp.dstPitch = static_cast<size_t>(width_) * 4;
    cp.WidthInBytes = static_cast<size_t>(width_) * 4;
    cp.Height = static_cast<size_t>(height_);
    g_cu.cuMemcpy2DAsync_v2(&cp, cu_stream_);
    g_cu.cuGraphicsUnmapResources(1, &cu_gl_res_, cu_stream_);

    CUdeviceptr d_y = d_nv12_;
    CUdeviceptr d_uv = d_nv12_ + static_cast<uint64_t>(width_) * height_;
    int w = width_;
    int h = height_;
    void* args[5] = {&d_rgba_, &d_y, &d_uv, &w, &h};
    unsigned int gx = static_cast<unsigned int>(((width_ / 2) + 15) / 16);
    unsigned int gy = static_cast<unsigned int>(((height_ / 2) + 15) / 16);
    if (g_cu.cuLaunchKernel(cu_func_, gx, gy, 1, 16, 16, 1, 0, cu_stream_, args, nullptr) != CUDA_SUCCESS) {
        return false;
    }
    if (g_cu.cuMemcpyDtoHAsync_v2(pinned_host_, d_nv12_, nv12_byte_size(), cu_stream_) != CUDA_SUCCESS) {
        return false;
    }
    g_cu.cuStreamSynchronize(cu_stream_);
    std::memcpy(dst_nv12_host, pinned_host_, nv12_byte_size());
    return true;
}

void CudaNV12Converter::shutdown() {
    if (cu_gl_res_) { g_cu.cuGraphicsUnregisterResource(cu_gl_res_); cu_gl_res_ = nullptr; }
    if (pinned_host_) { g_cu.cuMemFreeHost(pinned_host_); pinned_host_ = nullptr; }
    if (d_rgba_) { g_cu.cuMemFree_v2(d_rgba_); d_rgba_ = 0; }
    if (d_nv12_) { g_cu.cuMemFree_v2(d_nv12_); d_nv12_ = 0; }
    if (cu_module_) { g_cu.cuModuleUnload(cu_module_); cu_module_ = nullptr; }
    if (cu_stream_) { g_cu.cuStreamDestroy_v2(cu_stream_); cu_stream_ = nullptr; }
    if (cu_ctx_) { g_cu.cuCtxDestroy_v2(cu_ctx_); cu_ctx_ = nullptr; }
    if (nvcuda_dll_) { FreeLibrary(static_cast<HMODULE>(nvcuda_dll_)); nvcuda_dll_ = nullptr; }
    cuda_active_ = false;
}

} // namespace mc
