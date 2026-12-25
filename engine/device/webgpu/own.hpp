#pragma once

#include <memory>
#include <utility>
#include <webgpu/webgpu_cpp.h>

// A browser frees the card memory of a buffer or texture that nobody holds when it next collects its garbage. That can be
// gigabytes later. So a pipeline destroys what it made. The page keeps the list weakly: it never holds memory back, and
// what the browser collected before is gone from it.
extern "C" {
int engine_gpu_own_open();
void engine_gpu_own_add(int list, const void* thing);
void engine_gpu_own_retire(const void* thing, const void* queue);
void engine_gpu_own_close(int list, const void* queue);
}

namespace engine::webgpu {
// The device of the page, for one pipeline and its passes. Copies share the list of what they made.
class Device : public wgpu::Device {
  public:
    Device() = default;
    explicit Device(wgpu::Device from) : wgpu::Device(std::move(from)), list(std::make_shared<const int>(engine_gpu_own_open())) {}

    [[nodiscard]] wgpu::Buffer CreateBuffer(const wgpu::BufferDescriptor* desc) const { return add(wgpu::Device::CreateBuffer(desc)); }
    [[nodiscard]] wgpu::Texture CreateTexture(const wgpu::TextureDescriptor* desc) const { return add(wgpu::Device::CreateTexture(desc)); }
    // Puts something new in the place of what a running pipeline uses. The new one is made first. So when that throws, the
    // pipeline still has the old one and can draw with it.
    template <class T> void replace(T& held, T next) const {
        retire(held);
        held = std::move(next);
    }
    // For something that nothing recorded later will use. Null does nothing.
    template <class T> void retire(const T& old) const {
        if (old)
            engine_gpu_own_retire(old.Get(), GetQueue().Get());
    }
    // Destroys whatever is left. Nothing of it may be used again.
    void close() {
        if (list)
            engine_gpu_own_close(*list, GetQueue().Get());
        list.reset();
    }

  private:
    template <class T> T add(T made) const {
        if (list)
            engine_gpu_own_add(*list, made.Get());
        return made;
    }
    std::shared_ptr<const int> list;
};
} // namespace engine::webgpu
