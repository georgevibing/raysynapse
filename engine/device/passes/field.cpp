// SPDX-License-Identifier: MIT
#include "field.hpp"
#include "field-order.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

namespace engine::gpu {
void FieldFrame::validate(FieldProgram program) const {
    static_assert(sizeof(glm::vec4) == 16);
    if (steps > maxSteps)
        throw std::invalid_argument("Field steps must be in [0,64]");
    if (program.graph ? steps != 1 : !passes.empty())
        throw std::invalid_argument("Use passes with the default step count for a graph, or steps alone");
    if (copy.tag ? (!copy.count || copy.count > FieldCopy::maxRecords || copy.first >= program.states ||
                    copy.count > program.states - copy.first)
                 : (copy.first || copy.count))
        throw std::invalid_argument("Use a nonzero tag and 1..65536 valid state records for readback");
    if (inputs.empty()) {
        if (reset || steps != 1 || !passes.empty() || copy.tag)
            throw std::invalid_argument("Field operations require inputs");
        return;
    }
    if (!program.enabled() || inputs.size() != program.inputs)
        throw std::invalid_argument("Field input count must match Quality::field.inputs");
    for (const auto& v : inputs)
        if (!(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w)))
            throw std::invalid_argument("Field inputs must be finite");
}

std::vector<detail::FieldDispatch> detail::fieldSchedule(FieldProgram program, const FieldFrame& frame) {
    std::vector<FieldDispatch> result;
    if (frame.passes.size() <= FieldFrame::maxSteps)
        result.reserve(frame.passes.size());
    passes::field::visit(program, frame, [&](unsigned, const auto& step) { result.push_back(step); });
    return result;
}
} // namespace engine::gpu

namespace engine::gpu::passes::field {
// Record exact values, never borrowed host pointers. Input payloads and copy
// tags change independently of the shape, and are validated on every request.
struct Compiled {
    struct Key {
        unsigned inputs, states, steps, first, count;
        bool graph, valid, upload, reset;
        Policy policy;
        Bindings bindings;
        bool operator==(const Key&) const = default;
    };
    struct Node {
        unsigned kernel, lanes;
        std::vector<FieldRange> bindings;
        std::vector<unsigned> after;

        explicit Node(const FieldNode& node)
            : kernel(node.kernel), lanes(node.lanes), bindings(node.bindings.begin(), node.bindings.end()),
              after(node.after.begin(), node.after.end()) {}

        bool matches(const FieldNode& node) const {
            return kernel == node.kernel && lanes == node.lanes && std::ranges::equal(after, node.after) &&
                   std::ranges::equal(bindings, node.bindings, [](FieldRange a, FieldRange b) {
                       return a.first == b.first && a.count == b.count && a.access == b.access;
                   });
        }
    };
    Key key;
    std::vector<Node> nodes;
    std::vector<Step> steps;
    graph::Plan plan;
    unsigned result{};

    bool matches(const Key& next, std::span<const FieldNode> passes) const {
        return key == next && std::ranges::equal(nodes, passes, &Node::matches);
    }
};

const graph::Plan& Plan::compiled() const {
    if (!recording)
        throw std::logic_error("Unprepared field recording");
    return recording->plan;
}

namespace {
using namespace graph;

constexpr State upload{Stage::transfer, Access::copyTarget, Layout::copyTarget};
constexpr State readback{Stage::transfer, Access::copySource, Layout::copySource};
constexpr State sample{Stage::fragment, Access::storageRead, Layout::general};
constexpr State read{Stage::compute, Access::storageRead, Layout::general};
constexpr State write{Stage::compute, Access::storageWrite, Layout::general};
constexpr State atomic{Stage::compute, Access::atomic, Layout::general};
constexpr Index state0 = 0, inputs = 2, staging = 3;

enum Operation : Index { initialize = 1, update, snapshot, resolve };

constexpr rhi::ByteRange records(unsigned first, unsigned count) {
    return {Bytes(first) * sizeof(glm::vec4), Bytes(count) * sizeof(glm::vec4)};
}

// Version numbers are batch-local. Import the last submitted contents as
// version zero. Keep the arena partition sparse even for multi-million-record
// hosts, splitting reads and atomics only at actual changes of version.
struct Arena {
    std::map<unsigned, Index> versions{{0, 0}};
    Index next = 0;

    void publish(FieldRange range) {
        const auto end = range.first + range.count;
        const auto tail = std::prev(versions.upper_bound(end))->second;
        versions.erase(versions.lower_bound(range.first), versions.lower_bound(end));
        versions.emplace(end, tail);
        versions.emplace(range.first, ++next);
    }

    void assign(Pass& pass, FieldRange range, State state) {
        publish(range);
        pass.uses.push_back({{state0, next}, records(range.first, range.count), state});
    }

    void use(Pass& pass, FieldRange range, State state) {
        const auto end = range.first + range.count;
        for (auto first = range.first; first < end;) {
            const auto upper = versions.upper_bound(first);
            const auto prior = std::prev(upper)->second;
            const auto stop = upper == versions.end() ? end : std::min(end, upper->first);
            if (state == atomic)
                pass.uses.push_back({{state0, next + 1}, records(first, stop - first), state, prior});
            else
                pass.uses.push_back({{state0, prior}, records(first, stop - first), state});
            first = stop;
        }
        // The entire atomic binding now has one producer. Retire internal
        // boundaries only after all previous values have been declared.
        if (state == atomic)
            publish(range);
    }
};

struct Recording {
    Batch batch;
    const FieldProgram program;
    const rhi::Domain domain;
    const rhi::ByteRange states;
    std::array<Index, 2> version{};
    Arena arena;

    Recording(FieldProgram p, rhi::Domain owner) : program(p), domain(owner), states(records(0, p.states)) {
        batch.explicitOrder = true;
    }

    void bind(Index slot, rhi::ByteRange bytes, bool valid, bool writable) {
        // One immutable native allocation per slot, pinned by the field owner.
        const rhi::Identity id{domain, slot, 1};
        const auto flags = allow(Access::storageRead) | allow(Access::copyTarget) |
                           (writable ? allow(Access::storageWrite) | allow(Access::atomic) |
                                           allow(Access::copySource)
                                     : 0u);
        batch.resources.push_back({Kind::buffer, id, id, bytes, bytes.size, flags, {},
                                   Boundary{0, valid, sample, sample, {}}});
    }

    Pass& append(Operation kind, Effect effect, unsigned occurrence = 0, unsigned count = 1) {
        const auto id = Index(kind);
        return batch.passes.emplace_back(Pass{{id, 0, occurrence}, id, id, {count, 1}, {}, {}, effect});
    }

    void begin(const Plan& plan, bool valid) {
        for (unsigned i = 0; i < plan.buffers; ++i)
            bind(i, states, valid, true);
        if (plan.upload || plan.clearInputs)
            bind(inputs, records(0, program.inputs), false, false);
        if (!plan.upload && !plan.clearInputs && !plan.clearStates)
            return;
        auto& setup = append(initialize, Effect::history);
        if (plan.upload || plan.clearInputs)
            setup.uses.push_back({{plan.buffers, 1}, records(0, program.inputs), upload});
        if (plan.clearStates) {
            if (program.graph)
                arena.assign(setup, {0, program.states}, upload);
            else
                for (unsigned i = 0; i < plan.buffers; ++i)
                    setup.uses.push_back({{i, ++version[i]}, states, upload});
        }
    }

    void dispatch(const Step& step, std::span<const FieldRange> bindings, unsigned buffers) {
        const auto index = Index(batch.passes.size());
        auto& pass = append(update, Effect::history, step.node, step.groups);
        // visit() already refused unordered host conflicts. Preserve its stable
        // tie-break for every API, including disjoint nodes and repeated kernels.
        pass.after.push_back(index - 1);
        pass.uses.push_back({{buffers, 1}, records(0, program.inputs), read});
        if (program.graph) {
            for (const auto& range : bindings)
                if (range.access == FieldAccess::write)
                    arena.assign(pass, range, write);
                else
                    arena.use(pass, range, range.access == FieldAccess::atomic ? atomic : read);
        } else {
            pass.uses.push_back({{step.source, version[step.source]}, states, read});
            pass.uses.push_back({{step.target, ++version[step.target]}, states, write});
        }
    }

    void consume(const Plan& plan, bool copy, Policy policy) {
        const auto index = Index(batch.passes.size());
        auto& pass = copy ? append(snapshot, Effect::readback) : append(resolve, Effect::publish);
        if (index)
            pass.after.push_back(index - 1);
        if (copy) {
            // The owner reserves a distinct slot until native readback completion.
            // Import just the written prefix. The implicit backend also clears
            // the 32-bit completion word immediately after the payload.
            const rhi::Identity id{domain, staging + *plan.copySlot, 1};
            auto bytes = records(0, plan.copy.count);
            if (policy == Policy::implicit)
                bytes.size += sizeof(std::uint32_t);
            const auto target = Index(batch.resources.size());
            batch.resources.push_back({Kind::buffer, id, id, bytes, bytes.size, allow(Access::copyTarget), {},
                                       Boundary{0, false, upload, upload, {}}});
            pass.uses.push_back({{target, 1}, bytes, upload});
        } else {
            pass.uses.push_back({{plan.buffers, 1}, records(0, program.inputs), sample});
        }
        const auto state = copy ? readback : sample;
        const FieldRange range = copy ? FieldRange{plan.copy.first, plan.copy.count} : FieldRange{0, program.states};
        if (program.graph)
            arena.use(pass, range, state);
        else
            pass.uses.push_back({{plan.result, version[plan.result]}, records(range.first, range.count), state});
    }

    void finish(const Plan& plan, std::uint64_t serial, std::span<const Step> steps, Compiled& output) {
        if (plan.copySlot)
            consume(plan, true, output.key.policy);
        // fieldResolve disables the shader hook only for empty inputs.
        // Paused simulation still consumes the new inputs and retained state.
        if (plan.upload)
            consume(plan, false, output.key.policy);

        std::array<Live, 4> current{};
        for (std::size_t i = 0; i < batch.resources.size(); ++i)
            current[i] = {batch.resources[i], serial};
        output.plan = compile(batch, {domain, serial, std::span(current).first(batch.resources.size())});
        // The native resolve borrows exactly these versions. The arena can
        // straddle multiple generations within a single copy or read.
        if (program.graph) {
            for (auto part = arena.versions.begin(); part != arena.versions.end(); ++part) {
                const auto next = std::next(part);
                const auto end = next == arena.versions.end() ? program.states : next->first;
                if (part->first < end)
                    output.plan.requireReturn({state0, part->second}, records(part->first, end - part->first), sample);
            }
        } else {
            output.plan.requireReturn({plan.result, version[plan.result]}, states, sample);
        }
        if (plan.upload)
            output.plan.requireReturn({plan.buffers, 1}, records(0, program.inputs), sample);
        if (plan.copySlot)
            output.plan.requireReturn({plan.buffers + 1, 1}, batch.resources.back().placement, upload);
        output.steps.reserve(steps.size());
        for (auto i : output.plan.order) {
            const auto id = batch.passes[i].name;
            if (id.id == update)
                output.steps.push_back(steps[id.occurrence]);
        }
    }

    std::shared_ptr<const Compiled> build(Plan& plan, const FieldFrame& frame, Compiled::Key key,
                                          std::uint64_t serial) {
        auto output = std::make_shared<Compiled>();
        output->key = key;
        begin(plan, key.valid);
        std::vector<Step> steps;
        if (program.graph) {
            // visit checks the bound before any node is emitted.
            if (frame.passes.size() <= FieldFrame::maxSteps)
                steps.resize(frame.passes.size());
            visit(program, frame, [&](unsigned i, const auto& command) {
                steps[i] = {i, 0, 0, (command.words[3] + 63) / 64, command};
                dispatch(steps[i], frame.passes[i].bindings, plan.buffers);
            });
            output->nodes.reserve(frame.passes.size());
            for (const auto& node : frame.passes)
                output->nodes.emplace_back(node);
        } else {
            const auto count = plan.upload ? frame.steps : 0u;
            steps.resize(count);
            for (unsigned i = 0; i < count; ++i) {
                auto& step = steps[i];
                step = {i, plan.result, 1 - plan.result, (program.states + 63) / 64, {}};
                step.dispatch.words = {program.inputs, program.states, i, count};
                dispatch(step, {}, plan.buffers);
                plan.result = step.target;
            }
        }
        finish(plan, serial, steps, *output);
        output->result = plan.result;
        return output;
    }
};
} // namespace

Plan Schedule::prepare(FieldProgram definition, const FieldFrame& frame, Policy mode, Bindings current,
                       std::optional<unsigned> copySlot) {
    pending.reset();
    if (!definition.inputs || !definition.states || definition.inputs > FieldProgram::maxRecords ||
        definition.states > FieldProgram::maxRecords || mode > Policy::implicit ||
        mode < Policy::retain)
        throw std::invalid_argument("Invalid field program or policy");
    frame.validate(definition);
    if (bool(frame.copy.tag) != copySlot.has_value() || (copySlot && *copySlot >= FieldCopy::slots))
        throw std::invalid_argument("Invalid field copy staging slot");
    const auto [first, second] = current.states;
    if (!current.inputs || !first || current.inputs == first || current.inputs == second || first == second ||
        bool(second) == definition.graph)
        throw std::invalid_argument("Missing or aliased field buffers");
    if (initialized && (current != objects || program.inputs != definition.inputs ||
                        program.states != definition.states || program.graph != definition.graph || policy != mode))
        throw std::invalid_argument("Changed persistent field bindings, program or policy");
    if (serial == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("Field recordings exhausted");

    Plan plan;
    plan.owner = session.domain();
    plan.serial = ++serial;
    plan.upload = !frame.inputs.empty();
    plan.buffers = definition.graph ? 1u : 2u;
    plan.copy = frame.copy;
    plan.copySlot = copySlot;
    const auto valid = initialized || mode == Policy::implicit;
    plan.clearInputs = !initialized && !plan.upload && mode == Policy::retain;
    plan.clearStates = !valid || frame.reset;
    plan.start = plan.clearStates && mode != Policy::retain ? 0u : source;
    plan.result = plan.start;

    const Compiled::Key key{definition.inputs, definition.states, frame.steps, frame.copy.first, frame.copy.count,
                            definition.graph, valid, plan.upload, frame.reset, mode, current};
    // The compiled plan contains resource indices and byte ranges only. The
    // slot is a private, non-aliasing allocation selected anew on each call.
    // Its shape depends on count and policy, never on which slot was free.
    auto& entry = cache[plan.start];
    if (!entry || !entry->matches(key, frame.passes))
        entry = Recording(definition, plan.owner).build(plan, frame, key, serial);
    plan.recording = entry;
    plan.steps = entry->steps;
    plan.result = entry->result;
    objects = current;
    program = definition;
    policy = mode;
    pending = static_cast<const Controls&>(plan);
    return plan;
}

void Schedule::check(const Plan& plan, Bindings current) const {
    if (!pending || !plan.recording || serial != plan.serial || !session.accepts(plan.owner) || objects != current ||
        plan.steps.data() != plan.recording->steps.data() || plan.steps.size() != plan.recording->steps.size() ||
        plan != *pending)
        throw std::invalid_argument("Stale or foreign field recording");
}

namespace {
template<class Ref>
rhi::Import<Ref> adopt(rhi::Domain owner, unsigned slot, std::uint64_t object) {
    return {Ref{{owner, slot, 1}}, object};
}
} // namespace

void Compute::prepare(const Schedule& schedule, const Plan& plan, Bindings current, const Kernel& kernel,
                      Transfer transfer, Lease& flight) {
    lease = nullptr;
    schedule.check(plan, current);
    const auto owner = plan.owner;
    const auto program = schedule.program;
    const auto root = schedule.policy == Policy::retain;
    const auto inlineWords = root && !program.graph;
    constexpr unsigned pitch = 256;
    static_assert(sizeof(detail::FieldDispatch) <= pitch);
    const auto inputBytes = records(0, program.inputs);
    const auto stateBytes = records(0, program.states);
    const auto params = transfer.parameters;
    const auto copy = transfer.snapshot;
    const auto persistent = [&](std::uint64_t id) {
        return id && (id == current.inputs || id == current.states[0] || id == current.states[1]);
    };
    if (transfer.resolve.inputs != current.inputs || transfer.resolve.state != current.states[plan.result] ||
        transfer.copySlot != plan.copySlot)
        throw std::invalid_argument("Field resolve or copy slot differs from the prepared recording");
    if (kernel.bound != current || (!root && kernel.parameters != params.object) ||
        persistent(copy.object) || persistent(params.object) || persistent(transfer.zeros) ||
        (copy.object && (copy.object == params.object || copy.object == transfer.zeros)) ||
        (params.object && params.object == transfer.zeros))
        throw std::invalid_argument("Stale or aliased field resources");
    if (!inputBytes.fits(kernel.inputCapacity) || !stateBytes.fits(kernel.stateCapacity[0]) ||
        (!program.graph && !stateBytes.fits(kernel.stateCapacity[1])))
        throw std::invalid_argument("Field buffers are shorter than the declared program");
    const auto trailer = schedule.policy == Policy::implicit ? sizeof(std::uint32_t) : 0;
    if (bool(copy.object) != plan.copySlot.has_value() ||
        (copy.object && (records(0, plan.copy.count).size + trailer > copy.bytes ||
                         *plan.copySlot >= FieldCopy::slots)))
        throw std::invalid_argument("Invalid field readback allocation");
    const auto prefix = root && program.graph ? (inputBytes.size + pitch - 1) / pitch * pitch : 0;
    if (transfer.offset != prefix || (root && plan.upload && !inputBytes.fits(params.bytes)) ||
        (!inlineWords && !plan.steps.empty() && params.bytes < prefix + pitch * plan.steps.size()))
        throw std::invalid_argument("Invalid field upload allocation");

    constexpr auto parameterSlot = staging + FieldCopy::slots;
    const auto parameters = adopt<rhi::Buffer>(owner, parameterSlot, params.object);
    const auto input = adopt<rhi::Buffer>(owner, inputs, current.inputs);
    const auto state = [&](unsigned i) { return adopt<rhi::Buffer>(owner, i, current.states[i]); };

    using enum rhi::BindingAccess;
    const rhi::BindingSlot slots[]{{0, uniform}, {1, storageRead},
                                   {2, program.graph ? storageReadWrite : storageRead}, {3, storageWrite}};
    const auto first = inlineWords ? 1u : 0u;
    const auto count = plan.buffers + 2 - first;
    const auto layout = adopt<rhi::BindingLayout>(owner, 0, kernel.layout);
    const unsigned inlineBytes = inlineWords ? sizeof(detail::FieldDispatch::words) : 0;
    const rhi::ComputeProgram shader{adopt<rhi::Compute>(owner, 0, kernel.pipeline),
                                     {layout, std::span(slots).subspan(first, count), inlineBytes},
                                     program.graph ? "field-graph" : "field-step"};

    flight.begin(owner);
    try {
        // The resolve set still holds the buffers on pause and bypass.
        flight.retain(input);
        for (unsigned i = 0; i < plan.buffers; ++i)
            flight.retain(state(i));
        if (root && plan.upload)
            flight.retain(parameters);
        if (root && (plan.clearInputs || plan.clearStates))
            flight.retain(adopt<rhi::Buffer>(owner, parameterSlot + 1, transfer.zeros));
        if (plan.copySlot)
            flight.retain(adopt<rhi::Buffer>(owner, staging + *plan.copySlot, copy.object));
        encoder.emplace(owner, commands, rhi::Groups{kernel.maximum});
        for (std::size_t i = 0; i < plan.steps.size(); ++i) {
            const auto& step = plan.steps[i];
            auto& row = resources[i];
            if (!inlineWords) {
                const auto bytes = program.graph ? sizeof(step.dispatch) : sizeof(step.dispatch.words);
                row[0] = {0, uniform, rhi::BufferBinding{parameters, {prefix + i * pitch, bytes}, params.bytes}};
            }
            row[1] = {1, storageRead, rhi::BufferBinding{input, inputBytes, kernel.inputCapacity}};
            row[2] = {2, slots[2].access, rhi::BufferBinding{state(step.source), stateBytes,
                                                       kernel.stateCapacity[step.source]}};
            if (!program.graph)
                row[3] = {3, storageWrite, rhi::BufferBinding{state(step.target), stateBytes,
                                                       kernel.stateCapacity[step.target]}};
            const auto table = adopt<rhi::BindingSet>(owner, step.source, kernel.tables[step.source]);
            encoder->dispatch(flight, shader, {table, layout, std::span(row).subspan(first, count)},
                              {step.groups}, inlineBytes);
        }
        flight.seal();
        serial = plan.serial;
        lease = &flight;
    } catch (...) {
        (void)flight.abandon();
        throw;
    }
}

FieldCopy Schedule::submitted(const Plan& plan) noexcept {
    if (!pending || !plan.recording || serial != plan.serial || !session.accepts(plan.owner))
        return {};
    const auto copy = pending->copy;
    source = plan.recording->result;
    initialized = true;
    pending.reset();
    return copy;
}
} // namespace engine::gpu::passes::field
