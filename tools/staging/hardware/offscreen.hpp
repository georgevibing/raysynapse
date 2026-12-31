// SPDX-License-Identifier: MIT
#pragma once
#include "../../../engine/device/rhi/flight.hpp"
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
    [[nodiscard]] engine::gpu::rhi::Limits limits() const;

    // Of these four a refusal reaches no native object.
    [[nodiscard]] engine::gpu::rhi::Image target(engine::gpu::rhi::Extent size);
    [[nodiscard]] engine::gpu::rhi::Buffer output(engine::gpu::rhi::Extent size); // Where a picture of this size returns, as tight rows.
    [[nodiscard]] engine::gpu::rhi::Buffer corners(std::span<const std::byte> bytes, unsigned stride = sizeof(Vertex));
    [[nodiscard]] engine::gpu::rhi::Buffer order(std::span<const std::uint16_t> numbers);
    // Work on its way keeps what it uses.
    void release(engine::gpu::rhi::Image image);
    void release(engine::gpu::rhi::Buffer buffer);

    struct Frame {
        engine::gpu::rhi::Image target;
        engine::gpu::rhi::Buffer output, corners, order;
        bool draw = true; // Otherwise only the background.
    };
    // Checks every handle before it touches the device. An error after that keeps the frame until this goes away.
    [[nodiscard]] engine::gpu::rhi::Ticket submit(const Frame& frame);
    // Whether the picture is there. Until then the destination stays as it is.
    [[nodiscard]] bool poll(engine::gpu::rhi::Ticket ticket, std::span<std::byte> to);
    [[nodiscard]] engine::gpu::rhi::QueueState state() const;
    void abandon(); // Only what was never submitted.

  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace hardware
