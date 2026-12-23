#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mc {

// Converts OpenGL RGBA8 texture -> NV12 (BT.709) on RTX 4060 via nvcuda.dll + PTX kernel,
// with 4-slot pinned host memory (cuMemAllocHost) and automatic CPU fallback if unavailable.
class CudaNV12Converter {
public:
    CudaNV12Converter() = default;
    ~CudaNV12Converter();

    CudaNV12Converter(const CudaNV12Converter&) = delete;
    CudaNV12Converter& operator=(const CudaNV12Converter&) = delete;

    bool init(int width, int height, uint32_t gl_rgba_tex, std::string& out_mode_info);
    bool convert_and_readback(uint8_t* dst_nv12_host);
    void shutdown();

    bool is_cuda_active() const { return cuda_active_; }
    size_t nv12_byte_size() const { return static_cast<size_t>(width_) * height_ * 3 / 2; }

private:
    int width_ = 0;
    int height_ = 0;
    uint32_t gl_tex_ = 0;
    bool cuda_active_ = false;

    void* nvcuda_dll_ = nullptr;
    void* cu_ctx_ = nullptr;
    void* cu_stream_ = nullptr;
    void* cu_module_ = nullptr;
    void* cu_func_ = nullptr;
    void* cu_gl_res_ = nullptr;
    uint64_t d_rgba_ = 0;
    uint64_t d_nv12_ = 0;
    uint8_t* pinned_host_ = nullptr;
    std::vector<uint8_t> fallback_rgba_;
};

void rgba_to_nv12_bt709_cpu(const uint8_t* rgba, uint8_t* nv12, int width, int height);

} // namespace mc
