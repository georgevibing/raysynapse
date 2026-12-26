#pragma once
// What the compute passes of a frame share: layouts with one group, programs that can compile in the background
// and small results that come back a few frames later.

#include "own.hpp"
#include <webgpu/webgpu_cpp.h>

#include <cstring>
#include <functional>
#include <initializer_list>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace engine::webgpu {

struct ComputeKind {
    wgpu::BindGroupLayout layout;
    wgpu::PipelineLayout pipeline;
};

class ComputePrograms {
  public:
    using Load = std::function<wgpu::ShaderModule(const char*)>;
    // With `later` the browser compiles in the background. Use no program before arrived().
    void begin(const Device& device, bool later) {
        gpu = device;
        coming = later ? std::make_shared<Coming>() : nullptr;
        places.clear();
        draws.clear();
    }
    [[nodiscard]] ComputeKind kind(std::initializer_list<wgpu::BindGroupLayoutEntry> entries) const {
        ComputeKind made;
        const wgpu::BindGroupLayoutDescriptor shape{.entryCount = entries.size(), .entries = entries.begin()};
        made.layout = gpu.CreateBindGroupLayout(&shape);
        const wgpu::PipelineLayoutDescriptor desc{.bindGroupLayoutCount = 1, .bindGroupLayouts = &made.layout};
        made.pipeline = gpu.CreatePipelineLayout(&desc);
        return made;
    }
    [[nodiscard]] wgpu::BindGroup group(const ComputeKind& of, std::initializer_list<wgpu::BindGroupEntry> entries) const {
        const wgpu::BindGroupDescriptor desc{.layout = of.layout, .entryCount = entries.size(), .entries = entries.begin()};
        return gpu.CreateBindGroup(&desc);
    }
    // `to` must stay where it is until arrived().
    void add(wgpu::ComputePipeline& to, const char* label, const wgpu::ShaderModule& code, const ComputeKind& of, const char* entry) {
        const wgpu::ComputePipelineDescriptor desc{.label = label, .layout = of.pipeline, .compute = {.module = code, .entryPoint = entry}};
        if (!coming) {
            to = gpu.CreateComputePipeline(&desc);
            return;
        }
        places.push_back(&to);
        coming->programs.emplace_back();
        gpu.CreateComputePipelineAsync(&desc, wgpu::CallbackMode::AllowSpontaneous,
                                       [coming = coming, at = places.size() - 1, name = std::string(label)](wgpu::CreatePipelineAsyncStatus, wgpu::ComputePipeline made,
                                                                                                            wgpu::StringView why) {
                                           coming->programs[at] = std::move(made);
                                           if (!coming->programs[at] && coming->fault.empty())
                                               coming->fault = name + ": " + std::string(std::string_view(why));
                                       });
    }
    // The same for a program that draws.
    void add(wgpu::RenderPipeline& to, const wgpu::RenderPipelineDescriptor& desc) {
        if (!coming) {
            to = gpu.CreateRenderPipeline(&desc);
            return;
        }
        draws.push_back(&to);
        coming->draws.emplace_back();
        gpu.CreateRenderPipelineAsync(&desc, wgpu::CallbackMode::AllowSpontaneous,
                                      [coming = coming, at = draws.size() - 1, name = std::string(std::string_view(desc.label))](
                                          wgpu::CreatePipelineAsyncStatus, wgpu::RenderPipeline made, wgpu::StringView why) {
                                          coming->draws[at] = std::move(made);
                                          if (!coming->draws[at] && coming->fault.empty())
                                              coming->fault = name + ": " + std::string(std::string_view(why));
                                      });
    }
    // Why one of them will never come. Empty while there is hope.
    [[nodiscard]] std::string fault() const { return coming ? coming->fault : std::string(); }
    [[nodiscard]] bool arrived() {
        if (!coming)
            return true;
        for (const auto& program : coming->programs)
            if (!program)
                return false;
        for (const auto& draw : coming->draws)
            if (!draw)
                return false;
        for (std::size_t i = 0; i < places.size(); ++i)
            *places[i] = std::move(coming->programs[i]);
        for (std::size_t i = 0; i < draws.size(); ++i)
            *draws[i] = std::move(coming->draws[i]);
        coming = nullptr;
        return true;
    }

  private:
    // Programs that the browser still compiles, and where they go. It outlives this while one is on its way.
    struct Coming {
        std::vector<wgpu::ComputePipeline> programs;
        std::vector<wgpu::RenderPipeline> draws;
        std::string fault;
    };
    Device gpu;
    std::shared_ptr<Coming> coming;
    std::vector<wgpu::ComputePipeline*> places;
    std::vector<wgpu::RenderPipeline*> draws;
};

// Copy a T to room() in the encoder of a frame and call submitted() after its submission. Tag says what it was.
// `more` bytes of numbers may follow the T. Ask for the same in every call of a frame.
template <class T, class Tag>
class Readback {
  public:
    struct Reading {
        Tag tag;
        T value;
        std::vector<unsigned> more;
    };
    void create(const Device& device) {
        gpu = device;
        inbox = std::make_shared<Inbox>();
    }
    // What came back since the last call, oldest first.
    [[nodiscard]] std::vector<Reading> take() { return std::exchange(inbox->readings, {}); }
    // The buffer of this frame. When the page is behind there is none, and the frame goes without.
    [[nodiscard]] wgpu::Buffer room(std::uint64_t more = 0) {
        if (pending)
            return pending;
        if (inbox->idle.empty()) {
            if (inbox->made == 6)
                return {};
            inbox->idle.emplace_back();
            ++inbox->made;
        }
        pending = inbox->idle.back();
        inbox->idle.pop_back();
        if (!pending || pending.GetSize() < sizeof(T) + more) {
            const wgpu::BufferDescriptor desc{.label = "Readback", .usage = wgpu::BufferUsage::CopyDst | wgpu::BufferUsage::MapRead, .size = sizeof(T) + more};
            gpu.replace(pending, gpu.CreateBuffer(&desc));
        }
        return pending;
    }
    void submitted(const Tag& tag, std::uint64_t more = 0) {
        const auto buffer = std::exchange(pending, {});
        if (!buffer)
            return;
        buffer.MapAsync(wgpu::MapMode::Read, 0, sizeof(T) + more, wgpu::CallbackMode::AllowSpontaneous,
                        [box = inbox, buffer, tag, more](wgpu::MapAsyncStatus status, wgpu::StringView) {
                            if (status == wgpu::MapAsyncStatus::Success) {
                                Reading reading{tag, {}, {}};
                                const auto* from = static_cast<const std::byte*>(buffer.GetConstMappedRange(0, sizeof(T) + more));
                                std::memcpy(&reading.value, from, sizeof(T));
                                reading.more.resize(more / 4);
                                if (more)
                                    std::memcpy(reading.more.data(), from + sizeof(T), more);
                                box->readings.push_back(std::move(reading));
                            }
                            if (buffer.GetMapState() == wgpu::BufferMapState::Mapped)
                                buffer.Unmap();
                            box->idle.push_back(buffer);
                        });
    }

  private:
    struct Inbox { // Outlives this while a map is on its way.
        std::vector<Reading> readings;
        std::vector<wgpu::Buffer> idle;
        unsigned made = 0;
    };
    Device gpu;
    std::shared_ptr<Inbox> inbox;
    wgpu::Buffer pending;
};

} // namespace engine::webgpu
