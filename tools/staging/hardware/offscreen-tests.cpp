// SPDX-License-Identifier: MIT
// The handles and the frame of offscreen.cpp without a graphics card.
#include "card-recorded.hpp"
#include "offscreen.hpp"
#include <iostream>

namespace {
using namespace hardware;
namespace rhi = raysynapse::gpu::rhi;
using raysynapse::gpu::test::Recorded;
using rhi::QueueState;
constexpr rhi::Extent odd{127, 73};
constexpr auto untouched = std::byte{0x5a};
unsigned checks = 0;

void require(bool ok, const char* cause) {
    if (!ok)
        throw std::runtime_error(cause);
    ++checks;
}
template<class Error> void refused(std::string_view reason, auto call) {
    try {
        call();
    } catch (const Error& error) {
        if (!std::string_view(error.what()).contains(reason))
            throw std::runtime_error("Refused for another reason: " + std::string(error.what()));
        ++checks;
        return;
    }
    throw std::runtime_error("Not refused: " + std::string(reason));
}

struct Work {
    Offscreen device;
    Offscreen::Frame frame;
    std::vector<std::byte> pixels = std::vector(std::size_t(odd.width) * odd.height * 4, untouched);
    explicit Work(Fault fault = Fault::none) : device(fault) { make(); }
    void make() {
        frame = {device.target(odd), device.output(odd), device.corners(std::as_bytes(std::span(geometry))), device.order(order)};
    }
    void release() {
        device.release(frame.target);
        for (const auto buffer : {frame.output, frame.corners, frame.order})
            device.release(buffer);
    }
    [[nodiscard]] Card& card() const { return *Card::last; }
    [[nodiscard]] long alive() const { return card().gpu.alive(); }
    [[nodiscard]] bool quiet() const {
        return std::ranges::all_of(pixels, [](auto value) { return value == untouched; });
    }
    // What the graphics card leaves for the processor.
    void leave(std::byte value) const {
        for (auto& [id, item] : card().gpu.world->items)
            if (item.back == Recorded::Item::sent)
                item.constants.assign(std::size_t(item.bytes), value);
    }
};

// Nothing of this reaches the device.
void descriptions() {
    Work work;
    auto& device = work.device;
    const auto before = work.alive();
    const auto bytes = std::as_bytes(std::span(geometry));
    using Bad = std::invalid_argument;
    refused<Bad>("Invalid 2D target extent", [&] { (void)device.target({0, 1}); });
    refused<Bad>("Invalid 2D target extent", [&] { (void)device.target({4097, 1}); });
    refused<Bad>("Invalid 2D target extent", [&] { (void)device.output({1, 0}); });
    refused<std::length_error>("exceeds", [&] { (void)device.output({4096, 4096}); });
    refused<Bad>("at most", [&] { (void)device.corners(std::array<std::byte, 4096>{}, 4096); });
    refused<Bad>("reads corners", [&] { (void)device.corners(bytes, 0); });
    refused<Bad>("reads corners", [&] { (void)device.corners(bytes, 24); });
    refused<Bad>("reads corners", [&] { (void)device.corners({}); });
    refused<Bad>("reads corners", [&] { (void)device.corners(bytes.first(bytes.size() - 4)); });
    refused<Bad>("three corners", [&] { (void)device.order({}); });
    refused<Bad>("three corners", [&] { (void)device.order(std::span(order).first(2)); });
    require(work.alive() == before, "A refused description made something");
}

void handles() {
    Work work;
    auto& device = work.device;
    const auto old = work.frame;
    device.release(old.corners);
    refused<std::invalid_argument>("Expired", [&] { device.release(old.corners); });
    const auto next = device.corners(std::as_bytes(std::span(geometry)));
    require(next.id.slot == old.corners.id.slot && next.id.generation != old.corners.id.generation, "The slot was not reused");
    refused<std::invalid_argument>("Expired", [&] { (void)device.submit(old); });
    // Of another device, which has the same slots.
    auto* const card = Card::last;
    {
        const Work other;
        Card::last = card;
        for (const unsigned which : {0u, 1u, 2u, 3u}) {
            auto mixed = work.frame;
            mixed.corners = next;
            which == 0 ? void(mixed.target = other.frame.target) : which == 1 ? void(mixed.output = other.frame.output)
                : which == 2 ? void(mixed.corners = other.frame.corners) : void(mixed.order = other.frame.order);
            refused<std::invalid_argument>("Foreign", [&] { (void)device.submit(mixed); });
        }
        refused<std::invalid_argument>("Foreign", [&] { device.release(other.frame.target); });
    }
    Card::last = card;
    // Handles that live and do not belong there.
    auto swapped = work.frame;
    swapped.output = next, swapped.corners = next;
    refused<std::invalid_argument>("another size", [&] { (void)device.submit(swapped); });
    swapped.output = device.output({64, 64});
    refused<std::invalid_argument>("another size", [&] { (void)device.submit(swapped); });
    swapped = work.frame, swapped.corners = next, swapped.order = device.order(std::array<std::uint16_t, 3>{1, 2, 4});
    refused<std::invalid_argument>("a corner that is not there", [&] { (void)device.submit(swapped); });
    require(device.state() == QueueState::idle && !work.card().recording && !work.card().submissions, "A refused frame reached the device");
    work.frame.corners = next;
    (void)device.submit(work.frame);
    require(work.card().submissions == 1, "A refusal stands in the way of a good frame");
}

void steps() {
    for (const bool draw : {true, false}) {
        Work work;
        work.frame.draw = draw;
        (void)work.device.submit(work.frame);
        const auto& made = work.card().recording->work;
        require(made.size() == 7, "A frame has seven steps");
        for (unsigned i = 0; i < 3; ++i)
            require(made[i].kernel == "load" && made[i].pieces.size() == 1, "Uploads come first");
        require(std::ranges::all_of(made[0].pieces[0].bytes, [](auto value) { return value == std::byte{0xcd}; }) &&
                    made[0].pieces[0].size == 127 * 73 * 4, "The packed picture starts with poison, in tight rows");
        require(std::ranges::equal(made[1].pieces[0].bytes, std::as_bytes(std::span(geometry))), "The corners go up as they are");
        require(made[3].kernel == "open" && made[3].area.width == 127 && made[3].area.height == 73, "The whole target opens");
        require(made[4].kernel == "indexed-ps" && made[4].vertices.each == (draw ? 6u : 3u) && made[4].vertices.many == 1, "One draw, with the background");
        require(made[5].kernel == "pack" && made[5].groups == rhi::Groups{16, 10}, "Groups for every texel");
        require(made[6].kernel == "copy", "The picture returns");
    }
}

void success() {
    Work work;
    auto& device = work.device;
    const auto all = work.alive();
    refused<std::logic_error>("No pending work has this ticket", [&] { (void)device.poll({}, work.pixels); });
    const auto first = device.submit(work.frame);
    require(first.serial == 1 && device.state() == QueueState::submitted, "The frame is on its way");
    // Every handle goes before the end. What the graphics card reads stays, and another frame has to wait.
    const auto kept = work.frame;
    work.release();
    refused<std::invalid_argument>("Expired", [&] { (void)device.submit(kept); });
    require(work.alive() == all, "Released what the queue still reads");
    work.make();
    refused<std::logic_error>("occupied", [&] { (void)device.submit(work.frame); });
    auto wrong = first;
    refused<std::logic_error>("No pending work has this ticket", [&] { ++wrong.serial, (void)device.poll(wrong, work.pixels); });
    refused<std::logic_error>("No pending work has this ticket", [&] { wrong = first, ++wrong.domain.device, (void)device.poll(wrong, work.pixels); });
    refused<std::length_error>("tight RGBA8 rows", [&] { (void)device.poll(first, std::span(work.pixels).first(4)); });
    for (unsigned i = 0; i < 5; ++i)
        require(!device.poll(first, work.pixels) && work.quiet(), "A pending picture touched the destination");
    device.abandon();
    require(device.state() == QueueState::submitted && work.alive() == 2 * all, "Gave up work that the queue has");
    work.leave(std::byte{7});
    work.card().done = true;
    require(work.alive() == 2 * all, "Released what nobody has seen complete");
    require(device.poll(first, work.pixels) && std::ranges::all_of(work.pixels, [](auto value) { return value == std::byte{7}; }), "The picture did not come");
    require(device.state() == QueueState::idle && work.alive() == all, "The end of a frame releases what only it used");
    refused<std::logic_error>("No pending work has this ticket", [&] { (void)device.poll(first, work.pixels); });
    const auto second = device.submit(work.frame);
    require(second.serial == 2 && second.domain == first.domain, "The second frame has the next ticket");
    refused<std::logic_error>("No pending work has this ticket", [&] { (void)device.poll(first, work.pixels); });
    work.card().done = true;
    require(device.poll(second, work.pixels), "The second picture did not come");
}

// An error while a frame is recorded gives the frame up, and the next one works.
void recordingFailure() {
    Work work;
    work.card().gpu.unstaged = 2; // The corners find no memory on their way.
    refused<std::runtime_error>("Allocation failed", [&] { (void)work.device.submit(work.frame); });
    require(work.device.state() == QueueState::idle && !work.card().submissions, "A frame that was given up went out");
    const auto all = work.alive();
    const auto ticket = work.device.submit(work.frame);
    require(ticket.serial == 1, "A frame that never went out took a ticket");
    work.card().done = true;
    require(work.device.poll(ticket, work.pixels) && work.alive() == all, "The next frame works");
}

void uncertain(Work& work, long all) {
    auto& device = work.device;
    require(device.state() == QueueState::uncertain, "Forgot the work of a lost device");
    device.abandon();
    work.card().done = true;
    require(device.state() == QueueState::uncertain && work.alive() == all, "Released what a lost device may still read");
    refused<std::logic_error>("has been lost", [&] { (void)device.submit({}); });
    refused<std::logic_error>("has been lost", [&] { (void)device.target(odd); });
    refused<std::logic_error>("has been lost", [&] { (void)device.output(odd); });
    refused<std::logic_error>("has been lost", [&] { (void)device.order(order); });
}
void losses() {
    refused<std::runtime_error>("Injected", [] { const Work work(Fault::partialCreation); });
    require(!Card::last, "A device that was made in part stays");
    for (const auto fault : {Fault::lostSignal, Fault::afterUpload}) {
        Work work(fault);
        const auto all = work.alive();
        refused<std::runtime_error>("Injected", [&] { (void)work.device.submit(work.frame); });
        require(work.card().submissions == (fault == Fault::lostSignal), "The failure came at another place");
        uncertain(work, all);
    }
    for (const bool gone : {true, false}) { // The device, or only the bytes, as a browser can lose them.
        Work work;
        const auto ticket = work.device.submit(work.frame);
        const auto all = work.alive();
        work.release();
        require(!work.device.poll(ticket, work.pixels), "The frame is on its way");
        work.card().lost = gone, work.card().done = true;
        if (!gone)
            for (auto& [id, item] : work.card().gpu.world->items)
                if (item.back == Recorded::Item::sent)
                    item.back = Recorded::Item::free;
        refused<std::runtime_error>(gone ? "was lost" : "did not return", [&] { (void)work.device.poll(ticket, work.pixels); });
        require(work.quiet(), "A lost picture touched the destination");
        refused<std::logic_error>("No pending work has this ticket", [&] { (void)work.device.poll(ticket, work.pixels); });
        uncertain(work, all);
    }
}

// The memory outlives the work, whoever goes first, and nothing stays in the end.
void teardown() {
    std::shared_ptr<Recorded::World> world;
    const auto empty = [&] {
        require(world->fault.empty(), "Freed memory before the queue was done");
        require(std::ranges::none_of(world->items, [](const auto& item) { return item.second.held; }), "A device leaves something behind");
    };
    for (const auto fault : {Fault::lostSignal, Fault::afterUpload}) {
        Work work(fault);
        world = work.card().gpu.world;
        refused<std::runtime_error>("Injected", [&] { (void)work.device.submit(work.frame); });
    }
    empty();
    {
        Work work;
        world = work.card().gpu.world;
        (void)work.device.submit(work.frame);
        work.release();
    }
    empty();
    {
        Work work;
        world = work.card().gpu.world;
        const auto all = work.alive();
        const auto spare = work.device.corners(std::as_bytes(std::span(geometry)));
        require(work.alive() == all + 1, "A new buffer");
        work.device.release(spare);
        require(work.alive() == all, "What no frame used goes at once");
    }
    empty();
}
} // namespace

int main() try {
    descriptions();
    handles();
    steps();
    success();
    recordingFailure();
    losses();
    teardown();
    std::cout << "Checked " << checks << " refusals, handles, steps, losses and releases of the offscreen frame\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
