#pragma once
#include "vendor.hpp"
#include <memory>

struct IDXGISwapChain3;
namespace raysynapse::gpu { struct VendorUpscaling; }
namespace raysynapse::gpu::d3d12::upscale::vendor {

#ifdef RAYSYNAPSE_UPSCALE_TESTING
// Only diagnostic builds export this seam; no game Config can select it.
enum class TestEvent { beforeGraphics, deviceReady, chainAttached, presented, shutdown, destroyed };
struct TestFactory {
    void* user = nullptr;
    std::unique_ptr<Adapter> (*create)(void*, bool nvidia) = nullptr;
    bool (*bind)(void*, Adapter&, ID3D12Device&) = nullptr;
    bool (*attach)(void*, Adapter&, IDXGISwapChain3*&) = nullptr;
    void (*event)(void*, TestEvent) = nullptr;
};
// Borrowed factory user data outlives every Context created with it. Render-thread local.
void installTestFactory(const TestFactory* factory);
#endif

// One device/presentation owner. Construct before graphics initialization and
// stop while native objects still exist. Its lifetime extends past all proxies.
class TransportOwner {
  public:
    static void validate(const gpu::VendorUpscaling& config);
    TransportOwner(const gpu::VendorUpscaling& config, bool knownGraphicsStarted);
    ~TransportOwner();
    TransportOwner(const TransportOwner&) = delete;
    TransportOwner& operator=(const TransportOwner&) = delete;
    void bind(ID3D12Device& device);
    void attach(IDXGISwapChain3*& chain);
    [[nodiscard]] Adapter* dlss() const;
    [[nodiscard]] Adapter* amd() const;
    // Query only on startup/size edits. Failure overrides are sticky for this device.
    [[nodiscard]] const Support& query(bool nvidia, Size output);
    [[nodiscard]] const Support* refusal(bool nvidia) const;
    void refused(bool nvidia, Reason reason, std::string_view detail);
    [[nodiscard]] std::uint64_t presentedFrame() const;
    [[nodiscard]] bool canAcquireDlssToken(bool willPresent) const;
    void markFrameUsed(bool nvidia = false);
    void advanceFrame();
    void presented();
    [[nodiscard]] std::uint64_t bytes(bool nvidia) const;
    [[nodiscard]] bool requested(bool nvidia) const;
    // Shared actual allocation admission for both providers. May be lowered
    // below already live bytes; releases proceed and new allocations refuse.
    void memoryLimit(std::uint64_t bytes);
    // Further constrain an existing aggregate allowance while preparing a view.
    void constrainMemoryLimit(std::uint64_t bytes);
    void stop() noexcept;
  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace raysynapse::gpu::d3d12::upscale::vendor
