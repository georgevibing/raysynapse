// SPDX-License-Identifier: MIT
#include "../../rhi/imports.hpp"
#include <cstdio>
#include <type_traits>

namespace {
using namespace raysynapse::gpu::rhi;
using Kernel = Handle<struct KernelTag>;
constexpr Domain gpu{3, 5}, foreign{4, 5}, restarted{3, 6};
constexpr Import<View> picture{{{gpu, 0, 7}}, 101, 88};
constexpr Import<View> sibling{{{gpu, 1, 7}}, 102, 88};
constexpr Import<Buffer> frame{{{gpu, 0, 7}}, 101};
constexpr Import<Kernel> program{{{gpu, 0, 7}}, 101};
static_assert(picture.backing() == sibling.backing() && frame.backing() == 101);
static_assert(!std::is_copy_constructible_v<Lease<4>>);

void check(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}

template<class Error = std::logic_error, class F>
void reject(F test) {
    try {
        test();
    } catch (const Error&) {
        return;
    }
    throw std::runtime_error("Accepted invalid imported resource or operation");
}

void bindings() {
    Lease<4> lease;
    reject([&] { lease.begin({}); });
    reject([&] { lease.retain(frame); });
    reject([&] { lease.submitting(); });
    reject<std::invalid_argument>([] { picture.validate(foreign); });
    reject<std::invalid_argument>([] { picture.validate(restarted); });
    reject<std::invalid_argument>([] { Import<View>{}.validate({}); });
    lease.begin(gpu);
    reject([&] { lease.seal(); });
    reject([&] { lease.begin(gpu); });
    lease.retain(picture);
    lease.retain(sibling);
    lease.retain(frame);
    reject<std::invalid_argument>([&] { lease.require(program); });
    lease.retain(program);
    lease.retain(frame);
    check(lease.size() == 4, "Duplicate import consumed capacity");
    reject<std::length_error>([&] { lease.retain(Import<View>{{{gpu, 2, 1}}, 103}); });
    const auto mismatch = [&](auto change) {
        auto wrong = picture;
        change(wrong);
        reject<std::invalid_argument>([&] { lease.retain(wrong); });
        reject<std::invalid_argument>([&] { lease.require(wrong); });
    };
    mismatch([](auto& item) { item.handle.id.generation = 0; });
    mismatch([](auto& item) { ++item.handle.id.generation; });
    mismatch([](auto& item) { item.handle.id.domain = restarted; });
    mismatch([](auto& item) { item.handle.id.slot = UINT32_MAX; });
    mismatch([](auto& item) { item.object = 0; });
    mismatch([](auto& item) { ++item.object; });
    mismatch([](auto& item) { ++item.allocation; });
    lease.seal();
    for (auto item : {picture, sibling}) lease.require(item);
    lease.require(frame);
    lease.require(program);
    reject([&] { lease.retain(picture); });
    check(lease.abandon() && !lease.abandon() && lease.size() == 0, "Failed recording retained references");
}

void lifecycle() {
    Lease<2> lease;
    const auto record = [&] {
        lease.begin(gpu);
        lease.retain(picture);
        lease.seal();
        lease.submitting();
    };
    record(); // A queue-visible scene prefix owns its resources even without a presented picture.
    check(!lease.abandon() && !lease.complete({gpu, 1}), "Submission retired before a signal");
    check(lease.submitted({gpu, 3}) && lease.state() == QueueState::submitted, "Prefix missing");
    reject([&] { lease.require(picture); });
    reject([&] { lease.begin(gpu); });
    check(!lease.submitted({gpu, 4}) && !lease.complete({gpu, 2}) &&
          !lease.complete({foreign, 3}) && !lease.complete({restarted, 10}) && lease.size() == 1,
          "Unrelated work retired the prefix");
    check(lease.complete({gpu, 3}) && lease.size() == 0 && !lease.complete({gpu, 3}), "Prefix retirement");
    record();
    check(lease.submitted({gpu, 4}) && lease.complete({gpu, 7}), "Ordered queue completion");
    for (Ticket wrong : {Ticket{}, Ticket{foreign, 9}, Ticket{gpu, 4}, Ticket{gpu, 6}, Ticket{gpu, 0}}) {
        record();
        check(!lease.submitted(wrong) && !lease.submitted({gpu, 9}), "Untrusted signal recovered a flight");
        lease.queueDestroyed(restarted);
        check(!lease.complete({gpu, UINT64_MAX}) && !lease.abandon() &&
              lease.state() == QueueState::uncertain && lease.size() == 1, "Uncertain submission released");
        lease.queueDestroyed(gpu);
    }
    record();
    check(lease.submitted({gpu, 8}), "Accepted full submission");
    lease.quarantine(); // Late queue rejection.
    check(!lease.complete({gpu, 8}) && !lease.submitted({gpu, 8}) && lease.size() == 1, "Late error lost");
    lease.queueDestroyed(gpu);
    lease.begin(restarted);
    auto replacement = picture;
    replacement.handle.id.domain = restarted;
    lease.retain(replacement);
    reject<std::invalid_argument>([&] { lease.require(picture); });
    lease.seal();
    lease.submitting();
    check(lease.submitted({restarted, 1}) && !lease.complete({gpu, 9}) &&
          lease.complete({restarted, 1}), "Old completion crossed a device restart");
}

void owned() {
    Session owner;
    Flight flight;
    flight.begin(owner, 0);
    flight.seal(owner, 1);
    flight.submitting();
    flight.quarantine();
    flight.signalled();
    check(!flight.complete({owner.domain(), 1}), "Late signal revived a quarantined flight");
    flight.queueDestroyed(owner.domain());
    flight.begin(owner, 0);
    reject([&] { flight.seal(owner, 1); });
    check(flight.abandon(), "Pre-submit abandonment");
}
} // namespace

int main() try {
    bindings();
    lifecycle();
    owned();
    std::puts("Typed imports, prefix, abandonment, queue retirement and loss passed");
    return 0;
} catch (const std::exception& e) {
    std::fprintf(stderr, "%s\n", e.what());
    return 1;
}
