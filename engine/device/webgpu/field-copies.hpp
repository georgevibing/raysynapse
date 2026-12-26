#pragma once

#include "own.hpp"
#include "../pipeline.hpp"
#include <webgpu/webgpu_cpp.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <stdexcept>

namespace engine::webgpu {
class FieldCopies {
    static constexpr uint64_t trailer = 8;
    enum class Result { pending, ready, failed };

  public:
    struct Slot {
        wgpu::Buffer staging;
        std::shared_ptr<std::atomic<Result>> status;
        gpu::FieldCopy ticket{};

        void encode(const Device& device, const wgpu::CommandEncoder& encoder,
                    const wgpu::Buffer& source, gpu::FieldCopy request) {
            if (!staging) {
                constexpr auto maxBytes = uint64_t(gpu::FieldCopy::maxRecords) * sizeof(glm::vec4);
                const wgpu::BufferDescriptor desc{.label = "Readback", .usage =
                                                      wgpu::BufferUsage::MapRead | wgpu::BufferUsage::CopyDst,
                                                  .size = std::min(maxBytes, source.GetSize()) + trailer};
                staging = device.CreateBuffer(&desc);
                if (!staging)
                    throw std::runtime_error("Cannot allocate WebGPU field readback");
            }
            if (!status)
                status = std::make_shared<std::atomic<Result>>(Result::pending);
            // A successful map alone does not prove that the command buffer
            // ran. Poison a trailer independently of this encoder. Only a
            // successful submission can clear it alongside the payload copy.
            const auto bytes = request.count * sizeof(glm::vec4);
            constexpr uint32_t pending = 1;
            device.GetQueue().WriteBuffer(staging, bytes, &pending, sizeof(pending));
            encoder.CopyBufferToBuffer(source, request.first * sizeof(glm::vec4), staging, 0, bytes);
            encoder.ClearBuffer(staging, bytes, sizeof(pending));
        }

        // A map can complete after the player or its pipeline is destroyed.
        // Only this independent status word survives in the callback.
        void submitted(gpu::FieldCopy request) {
            ticket = request;
            status->store(Result::pending);
            staging.MapAsync(wgpu::MapMode::Read, 0, request.count * sizeof(glm::vec4) + trailer,
                             wgpu::CallbackMode::AllowSpontaneous,
                             [result = status](wgpu::MapAsyncStatus mapped, wgpu::StringView) {
                                 result->store(mapped == wgpu::MapAsyncStatus::Success ? Result::ready
                                                                                       : Result::failed);
                             });
        }
    };

    // Admission precedes surface acquisition and all queue writes. Only
    // submitted() publishes a ticket, so a dropped frame consumes no slot.
    Slot* available(uint64_t tag) {
        if (!tag)
            return nullptr;
        Slot* free = nullptr;
        for (auto& slot : slots) {
            if (slot.ticket.tag == tag)
                throw std::invalid_argument("Field copy tag already in use");
            if (!slot.ticket.tag && !free)
                free = &slot;
        }
        if (!free)
            throw std::invalid_argument("Poll a field copy before requesting another");
        return free;
    }

    bool poll(uint64_t tag, std::span<glm::vec4> destination) {
        for (auto& slot : slots) {
            if (!tag || slot.ticket.tag != tag)
                continue;
            if (destination.size() != slot.ticket.count)
                throw std::invalid_argument("Wrong field copy destination size");
            const auto result = slot.status->load();
            if (result == Result::pending)
                return false;
            slot.ticket = {};
            if (result == Result::failed) {
                slot.staging = nullptr;
                throw std::runtime_error("WebGPU field mapping failed");
            }
            uint32_t marker = 1;
            if (slot.staging.ReadMappedRange(destination.size_bytes(), &marker, sizeof(marker)) !=
                    wgpu::Status::Success ||
                marker) {
                slot.staging.Unmap();
                slot.staging = nullptr;
                throw std::runtime_error("WebGPU field copy did not complete");
            }
            const auto copied = slot.staging.ReadMappedRange(0, destination.data(), destination.size_bytes());
            slot.staging.Unmap();
            if (copied != wgpu::Status::Success) {
                slot.staging = nullptr;
                throw std::runtime_error("Cannot read WebGPU field mapping");
            }
            return true;
        }
        throw std::invalid_argument("Unknown field copy tag");
    }

  private:
    std::array<Slot, gpu::FieldCopy::slots> slots;
};
} // namespace engine::webgpu
