// SPDX-License-Identifier: MIT
#include "../pass-markers.hpp"
#include "../../render/profile.hpp"
#include <iostream>

namespace {
using namespace raysynapse::gpu::detail;
namespace render = raysynapse::render;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

void limits(unsigned requested) {
    constexpr std::uint64_t ticket = 0x30000000005ull;
    static_assert(PairedMarkers::capacity == 512 && BoundaryMarkers::capacity == 257);
    PairedMarkers pairs;
    pairs.reset(ticket);
    BoundaryMarkers chained;
    chained.reset(ticket);
    std::vector<const char*> lost;
    std::vector<unsigned> pairWrites, boundaryWrites;
    for (unsigned i = 0; i < requested; ++i) {
        const auto* label = i % 2 ? "Shadow page" : "Depth";
        PairedMarkers::remember(lost, label);
        const auto a = pairs.append(label);
        const auto b = chained.append(label);
        require(bool(a) == (i < 256) && bool(b) == bool(a), "Skipped or excessive markers");
        if (!a)
            continue;
        require(a.label == label && b.label == label && a.ticket == ticket && b.ticket == ticket,
                "Label or ticket changed");
        require(a.ordinal == i && b.ordinal == i, "Repeated label lost its ordinal");
        // Exercise the nonzero query base of a later flight slot.
        const auto start = 3 * PairedMarkers::capacity + PairedMarkers::first(a);
        pairWrites.push_back(start);
        pairWrites.push_back(start + 1);
        boundaryWrites.push_back(b.ordinal);
    }
    if (chained.queries())
        boundaryWrites.push_back(chained.count());
    const auto kept = std::min(requested, 256u);
    require(lost.size() == kept && pairs.queries() == kept * 2 && pairWrites.size() == kept * 2,
            "Paired measurements and loss labels keep the prefix");
    const auto complete = requested && requested <= 256;
    require(chained.queries() == (complete ? requested + 1 : 0), "Oversized boundary measurements must be dropped");
    if (requested > MarkerId::limit)
        require(!chained.count() && !chained.ticket() && !chained.append("Extra") && !chained.queries(),
                "Overflow left stale markers or accepted a partial measurement");
    else
        require(chained.count() == requested && chained.ticket() == ticket, "Wrong boundary count or ticket");
    require(boundaryWrites.size() == kept + unsigned(complete), "Unexpected terminal timestamp");
    for (unsigned i = 0; i < pairWrites.size(); ++i)
        require(pairWrites[i] == 1536 + i, "Pair skipped or reused a query");
    for (unsigned i = 0; i < boundaryWrites.size(); ++i)
        require(boundaryWrites[i] == i, "Bad shared boundary");
    unsigned collected = 0;
    pairs.each([&](MarkerId id) {
        require(id.ordinal == collected && id.label == lost.at(collected) && id.ticket == ticket,
                "Collected a different marker");
        ++collected;
    });
    require(collected == kept, "Incomplete paired readback");

    pairs.reset(ticket + 1);
    chained.reset(ticket + 1);
    const auto a = pairs.append("Output"), b = chained.append("Output");
    require(a && b && !a.ordinal && !b.ordinal && pairs.queries() == 2 && chained.queries() == 2,
            "New submission retained previous state");
}

void unmeasured() {
    PairedMarkers pairs;
    BoundaryMarkers chained;
    std::vector<const char*> lost;
    for (auto label : {"Resolve", "Output", "HUD"}) {
        PairedMarkers::remember(lost, label);
        require(!pairs.append(label) && !chained.append(label), "Recorded without a frame ticket");
    }
    require(!pairs.queries() && !chained.queries(), "Resolved inactive queries");
    require(lost.size() == 3 && std::string_view(lost.front()) == "Resolve" && std::string_view(lost.back()) == "HUD",
            "Missing diagnostic labels when timestamps are unavailable");
}

void delayed() {
    render::Profiler profiler;
    profiler.start();
    profiler.frame();
    PairedMarkers previous;
    previous.reset(profiler.ticket());
    require(bool(previous.append("Resolve")), "Missing initial marker");
    profiler.frame();
    PairedMarkers current;
    current.reset(profiler.ticket());
    require(bool(current.append("Output")), "Missing following marker");
    profiler.frame();
    require(!profiler.latest(1)->gpu, "Pending submission published a result");
    auto publish = [&](const PairedMarkers& markers) {
        markers.each([&](MarkerId id) {
            const render::ProfileSpan measured{id.label, 1'000'000, 2'000'000};
            profiler.addPasses(id.ticket, {&measured, 1});
        });
    };
    publish(previous);
    require(!profiler.latest()->gpu && profiler.latest(1)->gpu == 1., "Late result charged to wrong frame");
    const auto rows = profiler.rows(render::ProfileTrack::graphics, 2);
    require(rows.size() == 1 && rows.front().name == "Resolve", "Lost original profiler label");

    profiler.stop();
    profiler.start();
    profiler.frame();
    profiler.frame();
    publish(previous);
    require(!profiler.latest()->gpu, "Old ticket accepted after profiler restart");
    current.reset(profiler.ticket());
    require(bool(current.append("Recovered")), "Missing recovery marker");
    publish(current);
    profiler.frame();
    require(profiler.latest()->gpu == 1., "No recovery after stale completion");
}
} // namespace

int main() try {
    for (auto count : {0u, 1u, 255u, 256u, 257u, 1000u})
        limits(count);
    unmeasured();
    delayed();
    std::cout << "Marker bounds, query offsets, loss labels and profiler tickets passed\n";
} catch (const std::exception& e) {
    std::cerr << "Marker test failed: " << e.what() << '\n';
    return 1;
}
