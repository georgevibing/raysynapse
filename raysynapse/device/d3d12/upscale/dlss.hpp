#pragma once
#include "vendor.hpp"
#include <memory>

struct IDXGISwapChain3;

namespace raysynapse::gpu::d3d12::upscale::vendor {
struct DlssConfig {
    Runtime runtime;
    std::string projectId, engineVersion;
    std::uint32_t applicationId = 0; // Zero means use the supplied project UUID.
    Memory memory{};
};

// Owns the existing Streamline Session, never a second integration. Construct
// before any DXGI/D3D call. bind one device, attach its one flip-chain before its
// first Present; both calls borrow their arguments. attach replaces the owned
// chain reference with its proxy. Caller retains window, loop and submissions.
class Dlss final : public Adapter {
  public:
    explicit Dlss(const DlssConfig& config);
    ~Dlss() override;
    Dlss(const Dlss&) = delete;
    Dlss& operator=(const Dlss&) = delete;
    [[nodiscard]] bool bind(ID3D12Device& device);
    [[nodiscard]] bool attach(IDXGISwapChain3*& chain);
    [[nodiscard]] Support query(Size output) override;
    [[nodiscard]] bool prepare(View view, const Settings& settings) override;
    [[nodiscard]] bool encode(View view, ID3D12GraphicsCommandList& list, const Frame& frame) override;
    void submitted(View view) override;
    void discarded(View view) override;
    void reset(View view) override;
    void release(View view) override;
    [[nodiscard]] Selection selected(View view) const override;
    [[nodiscard]] std::uint64_t bytes() const override;
    [[nodiscard]] Reason reason() const override;
    [[nodiscard]] std::string_view detail() const override;
    void shutdown() override;
  private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace raysynapse::gpu::d3d12::upscale::vendor
