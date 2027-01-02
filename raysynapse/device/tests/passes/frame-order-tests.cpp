// SPDX-License-Identifier: MIT
// The recording that all adapters share, over every combination of what a view can have. Each step comes once and only
// where it is wanted, in an order that keeps the rules. The controls put steps in wrong places, and each has to fail.
#include "../../passes/frame-order.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
namespace fo = raysynapse::gpu::passes::frame;
namespace mx = raysynapse::gpu::passes::mixed;
namespace detail = raysynapse::gpu::detail;
using fo::Step;

void require(bool ok, const std::string& message) {
    if (!ok)
        throw std::runtime_error(message);
}
std::string name(Step step) {
    return std::string(fo::names[std::size_t(step)]);
}

constexpr std::array options{&fo::Has::sky, &fo::Has::lights, &fo::Has::bounce, &fo::Has::pages, &fo::Has::sun, &fo::Has::clusters,
                             &fo::Has::reflections, &fo::Has::skin, &fo::Has::clouds, &fo::Has::contacts, &fo::Has::rays, &fo::Has::points,
                             &fo::Has::ambient, &fo::Has::nextAmbient};
static_assert(sizeof(fo::Has) == options.size(), "A new option needs its combinations here");
constexpr unsigned views = 1u << options.size();
fo::Has view(unsigned bits) {
    fo::Has has;
    for (std::size_t i = 0; i < options.size(); ++i)
        has.*options[i] = bits >> i & 1;
    return has;
}

// What is wrong with a recording in this order. Empty when every view comes out right.
template <fo::Api api> std::string complaint(std::span<const Step> steps) {
    for (unsigned bits = 0; bits < views; ++bits) {
        const auto has = view(bits);
        std::uint32_t done = 0;
        std::string wrong;
        const bool whole = fo::record<api>(has, [&](Step step) {
            if (step < fo::opaque ? done >> unsigned(fo::opaque) & 1 : step > fo::opaque && !(done >> unsigned(fo::opaque) & 1))
                wrong = name(step) + " on the wrong side of the solid surfaces";
            if (done >> unsigned(step) & 1)
                wrong = name(step) + " twice";
            for (const auto& rule : fo::rules)
                if (rule.on & api && rule.before == step && done >> unsigned(rule.after) & 1)
                    wrong = name(step) + " after " + name(rule.after) + ": " + std::string(rule.reason);
            done |= 1u << unsigned(step);
            return wrong.empty();
        }, steps);
        if (!whole)
            return wrong;
        for (std::size_t i = 0; i < fo::names.size(); ++i)
            if (bool(done >> i & 1) != has(Step(i)))
                return name(Step(i)) + " is missing or was not wanted";
    }
    return {};
}

template <fo::Api api> void order(const char* api_name) {
    const auto& right = fo::order<api>;
    require(complaint<api>(right).empty(), complaint<api>(right));

    unsigned moved = 0;
    const auto refused = [&](const std::vector<Step>& wrong, const std::string& what) {
        require(!complaint<api>(wrong).empty(), std::string(api_name) + ": nobody notices " + what);
        ++moved;
    };
    for (const auto& rule : fo::rules) {
        require(rule.before != rule.after && rule.on && !rule.reason.empty(), "A rule without an effect or a reason");
        if (!(rule.on & api))
            continue;
        std::vector wrong(right.begin(), right.end());
        const auto from = std::ranges::find(wrong, rule.before), to = std::ranges::find(wrong, rule.after);
        require(from < to, name(rule.before) + " is not before " + name(rule.after));
        std::rotate(from, from + 1, to + 1);
        require(!fo::broken(wrong, api).empty(), "The build accepts " + name(rule.before) + " after " + name(rule.after));
        refused(wrong, name(rule.before) + " after " + name(rule.after));
    }
    std::vector<Step> twice(right.begin(), right.end()), less = twice;
    for (const int side : {-1, 1}) {
        std::vector wrong(right.begin(), right.end());
        const auto solid = std::ranges::find(wrong, fo::opaque);
        std::iter_swap(solid, solid + side);
        refused(wrong, "a step on the wrong side of the solid surfaces");
        require(!fo::broken(wrong, api).empty(), "The build accepts a step on the wrong side of the solid surfaces");
    }
    twice.insert(twice.begin(), fo::fog);
    refused(twice, "a step that comes twice");
    std::erase(less, fo::depth);
    refused(less, "a missing step");
    // The place of the capture differs between the APIs for a reason.
    const auto& other = [] -> const auto& {
        if constexpr (api & fo::captureLeads)
            return fo::order<fo::d3d12>;
        else
            return fo::order<fo::vulkan>;
    }();
    refused({other.begin(), other.end()}, "the capture in the place of another API");

    // A view can end at any step, and nothing follows it.
    for (const auto last : right) {
        std::vector<Step> seen;
        const bool whole = fo::record<api>(view(views - 1), [&](Step step) { seen.push_back(step); return step != last; });
        require(!whole && seen.back() == last && std::ranges::equal(seen, std::span(right).first(seen.size())), "Something follows the end of a view");
    }
    std::printf("%s: %u views in order, %u wrong orders refused\n", api_name, views, moved);
}

// The camera says which of the steps behind its depth a view has.
void camera() {
    const auto steps = [](mx::View settings, const detail::ContactPlan* contact) {
        settings.samples = 1;
        settings.raster = settings.output = {64, 32};
        std::string all;
        const mx::Camera camera(settings, {1, 2, 3, {4, 5}}, contact, 1u << 20);
        require(fo::record<fo::d3d12>({}, camera, [&](Step step) {
            if (step == fo::contacts || step == fo::rays || step == fo::points || step == fo::ambient || step == fo::nextAmbient)
                all += name(step) + ' ';
            return true;
        }), "A view ended early");
        return all;
    };
    const auto expect = [&](const std::string& found, const std::string& wanted) { require(found == wanted, "Expected " + wanted + "and got " + found); };
    const auto contact = detail::contactPlan(glm::perspectiveRH_ZO(1.f, 2.f, .1f, 400.f), {}, 64, 32, false, 16, {.4f, .8f, -.3f}, true, {}, false, {});
    expect(steps({}, nullptr), "");
    expect(steps({}, &contact), name(fo::contacts) + ' ');
    expect(steps({.traced = true}, nullptr), name(fo::rays) + ' ');
    expect(steps({.points = true}, nullptr), name(fo::points) + ' ');
    expect(steps({.points = true, .occlusion = true, .current = true}, nullptr), name(fo::points) + ' ' + name(fo::ambient) + ' ');
    expect(steps({.occlusion = true}, nullptr), name(fo::nextAmbient) + ' ');
}
} // namespace

int main() try {
    order<fo::d3d12>("Direct3D 12");
    order<fo::webgpu>("WebGPU");
    order<fo::vulkan>("Vulkan");
    order<fo::vulkanAgain>("Vulkan where clusters look again");
    camera();
} catch (const std::exception& error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
