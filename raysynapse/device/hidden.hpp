#pragma once
// CPU side of Quality::occlusionCulling: selects the objects the GPU tests and plans the draws that consume the result.
// shaders/hidden.slang performs the test. passes/hidden-objects.hpp owns the buffers and records the passes.

#include "../render/draw-queue.hpp"
#include "depth-pyramid.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace raysynapse::gpu::hidden {
// Two-pass occlusion culling. FIRST draws the objects visible in the last completed frame. The GPU then tests every
// object against the resulting depth, and SECOND draws the remaining visible ones. Later passes use BOTH. A wrong
// prediction costs time and never changes the image.
enum Round : unsigned { FIRST, SECOND, BOTH, NONE };
constexpr unsigned LEAST = 128;      // Minimum triangle count of a tested object. Smaller objects cost less to draw.
constexpr unsigned MOST = 1u << 16;  // Maximum number of objects in a scene.
constexpr unsigned SHARE = 6;        // Draw commands and list entries reserved per object of a frame.
constexpr unsigned COMMANDS = 65535; // WebGPU default limit of workgroups per dispatch dimension.
constexpr unsigned REST = 8;         // Frames between tests for a view in which culling has no benefit.

struct Box {
    glm::vec3 center;
    unsigned id;
    glm::vec3 half;
    unsigned triangles;
};
static_assert(sizeof(Box) == 32);
struct Command {
    unsigned first, copies, region, both; // Object run, start of its list, and whether the list
    unsigned firstIndex, indexCount, spare[2]{}; // also holds the objects of the first round.
};
static_assert(sizeof(Command) == 32);
struct Constants {
    glm::mat4 now{1};
    glm::vec4 screen{0};
    glm::uvec4 sizes{0};
    std::array<glm::uvec4, pyramid::MIPS> mips{};
};
static_assert(sizeof(Constants) == 352);
// Bit arrays with one bit per scene object: drawn by the first round, added by the second, visible. The culled counts
// follow them. The visible bits and the counts are read back by the CPU.
enum Part : unsigned { DRAWN, ADDED, SHOWS, PARTS };
enum Count : unsigned { OBJECTS, TRIANGLES, BOXES, COUNTS = 4 }; // BOXES is the number of tested objects.

// Cost of a test in triangles per pixel. COST applies to a view without virtual geometry, COST_BESIDE_CLUSTERS to one
// that builds the depth pyramid anyway. In a browser each indirect draw of the second round has a cost, even when it is
// empty.
#ifdef __EMSCRIPTEN__
constexpr float COST = 2, COST_BESIDE_CLUSTERS = 2;
#else
constexpr float COST = .5f, COST_BESIDE_CLUSTERS = 0;
#endif

// Decides whether the next frame of a view tests its objects. The view pauses testing while the last test culled fewer
// triangles than it costs. The image is the same either way.
struct Pace {
    unsigned rested = 0;
    // `last` holds the counts of the last completed test, `cost` is one of the constants above.
    [[nodiscard]] bool tests(std::span<const unsigned> last, std::uint64_t pixels, float cost) {
        const bool gains = !last[BOXES] || float(last[TRIANGLES]) >= cost * float(pixels);
        rested = gains || rested + 1 >= REST ? 0 : rested + 1;
        return !rested;
    }
};

// The tested objects of one view and the draws that reference them.
class Plan {
  public:
    enum class Way {
        direct,  // All instances.
        listed,  // `copies` instances whose IDs start at `region` in `list`.
        counted, // The GPU writes the instance count.
        nothing
    };
    struct Call {
        Way way;
        unsigned command = 0, region = 0, copies = 0;
    };
    void begin(std::size_t draws) {
        boxes.clear();
        commands.clear();
        list.clear();
        states.assign(draws, UNTESTED);
        used = expected = 0;
        now = NONE;
        why = nullptr;
    }
    // Disables the test when the device cannot hold its buffers. Every object is drawn and the view reports `reason`,
    // which must have static lifetime.
    void refuse(const char* reason) {
        begin(0);
        why = reason;
    }
    [[nodiscard]] const char* refused() const { return why; }
    void add(unsigned id, const render::Bounds& bounds, unsigned triangles) {
        if (id >= states.size())
            throw std::invalid_argument("Occlusion object outside the scene");
        boxes.push_back({bounds.center, id, bounds.half, triangles});
        states[id] = TESTED;
    }
    // `shown` holds one visibility bit per object from the last completed frame of this view, or is empty. Call before
    // the first draw. Writes PARTS * words() + COUNTS words for this frame to `bits`.
    void expect(std::span<const unsigned> shown, std::vector<unsigned>& bits) {
        bits.assign(PARTS * words() + COUNTS, 0);
        bits[PARTS * words() + BOXES] = unsigned(boxes.size());
        // A failed recording can retry the same plan with a newer prediction.
        expected = 0;
        for (const auto& box : boxes) {
            states.at(box.id) = TESTED;
            if (box.id / 32 < shown.size() && shown[box.id / 32] >> box.id % 32 & 1) {
                states[box.id] = EXPECTED;
                bits[box.id / 32] |= 1u << box.id % 32;
                ++expected;
            }
        }
    }
    [[nodiscard]] bool active() const { return !boxes.empty(); }
    // True when the second round has objects to test.
    [[nodiscard]] bool looks() const { return expected < boxes.size(); }
    // One extra word, so that the end of a run can be addressed.
    [[nodiscard]] unsigned words() const { return unsigned(states.size() / 32 + 1); }
    [[nodiscard]] unsigned calls() const { return calls(boxes.size()); }
    [[nodiscard]] unsigned places() const { return places(boxes.size()); }
    // The same for a given number of tested objects.
    [[nodiscard]] static unsigned calls(std::size_t tested) { return unsigned((std::min)(std::uint64_t(COMMANDS), std::uint64_t(tested) * SHARE + 64)); }
    [[nodiscard]] static unsigned places(std::size_t tested) { return unsigned(tested) * SHARE + 64; }

    // Selects the round of the following draws. NONE draws every object, for a view without a test.
    void enter(Round round) { now = active() ? round : NONE; }
    // How to draw a run of consecutive instances of one mesh.
    [[nodiscard]] Call ask(unsigned first, unsigned copies, unsigned firstIndex, unsigned indexCount) {
        if (now == NONE)
            return {Way::direct};
        if (!copies || first >= states.size() || copies > states.size() - first)
            throw std::invalid_argument("Occlusion instance run outside the scene");
        unsigned seen = 0;
        for (unsigned id = first; id < first + copies; ++id) {
            if (states[id] == UNTESTED) // Untested objects are drawn by the first round.
                return {now == SECOND ? Way::nothing : Way::direct};
            seen += states[id] == EXPECTED;
        }
        if (seen == copies)
            return {now == SECOND ? Way::nothing : Way::direct};
        // When the lists are full every instance is drawn. The image does not change.
        if (now == FIRST) {
            if (!seen)
                return {Way::nothing};
            if (list.size() + seen > places())
                return {Way::direct};
            const auto region = unsigned(list.size());
            for (unsigned id = first; id < first + copies; ++id)
                if (states[id] == EXPECTED)
                    list.push_back(id);
            return {Way::listed, 0, region, seen};
        }
        if (commands.size() == calls() || used + copies > places())
            return {Way::direct};
        commands.push_back({first, copies, used, now == BOTH, firstIndex, indexCount});
        used += copies;
        return {Way::counted, unsigned(commands.size() - 1), used - copies, copies};
    }

    std::vector<Box> boxes;
    std::vector<Command> commands;
    std::vector<unsigned> list; // Object IDs that the first round draws from partially visible runs.

  private:
    enum State : std::uint8_t { UNTESTED, TESTED, EXPECTED };
    const char* why = nullptr;
    std::vector<State> states;
    unsigned used = 0, expected = 0;
    Round now = NONE;
};

// Bytes required by the hidden-object kernels. The two vertex streams hold
// the same maximum number of object IDs. Only the GPU-written one is compacted.
struct Storage {
    static constexpr std::uint64_t dispatch = 3 * sizeof(unsigned), stride = 5 * sizeof(unsigned);
    std::uint64_t boxes, bits, prefixes, objects, commands, arguments;
    Storage(std::size_t tested, unsigned words)
        : boxes(tested * sizeof(Box)), bits(4ull * (PARTS * words + COUNTS)), prefixes(16ull * words),
          objects(4ull * Plan::places(tested)), commands(sizeof(Command) * Plan::calls(tested)),
          arguments(stride * Plan::calls(tested)) {}
};

// Direct and predicted draws both use an indexed call. Only the choice
// of vertex stream and its first instance differ. Counted draws use the
// compacted list and an indirect command written by hiddenDraws.
template<class Indexed, class Counted>
void encode(Plan* plan, unsigned id, unsigned first, unsigned count, unsigned copies, Indexed indexed,
            Counted indirect) {
    const auto call = plan ? plan->ask(id, copies, first, count) : Plan::Call{Plan::Way::direct};
    using enum Plan::Way;
    if (call.way == direct)
        indexed(direct, id, copies);
    else if (call.way == listed)
        indexed(listed, call.region, call.copies);
    else if (call.way == counted)
        indirect(call.command, 4ull * call.region, 4ull * call.copies);
}
} // namespace raysynapse::gpu::hidden
