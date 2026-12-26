#pragma once
// The one buffer that every camera program reads the air from: froxels of Quality::fogTile, then the parts of
// Quality::openSky, behind a header that says what is there. Shared by all views and written again for each. Without
// either it stays a header of zeros. See AirTable in fog.hpp and d3d12/air.hpp.

#include "own.hpp"
#include "../fog.hpp"
#include <utility>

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
    // Counts how often the parts moved. While it stays, a part that nobody writes keeps what it holds.
    [[nodiscard]] unsigned moves() const { return moved; }

    // Before the passes that write a view. Returns true when the buffer was replaced, and the scene's bind groups
    // must be made again before they are used.
    bool begin(const wgpu::Queue& queue, const gpu::detail::AirTable& table, bool froxels) {
        const bool on = froxels || table.bits, was = std::exchange(shows, on), replaced = on && volume.GetSize() < table.bytes;
        if (replaced) {
            volume.Destroy();
            volume = make(table.bytes);
        }
        if (on && (replaced || table != last)) {
            last = table;
            ++moved;
        }
        // Also once after the last part went off. The fog then writes the words of its froxels over the first eight.
        if (on || was) {
            const auto header = gpu::detail::airHeader(table);
            queue.WriteBuffer(volume, 0, header.data(), sizeof(header));
        }
        return replaced;
    }

  private:
    [[nodiscard]] wgpu::Buffer make(std::uint64_t size) const {
        const wgpu::BufferDescriptor desc{.label = "Air", .usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopyDst, .size = size};
        return gpu.CreateBuffer(&desc);
    }
    Device gpu;
    wgpu::Buffer volume;
    gpu::detail::AirTable last;
    unsigned moved = 0;
    bool shows = false;
};

} // namespace engine::webgpu
