#pragma once
#include "vendor-state.hpp"

namespace raysynapse::gpu::d3d12::upscale::vendor::dlssPolicy {
struct Coordinates {
    std::array<float, 2> jitterOffset{}, motionScale{};
    bool depthInverted = false;
};
// NormalizedImages takes pixel sample displacement, opposite the projected
// image displacement. Canonical current-to-previous UV motion already has the
// normalization requested by sl::Constants::mvecScale. depthInverted means that
// a nearer point has greater device depth (sl_consts.h:202-204,228-229).
inline Coordinates coordinates(Size render, const std::array<double, 2>& projectedJitter, Depth depth) {
    return {{float(-projectedJitter[0] * double(render.width)), float(-projectedJitter[1] * double(render.height))},
            {1.f, 1.f}, depth == Depth::reversed};
}
// With stable UV motion, Streamline needs the shift of the projected image
// in render pixels. A sample to the right moves an edge to the left.
inline std::array<float, 2> streamlineJitter(std::array<float, 2> pixelSample) {
    return {-pixelSample[0], -pixelSample[1]};
}
inline bool unchanged(const logic::ViewState* view, const Settings& settings) {
    return view && view->key && !view->pending && view->settings == settings;
}

inline bool fitsRectangle(std::uint64_t imageWidth, std::uint32_t imageHeight,
                          std::uint32_t x, std::uint32_t y, std::uint32_t width, std::uint32_t height) {
    return logic::validSize({width, height}) && x <= imageWidth && width <= imageWidth - x &&
           y <= imageHeight && height <= imageHeight - y;
}
inline bool validExposure(float gain, float scale) {
    return std::isfinite(gain) && gain > 0.f && std::isfinite(scale) && scale > 0.f;
}
// Input color is already exposed by preExposure while the 1x1 exposure texture holds 1.
// DLSS normalizes by (color / preExposure) * (exposureTexture * exposureScale), so
// exposureScale matches preExposure to preserve scene exposure and rescale history.
inline float exposureScale(float preExposure) {
    return preExposure;
}

// This ordering is used by the native Session and a recording fake. Failed
// commands are never submitted by this layer. A successful token is committed
// once even if a later call fails, since its lifetime belongs to Present.
enum class Step { none, frame, options, token, constants, tags, evaluate };
struct Result {
    Step failed = Step::none;
    bool touchedResources = false;
    explicit operator bool() const { return failed == Step::none; }
};
template <class Calls>
Result encode(Calls& calls, logic::Tokens& tokens, std::uint64_t serial) {
    const auto request = tokens.inspect(serial);
    using Request = logic::Tokens::Request;
    if (request == Request::stale || request == Request::exhausted)
        return {Step::frame};
    if (!calls.options()) return {Step::options};
    if (request == Request::fresh) {
        if (!calls.token(tokens.nextIndex())) return {Step::token};
        if (!tokens.commit(serial)) return {Step::frame};
    }
    if (!calls.constants()) return {Step::constants};
    if (!calls.tags()) return {Step::tags};
    if (!calls.evaluate()) return {Step::evaluate, true};
    return {Step::none, true};
}

// A shutdown leaves the interposer resident. Its owner unloads the module only
// after the application releases all native proxies.
template <class Calls> bool shutdown(Calls& calls) {
    const bool released = calls.releaseViews();
    if (!calls.stop()) return false;
    calls.releaseDevice();
    return released;
}
} // namespace raysynapse::gpu::d3d12::upscale::vendor::dlssPolicy
