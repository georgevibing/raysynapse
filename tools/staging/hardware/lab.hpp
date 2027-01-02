// SPDX-License-Identifier: MIT
#pragma once
#include "bench.hpp"
#include "modes.hpp"
#include "triangle.hpp"
#include "witness.hpp"
#include <cstring>
#include <deque>
#include <iostream>
#include <map>
#include <optional>

// The caller side of the checks. Resources, programs and tables go through the shared handles, leases and
// encoders. A bench only lowers what these accept.
namespace hardware {
inline void require(bool value, const std::string& message) {
    if (!value) throw std::runtime_error(message);
}
template<class Error, class Action> std::string refused(Action&& action, const std::string& accepted) {
    try {
        action();
    } catch (const Error& error) {
        return error.what();
    }
    throw std::runtime_error(accepted);
}
template<class T> std::vector<T> as(std::span<const std::byte> bytes) {
    std::vector<T> result(bytes.size() / sizeof(T));
    std::memcpy(result.data(), bytes.data(), result.size() * sizeof(T));
    return result;
}
inline std::string size(rhi::Extent extent) { return std::to_string(extent.width) + " x " + std::to_string(extent.height); }

// Tight RGBA8 rows.
struct Pixels {
    rhi::Extent size{};
    std::vector<std::byte> bytes;
    [[nodiscard]] std::array<unsigned, 4> at(unsigned x, unsigned y) const {
        const auto* p = &bytes[4 * (std::size_t(y) * size.width + x)];
        return {std::to_integer<unsigned>(p[0]), std::to_integer<unsigned>(p[1]), std::to_integer<unsigned>(p[2]), std::to_integer<unsigned>(p[3])};
    }
};
// What kernels.slang must give for these inputs. output 0 is also the result of the full-screen pass.
inline Pixels expected(std::span<const Pixels* const> inputs, rhi::Extent extent, unsigned output = 0) {
    Pixels result{extent, std::vector<std::byte>(std::size_t(extent.width) * extent.height * 4)};
    std::size_t next = 0;
    for (unsigned y = 0; y < extent.height; ++y)
        for (unsigned x = 0; x < extent.width; ++x) {
            std::array sum{x + 11, y + 23, (x ^ y) + 37, 51u};
            for (unsigned i = 0; i < inputs.size(); ++i) {
                const auto& source = *inputs[i];
                const auto texel = source.at(x * source.size.width / extent.width, y * source.size.height / extent.height);
                for (unsigned c = 0; c < 4; ++c) sum[c] = sum[c] * 3 + texel[c] + i;
            }
            for (auto value : sum) result.bytes[next++] = std::byte((output ? value * 5 + 7 : value) & 255);
        }
    return result;
}
inline void compare(const std::string& name, const Pixels& wanted, std::span<const std::byte> actual) {
    require(actual.size() == wanted.bytes.size(), name + " has another size");
    for (std::size_t i = 0; i < actual.size(); ++i)
        if (actual[i] != wanted.bytes[i])
            throw std::runtime_error(name + " unexpected pixel at " + std::to_string(i / 4 % wanted.size.width) + ","
                + std::to_string(i / 4 / wanted.size.width) + " channel " + std::to_string(i % 4) + " got "
                + std::to_string(std::to_integer<int>(actual[i])) + " expected " + std::to_string(std::to_integer<int>(wanted.bytes[i])));
}

template<class Ref, class T> struct Named {
    std::shared_ptr<T> object;
    rhi::Import<Ref> import;
    std::uint64_t number = 0; // The witness knows the native object by this.
    T* operator->() const { return object.get(); }
};
using Data = Named<rhi::Buffer, Words>;
using Shot = Named<rhi::View, Picture>;
struct Program {
    std::string name;
    std::shared_ptr<Object> object;
    rhi::Import<rhi::Compute> pipeline;
    rhi::Import<rhi::Graphics> graphics;
    rhi::Import<rhi::BindingLayout> layout;
    std::vector<rhi::BindingSlot> slots;
};

class Lab {
  public:
    explicit Lab(Options options = {}) : bench(Bench::open(options)) {
        std::cout << "Hardware adapter " << bench->name() << '\n';
    }
    [[nodiscard]] rhi::Domain domain() const { return bench->domain(); }

    [[nodiscard]] Data words(Memory kind, std::uint64_t bytes, std::span<const std::byte> initial = {}) {
        return name<rhi::Buffer>(buffers, bench->words(kind, bytes, initial));
    }
    template<class T> [[nodiscard]] Data words(Memory kind, const std::vector<T>& values) {
        return words(kind, values.size() * sizeof(T), std::as_bytes(std::span(values)));
    }
    [[nodiscard]] Shot shot(std::shared_ptr<Picture> picture) { return name<rhi::View>(pictures, std::move(picture)); }
    [[nodiscard]] Shot shot(rhi::Extent extent) { return shot(bench->picture(extent)); }
    void release(const Data& data) { buffers.release(data.import.handle); }
    void release(const Shot& shot) { pictures.release(shot.import.handle); }

    [[nodiscard]] Program kernel(const std::string& file, unsigned inputs, unsigned outputs, unsigned words) {
        Program program{file, {}, {}, {}, layout(), slots(inputs, outputs, words)};
        program.object = bench->kernel(load(file + RHI_FORMAT), program.slots);
        program.pipeline = {kernels.create(program.object), program.object->handle};
        return program;
    }
    [[nodiscard]] Program raster(const std::string& vertex, const std::string& fragment, unsigned inputs, bool vertices) {
        Program program{fragment, {}, {}, {}, layout(), slots(inputs, 0, 0)};
        program.object = bench->raster(load(vertex + RHI_FORMAT), load(fragment + RHI_FORMAT), program.slots, vertices);
        program.graphics = {rasters.create(program.object), program.object->handle};
        return program;
    }
    [[nodiscard]] rhi::Import<rhi::BindingSet> table() {
        return {sets.create(nullptr), ++issued};
    }
    std::unique_ptr<Bench> bench;

  private:
    using Owned = std::shared_ptr<Object>;
    template<class Ref, class T> static Named<Ref, T> name(rhi::Storage<Ref, Owned>& storage, std::shared_ptr<T> object) {
        return {object, {storage.create(object), object->handle, object->memory}, witness::number(object->handle)};
    }
    rhi::Import<rhi::BindingLayout> layout() { return {layouts.create(nullptr), ++issued}; }
    static std::vector<rhi::BindingSlot> slots(unsigned inputs, unsigned outputs, unsigned words) {
        std::vector<rhi::BindingSlot> result;
        for (unsigned i = 0; i < inputs; ++i) result.push_back({i, rhi::BindingAccess::sample, 1});
        for (unsigned i = 0; i < outputs; ++i) result.push_back({firstStore + i, rhi::BindingAccess::store, 1});
        for (unsigned i = 0; i < words; ++i) result.push_back({firstWords + i, rhi::BindingAccess::storageReadWrite});
        return result;
    }
    std::uint64_t issued = 0;
    rhi::Storage<rhi::Buffer, Owned> buffers{bench->session};
    rhi::Storage<rhi::View, Owned> pictures{bench->session};
    rhi::Storage<rhi::Compute, Owned> kernels{bench->session};
    rhi::Storage<rhi::Graphics, Owned> rasters{bench->session};
    rhi::Storage<rhi::BindingLayout, Owned> layouts{bench->session};
    rhi::Storage<rhi::BindingSet, Owned> sets{bench->session};
};

// One submission. It keeps every object that it names until its serial is done.
class Frame {
  public:
    explicit Frame(Lab& owner) : lab(owner), commands(owner.bench->record()) {
        lease.begin(lab.domain());
        pins.push_back(commands);
    }
    // A check that fails leaves its work on the GPU. Without this wait the GPU would use freed objects.
    ~Frame() {
        if (!commands || !serial) return;
        witness::open();
        lab.bench->finish();
    }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    template<class Ref, class T> void retain(const Named<Ref, T>& item) {
        lease.retain(item.import);
        keep(item.object);
    }
    void retain(const Program& program) {
        if (program.pipeline.object) lease.retain(program.pipeline);
        else lease.retain(program.graphics);
        keep(program.object);
    }

    // Bindings follow the order of the slots in the program.
    struct Step {
        const Program* program;
        std::vector<rhi::Binding> bindings;
        std::vector<Bound> bound;
        std::array<rhi::Dispatch, 1> scratch;
        std::optional<rhi::ComputeEncoder> encoder;
    };
    Step& bind(const Program& program, std::span<const Shot> shots, std::span<const Data> data = {}) {
        auto& step = steps.emplace_back();
        step.program = &program;
        require(shots.size() + data.size() == program.slots.size(), "Wrong number of bindings for " + program.name);
        for (std::size_t i = 0; i < program.slots.size(); ++i) {
            const auto [slot, access, format] = program.slots[i];
            if (i < shots.size()) {
                step.bindings.push_back({slot, access, rhi::ImageBinding{shots[i].import, {}, format}});
                retain(shots[i]);
            } else {
                const auto& words = data[i - shots.size()];
                step.bindings.push_back({slot, access, rhi::BufferBinding{words.import, {0, words->bytes}, words->bytes}});
                retain(words);
            }
        }
        retain(program);
        return step;
    }
    Step& dispatch(const Program& program, rhi::Groups groups, std::span<const Shot> shots, std::span<const Data> data = {}) {
        auto& step = bind(program, shots, data);
        step.encoder.emplace(lab.domain(), step.scratch);
        step.encoder->dispatch(lease, {program.pipeline, {program.layout, program.slots}, program.name},
                               {lab.table(), program.layout, step.bindings}, groups);
        return step;
    }
    void seal() { lease.seal(); }

    // The shared encoder names what to run by native identity. Look nothing up by name from here on.
    void run(Step& step) {
        step.encoder->record(lease, [&](const rhi::Dispatch& command) {
            const auto bound = resolve(command.bindings);
            commands->dispatch(dynamic_cast<Kernel&>(*objects.at(command.pipeline.object)), bound, command.groups);
        });
    }
    [[nodiscard]] std::vector<Bound> resolve(std::span<const rhi::Binding> bindings) const {
        std::vector<Bound> result;
        for (const auto& binding : bindings) {
            const auto object = std::visit([](const auto& resource) -> std::uint64_t {
                if constexpr (requires { resource.view; }) return resource.view.object;
                else if constexpr (requires { resource.buffer; }) return resource.buffer.object;
                else return 0;
            }, binding.resource);
            result.push_back({binding.slot, objects.at(object)});
        }
        return result;
    }

    // Copy a picture that is in the state of a copy source.
    [[nodiscard]] Data capture(const Shot& shot) {
        const auto rows = Bench::footprint(shot->extent);
        const auto output = lab.words(Memory::readback, rows.size);
        commands->copy(*shot.object, *output.object);
        pins.push_back(output.object);
        return output;
    }
    std::uint64_t submit(Surface* surface = nullptr) {
        lease.submitting();
        serial = lab.bench->submit(commands, surface);
        require(lease.submitted({lab.domain(), serial}), "Wrong completion serial");
        return serial;
    }
    // Everything stays until the queue reports this serial.
    [[nodiscard]] bool retire() {
        if (!commands) return true;
        if (lab.bench->completed() < serial || !lease.complete({lab.domain(), serial})) return false;
        steps.clear();
        objects.clear();
        pins.clear();
        commands.reset();
        return true;
    }

  private:
    void keep(const std::shared_ptr<Object>& object) {
        if (!objects.try_emplace(object->handle, object.get()).second) return;
        pins.push_back(object);
    }
    Lab& lab;

  public:
    std::shared_ptr<Commands> commands;
    rhi::Lease<128> lease;
    std::uint64_t serial = 0;

  private:
    std::deque<Step> steps;
    std::map<std::uint64_t, Object*> objects;
    std::vector<std::shared_ptr<void>> pins;
};

// Geometry of the triangle in memory that the CPU wrote.
struct Mesh {
    explicit Mesh(Lab& lab)
        : vertices(lab.words(Memory::upload, sizeof(geometry), std::as_bytes(std::span(geometry)))),
          indices(lab.words(Memory::upload, 8, std::as_bytes(std::span(padded)))) {}
    std::array<std::uint16_t, 4> padded{order[0], order[1], order[2], 0};
    Data vertices, indices;
    [[nodiscard]] rhi::Mesh bound() const {
        return {{vertices.import, {0, vertices->bytes}, vertices->bytes}, {indices.import, {0, indices->bytes}, indices->bytes}, sizeof(Vertex), 2};
    }
};
[[nodiscard]] inline Pixels tight(rhi::Extent extent, std::span<const std::byte> padded) {
    const auto rows = Bench::footprint(extent);
    Pixels result{extent, {}};
    for (unsigned y = 0; y < extent.height; ++y) {
        const auto row = padded.subspan(std::size_t(y) * rows.rowPitch, rows.rowBytes);
        result.bytes.insert(result.bytes.end(), row.begin(), row.end());
    }
    return result;
}

inline constexpr State computeRead{Stage::compute, Access::sample, graph::Layout::sampled};
inline constexpr State fragmentRead{Stage::fragment, Access::sample, graph::Layout::sampled};
inline constexpr State computeWrite{Stage::compute, Access::storageWrite, graph::Layout::general};
inline constexpr State computeChange{Stage::compute, Access::atomic, graph::Layout::general};
inline constexpr State target{Stage::attachment, Access::color, graph::Layout::color};
inline constexpr State copyFrom{Stage::transfer, Access::copySource, graph::Layout::copySource};
inline constexpr State copyTo{Stage::transfer, Access::copyTarget, graph::Layout::copyTarget};
inline constexpr State arguments{Stage::draw, Access::indirect, graph::Layout::general};
inline constexpr State shown{Stage::present, Access::present, graph::Layout::present};

inline void change(Commands& commands, Object& object, std::optional<State> before, State after) {
    commands.transition(object, before ? std::span<const State>(&*before, 1) : std::span<const State>{}, {&after, 1});
}
[[nodiscard]] inline std::size_t count(std::span<const Event> events, Event::Kind kind) {
    return std::size_t(std::ranges::count(events, kind, &Event::kind));
}
} // namespace hardware
