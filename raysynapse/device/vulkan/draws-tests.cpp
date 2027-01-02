// SPDX-License-Identifier: MIT
#include "draws.hpp"
#include "../tests/passes/draw-lists.hpp"
#include <algorithm>
#include <cstring>
#include <iostream>

// Counts the commands of SceneRecorder without a graphics card, and refuses a draw whose state does not fit. The functions
// of Vulkan below take the place of those of the loader.
namespace {
using namespace raysynapse::gpu;
using test::require;

template<class Handle> Handle handle(std::uint64_t id) { return reinterpret_cast<Handle>(id); }
template<class Handle> std::uint64_t number(Handle of) { return reinterpret_cast<std::uint64_t>(of); }
enum Address : std::uint64_t { triangles = 1, numbers, expected, counted, tested, collected, gathered, corners, ahead, joined };
const vk::DrawSources buffers{.triangles = handle<VkBuffer>(triangles), .numbers = handle<VkBuffer>(numbers),
                              .expected = handle<VkBuffer>(expected), .counted = handle<VkBuffer>(counted),
                              .tested = handle<VkBuffer>(tested), .collected = handle<VkBuffer>(collected),
                              .gathered = handle<VkBuffer>(gathered), .corners = handle<VkDescriptorSet>(corners)};

struct Commands {
    const test::DrawLists* lists = nullptr;
    const hidden::Plan* plan = nullptr;
    test::Calls calls{};
    std::uint64_t state = 0, indices = triangles, objects = numbers, offset = 0;
    std::uint64_t sets[4]{}, layouts[4]{};
    unsigned commands = 0, writes = 0;
    VkBool32 write = VK_FALSE;
    std::span<const std::byte> memory{}; // Of joined draws.
    std::vector<unsigned> objectsDrawn{};
    void ready(unsigned drawn, bool collects) const {
        lists->fits(drawn, state, sets[1], collects);
        require(layouts[1] == (collects ? 2 : 1), "The table of another layout");
        require(indices == (collects ? collected : triangles), "The wrong triangles are bound");
        require(!collects || (sets[3] == corners && layouts[3] == 2), "The corners of the clusters are not bound");
    }
    void join(VkDeviceSize at, uint32_t many, uint32_t stride) {
        require(stride == sizeof(VkDrawIndexedIndirectCommand), "The commands follow each other without a gap");
        for (uint32_t i = 0; i < many; ++i, at += stride) {
            require(at + stride <= memory.size(), "A command outside of the memory of the frame");
            VkDrawIndexedIndirectCommand command{};
            std::memcpy(&command, memory.data() + at, sizeof(command));
            const auto object = command.firstInstance;
            ready(object, false);
            require(command.indexCount == 300 && command.firstIndex == 300 * object && !command.vertexOffset, "Other triangles");
            require(objects == numbers && !offset && command.instanceCount == 1, "A joined draw takes the wrong numbers");
            objectsDrawn.push_back(object);
        }
    }
    void done() const {
        require(indices == triangles, "A list has to leave what the frame binds only once");
        require(commands == plan->commands.size(), "A counted draw was left out");
    }
} seen;

struct Driver {
    void bindVertex(VkCommandBuffer, uint32_t slot, VkBuffer buffer, VkDeviceSize offset, VkDeviceSize stride) const {
        require(slot == 1 && stride == 4, "Another vertex buffer");
        seen.objects = number(buffer), seen.offset = offset, ++seen.calls.numbers;
    }
    void setDepthWrite(VkCommandBuffer, VkBool32 on) const { seen.write = on, ++seen.writes; }
};
using Recorder = vk::SceneRecorder<Driver>;
bool dynamicDepth = false;

rhi::Surface<Recorder> surface(unsigned material, bool gathered) {
    if (material == test::DrawLists::missing)
        return {};
    return {{handle<VkPipeline>(test::DrawLists::program(material, gathered)), handle<VkPipelineLayout>(gathered ? 2 : 1),
             dynamicDepth ? Recorder::DepthWrite::on : Recorder::DepthWrite::fixed},
            {.maps = handle<VkDescriptorSet>(test::DrawLists::table(material, gathered))}};
}

test::Calls count(test::DrawLists& lists, std::span<const unsigned> ids, bool tests, bool collects) {
    seen = {.lists = &lists, .plan = &lists.plan};
    auto from = buffers;
    if (!tests)
        from.numbers = VK_NULL_HANDLE; // The view tests nothing, so what is bound stays.
    const Driver device;
    Recorder to(device, {}, from);
    lists.record(to, ids, surface, tests, collects);
    seen.done();
    return seen.calls;
}

// The calls for a crowd with memory for `room` joined draws on a device that takes `most` in one call, and each of its objects
// drawn once.
test::Calls crowd(unsigned robots, bool grouped, std::size_t room, uint32_t most = UINT32_MAX) {
    test::DrawLists lists(robots);
    std::vector<std::byte> memory(room * sizeof(VkDrawIndexedIndirectCommand));
    rhi::DrawMemory<VkDrawIndexedIndirectCommand> commands(memory);
    seen = {.lists = &lists, .plan = &lists.plan, .memory = memory};
    auto from = buffers;
    from.numbers = VK_NULL_HANDLE;
    from.joined = handle<VkBuffer>(joined);
    from.room = &commands;
    from.most = most;
    const Driver device;
    Recorder to(device, {}, from);
    passes::DrawOrder order;
    lists.record(to, grouped ? order.group(lists.all, lists.scene.draws, lists.scene) : std::span<const unsigned>(lists.all), surface);
    seen.done();
    std::ranges::sort(seen.objectsDrawn);
    require(seen.objectsDrawn == lists.all, "An object of the crowd is lost or draws twice");
    return seen.calls;
}
void crowds() {
    for (const unsigned robots : {1u, 7u, 127u}) {
        const test::Calls each{.programs = 8 * robots, .tables = 13 * robots, .draws = 17 * robots};
        const test::Calls joined{.programs = 3, .tables = 5, .indirect = 5};
        require(crowd(robots, false, 0) == each, "Without memory each draw is a call of its own");
        require(crowd(robots, false, 17 * robots) == each, "A few draws that follow each other stay calls of their own");
        require(crowd(robots, true, 17 * robots) == (robots == 1 ? each : joined), "A crowd takes one call for each of its materials");
    }
    require(crowd(7, true, 20) == test::Calls{.programs = 3, .tables = 5, .draws = 99, .indirect = 1}, "What finds no place draws by itself");
    require(crowd(7, true, 7) == test::Calls{.programs = 3, .tables = 5, .draws = 119}, "Memory for a few draws joins none");
    // 35, 21, 28, 21 and 14 draws.
    require(crowd(7, true, 119, 20) == test::Calls{.programs = 3, .tables = 5, .indirect = 9}, "A call has more draws than the device takes");
}
} // namespace

extern "C" {
VKAPI_ATTR void VKAPI_CALL vkCmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline next) {
    seen.state = number(next), ++seen.calls.programs;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout layout, uint32_t first,
                                                   uint32_t many, const VkDescriptorSet* sets, uint32_t, const uint32_t*) {
    require(first < 4 && many == 1, "One set at a time");
    seen.sets[first] = number(*sets), seen.layouts[first] = number(layout), ++seen.calls.tables;
}
VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer(VkCommandBuffer, VkBuffer buffer, VkDeviceSize, VkIndexType) {
    seen.indices = number(buffer), ++seen.calls.indices;
}
VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexed(VkCommandBuffer, uint32_t count, uint32_t copies, uint32_t first, int32_t, uint32_t base) {
    require(count == 300 && first % 300 == 0, "Other triangles");
    const auto listed = seen.offset / 4;
    require(seen.objects == numbers ? !seen.offset : seen.objects == expected && !base && listed + copies <= seen.plan->list.size(),
            "A draw takes the wrong numbers");
    const auto object = seen.objects == numbers ? base : seen.plan->list[listed];
    seen.ready(object, false);
    seen.objectsDrawn.push_back(object);
    ++seen.calls.draws;
}
VKAPI_ATTR void VKAPI_CALL vkCmdDrawIndexedIndirect(VkCommandBuffer, VkBuffer buffer, VkDeviceSize offset, uint32_t many, uint32_t stride) {
    const bool tests = number(buffer) == tested;
    if (number(buffer) == joined) {
        seen.join(offset, many, stride);
    } else if (number(buffer) == ahead) {
        require(offset == sizeof(cull::Indexed) * seen.commands++ && many == 1 && seen.objects == numbers, "A command was left out or drawn twice");
        require(seen.state && seen.sets[1] && seen.indices == triangles, "A command without its program, table or triangles");
    } else if (tests) {
        const auto& asked = seen.plan->commands.at(seen.commands);
        seen.ready(asked.first, false);
        require(seen.objects == counted && seen.offset == 4ull * asked.region, "A counted draw takes the wrong numbers");
        require(offset == 20ull * seen.commands++ && many == 1, "A command was left out or drawn twice");
    } else
        seen.ready(seen.lists->stands(offset), number(buffer) == gathered);
    ++seen.calls.indirect;
}
}

int main() try {
    crowds();
    test::DrawLists lists;
    require(count(lists, lists.all, false, false) == test::Calls{.programs = 2, .tables = 3, .draws = 5}, "Direct draws");
    lists.test(hidden::FIRST, 0b0100'0101);
    require(count(lists, lists.all, true, false) == test::Calls{.programs = 2, .tables = 3, .numbers = 2, .draws = 2},
            "The first round of the object test");
    lists.plan.enter(hidden::SECOND);
    require(count(lists, lists.all, true, false) == test::Calls{.programs = 2, .tables = 3, .numbers = 4, .indirect = 4},
            "Each counted draw brings its numbers");
    lists.test(hidden::BOTH, 0b0100'0101);
    require(count(lists, lists.all, true, false) == test::Calls{.programs = 2, .tables = 3, .numbers = 5, .draws = 1, .indirect = 4},
            "Both rounds at once");
    lists.test(hidden::NONE, 0);
    lists.collect(clusters::Current::Rounds::both);
    require(count(lists, lists.with(), false, true) ==
                test::Calls{.programs = 4, .tables = 6, .indices = 2, .draws = 5, .indirect = 4},
            "Clusters");
    // Config::gpuCulling: each command names its first copy, so nothing binds numbers.
    cull::Plan culled;
    require(culled.build(lists.scene.draws, lists.all, true, lists.scene.draws.size()), "A list to cull");
    seen = {.lists = &lists, .plan = &lists.plan};
    const vk::DrawSources named{.triangles = handle<VkBuffer>(triangles), .tested = handle<VkBuffer>(ahead)};
    const Driver driver;
    Recorder to(driver, {}, named);
    passes::record(to, culled, [](unsigned material, bool, auto& next) { next = surface(material, false); });
    require(seen.calls == test::Calls{.programs = 2, .tables = 3, .indirect = 5}, "Commands that were counted ahead of the pass");
    require(!seen.writes, "A program that fixes its depth writes needs no command for them");
    dynamicDepth = true;
    (void)count(lists, lists.all, false, false);
    require(seen.writes == seen.calls.programs, "A new program needs the depth writes again");
    const auto depth = [&](std::initializer_list<std::pair<std::uint64_t, Recorder::DepthWrite>> programs) {
        seen = {.lists = &lists, .plan = &lists.plan};
        const Driver device;
        Recorder to(device, {}, buffers);
        for (const auto& [id, writes] : programs) {
            require(to.program({handle<VkPipeline>(id), handle<VkPipelineLayout>(1), writes}), "A program can draw");
            require(writes == Recorder::DepthWrite::fixed || seen.write == (writes == Recorder::DepthWrite::on),
                    "The depth writes are those of an earlier run");
        }
        return seen.writes;
    };
    using enum Recorder::DepthWrite;
    require(depth({{1, on}, {1, off}, {1, off}}) == 2, "One program can write depth or leave it");
    require(depth({{1, on}, {2, fixed}, {1, on}}) == 2, "A program that fixes its depth writes ends those of the command buffer");
    std::cout << "Vulkan scene draws: calls and state\n";
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
