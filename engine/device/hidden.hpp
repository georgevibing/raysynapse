#pragma once
// Quality::occlusionCulling, the part of the processor: which objects the graphics card tests, and the draws that take
// their copies from it. shaders/hidden.slang does the test. passes/hidden-objects.hpp holds the buffers and records it.

#include "../render/draw-queue.hpp"
#include "depth-pyramid.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <stdexcept>
#include <vector>

namespace engine::gpu::hidden {
// The processor draws first what showed in the last frame that has finished. Behind the depth of that the graphics
// card tests every object, and the second draws take the others that show. Everything after them takes both. A
// wrong guess costs time and never changes the picture.
enum Round : unsigned { FIRST, SECOND, BOTH, NONE };
constexpr unsigned LEAST = 128;      // Triangles. An object with fewer costs less than its test.
constexpr unsigned MOST = 1u << 16;  // Objects in a scene.
constexpr unsigned SHARE = 6;        // Draws, and places in their lists, for each object of a frame.
constexpr unsigned COMMANDS = 65535; // A browser starts at most this many groups at once.
constexpr unsigned REST = 8;         // A view that gains nothing looks again after this many frames.

struct Box {
    glm::vec3 center;
    unsigned id;
    glm::vec3 half;
    unsigned triangles;
};
static_assert(sizeof(Box) == 32);
struct Command {
    unsigned first, copies, region, both; // Objects that follow each other, where their list starts, and whether
    unsigned firstIndex, indexCount, spare[2]{}; // it holds those of the first round too.
};
static_assert(sizeof(Command) == 32);
struct Constants {
    glm::mat4 now{1};
    glm::vec4 screen{0};
    glm::uvec4 sizes{0};
    std::array<glm::uvec4, pyramid::MIPS> mips{};
};
static_assert(sizeof(Constants) == 352);
// The words of bits, one bit for each object of the scene: what the first round draws, what the second adds and
// what shows. The counts of what a frame left out follow them. The last two come back to the processor.
enum Part : unsigned { DRAWN, ADDED, SHOWS, PARTS };
enum Count : unsigned { OBJECTS, TRIANGLES, BOXES, COUNTS = 4 }; // BOXES is how many it tested.

// What a test costs: as much as drawing this many triangles for each pixel. The first is for a view without virtual
// geometry, and the second for one that has the depth pyramid anyway. A browser also pays for every indirect draw
// of the second round, even for an empty one.
#ifdef __EMSCRIPTEN__
constexpr float COST = 2, COST_BESIDE_CLUSTERS = 2;
#else
constexpr float COST = .5f, COST_BESIDE_CLUSTERS = 0;
#endif

// Whether the next frame of a view tests its objects. Where the last test found fewer triangles to leave out than it
// costs, the view rests, because the picture is the same without it.
struct Pace {
    unsigned rested = 0;
    // `last` are the counts of the last test that has come back, `cost` one of the above.
    [[nodiscard]] bool tests(std::span<const unsigned> last, std::uint64_t pixels, float cost) {
        const bool gains = !last[BOXES] || float(last[TRIANGLES]) >= cost * float(pixels);
        rested = gains || rested + 1 >= REST ? 0 : rested + 1;
        return !rested;
    }
};

// The objects of one view and the draws that ask for them.
class Plan {
  public:
    enum class Way {
        direct,  // All copies.
        listed,  // `copies` of them, whose numbers start at `region` in `list`.
        counted, // The graphics card says how many.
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
    // The device cannot hold what the test needs. Every object draws, and the view reports `reason`, a text that stays.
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
    // What showed in the last frame of this view that has finished: a bit for each object, or nothing. Before the
    // first draw. Fills the bits of this frame, PARTS * words() + COUNTS of them.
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
    // Whether the second round has anything to look for.
    [[nodiscard]] bool looks() const { return expected < boxes.size(); }
    // Bits need a word after the last object, so that a run can ask for its end.
    [[nodiscard]] unsigned words() const { return unsigned(states.size() / 32 + 1); }
    [[nodiscard]] unsigned calls() const { return calls(boxes.size()); }
    [[nodiscard]] unsigned places() const { return places(boxes.size()); }
    // The same for a view that tests so many.
    [[nodiscard]] static unsigned calls(std::size_t tested) { return unsigned((std::min)(std::uint64_t(COMMANDS), std::uint64_t(tested) * SHARE + 64)); }
    [[nodiscard]] static unsigned places(std::size_t tested) { return unsigned(tested) * SHARE + 64; }

    // What the next draws take. NONE draws every object, for a view that has no test of its own.
    void enter(Round round) { now = active() ? round : NONE; }
    // How to draw copies of a mesh that follow each other.
    [[nodiscard]] Call ask(unsigned first, unsigned copies, unsigned firstIndex, unsigned indexCount) {
        if (now == NONE)
            return {Way::direct};
        if (!copies || first >= states.size() || copies > states.size() - first)
            throw std::invalid_argument("Occlusion instance run outside the scene");
        unsigned seen = 0;
        for (unsigned id = first; id < first + copies; ++id) {
            if (states[id] == UNTESTED) // The first round draws all of them.
                return {now == SECOND ? Way::nothing : Way::direct};
            seen += states[id] == EXPECTED;
        }
        if (seen == copies)
            return {now == SECOND ? Way::nothing : Way::direct};
        // Without room every copy draws. That costs time, and the picture stays the same.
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
    std::vector<unsigned> list; // The numbers of the objects that the first round takes from longer runs.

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
} // namespace engine::gpu::hidden
