#pragma once
// The one buffer that every camera program reads the air from: froxels of Quality::fogTile, then the parts of
// Quality::openSky, behind a header that says what is there. Shared by all views and written again for each. Without
// either it stays a header of zeros. See AirTable in fog.hpp and d3d12/air.hpp.

#include "own.hpp"
#include "../fog.hpp"

namespace engine::webgpu {

class AirVolume {
  public:
    void create(const Device& device) {
        gpu = device;
        volume = make(gpu::detail::fogHeaderWords * 4); // WebGPU zeroes new buffers.
    }
    [[nodiscard]] const wgpu::Buffer& buffer() const { return volume; }
    [[nodiscard]] std::uint64_t bytes() const { return volume ? volume.GetSize() : 0; }
    // Whether the view being recorded has anything in it.
    [[nodiscard]] bool lit() const { return shows; }

    // Before the passes that write a view. Returns true when the buffer was replaced, and the scene's bind groups
    // must be made again before they are used.
    bool begin(const wgpu::Queue& queue, const gpu::detail::AirTable& table, bool froxels) {
        const bool on = froxels || table.bits;
        if (!on && shows) { // The header of the last view still says on.
            const std::array<std::uint32_t, 2> off{};
            queue.WriteBuffer(volume, 0, off.data(), sizeof(off));
        }
        shows = on;
        if (!on || volume.GetSize() >= table.bytes)
            return false;
        volume.Destroy();
        volume = make(table.bytes);
        return true;
    }

  private:
    [[nodiscard]] wgpu::Buffer make(std::uint64_t size) const {
        const wgpu::BufferDescriptor desc{.label = "Air", .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst, .size = size};
        return gpu.CreateBuffer(&desc);
    }
    Device gpu;
    wgpu::Buffer volume;
    bool shows = false;
};

} // namespace engine::webgpu
