// SPDX-License-Identifier: MIT
#include "../../passes/bloom.hpp"
#include "../../passes/debug-draw.hpp"
#include "../../passes/outline.hpp"
#include "../../passes/output.hpp"
#include "../../passes/submission.hpp"
#include "../../transport.hpp"
#include "recorded.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <iostream>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::gpu;
using test::Recorded;
namespace po = passes::output;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template<class Error = std::invalid_argument, class Test>
void rejects(Test test) {
    try {
        test();
    } catch (const Error&) {
        return;
    }
    throw std::logic_error("Invalid output plan accepted");
}

// A browser compiles in the background. Until a program is ready, nothing may run it.
void programsLater() {
    constexpr std::array slots{rhi::Slot{.number = 1, .access = rhi::BindingAccess::storageWrite}};
    Recorded gpu;
    const auto now = gpu.kernel({.file = "now", .entry = "main", .label = "Now", .slots = slots}),
               later = gpu.kernel({.file = "later", .entry = "main", .label = "Later", .slots = slots, .later = true});
    const auto drawn = gpu.screen({.vertex = "vs", .pixel = "ps", .target = rhi::Format::rg8, .later = true});
    const auto image = gpu.image({{64, 32}, rhi::Format::rg8, "Drawn", 1, true});
    const auto numbers = gpu.buffer({64, "Numbers"});
    auto tables = gpu.tables({1, slots}), none = gpu.tables({1, {}});
    gpu.fill(tables, 0, now, std::array{gpu.source(numbers)});
    gpu.fill(none, 0, drawn, {});
    const auto runs = [&](bool draws, const Recorded::Kernel& program) {
        Recorded::Recorder recorder(gpu);
        recorder.begin("Later");
        recorder.order(std::array{rhi::Change<Recorded>{.buffer = &numbers, .from = rhi::State::none, .to = rhi::State::write}});
        bool ran = true;
        try {
            if (draws)
                recorder.draw(program, none, 0, gpu.target(image), {0, 0, 64, 32});
            else
                recorder.dispatch(program, tables, 0, {1, 1});
        } catch (const std::logic_error&) {
            ran = false;
        }
        recorder.order(std::array{rhi::Change<Recorded>{.buffer = &numbers, .from = rhi::State::write, .to = rhi::State::read}});
        recorder.end();
        return ran;
    };
    using enum rhi::Compiled;
    require(gpu.state(now) == ready && runs(false, now), "A program that nobody made wait is not ready");
    require(gpu.state(later) == coming && gpu.state(drawn) == coming && !runs(false, later) && !runs(true, drawn), "A program ran before it was ready");
    gpu.world->later["later"] = ready, gpu.world->later["ps"] = refused;
    require(gpu.state(later) == ready && runs(false, later) && gpu.fault(later).empty(), "A program never became ready");
    require(gpu.state(drawn) == refused && !runs(true, drawn) && !gpu.fault(drawn).empty(), "A refused program ran, or gave no reason");
    require(std::max({ready, coming, refused, coming}) == refused, "One refused program does not decide for all");
}
// What a graphics card does not draw, or draws wrong without a word.
// Each level of a drawn image reads the one before, and the first can go to a second target as well.
void drawnLevels() {
    constexpr std::array slots{rhi::Slot{.number = 1, .access = rhi::BindingAccess::sample}};
    Recorded gpu;
    const rhi::ScreenDesc desc{.vertex = "vs", .pixel = "ps", .slots = slots, .target = rhi::Format::rgba16f};
    auto pair = desc;
    pair.pixel = "both", pair.second = rhi::Format::rg16f;
    const auto one = gpu.screen(desc), two = gpu.screen(pair);
    const auto chain = gpu.image({{64, 32}, rhi::Format::rgba16f, "Chain", 7, true});
    require(gpu.world->items.at(chain.id).bytes == (64 * 32 + 32 * 16 + 16 * 8 + 8 * 4 + 4 * 2 + 2 + 1) * 8, "A chain has other levels");
    auto tables = gpu.tables({3, slots});
    gpu.fill(tables, 0, one, std::array{Recorded::Source{-1}});
    gpu.fill(tables, 1, one, std::array{gpu.source(chain, 0u)});
    gpu.fill(tables, 2, one, std::array{gpu.source(chain)});
    const Recorded::Lent lent{{-2}, true}, held{{-2}, false};
    const Recorded::Target beside{-2, rhi::Format::rg16f};
    const auto draw = [&](const Recorded::Lent& loan, auto steps) {
        Recorded::Recorder recorder(gpu);
        const std::array loans{&loan};
        recorder.borrow(loans);
        recorder.begin("Levels");
        steps(recorder);
        recorder.end();
        recorder.give(loans);
        recorder.done();
        return recorder.work;
    };
    const auto refuse = [&](const Recorded::Lent& loan, auto steps) {
        try {
            (void)draw(loan, steps);
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error("A wrong level was drawn");
    };
    refuse(lent, [&](auto& recorder) { recorder.draw(one, tables, 1, gpu.target(chain, 1), {0, 0, 32, 16}); }); // Before the first level.
    const auto work = draw(lent, [&](auto& recorder) {
        recorder.draw(two, tables, 0, gpu.target(chain, 0, beside), {0, 0, 64, 32});
        recorder.draw(one, tables, 1, gpu.target(chain, 1), {0, 0, 32, 16});
    });
    require(work.size() == 2 && work[0].writes == std::vector<int>{chain.id, -2} && work[1].from == 0 && work[1].level == 1,
            "A level read or wrote another one");
    refuse(lent, [&](auto& recorder) { recorder.draw(one, tables, 1, gpu.target(chain, 0), {0, 0, 32, 16}); });          // Reads itself.
    refuse(lent, [&](auto& recorder) { recorder.draw(one, tables, 2, gpu.target(chain, 2), {0, 0, 16, 8}); });           // Likewise.
    refuse(lent, [&](auto& recorder) { recorder.draw(one, tables, 1, gpu.target(chain, 1), {0, 0, 33, 16}); });          // Too large.
    refuse(lent, [&](auto& recorder) { recorder.draw(one, tables, 0, gpu.target(chain, 7), {0, 0, 1, 1}); });            // Not there.
    refuse(lent, [&](auto& recorder) { recorder.draw(two, tables, 0, gpu.target(chain), {0, 0, 64, 32}); });             // Alone.
    auto coming = desc;
    coming.pixel = "coming", coming.later = true;
    const auto optional = gpu.screen(coming);
    refuse(lent, [&](auto& recorder) { recorder.draw(optional, tables, 0, gpu.target(chain), {0, 0, 64, 32}); }); // Still compiles.
    coming.needed = true;
    const auto needed = gpu.screen(coming);
    require(gpu.state(needed) == rhi::Compiled::coming &&
                draw(lent, [&](auto& recorder) { recorder.draw(needed, tables, 0, gpu.target(chain), {0, 0, 64, 32}); }).size() == 1,
            "A picture went without a program that it needs");
    refuse(held, [&](auto& recorder) { recorder.draw(two, tables, 0, gpu.target(chain, 0, beside), {0, 0, 64, 32}); });  // Only to read.
}

void screenDraws() {
    constexpr std::array slots{rhi::Slot{.number = 1, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact},
                               rhi::Slot{.number = 2, .access = rhi::BindingAccess::sample, .place = 1, .texel = rhi::Texel::integer}};
    Recorded gpu;
    const auto program = gpu.screen({.vertex = "vs", .pixel = "ps", .slots = slots, .target = rhi::Format::rg8});
    const auto image = gpu.image({{64, 32}, rhi::Format::rg8, "Drawn", 1, true}), stored = gpu.image({.size = {64, 32}, .format = rhi::Format::rg8, .label = "Copied", .copied = true, .stored = false}),
               marked = gpu.image({{64, 32}, rhi::Format::depthStencil, "Marks"});
    auto tables = gpu.tables({1, slots});
    gpu.fill(tables, 0, program, std::array{gpu.source(marked, rhi::Plane::depth), gpu.source(marked, rhi::Plane::stencil)});
    const auto record = [&](auto steps) {
        Recorded::Recorder recorder(gpu);
        recorder.begin("Draws");
        steps(recorder);
        recorder.end();
        recorder.done();
        return recorder.work;
    };
    const auto refuse = [&](auto steps) {
        try {
            (void)record(steps);
        } catch (const std::logic_error&) {
            return;
        }
        throw std::runtime_error("A wrong draw was recorded");
    };
    refuse([&](auto& recorder) { recorder.draw(program, tables, 0, gpu.target(image), {0, 0, 64, 32}); }); // Nothing marked it.
    const auto work = record([&](auto& recorder) {
        recorder.mark(marked, {64, 32}).number(3);
        recorder.marked(marked);
        recorder.draw(program, tables, 0, gpu.target(image), {0, 0, 64, 32});
    });
    require(work.size() == 2 && work[0].numbers == std::vector<unsigned>{3} && work[1].reads == std::vector<int>{marked.id, marked.id} &&
                work[1].writes == std::vector<int>{image.id}, "A draw lost its images");
    refuse([&](auto& recorder) { recorder.draw(program, tables, 0, gpu.target(stored), {0, 0, 64, 32}); });
    refuse([&](auto& recorder) { recorder.draw(program, tables, 0, gpu.target(image), {0, 0, 65, 32}); });
    refuse([&](auto& recorder) { recorder.draw(program, tables, 0, {-1, rhi::Format::display}, {0, 0, 64, 32}); });
    refuse([&](auto& recorder) { recorder.dispatch(program, tables, 0, {1, 1}); });
    // A layer goes over a picture that an adapter lends. An own image loses what is below it.
    const auto layer = gpu.screen({.vertex = "vs", .pixel = "layer", .slots = slots, .target = rhi::Format::rg8, .blend = rhi::Blend::layer});
    const auto over = record([&](auto& recorder) { recorder.draw(layer, tables, 0, {-1, rhi::Format::rg8}, {0, 0, 64, 32}); });
    require(over.size() == 1 && over[0].writes == std::vector<int>{-1}, "A layer lost its picture");
    refuse([&](auto& recorder) { recorder.draw(layer, tables, 0, gpu.target(image), {0, 0, 64, 32}); });
    // So do the larger numbers of two pictures, and a colour that leaves the alpha of what it replaces.
    for (const auto blend : {rhi::Blend::most, rhi::Blend::light}) {
        const auto keeps = gpu.screen({.vertex = "vs", .pixel = "keeps", .slots = slots, .target = rhi::Format::rg8, .blend = blend});
        require(record([&](auto& recorder) { recorder.draw(keeps, tables, 0, {-1, rhi::Format::rg8}, {0, 0, 64, 32}); }).size() == 1, "A blend lost its picture");
        refuse([&](auto& recorder) { recorder.draw(keeps, tables, 0, gpu.target(image), {0, 0, 64, 32}); });
    }
    refuse([&](auto& recorder) { recorder.mark(marked, {64, 32}); });
    // The scene draws a map of depth alone, which a program then reads whole. It has no numbers.
    const auto map = gpu.image({{64, 32}, rhi::Format::depth, "Map"});
    const auto look = gpu.screen({.vertex = "vs", .pixel = "look", .slots = std::span(slots).first(1), .target = rhi::Format::rg8});
    auto looks = gpu.tables({1, std::span(slots).first(1)});
    gpu.fill(looks, 0, look, std::array{gpu.source(map)});
    refuse([&](auto& recorder) { recorder.draw(look, looks, 0, gpu.target(image), {0, 0, 64, 32}); });
    require(record([&](auto& recorder) {
                (void)recorder.mark(map, {64, 32});
                recorder.marked(map);
                recorder.draw(look, looks, 0, gpu.target(image), {0, 0, 64, 32});
            })[1].reads == std::vector<int>{map.id}, "A map of depth was not read");
    refuse([&](auto& recorder) { recorder.mark(map, {64, 32}).number(1); });
    drawnLevels();
    try {
        gpu.fill(tables, 0, program, std::array{gpu.source(marked, rhi::Plane::stencil), gpu.source(marked, rhi::Plane::depth)});
    } catch (const std::logic_error&) {
        return;
    }
    throw std::runtime_error("A stencil was read as a depth");
}

// One buffer that holds the constants of several steps, some of them from the graphics card.
void constantsInParts() {
    constexpr std::array slots{rhi::Slot{.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
                               rhi::Slot{.number = 1, .access = rhi::BindingAccess::storageWrite}};
    Recorded gpu;
    const auto kernel = gpu.kernel({"step", "step", "Step", slots});
    const auto constants = gpu.buffer({.bytes = 512, .label = "Constants", .zeroed = true, .constants = true}), out = gpu.buffer({.bytes = 16, .label = "Out"}),
               plain = gpu.buffer({.bytes = 512, .label = "Not for constants"});
    auto tables = gpu.tables({3, slots});
    for (const unsigned step : {0u, 1u})
        gpu.fill(tables, step, kernel, std::array{gpu.part(gpu.source(constants), step * 256, 16), gpu.source(out)});
    bool refused = false;
    try {
        gpu.fill(tables, 2, kernel, std::array{gpu.source(plain), gpu.source(out)});
    } catch (const std::logic_error&) {
        refused = true;
    }
    require(refused, "A program took constants from any buffer");
    const std::array<unsigned, 4> first{1, 2, 3, 4};
    const std::array<unsigned, 2> second{5, 6};
    const Recorded::Source other{.id = -1};
    const auto bytes = [](const auto& numbers) { return std::as_bytes(std::span(numbers)); };
    Recorded::Recorder recorder(gpu);
    recorder.zero(constants);
    recorder.load(gpu, constants, std::array{rhi::Piece<Recorded>{.at = 0, .bytes = bytes(first)}, rhi::Piece<Recorded>{.at = 256, .bytes = bytes(second)},
                                             rhi::Piece<Recorded>{.at = 264, .from = &other, .size = 8}});
    recorder.begin("Steps");
    for (const unsigned step : {0u, 1u}) {
        recorder.order(std::array{rhi::Change<Recorded>{.buffer = &out, .from = step ? rhi::State::write : rhi::State::none, .to = rhi::State::write}});
        recorder.dispatch(kernel, tables, step, {1, 1});
    }
    recorder.order(std::array{rhi::Change<Recorded>{.buffer = &out, .from = rhi::State::write, .to = rhi::State::read}});
    recorder.end();
    recorder.done();
    require((recorder.work[2].block<std::array<unsigned, 4>>() == first), "The first step has other constants");
    require((recorder.work[3].block<std::array<unsigned, 4>>()[1] == 6), "The second step has other constants");
}

// Several small things in one target: each has a table and a part of it, and the first stage finds their corners.
void severalDraws() {
    constexpr std::array slots{rhi::Slot{.number = 0, .access = rhi::BindingAccess::uniform, .block = true},
                               rhi::Slot{.number = 1, .access = rhi::BindingAccess::storageRead}};
    constexpr std::array<rhi::Slot, 1> writes{rhi::Slot{.number = 1, .access = rhi::BindingAccess::storageWrite}};
    constexpr std::array sees{rhi::Slot{.number = 1, .access = rhi::BindingAccess::sample}};
    Recorded gpu;
    rhi::ScreenDesc desc{.vertex = "vs", .pixel = "ps", .slots = slots, .target = rhi::Format::rgba16f, .blend = rhi::Blend::layer, .corners = true};
    const auto small = gpu.screen(desc);
    desc.strip = true;
    const auto band = gpu.screen(desc);
    desc = {.vertex = "vs", .pixel = "over", .slots = sees, .target = rhi::Format::rgba16f, .blend = rhi::Blend::layer};
    const auto over = gpu.screen(desc);
    const auto fly = gpu.kernel({"fly", "fly", "Fly", writes});
    const auto image = gpu.image({{64, 32}, rhi::Format::rgba16f, "Layer", 1, true});
    const auto sparks = gpu.buffer({.bytes = 256, .label = "Sparks", .corners = true}), other = gpu.buffer({.bytes = 256, .label = "Not for corners"});
    auto block = gpu.block({.bytes = 16, .label = "Two sizes"});
    constexpr std::array<std::byte, 16> sizes{};
    const auto here = gpu.write(block, sizes, false);
    auto tables = gpu.tables({3, slots}), flight = gpu.tables({2, writes}), seen = gpu.tables({1, sees});
    gpu.fill(tables, 0, small, std::array{here, gpu.source(sparks)});
    gpu.fill(tables, 1, small, std::array{here, gpu.source(sparks)});
    gpu.fill(tables, 2, small, std::array{here, gpu.source(other)});
    gpu.fill(flight, 0, fly, std::array{gpu.source(sparks)});
    gpu.fill(flight, 1, fly, std::array{gpu.source(other)});
    gpu.fill(seen, 0, over, std::array{gpu.source(image)});
    const auto record = [&](auto steps) {
        Recorded::Recorder recorder(gpu);
        recorder.begin("Draws");
        for (const auto* buffer : {&sparks, &other})
            recorder.order(std::array{rhi::Change<Recorded>{.buffer = buffer, .from = rhi::State::none, .to = rhi::State::write}});
        recorder.dispatch(fly, flight, 0, {1, 1}), recorder.dispatch(fly, flight, 1, {1, 1});
        for (const auto* buffer : {&sparks, &other})
            recorder.order(std::array{rhi::Change<Recorded>{.buffer = buffer, .from = rhi::State::write, .to = rhi::State::read}});
        steps(recorder);
        recorder.end();
        recorder.done();
        ++gpu.world->frame;
        return std::vector(recorder.work.begin() + 2, recorder.work.end());
    };
    const auto refuse = [&](auto steps) {
        try {
            (void)record(steps);
        } catch (const std::logic_error&) {
            ++gpu.world->frame; // Without what that frame left open.
            for (const auto* buffer : {&sparks, &other})
                gpu.world->items.at(buffer->id).parts = {{}};
            return;
        }
        throw std::runtime_error("A wrong draw was recorded");
    };
    const auto target = gpu.target(image);
    constexpr rhi::Vertices quads{6, 40};
    const auto work = record([&](auto& recorder) {
        recorder.open(target, {60, 30});
        recorder.draw(small, tables, 0, quads, {4, 4, 16, 16});
        recorder.draw(small, tables, 1, rhi::Vertices{}, {0, 0, 60, 30});
        recorder.close(target);
        recorder.draw(over, seen, 0, {-1, rhi::Format::rgba16f}, {0, 0, 64, 32}); // It rests after that.
    });
    require(work.size() == 4 && work[0].cleared && work[0].writes == std::vector<int>{image.id} && work[1].vertices.each == 6 &&
                work[1].vertices.many == 40 && work[1].area.left == 4 && work[1].writes == work[0].writes && work[2].vertices.each == 3 &&
                work[3].reads == std::vector<int>{image.id}, "Several draws in one target lost their order or their size");
    // What an adapter lends keeps what is in it.
    require(!record([&](auto& recorder) {
                 const Recorded::Target lent{-1, rhi::Format::rgba16f};
                 recorder.open(lent, {64, 32}), recorder.draw(small, tables, 0, quads, {0, 0, 1, 1}), recorder.close(lent);
             })[0].cleared, "Zeros replaced a picture that an adapter lent");
    constexpr rhi::Vertices four{4, 40}; // Two triangles, where a program makes a strip.
    require(record([&](auto& recorder) {
                recorder.open(target, {64, 32}), recorder.draw(band, tables, 0, four, {0, 0, 8, 8}), recorder.close(target);
            })[1].vertices.each == 4, "A strip lost its corners");
    // A program that counts them says where Direct3D 12 puts the number of the first one.
    constexpr std::array numbers{rhi::Slot{.number = 0, .access = rhi::BindingAccess::uniform}, slots[1]};
    desc = {.vertex = "vs", .pixel = "sheet", .slots = numbers, .target = rhi::Format::rgba16f, .blend = rhi::Blend::stack,
            .constantBytes = 16, .corners = true, .from = 2};
    const auto counts = gpu.screen(desc);
    auto counted = gpu.tables({2, numbers, 16});
    std::array<unsigned, 4> words{7, 7, 0, 7};
    for (unsigned i = 0; i < 2; ++i, ++words[2])
        gpu.fill(counted, i, counts, std::array{gpu.source(sparks)}), gpu.constants(counted, i, std::as_bytes(std::span(words)));
    const auto later = [&](const auto& program, auto& table, unsigned index) {
        return [&, index](auto& recorder) { recorder.open(target, {64, 32}), recorder.draw(program, table, index, {6, 2, 38}, {0, 0, 8, 8}), recorder.close(target); };
    };
    require(record(later(counts, counted, 0))[1].vertices.first == 38, "A draw lost the number of its first quad");
    refuse(later(counts, counted, 1)); // Its own constants count as well.
    refuse(later(small, tables, 0));   // Direct3D 12 would start at zero.
    try {
        desc.from = 4;
        (void)gpu.screen(desc);
        throw std::runtime_error("A number without a word was accepted");
    } catch (const std::logic_error&) {
    }
    // Layers over each other, which keep what is left of the light behind all of them. A second image of the effect adds up.
    desc = {.vertex = "vs", .pixel = "layers", .slots = slots, .target = rhi::Format::rgba16f, .blend = rhi::Blend::through,
            .second = rhi::Format::rg16f, .corners = true};
    const auto layers = gpu.screen(desc);
    const auto clear = gpu.image({.size = {64, 32}, .format = rhi::Format::rgba16f, .label = "Layers", .drawn = true, .alpha = 1});
    const auto sum = gpu.image({.size = {64, 32}, .format = rhi::Format::rg16f, .label = "Sum of layers", .drawn = true});
    const auto both = record([&](auto& recorder) {
        const auto pair = gpu.target(clear, sum);
        recorder.open(pair, {60, 30});
        recorder.draw(layers, tables, 0, rhi::Vertices{}, {0, 0, 8, 8}), recorder.draw(layers, tables, 1, rhi::Vertices{}, {4, 4, 8, 8});
        recorder.close(pair);
    });
    require(both.size() == 3 && both[0].cleared && both[0].alpha == 1 && both[2].writes == std::vector<int>{clear.id, sum.id} && !work[0].alpha,
            "Two images of an effect take the same draws");
    refuse([&](auto& recorder) { recorder.open(gpu.target(sum, image), {64, 32}), recorder.draw(layers, tables, 0, rhi::Vertices{}, {0, 0, 8, 8}); }); // Dark.
    refuse([&](auto& recorder) { recorder.open(gpu.target(clear), {64, 32}), recorder.draw(layers, tables, 0, rhi::Vertices{}, {0, 0, 8, 8}); });      // Alone.
    refuse([&](auto&) { (void)gpu.target(sum, clear); }); // Zeros fill the second one.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}), recorder.draw(small, tables, 0, four, {0, 0, 8, 8}); });    // Half a triangle.
    refuse([&](auto& recorder) { recorder.draw(small, tables, 0, quads, {0, 0, 8, 8}); });                                    // Not open.
    refuse([&](auto& recorder) { recorder.open(target, {65, 32}); });                                                         // Too large.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}); });                                                         // Never closed.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}), recorder.open({-1, rhi::Format::rgba16f}, {64, 32}); });    // Two.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}), recorder.close({-1, rhi::Format::rgba16f}); });             // Another one.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}), recorder.dispatch(fly, flight, 0, {1, 1}); });              // In between.
    refuse([&](auto& recorder) { recorder.open(target, {60, 30}), recorder.draw(small, tables, 0, quads, {50, 0, 11, 8}); }); // Past its size.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}), recorder.draw(small, tables, 0, {6, 0}, {0, 0, 8, 8}); });  // Of nothing.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}), recorder.draw(small, tables, 2, quads, {0, 0, 8, 8}); });   // Of another buffer.
    refuse([&](auto& recorder) { recorder.open(target, {64, 32}), recorder.draw(over, seen, 0, rhi::Vertices{}, {0, 0, 8, 8}); });         // Reads itself.
}

void outlineEffect() {
    Recorded gpu;
    po::OutlinePass<Recorded> outlines;
    require(!outlines.ready() && !outlines.bytes(), "Outlines exist before they were asked for");
    outlines.create(gpu, 2, 4);
    require(outlines.ready() && gpu.kernels == 3 && !gpu.alive() && !outlines.bytes(),
            "A pipeline without an outlined draw made images");
    require(outlines.state(gpu) == rhi::Compiled::coming, "An outline can draw before its programs are ready");
    auto& programs = gpu.world->later;
    programs["outline-find4-ps"] = programs["outline-show-ps"] = rhi::Compiled::ready;
    require(outlines.state(gpu) == rhi::Compiled::coming, "One program that is missing does not hold an outline back");
    programs["outline-spread-ps"] = rhi::Compiled::ready;
    require(outlines.state(gpu) == rhi::Compiled::ready, "An outline never becomes ready");

    detail::OutlineWork work;
    work.area = {40, 30, 200, 100};
    work.draws = {5, 6, 9};
    work.runs = {{2, 0, 2}, {7, 2, 1}};
    work.frame.other = {3, .5f, 0, 0};
    const glm::uvec2 full{640, 360};
    std::vector<unsigned> drawn;
    const auto show = [&](unsigned view, int scene, float white, bool finish = true) {
        outlines.prepare(gpu, view, work, full, full, white > 0);
        Recorded::Recorder recorder(gpu);
        drawn.clear();
        int page = 0;
        const Recorded::Target shown{-9, white > 0 ? rhi::Format::rgba16f : rhi::Format::display};
        outlines.record(gpu, recorder, view, work, {6.f, 1.5f}, {scene}, shown, white,
                        [&](Recorded::Marks&, Recorded::Source constants) { page = constants.id; },
                        [&](Recorded::Marks&, auto shapes) { drawn.insert(drawn.end(), shapes.begin(), shapes.end()); });
        if (finish)
            recorder.done();
        const auto held = gpu.world->items.at(page).constants;
        detail::PageFrame constants;
        require(held.size() == sizeof(constants), "The marked draws have other constants");
        std::memcpy(&constants, held.data(), sizeof(constants));
        require(constants.motion.x == 6 && constants.motion.y == 1.5f, "The marked draws lost the time or the packed positions");
        return recorder.work;
    };
    const auto first = show(1, -1, 0);
    require(first.size() == 4 && first[0].kernel == "mark" && first[1].kernel == "outline-find4-ps" && first[2].kernel == "outline-spread-ps" &&
                first[3].kernel == "outline-show-ps", "The steps of an outline are out of order");
    require(first[0].numbers == std::vector<unsigned>{2, 7} && drawn == std::vector<unsigned>{5, 6, 9}, "A shape lost its number");
    const int marked = first[0].writes[0], found = first[1].writes[0], nearest = first[2].writes[0], block = first[1].reads[0];
    require(first[1].reads == std::vector<int>{block, marked, marked, -1} && first[2].reads == std::vector<int>{block, found} &&
                first[3].reads == std::vector<int>{block, found, nearest} && first[3].writes == std::vector<int>{-9}, "A step reads something else");
    require(first[1].area.left == 0 && first[1].area.width == 200 && first[3].area.left == 40 && first[3].area.top == 30 &&
                first[3].area.height == 100, "The outline is shown in another place");
    // 200 by 100 pixels stand in images of 288 by 128: four samples, a shape and a distance.
    require(outlines.bytes() == 288ull * 128 * (4 * 8 + 2 + 4), "Wrong memory of the images");

    // The other view reads another history and shares the images. A steady view binds nothing again.
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i) {
        gpu.next();
        (void)show(0, -2, 0);
        (void)show(1, -1, 0);
    }
    const int steady = gpu.fills;
    const long alive = gpu.alive();
    gpu.next();
    require(show(0, -2, 0)[1].reads[3] == -2 && gpu.fills == steady && gpu.alive() == alive && !gpu.waits, "A steady view makes something or waits");

    // A view that gives up its scene binds everything once more, without a wait for submitted work.
    outlines.forget(0);
    gpu.next();
    require(show(0, -2, 0)[1].reads[3] == -2 && gpu.fills == steady + 3 && gpu.alive() == alive && !gpu.waits,
            "A view held on to a scene that it gave up");

    // HDR has a program of its own, and its white reaches the constants of that frame.
    gpu.next();
    const auto bright = show(1, -1, 2.5f);
    require(gpu.kernels == 4 && bright[3].block<detail::OutlineFrame>().other.z == 2.5f && bright[3].block<detail::OutlineFrame>().other.x == 3 &&
                first[3].block<detail::OutlineFrame>().other.z == 0, "An HDR window has the wrong white");

    // A larger shape needs other images.
    work.area = {0, 0, 600, 300};
    gpu.next();
    const auto large = show(1, -1, 0);
    require(gpu.waits == 1 && gpu.alive() == alive && large[1].reads[1] != marked && outlines.bytes() == 640ull * 360 * (4 * 8 + 2 + 4),
            "Larger outlines did not replace the images");
    gpu.next();
    gpu.idle();
    outlines.release(1);
    require(gpu.alive() == alive - 2 * int(Recorded::flights), "A released view kept its constants");

    // A broken list of shapes leaves the picture alone.
    work.runs.back().count = UINT32_MAX;
    gpu.next();
    rejects([&] { (void)show(0, -2, 0, false); });
}

void debugShapes() {
    Recorded gpu;
    using Pass = po::DebugPass<Recorded>;
    Pass shapes;
    require(!shapes.ready() && !shapes.bytes(), "Debug shapes exist before they were asked for");
    shapes.forget(0);
    shapes.create(gpu, 2);
    require(shapes.ready() && gpu.kernels == 1 && !gpu.alive() && !shapes.bytes(), "A pipeline that shows no shape takes memory for them");

    detail::DebugWork work;
    work.frame.size = {640, 360, 0, 500};
    work.records.resize(3);
    work.records[2].width = 4;
    const auto show = [&](unsigned view, int scene, float white = 0, bool hdr = false) {
        shapes.prepare(gpu, view, work, hdr, white);
        Recorded::Recorder recorder(gpu);
        shapes.record(gpu, recorder, view, {scene}, {-9, hdr ? rhi::Format::rgba16f : rhi::Format::display});
        recorder.done();
        require(recorder.work.size() == 2 && recorder.work[0].kernel == "open" && recorder.labels == std::vector<std::string>{"Debug shapes"},
                "All shapes are one draw with a name");
        return recorder.work[1];
    };
    const auto held = [&](int records) {
        std::vector<raysynapse::render::DebugRecord> all(work.records.size());
        std::memcpy(all.data(), gpu.world->items.at(records).constants.data(), std::span(all).size_bytes());
        return all;
    };
    const auto first = show(1, -1);
    require(first.kernel == "debug-draw-ps" && first.vertices.each == 6 && first.vertices.many == 3 && first.area == rhi::Area{0, 0, 640, 360} &&
                first.reads.size() == 3 && first.reads[2] == -1 && first.writes == std::vector<int>{-9}, "Six corners for each shape, over the whole view");
    require(held(first.reads[1])[2].width == 4 && first.block<detail::DebugFrame>().size == glm::vec4(640, 360, 0, 500) && shapes.bytes() == 4096,
            "The draw got other shapes");

    // Two views of one frame each have their own shapes. A steady view makes and binds nothing.
    for (unsigned i = 0; i < 2 * Recorded::flights; ++i) {
        gpu.next();
        const auto one = show(0, -2), other = show(1, -1);
        require(one.reads[1] != other.reads[1] && one.reads[0] != other.reads[0], "Two views share their shapes");
    }
    const int steady = gpu.fills;
    const long alive = gpu.alive();
    gpu.next();
    (void)show(0, -2), (void)show(1, -1);
    require(gpu.fills == steady && gpu.alive() == alive && !gpu.waits, "A steady view makes something or waits");

    // More shapes than there is room for. Without memory the last ones still fit, and nothing waits.
    work.records.resize(100);
    gpu.next();
    gpu.refuse = 1;
    rejects<std::runtime_error>([&] { shapes.prepare(gpu, 1, work, false, 0); });
    work.records.resize(3);
    require(show(1, -1).reads[1] == first.reads[1], "A refusal takes the old buffer away");
    work.records.resize(100);
    gpu.next();
    const auto larger = show(1, -1);
    require(larger.reads[1] != first.reads[1] && larger.vertices.many == 100 && shapes.bytes() == 4096 + 8192, "A longer list did not get its room");
    for (unsigned i = 0; i <= Recorded::flights; ++i)
        gpu.next(), (void)show(1, -1);
    require(gpu.alive() == alive && !gpu.waits, "The shorter buffer stays, or something waited");

    // An HDR window has a program of its own and its white in the constants.
    gpu.next();
    require(show(1, -1, 2.5f, true).block<detail::DebugFrame>().size.z == 2.5f && gpu.kernels == 2, "An HDR window has the wrong white");
    gpu.next();
    require(show(1, -1).block<detail::DebugFrame>().size.z == 0 && gpu.kernels == 2, "The white stays after HDR");
    // An abandoned list takes nothing with it.
    gpu.abandon();
    require(show(1, -1).reads[1] == larger.reads[1], "A frame after a list that was given up");

    Recorded other;
    Pass last;
    last.create(other, 1);
    const auto over = [&](Recorded::Source scene) {
        scene.id = -1;
        last.prepare(other, 0, work, false, 0);
        Recorded::Recorder recorder(other);
        last.record(other, recorder, 0, scene, {-9, rhi::Format::display});
    };
    require(!comesBack(other, over, [] {}), "The test does not see who holds on to a scene");
    require(comesBack(other, over, [&] { last.forget(0); }) && !other.waits, "A view holds on to a scene that it gave up");
}

void bloomEffect() {
    Recorded gpu;
    po::BloomPyramid<Recorded> bloom;
    require(!bloom.ready(), "Bloom exists before it was asked for");
    bloom.create(gpu, 2);
    require(bloom.ready() && !gpu.alive() && !gpu.waits, "Views without bloom must cost nothing");

    const auto show = [&](unsigned slot, const Recorded::Source& picture) {
        Recorded::Recorder recorder(gpu);
        bloom.record(gpu, recorder, slot, picture);
        recorder.done();
        require(recorder.labels == std::vector<std::string>{"Bloom pyramid"}, "The pyramid has another name");
        gpu.next();
        return std::move(recorder.work);
    };
    const Recorded::Source picture{-1}, history{-2};
    const auto& sum = bloom.prepare(gpu, 1, {1280, 720});
    const int count = int(po::Bloom({1280, 720}).steps().size());
    require(gpu.alive() == count && gpu.fills == count - 1 && !gpu.waits, "Unexpected work for the first frame");
    require(sum.size == rhi::Extent{640, 360}, "The sum is not half the size of the view");

    // Each step reads complete images that an earlier step or the scene wrote.
    const auto first = show(1, picture);
    require(int(first.size()) == count, "The pyramid is not complete");
    std::vector<int> written{picture.id};
    for (const auto& step : first) {
        for (const int read : step.reads)
            require(std::ranges::find(written, read) != written.end(), "A step reads an image before it is written");
        require(step.writes.size() == 1 && std::ranges::find(written, step.writes[0]) == written.end(), "An image was written twice");
        written.push_back(step.writes[0]);
    }
    require(first.back().writes[0] == sum.id && first.front().kernel == "bloom-down" && first.back().kernel == "bloom-up",
            "The last step does not write the sum");

    // Each frame in flight has a table for the first step. After those, a steady view fills nothing.
    const auto flights = int(Recorded::flights);
    for (int i = 0; i < 2 * flights; ++i) {
        require(&bloom.prepare(gpu, 1, {1280, 720}) == &sum, "A steady view made something");
        (void)show(1, picture);
    }
    require(gpu.fills == count - 1 + flights && gpu.alive() == count && !gpu.waits, "A steady view filled a table again");
    // Another picture in each frame, as many as there are. Only the first step changes, and nothing waits.
    for (int i = 0; i < 2 * flights; ++i) {
        const auto work = show(1, {history.id - i});
        require(work[0].reads == std::vector{history.id - i, history.id - i} && work[1].reads == first[1].reads,
                "The view reads the wrong picture");
    }
    require(gpu.fills == count - 1 + 3 * flights && !gpu.waits && gpu.alive() == count, "Another picture rebuilt the pyramid");

    // A picture that its owner releases. Without `unbind` the test reports the remaining references.
    const auto lent = [&](const Recorded::Source& from) {
        auto source = from;
        source.id = history.id;
        (void)show(1, source);
    };
    const auto waits = gpu.waits;
    require(!test::comesBack(gpu, lent, [] {}), "The test does not see who holds on to a picture");
    require(test::comesBack(gpu, lent, [&] { bloom.unbind(1); }) && gpu.waits == waits, "The bloom keeps a picture that is gone");
    require(show(1, picture).front().reads[0] == picture.id, "The view shows a picture that is gone");

    // Another view, another size, and views that go away.
    (void)bloom.prepare(gpu, 0, {64, 64});
    (void)show(0, picture);
    const auto both = gpu.alive();
    (void)bloom.prepare(gpu, 1, {641, 359});
    require(gpu.waits == 1 && gpu.alive() < both + count, "A new size kept the old images");
    bloom.release(gpu, 1);
    bloom.release(gpu, 0);
    require(!gpu.alive() && gpu.waits == 3, "A released view kept images");
    bloom.release(gpu, 0);
    require(gpu.waits == 3, "An empty view waited");
    // One level has nothing to add up.
    require(bloom.prepare(gpu, 0, {1, 1}).size == rhi::Extent{1, 1} && show(0, picture).size() == 1, "A view of one level");
}

void displayState() {
    constexpr po::Formats formats{"FP16", "RGBA8"};
    constexpr detail::DisplayProbe bright{.hdr = true, .peak = 445}, plain{.peak = 300, .reason = "Not in HDR mode"},
        failed{.reason = "No answer", .failed = true};
    const Output automatic{.hdr = Hdr::available};
    const auto sdr = po::state({}, {}, {}, true, formats);
    require(!sdr.hdr && sdr.format == "RGBA8" && !sdr.paperWhite && !sdr.peak && sdr.reason.empty(), "Off is not plain SDR");

    const auto high = po::state(automatic, bright, sdr, true, formats);
    require(high.hdr && high.format == "FP16" && high.paperWhite == 203 && high.peak == 445 && high.displayPeak == 445 &&
                high.reason.empty(), "An HDR display was not used at its own peak");

    // A failed query keeps HDR, its peak and format. The report names the failure.
    const auto kept = po::state(automatic, failed, high, true, formats);
    require(kept.hdr && kept.format == "FP16" && kept.peak == 445 && kept.displayPeak == 445 && kept.reason == "No answer",
            "A failed query changed the picture");
    unsigned checks = 0;
    for (unsigned frame = 1; frame < 30; ++frame)
        require(!po::checkDisplay(automatic.hdr, true, checks), "A failed query was asked again too soon");
    require(po::checkDisplay(automatic.hdr, true, checks), "A failed query was never asked again");
    require(po::state(automatic, bright, kept, true, formats).reason.empty(), "The failure stayed after an answer");
    const auto waiting = po::state(automatic, failed, sdr, true, formats);
    require(!waiting.hdr && waiting.format == "RGBA8" && waiting.reason == "No answer", "A failed query switched HDR on");
    // The host can still change its own values while the display does not answer.
    const auto dimmer = po::state({.hdr = Hdr::available, .paperWhite = 160, .peak = 400}, failed, high, true, formats);
    require(dimmer.hdr && dimmer.paperWhite == 160 && dimmer.peak == 400, "A failed query swallowed the request");

    // The display really left HDR mode.
    const auto lost = po::state(automatic, plain, high, true, formats);
    require(!lost.hdr && lost.format == "RGBA8" && !lost.peak && lost.displayPeak == 300 && lost.reason == "Not in HDR mode",
            "An SDR display kept the HDR picture");

    // The surface cannot present the format, whatever the display says.
    for (const auto& found : {bright, failed}) {
        const auto refused = po::state(automatic, found, high, false, formats);
        require(!refused.hdr && refused.format == "RGBA8" && refused.reason.find("scRGB") != std::string::npos,
                "An unready surface kept HDR");
    }
    require(po::state(automatic, plain, high, false, formats).reason == "Not in HDR mode", "The first reason was hidden");
    rejects([&] { (void)po::state({.hdr = Hdr::always}, bright, high, false, formats); });

    const auto forced = po::state({.hdr = Hdr::always, .paperWhite = 1000, .peak = 0}, plain, sdr, true, formats);
    require(forced.hdr && forced.peak == 1000 && forced.reason.empty(), "Forced HDR needs no HDR display");
    require(po::state({.hdr = Hdr::always}, {}, sdr, true, formats).peak == detail::fallbackPeak, "Lost the fallback peak");
    require(po::state({}, bright, high, true, formats).reason.empty() && !po::state({}, failed, high, true, formats).hdr,
            "Off kept the HDR format");
}

void bloomSchedule() {
    rejects([] { (void)po::Bloom({0, 4}); });
    rejects([] { (void)po::Bloom({1, 16u * 65535 + 1}); });
    const po::Bloom one({1, 1}), odd({65, 33}), wide({3840, 2160});
    require(one.steps().size() == 1 && one.steps().front().source == po::Bloom::picture &&
                one.steps().front().detail == po::Bloom::picture && one.steps().front().groups() == rhi::Extent{1, 1},
            "Single level must read the source twice");
    require(wide.steps().size() == 11 && wide.steps().back().to == rhi::Extent{1920, 1080},
            "Six-level bloom must finish at half resolution");
    const std::array<rhi::Extent, 5> sizes{{{33, 17}, {17, 9}, {9, 5}, {17, 9}, {33, 17}}};
    require(odd.matches(65, 33) && !odd.matches(65, 34) && odd.steps().size() == sizes.size(),
            "Resize must rebuild the pyramid");
    for (unsigned i = 0; i < sizes.size(); ++i) {
        const auto& step = odd.steps()[i];
        const auto prev = i ? i - 1 : po::Bloom::picture;
        require(step.index == i && step.source == prev && step.detail == (i < 3 ? prev : 4 - i) &&
                    step.up() == (i >= 3) && step.to == sizes[i] &&
                    step.from == (i ? sizes[i - 1] : rhi::Extent{65, 33}),
                "Wrong bloom attachment, direction or extent");
        const auto size = step.constants();
        require(size[0] == float(step.from.width) && size[3] == 1.f / float(step.from.height) &&
                    size[4] == float(sizes[i].width) && size[7] == 1.f / float(sizes[i].height) &&
                    step.groups() == rhi::Extent{sizes[i].width / 8 + 1, sizes[i].height / 8 + 1},
                "Bloom constants or work groups no longer match their image");
    }
    require(wide.steps().front().groups() == rhi::Extent{240, 135}, "Exact bloom group boundary");
}

void mapping() {
    Effects request;
    const po::Mapping window(request, 0, true, false, false), target(request, 1, true, false, false);
    require(window.linear(true) && !target.linear(true) && target.linear(true, true) && !window.linear(false),
            "HDR must not leak into a target");
    require(po::Mapping(request, 1, false, true, false).linear(true), "Rain needs a linear picture");
    request.finish.defocus = 1;
    require(!po::Mapping(request, 0, false, false, false).linear(true) &&
                po::Mapping(request, 0, false, false, true).linear(true),
            "Layered focus and compact resolve must stay distinct");
    request.finish.bloomFilter = BloomFilter::pyramid;
    request.finish.bloom = .5f;
    request.finish.sharpen = .75f;
    request.exposure.mode = ExposureMode::automatic;
    const po::Mapping active(request, 0, true, false, true);
    detail::Constants camera{};
    camera.finishTone = {1, 0, 1, 1};
    const auto frame = active.frame(camera, .5f, 2, false, 0, {65, 33}, 4, 2, 55);
    require(camera.temporal.w == 2 && frame.exposure.y == 1 && frame.display == glm::vec4(1, 4, 2, 1) &&
                frame.view == glm::uvec4(0, 65, 33, 3) && frame.frame.x == 55 &&
                std::bit_cast<float>(frame.frame.y) == .125f && std::bit_cast<float>(frame.frame.z) == .75f,
            "Meter, gain or finish packing changed");
    const auto cut = active.frame(camera, .5f, 2, true, 0, {65, 33}, 4, 2, 56, true);
    require(camera.temporal.w == -2 && cut.frame.w == 1, "Cut and borrowed history depth");
    raysynapse::render::ViewInput input{};
    request.exposure.mode = ExposureMode::manual;
    request.finish.layer = PictureLayer::normals;
    detail::revealLayer(input, request);
    const po::Mapping inspect(request, 1, true, false, true);
    require(!inspect.linear(true) && !inspect.pyramid && !inspect.defocused, "Picture inspection must bypass finishing");
    require(po::meter({32, 63}) == rhi::Extent{1, 2} && po::meter({1, 33}) == rhi::Extent{1, 2},
            "The meter misses pixels or runs empty groups");
}

// Another program can stand in for the display program only while the finish is a curve for each pixel.
void plainFinish() {
    const auto plain = [](auto&& change, unsigned slot = 0, bool high = false, bool drops = false) {
        Effects request;
        request.finish.filmic = true;
        change(request);
        return po::Mapping(request, slot, high, drops, true).plain();
    };
    const auto nothing = [](Effects&) {};
    require(plain(nothing) && plain(nothing, 1, true), "A curve alone is plain, on a window and on a target");
    require(plain([](Effects& e) { e.finish = {.temperature = .2f}; }) && plain([](Effects& e) { e.finish = {.contrast = 1.2f}; }) &&
                plain([](Effects& e) { e.finish = {.saturation = .5f}; }), "Each colour setting is plain");
    require(!plain([](Effects& e) { e.finish = {}; }), "A finish that does nothing has no curve");
    require(!plain(nothing, 0, true) && !plain(nothing, 0, false, true), "HDR and drops on the lens need the display program");
    const auto refused = [&](const char* what, auto&& change) { require(!plain(change), what); };
    refused("The graphics card sets the gain", [](Effects& e) { e.exposure.mode = ExposureMode::automatic; });
    refused("Bloom of the resolve reads neighbours", [](Effects& e) { e.finish.bloom = .1f; });
    refused("The bloom pyramid reads neighbours", [](Effects& e) { e.finish.bloom = .1f, e.finish.bloomFilter = BloomFilter::pyramid; });
    refused("Sharpening reads neighbours", [](Effects& e) { e.finish.sharpen = .1f; });
    refused("Focus reads neighbours", [](Effects& e) { e.finish.defocus = 1; });
    refused("A shutter reads neighbours", [](Effects& e) { e.finish.shutter = .5f; });
    refused("An inspection has codes of its own", [](Effects& e) { e.finish.debug = Finish::layers; });
    refused("A layer has codes of its own", [](Effects& e) { e.finish.layer = PictureLayer::normals; });
}

void extensions() {
    detail::Constants frame{};
    frame.reserved[2] = glm::vec4(77);
    ResolveFrame custom{.enabled = true};
    custom.parameters[8] = glm::vec4(19);
    const auto copy = po::resolveFrame(frame, {}, custom, {}, {});
    require(copy.reserved[2].x == 19 && copy.reserved[3].w == 1 && frame.reserved[2].x == 77,
            "Custom resolve overwrote camera data");
    const auto inactive = po::resolveFrame(frame, {}, {}, {}, {});
    const auto field = po::resolveFrame(frame, {}, {}, {}, {12, 16});
    require(inactive.reserved[3].w == 0 && field.reserved[2] == glm::vec4(12, 16, 1, 0),
            "Disabled custom and bypassed field resolve have distinct layouts");
    rejects([&] { (void)po::resolveFrame(frame, {}, custom, {}, {12, 16}); });
}

void finishing() {
    constexpr po::Surface native{12, {641, 479}, 28, true, 2.f};
    constexpr po::Surface canvas{12, {641, 479}, 28, true};
    constexpr po::Surface feed{13, {341, 219}, 8, false};
    constexpr po::Composition::Stages all{true, true, true, true};
    const glm::vec4 codes(1, .1f, 0, .35f);
    require(feed.clear(codes) == codes && canvas.clear(codes) == codes &&
                native.clear(codes) == po::clearColor(codes, 2),
            "HUD-only clear changed a canvas code or lost the native white scale");
    const auto host = native.host(LastPass::Frame{});
    require(host.width == 641 && host.height == 479 && host.format == 28 && host.hdr && host.white == 2 &&
                canvas.host(LastPass::Frame{}).white == 1 && !feed.host(LastPass::Frame{}).hdr,
            "Host callback received the wrong display parameters");
    require(po::foreground(true, true, false) && po::foreground(true, false, true) &&
                !po::foreground(true, false, false) && !po::foreground(false, true, true),
            "Only a reconstructed thin foreground draws after resolve");

    unsigned trace = 0;
    const auto record = [&](po::Surface target, bool window, std::uint64_t feedback, std::uint64_t intermediate,
                            po::Composition::Stages stages) {
        const po::Composition plan(target, window, feedback, intermediate, stages);
        const auto step = [&](unsigned id) { trace = 10 * trace + id; };
        plan.record([&] { step(1); }, [&] { step(2); }, [&] { step(3); }, [&] { step(4); }, [&] { step(5); });
    };
    auto invalid = native;
    invalid.extent.width = 0;
    rejects([&] { record(invalid, true, 2, 3, all); });
    invalid = native;
    invalid.format = 0;
    rejects([&] { record(invalid, true, 2, 3, all); });
    invalid = feed;
    invalid.scale = 1;
    rejects([&] { (void)invalid.clear(codes); });
    rejects([&] { record(native, false, 2, 3, all); });
    rejects([&] { record(native, true, 0, 3, all); });
    rejects([&] { record(native, true, 12, 3, all); });
    rejects([&] { record(native, true, 2, 12, all); });
    rejects([&] { record(native, true, 2, 2, all); });
    rejects([&] { record(native, true, 2, 0, all); });
    rejects([&] { record(canvas, true, 2, 0, {true, false, false, true, true}); });
    rejects([&] { record(canvas, true, 2, 0, {false, true, false, true, true}); });
    rejects([&] { record(canvas, true, 2, 0, {false, false, true, true, true}); });
    rejects([&] { record(canvas, true, 2, 0, {}); });
    record(feed, false, 2, 0, {});
    require(trace == 1, "An invalid output recorded something, or a direct one more than its resolve");
    record(native, true, 2, 3, all);
    record(canvas, true, 2, 0, {false, false, false, true, true});
    record(feed, false, 2, 0, {true, false, false, false});
    require(trace == 1123451512, "The order of resolve, foreground, precipitation, lens and mapping changed");

    // One stage after the other, so that a new member of Stages is among them. All but these three change the linear picture.
    using Stages = po::Composition::Stages;
    for (std::size_t i = 0; i < sizeof(Stages); ++i) {
        std::array<bool, sizeof(Stages)> one{};
        one[i] = true;
        auto stages = std::bit_cast<Stages>(one);
        const bool changes = !stages.foreground && !stages.linear && !stages.kept;
        require(stages.needsLinear() == changes, "A stage of the composition does not say that it needs a linear picture");
        if (!changes)
            continue;
        rejects([&] { record(feed, false, 2, 0, stages); });
        stages.linear = true;
        rejects([&] { record(feed, false, 2, 0, stages); });
        record(feed, false, 2, 3, stages);
        stages.foreground = true;
        require(stages.needsLinear(), "A foreground hides that another stage needs a linear picture");
    }
    require(!Stages{true, false, false, true, false}.needsLinear(), "A foreground alone asks for a linear picture");
}

void composition() {
    unsigned checks = 0;
    for (int i = 0; i < 29; ++i)
        require(!po::checkDisplay(Hdr::available, true, checks), "Display queried early");
    require(!po::checkDisplay(Hdr::available, false, checks) && !po::checkDisplay(Hdr::off, true, checks) &&
                po::checkDisplay(Hdr::available, true, checks) && po::checkDisplay(Hdr::always, false, checks, true),
            "Only windows advance polling, surface loss retries immediately");
    const glm::vec4 codes(1, .04045f, 0, .6f);
    const auto clear = po::clearColor(codes, 2);
    require(po::clearColor(codes, 0) == codes && clear == glm::vec4(2, .04045f / 12.92f * 2, 0, .6f),
            "HDR clear must use linear white and preserve alpha");

    const auto order = [](const po::Overlays& over) {
        std::string steps;
        over.record([&] { steps += 'o'; }, [&] { steps += 'd'; }, [&] { steps += 'h'; }, [&] { steps += 'l'; });
        return steps;
    };
    const po::Overlays window(0, true, true, true, true), target(2, true, true, true, true),
        panel(0, false, false, true, false), host(0, false, false, false, true);
    require(order(window) == "odhl" && order(target) == "od" && order(panel) == "h" && order(host) == "l" && !target.last &&
                order(po::Overlays(0, false, false, false, false)).empty(),
            "Wrong window, target or foreground composition");
    rejects([] { (void)po::Overlays(maxTargets + 1, false, false, false, false); });
    unsigned recorded = 0, closed = 0, submitted = 0;
    const auto render = [&](bool fail) {
        po::borrowedPass([&] {
            const auto draw = [&] { ++recorded; };
            window.record(draw, draw, draw, [&] {
                if (fail)
                    throw std::runtime_error("Host callback failed");
                ++recorded;
            });
        }, [&] { ++closed; });
        ++submitted;
    };
    try {
        render(true);
    } catch (const std::runtime_error&) {
        require(recorded == 3 && order(window) == "odhl", "Host failure must not consume the next plan");
    }
    require(closed == 1 && submitted == 0, "Throwing host left its pass open or submitted an incomplete picture");
    render(false);
    require(closed == 2 && submitted == 1 && recorded == 7, "Retry did not record and close exactly once");
    detail::OutlineWork marks;
    marks.draws = {5, 6, 9};
    marks.runs = {{2, 0, 2}, {7, 2, 1}};
    unsigned seen = 0;
    po::marks(marks, [&](unsigned stencil, auto ids) {
        require(seen ? stencil == 7 && ids.front() == 9 : stencil == 2 && ids.size() == 2 && ids.front() == 5,
                "Outline batches lost their stencil reference");
        ++seen;
    });
    require(seen == 2, "Outline runs merged");
    marks.runs.back().count = UINT32_MAX;
    rejects([&] { po::marks(marks, [&](unsigned, auto) { ++seen; }); });
    require(seen == 2, "Malformed outline was partially recorded");
}
void submittedViews() {
    using Result = passes::Submission;
    using Source = Result::Pending::Source;
    UpscaleState state{};
    state.active = UpscaleActive::fsr31;
    state.historyFrames = 7;
    state.support.dlss.available = state.support.fsrRuntime.available = true;
    Result surface{Result::Pending{}};
    surface.pending.report(state);
    require(!surface.picture && state.reason == UpscaleReason::none && state.historyFrames == 7,
            "An absent surface published a picture or changed its history");
    Result camera{Result::Pending{Source::camera, UpscaleReason::none, "Compiling"}};
    camera.pending.report(state);
    require(!camera.picture && state.preparing && state.reason == UpscaleReason::notPrepared &&
                state.detail == "Compiling" && state.active == UpscaleActive::fsr31,
            "The pending camera lost the last active provider");
    Result::Pending{Source::camera, UpscaleReason::programMissing, "No camera"}.report(state);
    require(!state.preparing && state.reason == UpscaleReason::programMissing && state.support.dlss.available,
            "A camera refusal changed a vendor capability");
    Result::Pending{Source::dlss, UpscaleReason::evaluationFailed, "DLSS"}.report(state);
    require(!state.support.dlss.available && state.support.fsrRuntime.available &&
                state.support.dlss.detail == "DLSS" && state.historyFrames == 7, "Wrong vendor retired");
    Result::Pending{Source::fsrRuntime, UpscaleReason::memoryRefused, "Runtime"}.report(state);
    require(!state.support.fsrRuntime.available && state.support.fsrRuntime.detail == "Runtime" &&
                state.support.dlss.detail == "DLSS", "Second refusal overwrote the first provider");

    const auto wanted = int(PictureLayer::baseColor);
    Result first{Result::Picture{.layer = Result::selectLayer(wanted, false)}};
    require(first.picture->layer == PictureLayer::finished && !camera.picture,
            "A layer still compiling appeared in the submitted report");
    require(Result::selectLayer(int(PictureLayer::overdraw), false) == PictureLayer::overdraw,
            "Ordinary layers must not wait on inspection shaders");
    Result accepted{Result::Picture{.layer = Result::selectLayer(wanted, true)}};
    require(accepted.picture->layer == PictureLayer::baseColor && first.picture->layer == PictureLayer::finished,
            "A warmed layer changed the earlier picture");
    auto& picture = accepted.picture.value();
    detail::OutlineWork marked;
    marked.draws = {3, 5};
    marked.area = {8, 4, 32, 16};
    require(picture.outlines(marked, 4) == OutlineState{.samples = 4}, "Outlines that no pass drew were reported");
    picture.outlined = true;
    require(picture.outlines(marked, 4) == OutlineState{2, {8, 4, 32, 16}, 4}, "Lost the outlines that were drawn");
    require(picture.technique(true, true) == DiffuseTechnique::probes &&
                picture.technique(true, false) == DiffuseTechnique::surface,
            "Stock diffuse selection disagrees with the packet");
    picture.diffuse = DiffuseTechnique::hardwareProbes;
    require(picture.technique(false, true) == DiffuseTechnique::off &&
                picture.technique(true, true) == DiffuseTechnique::hardwareProbes, "Lost actual probe selection");
    OpenSkyState sky{};
    unsigned recent = 0;
    picture.sky = {1024, 3, true, true, {}};
    picture.sky.publish(sky, recent);
    require(recent == 0 && !sky.cloudsComing, "Disabled sky reported pending clouds or underflowed history");
    sky.asked = raysynapse::render::SkyTier::medium;
    picture.sky.publish(sky, recent);
    require(recent == 60 && sky.cloudsComing && sky.lightAge == 3 && sky.bytes == 1024, "Lost sky accounting");
    picture.sky.cloudy = false;
    picture.sky.fault = "Rejected";
    picture.sky.publish(sky, recent);
    require(recent == 59 && !sky.cloudsComing && sky.reason.ends_with("Rejected"), "Cloud failure did not settle");
}

} // namespace

int main() try {
    submittedViews();
    bloomEffect();
    programsLater();
    screenDraws();
    severalDraws();
    constantsInParts();
    outlineEffect();
    debugShapes();
        displayState();
    bloomSchedule();
    mapping();
    plainFinish();
    extensions();
    finishing();
    composition();
    std::cout << "Output, bloom, resolve and overlay schedule checks passed\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
