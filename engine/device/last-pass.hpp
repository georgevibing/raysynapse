#pragma once

#include <cstdint>

#ifdef _WIN32
struct ID3D12Device;
struct ID3D12CommandQueue;
struct ID3D12GraphicsCommandList;
#else
struct WGPUDeviceImpl;
struct WGPUQueueImpl;
struct WGPURenderPassEncoderImpl;
#endif

namespace engine::gpu {
// Code of the game that draws over the finished picture by itself, such as a panel of Dear ImGui. Give it to
// Effects::lastPass. See docs/own-panels.md.
class LastPass {
  public:
    // Borrowed until draw returns. The picture is the only target, already set, and has no depth.
    struct Frame {
        unsigned width = 0, height = 0; // Of the picture, in pixels.
        std::uint32_t format = 0;       // A DXGI_FORMAT on Windows and a WGPUTextureFormat in a browser.
        // On an HDR display the picture is not in the usual 8 bits. Multiply your colours with `white` there. On
        // Windows they must be linear light then, and in a browser sRGB as always.
        bool hdr = false;
        float white = 1;
#ifdef _WIN32
        ID3D12Device* device = nullptr;
        ID3D12CommandQueue* queue = nullptr;
        ID3D12GraphicsCommandList* list = nullptr;
#else
        WGPUDeviceImpl* device = nullptr; // The same as WGPUDevice and its like.
        WGPUQueueImpl* queue = nullptr;
        WGPURenderPassEncoderImpl* pass = nullptr;
#endif
    };
    static constexpr unsigned framesInFlight = 3; // How many frames the graphics card can still read from.

    virtual ~LastPass() = default;
    virtual void draw(const Frame& frame) = 0;
};
} // namespace engine::gpu
