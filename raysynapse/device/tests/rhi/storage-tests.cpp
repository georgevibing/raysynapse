// SPDX-License-Identifier: MIT
#include "../../rhi/flight.hpp"
#include <iostream>
#include <string_view>
#include <type_traits>

using namespace raysynapse::gpu::rhi;
namespace {
void require(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class Action>
void rejects(Action action) {
    try {
        action();
    } catch (const std::logic_error&) {
        return;
    }
    throw std::runtime_error("Expected a rejected resource or operation");
}

struct Allocation {
    explicit Allocation(int tag) : value(tag) {
        if (tag < 0) throw std::invalid_argument("Creation failed");
    }
    int value;
};
struct NativeView {
    std::shared_ptr<const Allocation> image;
};
static_assert(!std::is_convertible_v<Image, Buffer>);

void descriptions() {
    constexpr auto big = std::numeric_limits<std::uint64_t>::max();
    static_assert(ByteRange{big - 4, 4}.fits(big));
    static_assert(!ByteRange{big - 1, 4}.fits(big));
    static_assert(!ByteRange{0, 0}.fits(4));
    Limits limits{64 * 1024, 8192, 1, true};
    auto fp = rgba8Footprint({127,73}, limits, 256);
    require(fp.rowBytes == 508 && fp.rowPitch == 512 && fp.size == 512 * 73, "Odd row size");
    require(rgba8Footprint({64,64}, limits, 1).size == 64 * 64 * 4, "Tight rows");
    rejects([&]{ (void)rgba8Footprint({0,1}, limits, 1); });
    rejects([&]{ (void)rgba8Footprint({8193,1}, limits, 1); });
    rejects([&]{ (void)rgba8Footprint({127,73}, limits, 3); });
    rejects([&]{ (void)rgba8Footprint({127,73}, limits, 0); });
    rejects([&]{ (void)rgba8Footprint({127,73}, {}, 256); });
    rejects([&]{ (void)rgba8Footprint({127,129}, limits, 256); });
    limits.rgba8Samples = 4;
    rejects([&]{ (void)rgba8Footprint({64,64}, limits, 4); });
    limits = {big, UINT32_MAX, 1, true};
    rejects([&]{ (void)rgba8Footprint({UINT32_MAX,1}, limits, 256); });
    limits.rgba8CopySource = false;
    rejects([&]{ (void)rgba8Footprint({64,64}, limits, 4); });
}

void lifetime() {
    Session owner, foreign;
    Storage<Image, Allocation> images(owner), second(owner), other(foreign);
    Storage<View, NativeView> views(owner);
    auto a = images.create(1);
    auto b = second.create(2);
    auto c = other.create(3);
    rejects([&]{ (void)images.get(b); });
    rejects([&]{ (void)images.get(c); });
    rejects([&]{ images.release({}); });
    auto view = views.create(images.get(a));
    std::weak_ptr<const Allocation> original = images.get(a);
    Flight first, next;
    first.begin(owner, 1);
    rejects([&]{ (void)first.retain(other, c); });
    const auto& pinned = first.retain(views, view);
    rejects([&]{ (void)first.retain(images, a); });
    rejects([&]{ first.seal(owner, 0); });
    first.seal(owner, 3);
    first.submitting();
    first.signalled();
    next.begin(owner, 1);
    (void)next.retain(views, view);
    next.seal(owner, 4);
    next.submitting();
    next.signalled();
    images.release(a);
    views.release(view);
    rejects([&]{ (void)images.get(a); });
    rejects([&]{ (void)views.get(view); });
    rejects([&]{ (void)images.create(-1); });
    auto replaced = images.create(4);
    require(replaced.id.slot == a.id.slot && replaced.id.generation != a.id.generation,
            "Replacement did not reuse the slot safely");
    require(pinned.image->value == 1 && images.get(replaced)->value == 4, "View retargeted");
    rejects([&]{ images.release(a); });
    require(!first.abandon() && !first.complete({owner.domain(), 2}), "Released early");
    require(!first.complete({foreign.domain(), 7}), "Foreign completion");
    require(first.complete({owner.domain(), 3}) && !original.expired(), "Lost later reader");
    require(next.complete({owner.domain(), 4}) && original.expired(), "Pin not retired");
    first.begin(owner, 0);
    rejects([&]{ first.seal(owner, 3); });
    require(first.abandon(), "Cannot unwind preflight");
    first.begin(owner, 1);
    auto pending = std::weak_ptr{images.get(replaced)};
    (void)first.retain(images, replaced);
    images.release(replaced);
    first.seal(owner, 5);
    first.submitting(); // Lost signal. No proof that the queue rejected the commands.
    require(!first.complete({owner.domain(), 9}) && !first.abandon(), "Reused uncertain work");
    const auto lost = owner.domain();
    rejects([&]{ owner.restart(); });
    owner.invalidate();
    rejects([&]{ (void)second.get(b); });
    owner.restart();
    Storage<Image, Allocation> restored(owner);
    auto fresh = restored.create(9);
    rejects([&]{ (void)images.create(1); });
    rejects([&]{ (void)restored.get(a); });
    first.queueDestroyed(owner.domain());
    require(!pending.expired(), "Unrelated device retired old work");
    first.queueDestroyed(lost);
    require(pending.expired(), "Torn-down device still retained");
    first.begin(owner, 1);
    (void)first.retain(restored, fresh);
    first.seal(owner, 1);
    first.submitting();
    first.signalled();
    require(!first.complete({lost, UINT64_MAX}) && first.complete({owner.domain(), 1}),
            "Late completion modified replacement");
}
} // namespace

int main() {
    descriptions();
    lifetime();
    std::cout << "Checked resource descriptions, ownership, retirement and recovery\n";
}
