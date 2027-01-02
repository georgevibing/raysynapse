#pragma once

#include "program-queue.hpp"
#include <memory>
#include <utility>
#include <webgpu/webgpu_cpp.h>

// A browser frees the memory of an unreferenced buffer or texture only at its next garbage collection, which can be
// gigabytes later. Therefore a pipeline destroys its resources explicitly. The page tracks them with weak references,
// so the list does not keep memory alive.
extern "C" {
int raysynapse_gpu_own_open();
void raysynapse_gpu_own_add(int list, const void* thing);
void raysynapse_gpu_own_retire(const void* thing, const void* queue);
void raysynapse_gpu_own_close(int list, const void* queue);
}

namespace raysynapse::webgpu {
// The device of the page, for one pipeline and its passes. Copies share the list of created resources.
class Device : public wgpu::Device {
  public:
    unsigned anisotropy = 16; // Of every sampler with rhi::Filter::anisotropic. The browser lowers it to what the GPU allows.

    Device() = default;
    explicit Device(wgpu::Device from) : wgpu::Device(std::move(from)), list(std::make_shared<Owner>(raysynapse_gpu_own_open())) {}

    // Copies of a renderer device share the optional compiler queue. The absent
    // path queues nothing and retains its existing scheduling.
    [[nodiscard]] std::shared_ptr<ProgramQueue> programQueue() const {
        return list ? std::shared_ptr<ProgramQueue>(list, &list->programs) : nullptr;
    }

    [[nodiscard]] wgpu::Buffer CreateBuffer(const wgpu::BufferDescriptor* desc) const { return add(wgpu::Device::CreateBuffer(desc)); }
    [[nodiscard]] wgpu::Texture CreateTexture(const wgpu::TextureDescriptor* desc) const { return add(wgpu::Device::CreateTexture(desc)); }
    // Replaces a resource of a running pipeline. The new one is created first, so when that throws the pipeline keeps
    // the old one and can still draw.
    template <class T> void replace(T& held, T next) const {
        retire(held);
        held = std::move(next);
    }
    // Destroys a resource that no later command uses. Null is ignored.
    template <class T> void retire(const T& old) const {
        if (old)
            raysynapse_gpu_own_retire(old.Get(), GetQueue().Get());
    }
    // Destroys all remaining resources. None of them may be used afterwards.
    void close() {
        if (list) {
            list->programs.cancel();
            raysynapse_gpu_own_close(list->id, GetQueue().Get());
        }
        list.reset();
    }

  private:
    template <class T> T add(T made) const {
        if (list)
            raysynapse_gpu_own_add(list->id, made.Get());
        return made;
    }
    struct Owner {
        int id;
        ProgramQueue programs;
        explicit Owner(int value) : id(value) {}
    };
    std::shared_ptr<Owner> list;
};
} // namespace raysynapse::webgpu
