#include "amd.hpp"
#include "amd-policy.hpp"
#include <map>
#include <stdexcept>
#include <vector>

namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::d3d12::upscale::vendor;
using detail::AmdResult;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
struct Trace {
    std::vector<std::string> events;
    std::vector<bool> resets;
    std::string fail, provider = "3.1.6";
    Reason failure = Reason::evaluationFailed;
    std::uint64_t required = 15, bytes = 0;
};
class Fake final : public detail::AmdCalls {
    Trace& trace;
    logic::Budget budget;
    std::map<std::uintptr_t, std::uint64_t> contexts;
    std::uintptr_t next = 1;
    AmdResult operation(std::string stage) {
        trace.events.push_back(stage);
        return trace.fail == stage ? AmdResult{trace.failure, stage + " injected refusal"} : AmdResult{};
    }
  public:
    explicit Fake(Trace& t, std::uint64_t limit = 1000) : trace(t), budget(Memory{.limit = limit}) {}
    ~Fake() override { trace.events.push_back("unload"); }
    Support support(Size output) override {
        const auto result = operation("query"); Support out; out.available = bool(result); out.reason = result.reason; out.detail = result.detail;
        constexpr std::array ratios{1.f, 1.f, 1.5f, 1.7f, 2.f, 3.f};
        for (std::size_t n = 0; n < out.modes.size(); ++n)
            out.modes[n] = {bool(result), result.reason, unsigned(float(output.width) / ratios[n]), unsigned(float(output.height) / ratios[n]), 100};
        return out;
    }
    AmdResult estimate(const Settings&, Size, std::uint64_t& bytes) override { bytes = 100; return operation("estimate"); }
    AmdResult create(const Settings&, Size, std::uintptr_t& handle) override {
        handle = 0; auto result = operation("create"); if (!result) return result;
        // Record resource and heap allocations separately through the actual
        // admission policy; refuse the second and prove the first is balanced.
        trace.events.push_back("resource");
        if (!budget.reserve(60)) return {Reason::memoryRefused, "resource refused"};
        trace.events.push_back("heap");
        if (!budget.reserve(40)) { budget.release(60); return {Reason::memoryRefused, "heap refused"}; }
        handle = next++; contexts.emplace(handle, 100); trace.bytes = budget.bytes(); return {};
    }
    AmdResult provider(std::uintptr_t, detail::AmdProvider& provider) override {
        auto result = operation("provider"); provider = {1, trace.provider}; return result;
    }
    AmdResult requirements(std::uintptr_t, std::uint64_t& required) override {
        required = trace.required; return operation("requirements");
    }
    AmdResult dispatch(std::uintptr_t handle, ID3D12GraphicsCommandList&, const Frame&, bool reset) override {
        check(contexts.contains(handle), "dispatch used destroyed AMD context");
        trace.resets.push_back(reset); return operation("dispatch");
    }
    AmdResult destroy(std::uintptr_t handle) override {
        auto result = operation("destroy"); if (!result) return result;
        check(contexts.contains(handle), "AMD destroyed an unknown context");
        budget.release(contexts.at(handle)); contexts.erase(handle); trace.bytes = budget.bytes(); return {};
    }
    AmdResult finish() override {
        auto result = operation("finish"); if (!result) return result;
        while (!contexts.empty()) { result = destroy(contexts.begin()->first); if (!result) return result; }
        return {};
    }
    std::uint64_t bytes() const override { return budget.bytes(); }
};
Frame frame(Size size, std::uint64_t serial) {
    Frame result; result.render = size; result.presentedFrame = serial;
    result.images.color = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x1000});
    result.images.depth = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x2000});
    result.images.motion = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x3000});
    result.images.exposure = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x4000});
    result.images.output = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x5000});
    return result;
}
auto& commandList() {
    // Recording fake does not dereference this opaque native argument.
    return *reinterpret_cast<ID3D12GraphicsCommandList*>(std::uintptr_t{0x6000});
}
void providerVersions() {
    check(detail::amdProvider("3.1.6") == UpscaleActive::fsr31Runtime, "AMD 3.1 provider classification");
    check(detail::amdProvider("FSR 3.1.6") == UpscaleActive::fsr31Runtime, "AMD display prefix");
    check(detail::amdProvider("4.1.2 (Driver)") == UpscaleActive::fsr4, "AMD 4 driver provider classification");
    for (auto v : {"3.0.6", "3.2.0", "5.0.0", "4", "4.1", "4.1.2.3", "04.1.2", "4.1.2 / 3.1.6", "unknown"})
        check(detail::amdProvider(v) == UpscaleActive::off, "Unknown AMD provider was accepted");
}
void lifecycle() {
    Trace trace;
    auto adapter = detail::makeAmdTestAdapter(std::make_unique<Fake>(trace));
    const Settings settings{{960, 540}, Mode::quality};
    check(adapter->query(settings.output).available && adapter->bytes() == 0, "AMD support query allocated history");
    check(trace.events == std::vector<std::string>{"query"}, "AMD support query created/evaluated a context");
    trace.events.clear();
    check(adapter->prepare(1, settings), "AMD view preparation");
    check(trace.events == std::vector<std::string>{"query", "estimate", "create", "resource", "heap", "provider", "requirements"}, "AMD descriptor lifecycle ordering");
    check(adapter->selected(1).provider == UpscaleActive::fsr31Runtime, "Actual AMD view provider missing");
    const auto count = trace.events.size();
    check(adapter->prepare(1, settings) && trace.events.size() == count, "Identical AMD settings recreated context");
    trace.provider = "4.1.2 (Driver)";
    check(adapter->prepare(2, settings), "Second AMD view preparation");
    check(adapter->selected(1).provider == UpscaleActive::fsr31Runtime && adapter->selected(2).provider == UpscaleActive::fsr4,
          "AMD per-view providers were conflated");
    auto input = frame({640, 360}, 1);
    check(adapter->encode(1, commandList(), input), "AMD first encode");
    check(!adapter->encode(1, commandList(), input), "AMD duplicate pending encode accepted");
    adapter->submitted(1); input.presentedFrame = 2;
    check(adapter->encode(1, commandList(), input), "AMD second encode"); adapter->discarded(1);
    input.presentedFrame = 3; check(adapter->encode(1, commandList(), input), "AMD encode after discard"); adapter->submitted(1);
    input.presentedFrame = 5; check(adapter->encode(1, commandList(), input), "AMD skipped-view encode"); adapter->submitted(1);
    check(trace.resets == std::vector<bool>{true, false, true, true}, "AMD submitted/discarded/skipped reset semantics");
    adapter->reset(1); input.presentedFrame = 6;
    check(adapter->encode(1, commandList(), input), "AMD explicit reset encode"); adapter->submitted(1);
    check(trace.resets.back(), "AMD explicit reset was lost");
    adapter->shutdown();
    check(adapter->bytes() == 0 && adapter->reason() == Reason::notPrepared, "AMD explicit shutdown state");
    check(trace.events[trace.events.size() - 3] == "destroy" && trace.events[trace.events.size() - 2] == "finish" && trace.events.back() == "unload", "AMD unload precedes context destruction");
}
void refusals() {
    const Settings settings{{960, 540}, Mode::quality};
    for (const auto* failure : {"query", "estimate", "create", "provider", "requirements"}) {
        Trace trace; auto adapter = detail::makeAmdTestAdapter(std::make_unique<Fake>(trace));
        check(adapter->prepare(1, settings), "AMD baseline prepare for refusal");
        trace.fail = failure;
        check(!adapter->prepare(1, {{1280, 720}, Mode::balanced}), "AMD ignored preparation refusal");
        check(adapter->selected(1).settings == settings && adapter->bytes() == 100, "AMD refusal replaced/freed previous context");
        trace.fail.clear(); adapter->shutdown(); check(trace.bytes == 0, "AMD refusal leaked allocation");
    }
    for (const auto limit : {0ULL, 59ULL, 60ULL, 99ULL}) {
        Trace trace; auto adapter = detail::makeAmdTestAdapter(std::make_unique<Fake>(trace, limit));
        check(!adapter->prepare(1, settings) && adapter->reason() == Reason::memoryRefused && adapter->bytes() == 0,
              "AMD resource/heap refusal did not roll back");
    }
    Trace trace; auto adapter = detail::makeAmdTestAdapter(std::make_unique<Fake>(trace));
    trace.provider = "5.0.0";
    check(!adapter->prepare(1, settings) && adapter->reason() == Reason::providerUnknown && adapter->bytes() == 0, "Unknown AMD provider stayed live");
    trace.provider = "3.1.6"; trace.required = 1ULL << 10;
    check(!adapter->prepare(1, settings) && adapter->reason() == Reason::providerUnknown && adapter->bytes() == 0, "Unknown AMD resource requirement accepted");
    trace.required = 63; check(adapter->prepare(1, settings), "Required mask provider prepare");
    auto input = frame({640, 360}, 1);
    check(!adapter->encode(1, commandList(), input), "AMD omitted a required mask");
    input.images.reactive = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x7000});
    input.images.composition = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x8000});
    trace.fail = "dispatch"; trace.failure = Reason::memoryRefused;
    check(!adapter->encode(1, commandList(), input) && adapter->reason() == Reason::memoryRefused, "AMD dispatch memory refusal lost");
    const auto count = trace.events.size(); trace.fail.clear(); input.presentedFrame = 2;
    check(!adapter->encode(1, commandList(), input) && trace.events.size() == count && adapter->bytes() == 100,
          "AMD retried a failed provider or freed live context");
    adapter->submitted(999); adapter->discarded(999); adapter->reset(1); adapter->release(1);
    check(adapter->reason() == Reason::memoryRefused && !adapter->query(settings.output).available &&
          adapter->reason() == Reason::memoryRefused, "AMD cleanup erased fatal dispatch refusal");
    adapter->shutdown(); check(trace.bytes == 0, "AMD failed provider teardown");
}
void invalidAndRecovery() {
    Trace trace; auto adapter = detail::makeAmdTestAdapter(std::make_unique<Fake>(trace));
    const Settings settings{{960, 540}, Mode::quality};
    check(!adapter->prepare(0, settings) && !adapter->prepare(1, {{0, 540}, Mode::quality}) &&
          !adapter->prepare(1, {{960, 540}, static_cast<Mode>(99)}) && trace.events.empty(), "Invalid AMD settings reached vendor");
    check(adapter->prepare(1, settings), "AMD valid settings did not recover");
    auto input = frame({639, 360}, 1); const auto count = trace.events.size();
    check(!adapter->encode(1, commandList(), input) && trace.events.size() == count, "Wrong render size reached AMD");
    input.render = {640, 360}; input.preExposure = 0;
    check(!adapter->encode(1, commandList(), input), "Invalid AMD exposure accepted");
    input.preExposure = 4; input.images.output = input.images.color;
    check(!adapter->encode(1, commandList(), input), "AMD output alias accepted");
    input.images.output = reinterpret_cast<ID3D12Resource*>(std::uintptr_t{0x5000});
    check(adapter->encode(1, commandList(), input), "AMD frame did not recover");
    adapter->release(1); check(adapter->bytes() == 100, "AMD released pending command resources");
    adapter->submitted(1); trace.fail = "destroy";
    adapter->shutdown();
    check(adapter->reason() == Reason::evaluationFailed && adapter->bytes() == 100 && trace.events.back() == "destroy", "AMD destroy refusal freed resources or unloaded DLL");
    trace.fail.clear(); adapter->shutdown();
    check(adapter->bytes() == 0 && trace.events.back() == "unload", "AMD explicit shutdown retry did not recover");
}
}
void amdTests() { providerVersions(); lifecycle(); refusals(); invalidAndRecovery(); }
