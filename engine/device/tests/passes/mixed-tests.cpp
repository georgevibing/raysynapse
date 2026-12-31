// SPDX-License-Identifier: MIT
#include "../../passes/contact-shadows.hpp"
#include "recorded.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <iostream>

namespace {
using namespace engine::gpu;
namespace mx = passes::mixed;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Action>
void refuse(Action action) {
    try {
        action();
    } catch (const std::logic_error&) {
        return;
    }
    throw std::runtime_error("Invalid mixed recording accepted");
}

void attachments() {
    for (unsigned samples : {1u, 4u}) {
        const mx::Attachment image{{513, 257}, samples};
        const auto validate = [&](mx::Attachment depth, mx::Attachment color, mx::Attachment motion) {
            mx::checkAttachments({257, 129}, samples, depth, color, motion);
        };
        validate(image, image, image);
        // All three still cover the raster. Mismatched backing sizes can
        // change sample coordinates when switching from drawing to reading.
        auto other = image;
        --other.extent.width;
        refuse([&] { validate(image, other, image); });
        other = {image.extent, samples == 1 ? 4u : 1u};
        refuse([&] { validate(image, image, other); });
        refuse([&] { validate(other, other, other); });
        other = {{257, 128}, samples};
        refuse([&] { validate(other, other, other); });
        mx::checkAttachments(image.extent, samples, image, image, image);
    }
}

void views() {
    const mx::Inputs images{1, 2, 3, {4, 5}};
    mx::View view{.slot = 0, .samples = 1, .raster = {257, 129}, .output = {257, 129}};
    const mx::Camera simple(view, images, nullptr, 0);
    const auto depth = simple.opaque(false, false);
    require(depth.load == graph::Load::clear && depth.store == graph::Store::discard && depth.clear == 1.f &&
                !simple.prepass && simple.contacts.dispatches().empty() && simple.ambient == mx::Occlusion::off,
            "Unexpected work for simple camera");
    require(simple.opaque(true, true).load == graph::Load::load && simple.opaque(true, true).store == graph::Store::store,
            "Discarded recovered depth or depth needed for glass");
    require(simple.output(6).presents() && simple.output(6).resolve == mx::Resolve::stock, "Wrong window handoff");

    refuse([&] { (void)simple.output(6).bind(images.history[0]); });
    require(simple.output(6).bind(5) == 5, "Stock resolve must sample the new history");

    view.slot = 2;
    view.samples = 4;
    view.reverse = true;
    view.output = {513, 257};
    view.occlusion = view.linear = true;
    const mx::Camera late(view, {10, 11, 12, {14, 13}}, nullptr, 0);
    require(late.ambient == mx::Occlusion::next && late.opaque(false, false).store == graph::Store::store &&
                late.clear == 0.f && !late.output(15).presents() && late.output(15).linear,
            "Late occlusion must retain depth for the next field");
    view.current = true;
    refuse([&] { (void)mx::Camera(view, images, nullptr, 0); });
    view.points = true;
    const mx::Camera fresh(view, images, nullptr, 0);
    mx::Sequence sequence;
    mx::Recording noProducer(sequence, fresh, {});
    auto wrong = images;
    ++wrong.depth;
    unsigned reads = 0;
    const auto read = [&] { ++reads; };
    refuse([&] { (void)noProducer.opaque(images, {}, false); });
    refuse([&] { noProducer.sample(images, mx::Reader::points, read); });
    refuse([&] { noProducer.stored(wrong, mx::Producer::visibility); });
    noProducer.geometry(images, false, [] {}); // Receiver discovery does not store depth.
    refuse([&] { noProducer.sample(images, mx::Reader::points, read); });
    noProducer.stored(images, mx::Producer::visibility);
    noProducer.stored(images, mx::Producer::partial);
    require(noProducer.needsDepth(), "Thin surfaces cannot donate reflection depth");
    refuse([&] { noProducer.sample(images, mx::Reader::points, read); });
    noProducer.stored(images, mx::Producer::fill);
    refuse([&] { noProducer.stored(images, mx::Producer::fill); });
    refuse([&] { noProducer.sample(wrong, mx::Reader::points, read); });
    refuse([&] { noProducer.sample(images, mx::Reader::ambient, read); });
    refuse([&] { noProducer.sample(images, mx::Reader::rays, read); });
    noProducer.sample(images, mx::Reader::points, read);
    refuse([&] { noProducer.sample(images, mx::Reader::points, read); });
    refuse([&] { (void)noProducer.opaque(images, {}, false); });
    noProducer.sample(images, mx::Reader::ambient, read);
    (void)noProducer.opaque(images, {}, false);
    mx::Recording reused(sequence, fresh, {});
    reused.stored(images, mx::Producer::visibility);
    reused.stored(images, mx::Producer::reflection);
    require(!reused.needsDepth(), "Repeated a stored reflection pass");
    reused.sample(images, mx::Reader::points, read);
    reused.sample(images, mx::Reader::ambient, read);
    require(reads == 4 && reused.opaque(images, {}, false).load == graph::Load::load,
            "Repeated a reader or lost fresh camera depth");
    mx::Recording consumed(sequence, fresh, {});
    consumed.stored(images, mx::Producer::visibility);
    consumed.sample(images, mx::Reader::points, read);
    refuse([&] { consumed.stored(images, mx::Producer::partial); });
    auto rays = view;
    rays.points = rays.current = rays.occlusion = false;
    rays.traced = true;
    const mx::Camera traced(rays, images, nullptr, 0);
    mx::Recording abandoned(sequence, traced, {});
    refuse([&] { abandoned.sample(images, mx::Reader::rays, read); });
    abandoned.stored(images, mx::Producer::fill);
    refuse([&] {
        abandoned.sample(images, mx::Reader::rays, [] { throw std::logic_error("Failed depth read"); });
    });
    refuse([&] { abandoned.seal(false); });
    refuse([&] { (void)abandoned.opaque(images, {}, false); });
    mx::Recording superseded(sequence, traced, {});
    superseded.stored(images, mx::Producer::visibility);
    refuse([&] {
        superseded.sample(images, mx::Reader::rays, [&] {
            mx::Recording replacement(sequence, traced, {});
            replacement.seal(false);
        });
    });
    mx::Recording recovered(sequence, traced, {});
    recovered.stored(images, mx::Producer::fill);
    recovered.sample(images, mx::Reader::rays, read);
    (void)recovered.opaque(images, {}, false);
    require(fresh.ambient == mx::Occlusion::current && fresh.drawDepth(false) && !fresh.drawDepth(true) &&
                fresh.opaque(false, false).load == graph::Load::load,
            "Fresh occlusion requires exactly one complete prepass");
    require(fresh.opaque(false, true, true).solid == graph::Access::depthRead &&
                fresh.opaque(false, true, false).solid == graph::Access::depthWrite,
            "Incomplete cutout coverage must still write depth");
    // A wait can abandon this prefix. Binding a missing or overlapping
    // surface cannot produce a presentation or mutate a subsequent view.
    for (auto target : {0, 1, 2, 3, 4, 5})
        refuse([&] { (void)simple.output(target); });
    require(simple.output(6).presents(), "Presentation retry lost the original view");
    for (auto bad : {mx::Inputs{1, 1, 3, {4, 5}}, mx::Inputs{1, 2, 2, {4, 5}}, mx::Inputs{1, 2, 3, {2, 5}},
                     mx::Inputs{1, 2, 3, {4, 4}}, mx::Inputs{1, 2, 3, {0, 5}}})
        refuse([&] { (void)mx::Camera(view, bad, nullptr, 0); });
    view.samples = 2;
    refuse([&] { (void)mx::Camera(view, images, nullptr, 0); });
    view.samples = 1;
    view.spatial = true;
    const auto spatial = mx::Camera(view, {1, 2, 3, {}}, nullptr, 0).output(6);
    require(spatial.resolve == mx::Resolve::spatial, "Spatial resolve lost");
    const auto missing = []() -> mx::Image { throw std::logic_error("Read a retired image"); };
    refuse([&] { (void)spatial.bind(5); });
    require(spatial.bind(mx::feedback(spatial.resolve, missing, [&] { return images.color; }, missing)) == 2,
            "Spatial resolve must sample the scene");
    refuse([&] { (void)mx::resolve(true, true); });
    view.upscale = true;
    refuse([&] { (void)mx::Camera(view, images, nullptr, 0); });
    view.spatial = false;
    auto scaled = images;
    for (auto alias : {0, 1, 2, 3, 4, 5}) {
        scaled.reconstructed = alias;
        refuse([&] { (void)mx::Camera(view, scaled, nullptr, 0); });
    }
    scaled.reconstructed = 7;
    const mx::Camera full(view, scaled, nullptr, 0);
    refuse([&] { (void)full.output(6).bind(2); });
    require(full.output(6).bind(7) == 7, "Reconstruction must sample the provider result");
    refuse([&] { full.checkSnapshot(view.slot, scaled.color, 7, 0); });
    mx::Sequence queue;
    mx::Recording path(queue, full, {});
    path.stored(scaled, mx::Producer::fill);
    path.sample(scaled, mx::Reader::points, read);
    path.sample(scaled, mx::Reader::ambient, read);
    (void)path.opaque(scaled, {}, false);
    path.split();
    auto rebound = scaled;
    rebound.reconstructed = 8;
    refuse([&] { (void)path.output(rebound, 6); });
    refuse([&] { (void)path.output(scaled, 7); });
    require(path.output(scaled, 6).resolve == mx::Resolve::upscale, "Upscale retry lost");
    path.seal(true);
    view.raster.width = 0;
    refuse([&] { (void)mx::Camera(view, scaled, nullptr, 0); });
}

void contacts() {
    const mx::View view{.slot = 2, .samples = 4, .raster = {257, 129}, .output = {257, 129}, .reverse = true};
    const mx::Inputs images{1, 2, 3, {4, 5}};
    auto plain = view;
    plain.samples = 1;
    plain.reverse = false;
    const auto projection = glm::perspectiveRH_ZO(1.f, 257.f / 129.f, .1f, 400.f);
    const auto sun = detail::contactPlan(projection, {}, 257, 129, false, 16, {.4f, .8f, -.3f}, true, {}, false, {});
    const mx::Camera sunny(plain, images, &sun, 64 + 257 * 129 * 4);
    const auto dispatches = sunny.contacts.dispatches();
    require(dispatches.size() == 2 && dispatches[0].y == 3 &&
                dispatches[1].y == (detail::contactLines(sun.frames[0]) + 255) / 256,
            "Single-sample sun plan disagrees with the contact shader");

    detail::ContactPlan plan{};
    plan.sun = true;
    plan.count = 2;
    for (auto& f : plan.frames) {
        f.layout = {16, 257, 129, 1};
        f.depth.x = 0;
        f.fans[0] = {0, 0, 3, 2};
        f.lamp.z = 2;
    }
    plan.frames[1].lamp.x = 1;
    constexpr auto bytes = 64 + 257 * 129 * 8;
    const auto check = [&] {
        const mx::Camera camera(view, images, &plan, bytes);
        const auto work = camera.contacts.dispatches();
        require(camera.drawDepth(false) && camera.contacts.coverage == rhi::ByteRange{64, bytes - 64},
                "Contact read has no depth producer or wrong light-buffer range");
        require(work.size() == 3 && work[0].clear && work[0].x == 256 && work[0].y == 5,
                "Contact clear did not cover odd-size packed words");
        for (unsigned i = 1; i < work.size(); ++i)
            require(!work[i].clear && work[i].frame == i - 1 && work[i].x == 256 && work[i].y == 2,
                    "Contact march was merged or reordered");
    };
    check();
    refuse([&] { (void)mx::Camera(view, images, &plan, bytes - 1); });
    plan.frames[1].depth.x = 1.f;
    refuse([&] { (void)mx::Camera(view, images, &plan, bytes); });
    plan.frames[1].depth.x = 0.f;
    plan.frames[1].layout.x++;
    refuse([&] { (void)mx::Camera(view, images, &plan, bytes); });
    plan.frames[1].layout.x--;
    plan.frames[1].fans[0].z = INT32_MAX;
    refuse([&] { (void)mx::Camera(view, images, &plan, bytes); });
    plan.frames[1].fans[0].z = 3;
    check();
    plan.count = 0;
    plan.sun = false;
    require(mx::Camera(view, images, &plan, bytes).contacts.dispatches().size() == 1,
            "A view without selected lamps still clears the reserved coverage");
}

void contactEffect() {
    using test::Recorded;
    Recorded gpu;
    mx::ContactPass<Recorded> pass;
    require(!pass.ready(1) && !pass.ready(4), "Contact shadows exist before they were asked for");
    pass.add(gpu, 2, 1);
    require(pass.ready(1) && !pass.ready(4) && gpu.kernels == 2, "One sample asked for other programs");
    pass.add(gpu, 2, 4);

    // The sun and a lamp, or neither of them.
    detail::ContactPlan plan{};
    plan.sun = true;
    plan.count = 2;
    for (auto& f : plan.frames) {
        f.layout = {16, 257, 129, 1};
        f.depth.x = 1;
        f.fans[0] = {0, 0, 3, 2};
        f.lamp.z = 2;
    }
    plan.frames[1].lamp.x = 1;
    const auto draw = [&](unsigned view, unsigned samples, int depth, bool atomics = true) {
        const mx::Contacts work({.slot = view, .samples = samples, .raster = {257, 129}, .output = {257, 129}}, &plan, 64 + 257 * 129 * 8);
        Recorded::Recorder recorder(gpu);
        recorder.disjoint = atomics;
        pass.record(gpu, recorder, view, samples, {{depth}}, {{-2}, true}, work);
        recorder.done();
        return recorder.work;
    };
    const auto both = draw(1, 1, -1);
    require(both.size() == 3 && both[0].kernel == "contact-clear" && both[1].kernel == "contact-shadows" &&
                both[2].kernel == "contact-shadows", "The marches do not follow the clear");
    for (const auto& step : both)
        require(step.reads == std::vector<int>{-1, -2} && step.writes == std::vector<int>{-2}, "A march uses something else");
    require(both[0].block<detail::ContactFrame>().lamp.x == 0 && both[1].block<detail::ContactFrame>().lamp.x == 0 &&
                both[2].block<detail::ContactFrame>().lamp.x == 1, "A light marches with the constants of another one");
    // Marches that did not write with atomics would have to wait for each other.
    refuse([&] { (void)draw(0, 1, -1, false); });

    // Each frame in flight fills the tables of its lights once. A steady view then fills nothing.
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i) {
        gpu.next();
        (void)draw(1, 1, -1);
    }
    const int steady = gpu.fills;
    gpu.next();
    (void)draw(1, 1, -1);
    require(gpu.fills == steady && !gpu.waits, "A steady view binds again or waits");
    gpu.next();
    const auto four = draw(1, 4, -3);
    require(gpu.fills == steady + 2 && four[0].kernel == "contact-clear4" && four[1].kernel == "contact-shadows4" &&
                four[1].reads[0] == -3, "The view reads the old depth");
    gpu.idle();
    pass.release(1);
    gpu.next();
    (void)draw(1, 1, -1);
    require(gpu.fills == steady + 4, "A released view kept its tables");

    // A view without lights still clears what the camera reads.
    plan.count = 0;
    plan.sun = false;
    gpu.next();
    require(draw(1, 1, -1).size() == 1, "A view without lights did not clear its shade");
}

void readers() {
    engine::render::Scene scene;
    scene.materials.resize(2);
    scene.materials[0].shader = 0;
    scene.materials[1].shader = -1;
    scene.materials[1].lobes.transmission = 1;
    scene.draws.resize(2);
    scene.draws[0].material = 0;
    scene.draws[1].material = 1;
    constexpr unsigned reader[]{0}, glass[]{1};
    constexpr std::uint8_t seeing[]{1};
    const auto off = mx::copies(scene, glass, {}, seeing, {}, false, false);
    const auto one = mx::copies(scene, reader, {}, seeing, {}, false, false);
    const auto two = mx::copies(scene, reader, glass, seeing, {}, true, true);
    const auto blend = mx::copies(scene, {}, reader, seeing, {}, false, false);
    require(!off.first && !off.again(true, true), "Disabled transmission still copies");
    require(one.first && one.distance && !one.again(true, false) && one.again(true, true), "Opaque reader copy");
    require(two.first && two.again(true, false) && !two.again(false, false), "Glass saw stale opaque color");
    require(blend.blendedDistance && blend.first && !blend.again(false, false), "Blended reader copy");
    const auto counted = mx::copies(scene, reader, glass, seeing, {}, true, true, true);
    require(!counted.first && !counted.distance && !counted.again(true, true), "A view that counts surfaces copied the scene");
}

void handoff() {
    const mx::View view{.slot = 1, .samples = 4, .raster = {257, 129}, .output = {513, 257}, .reverse = true};
    const mx::Inputs images{1, 2, 3, {4, 5}};
    detail::ContactPlan plan{};
    plan.frames[0].layout = {16, 257, 129, 0};
    plan.frames[0].lamp.z = 2;
    constexpr auto bytes = 64 + 257 * 129 * 8;
    const mx::Binding binding{1, 10, {513, 257}, 4, 11, bytes, 64, {16, 257, 0, 129}};
    const mx::Camera camera(view, images, &plan, bytes);
    mx::Sequence queue;
    unsigned calls = 0;
    const auto write = [&](const mx::Contacts& work) {
        require(work.coverage == rhi::ByteRange{64, bytes - 64} && work.dispatches().size() == 1 &&
                    work.dispatches().front().clear, "Changed contact coverage or skipped the empty light list");
        ++calls;
    };
    const auto invalid = [&](auto damage) {
        auto bad = binding;
        damage(bad);
        refuse([&] {
            mx::Recording attempt(queue, camera, bad);
            attempt.stored(images, mx::Producer::fill);
            attempt.shade(bad, write);
        });
    };
    invalid([](auto& b) { b.lights = 1; });
    invalid([](auto& b) { b.lights = 4; });
    invalid([](auto& b) { b.depth = 2; });
    invalid([](auto& b) { b.sampled = 0; });
    invalid([](auto& b) { b.extent.width = 256; });
    invalid([](auto& b) { b.samples = 1; });
    invalid([](auto& b) { b.prefix += 4; });
    invalid([](auto& b) { --b.capacity; });
    invalid([](auto& b) { ++b.fragment.x; });
    invalid([](auto& b) { b.fragment.w = 0; });
    // The camera shader converts the float address back to whole words.
    // An odd point-block count can leave the light tail between two floats.
    constexpr std::uint64_t raw = (128ull << 20) + 8;
    constexpr auto safe = mx::coverageStart(raw);
    constexpr auto address = mx::CoverageAddress::bounded32;
    static_assert(mx::coverageStart(64ull << 20, address) == (64ull << 20));
    static_assert(mx::coverageStart((64ull << 20) + 4, address) == (64ull << 20) + 256);
    static_assert(mx::coverageStart((64ull << 20) + 4) == (64ull << 20) + 8);
    static_assert(mx::coverageStart(UINT32_MAX - 255, address) == UINT32_MAX - 255);
    static_assert(mx::coverageStart(UINT32_MAX - 254, address) == UINT32_MAX);
    static_assert(mx::coverageStart(UINT64_MAX, address) == UINT32_MAX);
    const auto fit = [](std::uint64_t room, bool sun = true) {
        return mx::contactLights({sun, true}, {33, 17}, room);
    };
    constexpr auto plane = 33u * 17 * 4;
    require(fit(2 * plane).sun && fit(2 * plane).lamps, "Both masks should fit");
    require(fit(2 * plane - 1).sun && !fit(2 * plane - 1).lamps, "Lamp fallback lost the sun");
    require(fit(plane).sun && !fit(plane, false).any(), "Lamp-only view invented a sun");
    require(!fit(plane - 1).any(), "Contact masks exceeded storage");
    require(!mx::contactLights({true, true}, {UINT32_MAX, UINT32_MAX}, UINT64_MAX).any(),
            "Oversize contact count wrapped into the buffer");
    static_assert(safe == raw + 8 && mx::coverageStart(safe) == safe && mx::coverageStart(68) == 68);
    const auto large = [&](std::uint64_t offset) {
        auto wide = binding;
        auto shifted = plan;
        shifted.frames[0].layout.x = unsigned(offset / 4);
        wide.prefix = offset;
        wide.capacity = offset + bytes - 64;
        wide.fragment.x = float(offset / 4);
        const mx::Camera big(view, images, &shifted, wide.capacity);
        mx::Recording attempt(queue, big, wide);
        attempt.seal(false); // An acquired view may still be waiting for its programs.
    };
    refuse([&] { large(raw); });
    large(safe);
    refuse([] { (void)mx::coverageStart(UINT64_MAX); });
    // D3D12 and WebGPU issue contacts first. Vulkan runs points and
    // current occlusion first. Ray shadows replace contacts on native APIs.
    for (bool trace : {false, true}) {
        auto combined = view;
        combined.points = combined.occlusion = combined.current = true;
        combined.traced = trace;
        const mx::Camera lit(combined, images, trace ? nullptr : &plan, bytes);
        for (bool shadowsFirst : {true, false}) {
            mx::Recording frame(queue, lit, binding);
            frame.stored(images, mx::Producer::visibility);
            const auto shadows = [&] {
                if (trace)
                    frame.sample(images, mx::Reader::rays, [] {});
                else
                    frame.shade(binding, [](const auto&) {});
            };
            if (shadowsFirst)
                shadows();
            refuse([&] { (void)frame.opaque(images, binding, false); });
            frame.sample(images, mx::Reader::points, [] {});
            frame.sample(images, mx::Reader::ambient, [] {});
            if (!shadowsFirst) {
                refuse([&] { (void)frame.opaque(images, binding, false); });
                shadows();
            }
            require(frame.opaque(images, binding, false).load == graph::Load::load, "Combined lighting lost depth");
        }
    }
    mx::Recording first(queue, camera, binding);
    refuse([&] { (void)first.opaque(images, binding, true); });
    refuse([&] { first.shade(binding, write); });
    first.stored(images, mx::Producer::fill);
    auto other = binding;
    ++other.sampled;
    refuse([&] { first.shade(other, write); });
    require(!calls, "Invalid import reached a contact writer");
    refuse([&] {
        first.shade(binding, [&](const auto&) {
            if (!calls)
                throw std::logic_error("Interrupted contact dispatch");
        });
    });
    refuse([&] { (void)first.opaque(images, binding, true); });
    refuse([&] { first.seal(false); });
    mx::Recording retry(queue, camera, binding);
    retry.stored(images, mx::Producer::fill);
    retry.shade(binding, write);
    refuse([&] { retry.shade(binding, write); });
    refuse([&] { (void)retry.output(images, 6); });
    other = binding;
    ++other.lights;
    refuse([&] { (void)retry.opaque(images, other, false); });
    const auto depth = retry.opaque(images, binding, true, true);
    require(depth.load == graph::Load::load && depth.store == graph::Store::store &&
                depth.solid == graph::Access::depthRead, "Lost loaded depth at the contact handoff");
    retry.seal(false);
    refuse([&] { (void)retry.output(images, 6); });
    mx::Recording stale(queue, camera, binding);
    stale.stored(images, mx::Producer::fill);
    stale.shade(binding, write);
    mx::Recording next(queue, camera, binding);
    refuse([&] { (void)stale.opaque(images, binding, false); });
    next.stored(images, mx::Producer::fill);
    next.shade(binding, write);
    (void)next.opaque(images, binding, false);
    next.split();
    refuse([&] { next.seal(true); });
    auto swapped = images;
    std::swap(swapped.history[0], swapped.history[1]);
    refuse([&] { (void)next.output(swapped, 6); });
    require(!next.output(images, 6).presents(), "Offscreen resolve became presentation");
    next.seal(true);
    refuse([&] { next.seal(true); });
    const mx::Camera off(view, images, nullptr, 0);
    mx::Recording plain(queue, off, {});
    refuse([&] { plain.stored(images, mx::Producer::fill); });
    require(!plain.shade({}, write) && calls == 3, "Disabled contacts touched coverage");
    require(plain.opaque(images, {}, false).load == graph::Load::clear, "Unexpected contact load");
    (void)plain.output(images, 6);
    plain.seal(true);
}
} // namespace

int main() try {
    attachments();
    views();
    contacts();
    contactEffect();
    handoff();
    readers();
    std::cout << "Mixed camera recording, coverage and copy checks passed\n";
} catch (const std::exception& e) {
    std::cerr << "Mixed camera test failed: " << e.what() << '\n';
    return 1;
}
