// SPDX-License-Identifier: MIT
#pragma once

#include "graphics.hpp"

namespace engine::gpu::vk {
// A frame packet places the grid header after the local lights on the CPU.
// On the GPU it follows persistent probe and triangle fields instead.
struct DiffuseWork {
    unsigned offset{}, cells{}, rounds{}, grid{}, scratch{}, destination{}, trees{};
    uint64_t fullPrefix{};
    bool wide{}, reuse{}, lampMoved{};
    std::span<const uint32_t> triangles;
    unsigned distantWord{}, scaleWord{}, flagsWord{}, cloudMask{};

    DiffuseWork() = default;
    template <class Packet>
    DiffuseWork(const Packet& frame, uint64_t capacity)
        : offset(frame.diffuseOffset), cells(frame.diffuseCells), rounds(frame.diffuseField),
          grid(frame.diffuseBegin()), scratch(frame.pointsBegin()), destination(frame.diffuseDestination),
          trees(frame.diffuseBegin() - frame.reservation.trees), fullPrefix(capacity), wide(frame.diffuseWide), reuse(frame.diffuseReuse),
          lampMoved(frame.lampMoved), triangles(frame.diffuseUpload), distantWord(frame.distantWord),
          scaleWord(frame.distantWord + frame.distantScale),
          flagsWord(frame.diffuseOffset + frame.bounceFlags), cloudMask(frame.bounceClouds) {}
};

class DiffusePass {
  public:
    DiffusePass(Context&, const Config&, std::span<const Buffer, Context::maxFlights> constants,
                std::string_view airPrefix = {});
    // Raster and shadow profile changes keep the same scene and shared CPU cache.
    void retain(const DiffusePass& previous) noexcept { live = previous.live; }
    // `required` holds the last step of the probes too. See passes::view::Lights::bytes.
    const Buffer& prepare(Context&, const DiffuseWork&, std::span<const uint32_t> words,
                          VkDeviceSize required, VkDescriptorSet scene, const Buffer* cloudShadow = nullptr,
                          const Buffer* skyShares = nullptr, float skyScale = 1.f, unsigned flight = 0);
    // Memory for a longer light list, before the frame counts on it. prepare() then takes it.
    void reserve(Context&, VkDeviceSize bytes);
    // A volume can update a lamp after upload, before the probes sample it.
    void uploadLights(VkCommandBuffer) const;
    void encode(VkCommandBuffer, const DiffuseWork&) const;
    void submitted() noexcept {
        if (next != live) {
            retained[activeSlot] = std::move(live);
            live = std::move(next);
        } else {
            next.reset();
        }
    }
    [[nodiscard]] uint64_t extraBytes() const noexcept {
        uint64_t sum = 0;
        for (unsigned k = 1; k < Context::maxFlights; ++k)
            sum += uploads[k].size;
        return sum;
    }

  private:
    SetLayout bindings;
    Layout layout;
    std::array<Program, 7> kernels;
    std::array<Buffer, Context::maxFlights> uploads;
    Buffer clearSky;
    const Buffer* shares{};
    VkDeviceSize distant{};
    std::shared_ptr<Buffer> live, next, longer;
    std::array<std::shared_ptr<Buffer>, Context::maxFlights> retained;
    std::array<VkBufferCopy, 3> copies{};
    unsigned regions = 0;
    unsigned activeSlot = 0;
    Pool pool;
    std::array<VkDescriptorSet, Context::maxFlights> sets{};
};
} // namespace engine::gpu::vk
