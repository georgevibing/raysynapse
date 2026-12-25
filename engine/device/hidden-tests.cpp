// CPU checks for Quality::occlusionCulling: the sizes of the depth pyramid, and which draws take which copies in
// each round. kit-check --culling checks the picture.
#include "hidden.hpp"
#include <cstdio>
#include <vector>

namespace {
using namespace engine::gpu::hidden;
using enum Plan::Way;
int failures = 0;
void expect(bool ok, const char* what) {
    if (!ok) {
        std::fprintf(stderr, "hidden: FAILED %s\n", what);
        ++failures;
    }
}

void pyramid() {
    const engine::gpu::pyramid::Pyramid shape({1919, 1080});
    expect(shape.mips[0] == glm::uvec4(0, 960, 540, 0) && shape.mips[1] == glm::uvec4(960 * 540, 480, 270, 0) && shape.levels == 11,
           "each level halves the last");
    unsigned texels = 0;
    for (unsigned i = 0; i < shape.levels; ++i)
        texels += shape.mips[i].y * shape.mips[i].z;
    expect(texels == shape.texels && shape.mips[shape.levels - 1].y == 1 && shape.mips[shape.levels - 1].z == 1, "it ends in one texel");
    const engine::gpu::pyramid::Pyramid one({1, 1});
    expect(one.levels == 1 && one.texels == 1, "a single pixel has one level");
}

// A scene of `draws` objects of which the plan tests those in `tested`.
struct Test {
    Plan plan;
    std::vector<unsigned> bits;
    Test(unsigned draws, std::initializer_list<unsigned> tested, const std::vector<unsigned>& shown = {}) {
        plan.begin(draws);
        for (const auto id : tested)
            plan.add(id, {glm::vec3(float(id)), glm::vec3(1)}, 1000 + id);
        plan.expect(shown, bits);
    }
    Plan::Call ask(Round round, unsigned first, unsigned copies) {
        plan.enter(round);
        return plan.ask(first, copies, 30, 60);
    }
};

void nothingToTest() {
    Test empty(100, {});
    expect(!empty.plan.active() && !empty.plan.looks(), "a scene of small objects has no test");
    for (const auto round : {FIRST, SECOND, BOTH, NONE})
        expect(empty.ask(round, 3, 4).way == direct, "and draws all of them");
    expect(empty.plan.commands.empty(), "without the graphics card");
}

void firstFrame() {
    Test t(40, {4, 5, 33});
    expect(t.plan.active() && t.plan.looks() && t.plan.words() == 2, "forty objects have two words of bits");
    expect(t.bits.size() == PARTS * 2 + COUNTS && t.bits[PARTS * 2 + BOXES] == 3, "the counts follow the bits");
    expect(t.bits[0] == 0 && t.bits[1] == 0, "nothing is known yet");
    expect(t.ask(FIRST, 4, 2).way == nothing && t.ask(FIRST, 6, 1).way == direct, "the first round draws what has no test");
    const auto later = t.ask(SECOND, 4, 2);
    expect(later.way == counted && later.command == 0 && later.region == 0 && later.copies == 2, "the second asks the graphics card for the rest");
    expect(t.ask(SECOND, 6, 1).way == nothing, "and leaves out what the first drew");
    const auto all = t.ask(BOTH, 4, 2);
    expect(all.way == counted && all.command == 1 && all.region == 2 && t.ask(BOTH, 6, 1).way == direct, "the colour takes both");
    const auto& a = t.plan.commands[0];
    const auto& b = t.plan.commands[1];
    expect(a.first == 4 && a.copies == 2 && a.firstIndex == 30 && a.indexCount == 60 && !a.both && b.both && b.region == 2, "a command says what to draw");
    expect(t.ask(NONE, 4, 2).way == direct, "a mirror draws every object");
}

void laterFrames() {
    // 4, 5 and 33 showed. So did 2, which has no test, and 7, which the last frame had and this one does not.
    const std::vector<unsigned> shown{1u << 2 | 1u << 4 | 1u << 5 | 1u << 7, 1u << 1};
    Test t(40, {4, 5, 6, 8, 33}, shown);
    expect(t.bits[0] == (1u << 4 | 1u << 5) && t.bits[1] == 1u << 1 && t.plan.looks(), "only what this frame tests counts as drawn");
    expect(t.ask(FIRST, 4, 2).way == direct && t.ask(SECOND, 4, 2).way == nothing && t.ask(BOTH, 4, 2).way == direct, "what showed needs no list");
    const auto some = t.ask(FIRST, 4, 3);
    expect(some.way == listed && some.region == 0 && some.copies == 2 && t.plan.list == std::vector<unsigned>{4, 5}, "a longer run takes those that showed");
    expect(t.ask(SECOND, 4, 3).way == counted && t.ask(BOTH, 4, 3).way == counted, "and the graphics card finds the others");
    expect(t.ask(FIRST, 8, 1).way == nothing && t.ask(SECOND, 8, 1).way == counted, "what was hidden waits");
    Test same(40, {4, 5, 33}, shown);
    expect(!same.plan.looks(), "when all of them showed the second round has nothing to do");
    Test shorter(400, {4, 399}, {1u << 4});
    expect(shorter.bits[0] == 1u << 4 && shorter.plan.words() == 13 && shorter.plan.looks(), "a scene may have grown since");
}

void noRoom() {
    Test t(10, {1, 2});
    expect(t.plan.calls() == 76 && t.plan.places() == 76, "a frame has room for some draws of each object");
    unsigned asked = 0;
    while (asked < 1000 && t.ask(BOTH, 1, 2).way == counted)
        ++asked;
    expect(asked == 38 && t.plan.commands.size() == 38, "then every copy draws");
    Test first(10, {1, 2, 3}, {1u << 1 | 1u << 2});
    asked = 0;
    while (asked < 1000 && first.ask(FIRST, 1, 3).way == listed)
        ++asked;
    expect(asked == 41 && first.plan.list.size() == 82, "in the first round too");
    t.plan.begin(10);
    expect(!t.plan.active() && t.plan.commands.empty() && t.plan.list.empty(), "a frame starts empty");
}

void pace() {
    const std::vector<unsigned> unknown(COUNTS), little{5, 900, 50, 0}, much{40, 2000, 50, 0};
    Pace view;
    expect(view.tests(unknown, 4000, .5f) && view.tests(unknown, 4000, .5f), "a view tests until it knows more");
    expect(view.tests(much, 4000, .5f) && view.tests(much, 4000, .5f), "and while that saves something");
    unsigned tests = 0;
    for (unsigned i = 0; i < 4 * REST; ++i)
        tests += view.tests(little, 4000, .5f);
    expect(tests == 4, "without a gain it looks now and then");
    expect(view.tests(little, 4000, 0) && view.tests(much, 4000, .5f), "a test that costs nothing never rests, and a gain wakes the view");
    expect(!view.tests(much, 4000, 2), "what pays for a cheap test does not pay for a dear one");
}
} // namespace

int main() {
    pace();
    pyramid();
    nothingToTest();
    firstFrame();
    laterFrames();
    noRoom();
    return failures != 0;
}
