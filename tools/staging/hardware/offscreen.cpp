// SPDX-License-Identifier: MIT
#include "offscreen.hpp"
#include CARD // The context of one API: how a frame begins, goes out and is over.
#include <cstring>
#include <optional>

namespace hardware {
namespace {
using namespace engine::gpu;
using Gpu = Card::Gpu;
using enum rhi::BindingAccess;

constexpr std::array<rhi::Slot, 2> meshSlots{{{0, storageRead, 0}, {1, storageRead, 1}}};
constexpr std::array<rhi::Slot, 2> packSlots{{
    {.number = 0, .access = sample, .texel = rhi::Texel::exact},
    {.number = 1, .access = storageReadWrite},
}};
constexpr unsigned widest = 2048; // Bytes of one element of a buffer on Direct3D 12.

struct Shot {
    Gpu::Image image;
    rhi::Extent size;
};
struct Data {
    Gpu::Buffer buffer;
    std::vector<std::byte> first; // What its frame loads.
    mutable std::optional<Gpu::Buffer> returned{}; // Only of an output.
};
} // namespace

struct Offscreen::Impl {
    explicit Impl(Fault injected) : fault(injected) {
        program = card.gpu.screen({.vertex = "indexed-vs", .pixel = "indexed-ps", .vertexEntry = "pulledMain", .pixelEntry = "fragmentMain",
                                   .label = "Indexed triangle", .slots = meshSlots, .target = rhi::Format::rgba8, .corners = true});
        if (fault == Fault::partialCreation)
            throw std::runtime_error("Injected failure of a partial creation");
        pack = card.gpu.kernel({.file = "pack", .entry = "pack", .label = "Packed picture", .slots = packSlots});
        mesh = card.gpu.tables({1, meshSlots});
        packs = card.gpu.tables({1, packSlots});
    }
    ~Impl() {
        card.drain();
        flight.queueDestroyed(session.domain());
    }

    void alive() const {
        if (!session.accepts(session.domain()))
            throw std::logic_error("The device has been lost");
    }
    // Nobody knows any more what the graphics card reads, so everything of the frame stays.
    void lose() noexcept {
        flight.quarantine();
        session.invalidate();
    }
    [[nodiscard]] std::uint64_t bytes(rhi::Extent size) const { return rhi::rgba8Footprint(size, card.limits(), 4).size; }
    [[nodiscard]] rhi::Buffer data(std::span<const std::byte> first, const char* label) {
        alive();
        return buffers.create(card.gpu.buffer({.bytes = first.size(), .label = label, .corners = true}), std::vector(first.begin(), first.end()));
    }

    void record(const Shot& shot, const Data& output, const Data& corners, const Data& order, bool draw) {
        auto& gpu = card.gpu;
        const std::array bound{gpu.source(corners.buffer), gpu.source(order.buffer)};
        const std::array packed{gpu.source(shot.image), gpu.source(output.buffer)};
        gpu.fill(mesh, 0, program, bound);
        gpu.fill(packs, 0, pack, packed);
        auto&& recorder = card.recorder();
        for (const auto* each : {&output, &corners, &order}) {
            const rhi::Piece<Gpu> piece{.bytes = each->first};
            recorder.load(gpu, each->buffer, std::span(&piece, 1));
        }
        recorder.begin("Indexed triangle");
        const auto target = gpu.target(shot.image);
        const auto count = draw ? unsigned(order.first.size() / sizeof(std::uint32_t)) : 0;
        recorder.open(target, shot.size);
        // The first three corners cover the picture with the background.
        recorder.draw(program, mesh, 0, rhi::Vertices{.each = 3 + count}, rhi::Area{0, 0, shot.size.width, shot.size.height});
        recorder.close(target);
        const auto change = [&](rhi::State from, rhi::State to) {
            const rhi::Change<Gpu> one{.buffer = &output.buffer, .from = from, .to = to};
            recorder.order(std::span(&one, 1));
        };
        change(rhi::State::read, rhi::State::write);
        recorder.dispatch(pack, packs, 0, rhi::Groups{(shot.size.width + 7) / 8, (shot.size.height + 7) / 8});
        change(rhi::State::write, rhi::State::read);
        recorder.end();
        recorder.copy(gpu.source(output.buffer), *output.returned, output.first.size());
    }

    [[nodiscard]] rhi::Ticket submit(const Frame& frame) {
        alive();
        const auto shot = images.get(frame.target);
        const auto output = buffers.get(frame.output), corners = buffers.get(frame.corners), order = buffers.get(frame.order);
        if (!output->returned || output->first.size() != bytes(shot->size))
            throw std::invalid_argument("The output has another size than the target");
        for (std::size_t at = 0; at < order->first.size(); at += sizeof(std::uint32_t)) {
            std::uint32_t number;
            std::memcpy(&number, &order->first[at], sizeof(number));
            if (number >= corners->first.size() / sizeof(Vertex))
                throw std::invalid_argument("The order names a corner that is not there");
        }
        flight.begin(session, 4);
        try {
            (void)flight.retain(images, frame.target);
            for (const auto each : {frame.output, frame.corners, frame.order})
                (void)flight.retain(buffers, each);
            card.begin();
            record(*shot, *output, *corners, *order, frame.draw);
            flight.seal(session, serial + 1);
        } catch (...) {
            (void)flight.abandon();
            throw;
        }
        ++serial;
        try {
            flight.submitting();
            if (fault == Fault::afterUpload) // The queue of a browser has the uploads already.
                throw std::runtime_error("Injected failure after an upload");
            card.submit();
            if (fault == Fault::lostSignal)
                throw std::runtime_error("Injected loss of the signal");
        } catch (...) {
            lose();
            throw;
        }
        flight.signalled();
        pending = output.get();
        return flight.ticket();
    }

    [[nodiscard]] bool poll(rhi::Ticket ticket, std::span<std::byte> to) {
        if (flight.state() != rhi::QueueState::submitted || ticket != flight.ticket())
            throw std::logic_error("Nothing with this ticket is on its way");
        if (to.size() != pending->first.size())
            throw std::length_error("Supply tight RGBA8 rows for the picture");
        try {
            if (!card.over())
                return false;
            if (!card.gpu.take(*pending->returned, to, true)) {
                if (card.gpu.free(*pending->returned))
                    throw std::runtime_error("The picture did not return");
                return false;
            }
        } catch (...) {
            lose();
            throw;
        }
        pending = nullptr;
        return flight.complete(ticket);
    }

    Fault fault;
    Card card;
    Gpu::Kernel program, pack;
    Gpu::Tables mesh, packs;
    rhi::Session session;
    rhi::Storage<rhi::Image, Shot> images{session};
    rhi::Storage<rhi::Buffer, Data> buffers{session};
    rhi::Flight flight;
    const Data* pending = nullptr; // The flight keeps it.
    std::uint64_t serial = 0;
};

Offscreen::Offscreen(Fault fault) : impl(std::make_unique<Impl>(fault)) {}
Offscreen::~Offscreen() = default;
std::string_view Offscreen::name() const { return impl->card.name(); }
rhi::Limits Offscreen::limits() const { return impl->card.limits(); }

rhi::Image Offscreen::target(rhi::Extent size) {
    impl->alive();
    (void)impl->bytes(size);
    return impl->images.create(impl->card.gpu.image({.size = size, .format = rhi::Format::rgba8, .label = "Indexed target", .drawn = true}), size);
}
rhi::Buffer Offscreen::output(rhi::Extent size) {
    impl->alive();
    const auto bytes = std::size_t(impl->bytes(size));
    // The program has to write over all of this.
    std::vector poison(bytes, std::byte{0xcd});
    return impl->buffers.create(impl->card.gpu.buffer({.bytes = bytes, .label = "Packed picture"}), std::move(poison),
                                impl->card.gpu.buffer({.bytes = bytes, .label = "Returned picture", .returned = true}));
}
rhi::Buffer Offscreen::corners(std::span<const std::byte> bytes, unsigned stride) {
    if (stride > widest)
        throw std::invalid_argument("A corner takes " + std::to_string(widest) + " bytes at most");
    if (stride != sizeof(Vertex) || bytes.empty() || bytes.size() % stride)
        throw std::invalid_argument("The program reads corners of " + std::to_string(sizeof(Vertex)) + " bytes");
    return impl->data(bytes, "Corners");
}
rhi::Buffer Offscreen::order(std::span<const std::uint16_t> numbers) {
    if (numbers.empty() || numbers.size() % 3)
        throw std::invalid_argument("The order names three corners for each triangle");
    const std::vector<std::uint32_t> words(numbers.begin(), numbers.end());
    return impl->data(std::as_bytes(std::span(words)), "Order of the corners");
}
void Offscreen::release(rhi::Image image) { impl->images.release(image); }
void Offscreen::release(rhi::Buffer buffer) { impl->buffers.release(buffer); }
rhi::Ticket Offscreen::submit(const Frame& frame) { return impl->submit(frame); }
bool Offscreen::poll(rhi::Ticket ticket, std::span<std::byte> to) { return impl->poll(ticket, to); }
rhi::QueueState Offscreen::state() const { return impl->flight.state(); }
void Offscreen::abandon() { (void)impl->flight.abandon(); }
} // namespace hardware
