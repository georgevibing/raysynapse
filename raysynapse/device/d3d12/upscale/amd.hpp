#pragma once
#include "vendor.hpp"
#include <memory>

namespace raysynapse::gpu::d3d12::upscale::vendor {
namespace detail {
class AmdCalls;
std::unique_ptr<Adapter> makeAmdTestAdapter(std::unique_ptr<AmdCalls>);
}
struct AmdConfig {
    ID3D12Device* device = nullptr; // Borrowed until shutdown; native adapter also retains a reference.
    Runtime runtime;              // Exact game-owned loader/upscaler lock; empty loads nothing.
    Memory memory{};
};

// One device/runtime, independent context per caller view generation. Prepare
// retains all creation descriptors until that context's destruction. All calls
// are serialized; shutdown/destruction requires the host's GPU to be idle.
class Amd final : public Adapter {
  public:
    explicit Amd(const AmdConfig&);
    ~Amd() override;
    Amd(const Amd&) = delete;
    Amd& operator=(const Amd&) = delete;
    [[nodiscard]] static bool compiled();
    [[nodiscard]] Support query(Size) override;
    [[nodiscard]] Selection selected(View) const override;
    [[nodiscard]] bool prepare(View, const Settings&) override;
    [[nodiscard]] bool encode(View, ID3D12GraphicsCommandList&, const Frame&) override;
    void submitted(View) override;
    void discarded(View) override;
    void reset(View) override;
    void release(View) override;
    [[nodiscard]] std::uint64_t bytes() const override;
    [[nodiscard]] Reason reason() const override;
    [[nodiscard]] std::string_view detail() const override;
    void shutdown() override;
  private:
    explicit Amd(std::unique_ptr<detail::AmdCalls>);
    friend std::unique_ptr<Adapter> detail::makeAmdTestAdapter(std::unique_ptr<detail::AmdCalls>);
    struct Impl;
    std::unique_ptr<Impl> impl;
};
} // namespace raysynapse::gpu::d3d12::upscale::vendor
