// SPDX-License-Identifier: MIT
#include "draw-lists.hpp"
#include "recorded-draws.hpp"
#include "recorded.hpp"
#include <iostream>
#include <string_view>

namespace {
using namespace raysynapse::gpu;
using test::require;
using Record = test::RecordedDraws;
using enum Record::Kind;

template<class Test>
void refuse(std::string_view reason, Test check) {
    try {
        check();
    } catch (const std::logic_error& issue) {
        if (issue.what() == reason)
            return;
        throw;
    }
    throw std::runtime_error("The stand-in took a wrong draw");
}

// Programs and tables have the number of their material and one more. Those for collected triangles come 10 later.
raysynapse::gpu::rhi::Surface<Record> surface(unsigned material, bool gathered) {
    if (material == test::DrawLists::missing)
        return {};
    const int id = int(material) + (gathered ? 11 : 1);
    return {{id, id, gathered}, {id, id}};
}

void direct() {
    test::DrawLists lists;
    Record to;
    lists.record(to, lists.all, surface);
    to.done();
    require(to.calls == std::vector<Record::Call>{{program, 1}, {table, 1}, {scene, 0, 3}, {scene, 3, 1}, {program, 2}, {table, 2},
                                                  {scene, 4, 2}, {program, 3}, {table, 3}, {scene, 6, 1}, {scene, 7, 1}, {end}},
            "Each material binds once, copies draw at once, and a material without a program draws nothing");
    require(lists.counts == FrameStats::Pass{9, 6, 900, 4}, "The counts are those of the lists");
    Record none;
    lists.record(none, {}, surface);
    none.done();
    require(none.calls == std::vector<Record::Call>{{end}}, "An empty list costs nothing");
}

void tested() {
    test::DrawLists lists;
    lists.test(hidden::FIRST, 0b0100'0101);
    Record first(&lists.plan);
    lists.record(first, lists.all, surface, true);
    first.done();
    require(first.calls == std::vector<Record::Call>{{program, 1}, {table, 1}, {expected, 0, 2}, {program, 2}, {table, 2},
                                                     {program, 3}, {table, 3}, {scene, 6, 1}, {end}},
            "The first round draws what the last frame showed");
    lists.plan.enter(hidden::SECOND);
    Record second(&lists.plan);
    lists.record(second, lists.all, surface, true);
    second.done();
    require(second.calls == std::vector<Record::Call>{{program, 1}, {table, 1}, {counted, 0}, {counted, 1}, {program, 2}, {table, 2},
                                                      {counted, 2}, {program, 3}, {table, 3}, {counted, 3}, {end}},
            "The second round draws what the graphics card counts");
}

void collected() {
    using enum clusters::Current::Rounds;
    constexpr auto at = [](unsigned draw) { return 4ull * clusters::DRAW_ARGS + 20ull * draw; };
    test::DrawLists lists;
    const auto ids = lists.with();
    const auto run = [&](clusters::Current::Rounds rounds, bool tests = false) {
        lists.collect(rounds);
        Record to(&lists.plan, lists.argumentBytes);
        lists.record(to, ids, surface, tests, true);
        to.done();
        return to.calls;
    };
    require(run(second) == std::vector<Record::Call>{{program, 15}, {table, 15}, {gathered, at(2)}, {program, 16}, {table, 16},
                                                     {gathered, at(3)}, {end}},
            "Without an object test the second round has clusters alone");
    const auto calls = run(both);
    require(calls.size() == 11 + 8 + 1 && calls[11] == Record::Call{program, 15} && calls[13] == Record::Call{gathered, at(0)} &&
                calls[14] == Record::Call{gathered, at(2)} && calls[17] == Record::Call{gathered, at(1)},
            "Clusters follow the ordinary draws, both rounds of a bin together");
    require(run(none).size() == 1, "A view that skips its clusters draws nothing");
    lists.test(hidden::SECOND, 0);
    require(run(second, true).front() == Record::Call{program, 1}, "The object test keeps its own second round");
}

// The layers of the shadow pages: the same materials again and again within one recording.
void remembered() {
    test::DrawLists lists;
    passes::SurfaceTable<Record> table;
    unsigned looked = 0, refused = 6;
    std::vector<int> programs{1, 2, 3, 0, 5, 6}; // Of each material. Material 3 has none yet.
    const auto layers = [&](unsigned many) {
        table.begin(lists.scene.materials.size());
        Record to;
        for (looked = 0; many; --many)
            lists.record(to, lists.all, [&](unsigned material, bool) {
                return table.get(material, [&](auto& surface) {
                    require(!surface.program.id && !surface.table.id, "A material finds what another edit left");
                    ++looked, surface.program.id = programs[material];
                    if (material == refused)
                        throw std::runtime_error("No memory for a program");
                    surface = {{programs[material], 1}, {programs[material], 1}};
                });
            });
        std::vector<std::uint64_t> drawn;
        for (const auto& call : to.calls)
            if (call.kind == program)
                drawn.push_back(call.what);
        return drawn;
    };
    require(layers(3) == std::vector<std::uint64_t>{1, 2, 3, 1, 2, 3, 1, 2, 3} && looked == 4, "One recording looks once at each material");
    programs[1] = 20; // An edit of a material, or another program for it.
    programs[3] = 40; // A program that came later.
    require(layers(2) == std::vector<std::uint64_t>{1, 20, 3, 40, 1, 20, 3, 40} && looked == 4, "An edit reaches the next recording");
    refused = 1;
    try {
        (void)layers(1);
        require(false, "A failure has to reach the caller");
    } catch (const std::runtime_error& issue) {
        require(std::string_view(issue.what()) == "No memory for a program", issue.what());
    }
    refused = 6;
    require(layers(1) == std::vector<std::uint64_t>{1, 20, 3, 40}, "A failure leaves nothing behind");
    lists.scene.materials.resize(9), programs.resize(9, 9);
    lists.scene.draws[0].material = 8;
    require(layers(1).front() == 9, "A new material has a place");
    table.begin(8);
    try {
        (void)table.get(8, [](auto&) {});
    } catch (const std::out_of_range&) {
        return;
    }
    require(false, "A material that is gone has no surface");
}

// An effect numbers what the scene leaves in its depth and stencil image: one list for each number, one recorder for all.
void marks() {
    test::DrawLists lists;
    test::Recorded gpu;
    const auto image = gpu.image({{64, 32}, rhi::Format::depthStencil, "Marks", 1, true});
    test::Recorded::Recorder pass(gpu);
    pass.begin("Marks");
    const auto into = pass.mark(image, {64, 32});
    Record to;
    for (unsigned number = 1; const auto id : {0u, 3u}) {
        into.number(number++);
        lists.record(to, std::array{id}, surface);
        to.done();
    }
    pass.marked(image);
    pass.end();
    pass.done();
    require(pass.work.back().numbers == std::vector{1u, 2u} && to.calls.size() == 8 && to.calls[3] == Record::Call{end} &&
                to.calls.back() == Record::Call{end},
            "Each number has a list of its own that ends before the next");
}

void refusals() {
    const hidden::Plan none;
    Record to(&none, 20);
    refuse("A draw without a program", [&] { to.draw({0, 0, 3, 0, 1}, rhi::Numbers::scene); });
    refuse("A table without a program", [&] { to.table({1, 1}); });
    require(!to.program({}) && to.program({1, 1}), "Only a program can draw");
    refuse("A draw without the table of its material", [&] { to.draw({0, 0, 3, 0, 1}, rhi::Numbers::scene); });
    refuse("A table of another program", [&] { to.table({2, 2}); });
    to.table({1, 1});
    refuse("A draw of the scene starts at another object", [&] { to.draw({3, 0, 3, 0, 1}, rhi::Numbers::scene); });
    refuse("A draw takes numbers that nobody wrote for it", [&] { to.draw({0, 0, 3, 0, 1}, rhi::Numbers::expected); });
    refuse("A counted draw without a command", [&] { to.counted(0, {0, 4}); });
    refuse("A program draws triangles that it cannot read", [&] { to.gathered(0); });
    (void)to.program({2, 1, true});
    refuse("A draw without the table of its material", [&] { to.gathered(0); });
    to.table({1, 1});
    refuse("Collected triangles without a command", [&] { to.gathered(4); });
    to.gathered(0);
    refuse("A list without an end", [&] { to.done(); });

    test::DrawLists lists;
    lists.test(hidden::SECOND, 0);
    (void)lists.plan.ask(0, 3, 0, 300);
    Record wrong(&lists.plan);
    (void)wrong.program({1, 1});
    wrong.table({1, 1});
    refuse("A counted draw takes the numbers of another", [&] { wrong.counted(0, {4, 12}); });
    wrong.counted(0, {0, 12});
}
} // namespace

int main() try {
    direct();
    tested();
    collected();
    remembered();
    marks();
    refusals();
    std::cout << "Scene draws: order, object test, clusters and refusals\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
