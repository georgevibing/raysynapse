// SPDX-License-Identifier: MIT
#pragma once
#include "../../../raysynapse/device/rhi/flight.hpp"
#include "triangle.hpp"
#include <memory>
#include <span>
#include <string_view>

// The triangle through the interface that the effects of the renderer use, without a scene or a window. A program finds the
// corners in buffers, a second one packs the picture for its return, and one picture at a time is on its way.
namespace hardware {
enum class Fault { none, partialCreation, lostSignal, afterUpload };

class Offscreen {
  public:
    explicit Offscreen(Fault fault = Fault::none);
    ~Offscreen();
    Offscreen(const Offscreen&) = delete;
    Offscreen& operator=(const Offscreen&) = delete;

    [[nodiscard]] std::string_view name() const;
    [[nodiscard]] raysynapse::gpu::rhi::Limits limits() const;

    // Of these four a refusal reaches no native object.
    [[nodiscard]] raysynapse::gpu::rhi::Image target(raysynapse::gpu::rhi::Extent size);
    [[nodiscard]] raysynapse::gpu::rhi::Buffer output(raysynapse::gpu::rhi::Extent size); // Where a picture of this size returns, as tight rows.
    [[nodiscard]] raysynapse::gpu::rhi::Buffer corners(std::span<const std::byte> bytes, unsigned stride = sizeof(Vertex));
    [[nodiscard]] raysynapse::gpu::rhi::Buffer order(std::span<const std::uint16_t> numbers);
    // Work on its way keeps what it uses.
    void release(raysynapse::gpu::rhi::Image image);
    void release(raysynapse::gpu::rhi::Buffer buffer);

    struct Frame {
        raysynapse::gpu::rhi::Image target;
        raysynapse::gpu::rhi::Buffer output, corners, order;
        bool draw = true; // Otherwise only the background.
    };
    // Checks every handle before it touches the device. An error after that keeps the frame until this goes away.
    [[nodiscard]] raysynapse::gpu::rhi::Ticket submit(const Frame& frame);
    // Whether the picture is there. Until then the destination stays as it is.
    [[nodiscard]] bool poll(raysynapse::gpu::rhi::Ticket ticket, std::span<std::byte> to);
    [[nodiscard]] raysynapse::gpu::rhi::QueueState state() const;
    void abandon(); // Only what was never submitted.

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace hardware
