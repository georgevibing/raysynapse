// CPU checks for contact shadows: the lines that contact-shadows.slang marches cover every pixel, point to the
// light and follow the projection of a ray through the depth buffer.
#include "contact-shadows.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstdio>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::gpu;
using namespace raysynapse::gpu::detail;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "contact-shadows: FAILED %s\n", what.c_str());
        ++failures;
    }
}

constexpr unsigned width = 419, height = 233;
const glm::vec3 eye(12, 3, -7);

void view(const std::string& name, glm::mat4 projection, bool reverse, glm::vec4 light) {
    if (reverse) // 1 - z, as the devices draw it.
        for (int c = 0; c < 4; ++c)
            projection[c][2] = projection[c][3] - projection[c][2];
    const glm::mat4 vp = projection * glm::lookAtRH(eye, glm::vec3(9, 1, 4), glm::vec3(0, 1, 0));
    const auto f = contactFrame(vp, eye, width, height, reverse, 11, light, {.enabled = true});
    expect(f.layout.x == 11 && f.layout.y == width && f.layout.z == height && f.layout.w > 0 && f.layout.w <= 8, name + " has its layout");
    expect(f.depth.x == (reverse ? 0.f : 1.f), name + " knows an empty pixel");

    // Every pixel has a line except the one that contains the light. Lines meet near the light, where some
    // pixels have two.
    std::vector<int> seen(width * height);
    const unsigned lines = contactLines(f);
    unsigned aim = 0, empty = 0;
    for (unsigned i = 0; i < lines; ++i) {
        const auto line = contactLineAt(f, i);
        const glm::dvec2 way = line.to - line.from, want = glm::dvec2(f.light) - line.from;
        aim += std::abs(way.x * want.y - way.y * want.x) > 1e-3 * glm::length(way) * glm::length(want) + 1e-6;
        for (int k = 0; k < contactLine; ++k) {
            const glm::ivec2 p(glm::floor(line.at(k)));
            if (line.distance - k > 0 && p.x >= 0 && p.y >= 0 && p.x < int(width) && p.y < int(height))
                ++seen[size_t(p.y) * width + size_t(p.x)];
        }
    }
    for (const int n : seen)
        empty += n == 0;
    expect(aim == 0, name + ": " + std::to_string(aim) + " lines miss the light");
    const bool inside = f.light.x >= 0 && f.light.y >= 0 && f.light.x < width && f.light.y < height;
    expect(empty <= unsigned(inside), name + ": " + std::to_string(empty) + " pixels have no line");
    expect(lines < 2 * (width / 64 + 3) * (height / 64 + 3) * 64, name + ": " + std::to_string(lines) + " lines are too many");

    // A ray from a position toward the light passes through the pixels and depths that the march expects.
    for (const glm::vec3 p : {glm::vec3(9, 1, 4), glm::vec3(10.5f, 2, 1), glm::vec3(2, 0, 25)}) {
        const auto project = [&](glm::dvec3 q) {
            const glm::dvec4 c = glm::dmat4(vp) * glm::dvec4(q, 1);
            return glm::dvec3((c.x / c.w * .5 + .5) * width, (.5 - c.y / c.w * .5) * height, c.z / c.w);
        };
        const glm::dvec3 toLight = light.w > 0 ? glm::normalize(glm::dvec3(light) - glm::dvec3(p)) : glm::dvec3(light);
        const auto a = project(p), b = project(glm::dvec3(p) + .03 * toLight);
        const glm::dvec2 step = glm::dvec2(b) - glm::dvec2(a), want = double(f.light.w) * (glm::dvec2(f.light) - glm::dvec2(a));
        expect(glm::dot(glm::normalize(step), glm::normalize(want)) > .99999, name + " walks toward the light");
        const bool wide = std::abs(want.x) > std::abs(want.y);
        const double whole = wide ? want.x : want.y, share = (wide ? step.x : step.y) / whole * double(f.light.w);
        const double expected = a.z + (double(f.light.z) - a.z) * share;
        expect(std::abs(expected - b.z) < 1e-3 * std::abs(b.z - a.z) + 2e-6, name + " finds the depth on its way");
        // The thickness is a share of the distance.
        const auto deeper = project(glm::dvec3(p) + (glm::dvec3(p) - glm::dvec3(eye)) * .005);
        const double thick = std::abs(a.z - double(f.depth.y)) * f.depth.z + f.depth.w;
        if (f.depth.w == 0)
            expect(std::abs(std::abs(deeper.z - a.z) - thick) < .02 * thick, name + " measures the thickness");
    }
    if (f.depth.w > 0) { // Half a percent of the visible height.
        const glm::dvec4 a = glm::dmat4(vp) * glm::dvec4(9, 1, 4, 1);
        const glm::dvec3 forward = glm::normalize(glm::dvec3(glm::vec3(9, 1, 4) - eye));
        const glm::dvec4 b = glm::dmat4(vp) * glm::dvec4(glm::dvec3(9, 1, 4) + .005 * 12. * forward, 1);
        expect(std::abs(std::abs(b.z - a.z) - double(f.depth.w)) < .01 * f.depth.w, name + " measures the thickness");
    }
}

// A march covers the same share of every view, and a group reads the depth of every pixel that it enters.
void lengths() {
    const auto steps = [](unsigned rows, float length = ContactShadows{}.length) { return contactSteps({.length = length}, rows); };
    for (const unsigned rows : {540u, 720u, 1080u, 1440u, 2160u, 4096u})
        expect(std::abs(float(steps(rows)) - ContactShadows{}.length * float(rows)) <= 2, "the length at " + std::to_string(rows) + " rows");
    expect(steps(2160) == 2 * steps(1080) && steps(1080) == 2 * steps(540), "twice the rows take twice the pixels");
    expect(steps(2160, 1) == contactLongest && steps(90) == 12 && steps(1, .001f) == 12, "a march has a longest and a shortest length");
    for (const unsigned rows : {90u, 540u, 1080u, 1100u, 2160u, 8192u}) {
        const auto f = contactFrame(glm::perspectiveRH_ZO(.9f, 1.f, .1f, 300.f), {}, rows, rows, false, 0, {0, 1, 0, 0}, {});
        const unsigned last = contactLine - 1 + f.march.x;
        expect(f.march.x == steps(rows) && f.march.x % 4 == 0 && last < f.march.y * contactLine && last >= (f.march.y - 1) * contactLine &&
                   f.march.y * contactLine <= contactLine + contactLongest,
               "the segments of a march at " + std::to_string(rows) + " rows");
    }
}

struct Lamps {
    std::vector<raysynapse::render::lights::Light> list;
    std::vector<std::uint32_t> lights, pages;
    void add(glm::vec3 at, float candela, float range, bool shadow = true) {
        list.push_back({.position = at, .range = range, .intensity = glm::vec3(candela)});
        raysynapse::render::lights::Set set;
        raysynapse::render::FrameView view{};
        view.viewProjection = glm::mat4(1);
        view.screen = {width, height, 1.f / width, 1.f / height};
        set.build(view, list, {.method = raysynapse::render::lights::Method::exhaustive});
        lights.assign(set.words().begin(), set.words().end());
        pages.resize(8 + list.size());
        pages[6] = unsigned(list.size());
        pages.back() = shadow ? 100 : 0;
    }
    [[nodiscard]] ContactLamps choose(const glm::mat4& vp, unsigned most = 4) const {
        return contactLamps(lights, pages, vp, eye, width, height, most);
    }
};
float strengthOf(const ContactLamps& chosen, unsigned id) {
    for (unsigned i = 0; i < chosen.count; ++i)
        if (chosen.lamps[i].id == id)
            return chosen.lamps[i].strength;
    return 0;
}

// Which lamps a view selects, and that their strengths change continuously.
void choice(const glm::mat4& vp, glm::vec3 forward, glm::vec3 across) {
    Lamps l;
    expect(l.choose(vp).count == 0, "no lamp without a list");
    l.add(eye + 6.f * forward, 10, 8);
    l.add(eye + 7.f * forward, 90, 8, false);
    l.add(eye - 40.f * forward, 500, 8);
    l.add(eye + 60.f * across, 500, 8);
    auto chosen = l.choose(vp);
    expect(chosen.count == 1 && chosen.lamps[0].id == 0 && chosen.lamps[0].strength == 1, "only a lamp with a map whose light the view can see");
    l.add(eye + 60.f * forward, 100, 4);
    chosen = l.choose(vp);
    const auto far = chosen.lamps[1].area;
    expect(chosen.count == 2 && far.x > 0 && far.y > 0 && far.z < int(width) && far.w < int(height), "a far lamp covers a part of the picture");
    const glm::vec4 c = vp * glm::vec4(eye + 60.f * forward, 1);
    const glm::vec2 middle((c.x / c.w * .5f + .5f) * width, (.5f - c.y / c.w * .5f) * height);
    expect(far.x < middle.x && far.z > middle.x && far.y < middle.y && far.w > middle.y, "and that part is around it");
    expect(l.choose(vp, 0).count == 0 && l.choose(vp, 1).count == 1, "no more than asked for");

    // Its lines cover every pixel of that part.
    const auto f = contactFrame(vp, eye, width, height, true, 0, {eye + 60.f * forward, 1}, {}, 2, chosen.lamps[1], true);
    std::vector<int> seen(width * height);
    const unsigned lines = contactLines(f), all = contactLines(contactFrame(vp, eye, width, height, true, 0, {eye + 60.f * forward, 1}, {}));
    for (unsigned i = 0; i < lines; ++i)
        for (int k = 0; k < contactLine; ++k) {
            const auto line = contactLineAt(f, i);
            const glm::ivec2 p(glm::floor(line.at(k)));
            if (line.distance - k > 0 && p.x >= 0 && p.y >= 0 && p.x < int(width) && p.y < int(height))
                ++seen[size_t(p.y) * width + size_t(p.x)];
        }
    int missed = 0;
    for (int y = far.y; y < far.w; ++y)
        for (int x = far.x; x < far.z; ++x)
            missed += seen[size_t(y) * width + size_t(x)] == 0;
    expect(missed <= 1, "lines miss " + std::to_string(missed) + " pixels of a far lamp");
    expect(lines < all, "a far lamp takes fewer lines than the whole view");
    expect(f.lamp.x == 2 && f.lamp.y > 0 && f.lamp.z == 2, "a lamp knows its slot and its own shade");
    // For a lamp no surface is thicker than contactDeep, however far away it is.
    for (const float distance : {4.f, 40.f}) {
        const auto depth = [&](float d) {
            const glm::dvec4 p = glm::dmat4(vp) * glm::dvec4(glm::dvec3(eye) + double(d) * glm::dvec3(forward), 1);
            return p.z / p.w;
        };
        const double far = std::abs(depth(distance) - f.depth.y), thick = std::min(far * f.depth.z, far * far * f.lamp.w);
        const double metres = std::min(.005f * distance, contactDeep), want = std::abs(depth(distance + float(metres)) - depth(distance));
        expect(std::abs(thick - want) < .02 * want, "a surface " + std::to_string(int(distance)) + " m away is as thick as it may be");
    }
    // Lamps validate a pixel by the depth stored beside its shade. One pass writes it, whichever lights are
    // active.
    for (const bool sun : {false, true})
        for (const bool any : {false, true}) {
            const auto plan = contactPlan(vp, eye, width, height, true, 0, {0, 1, 0}, sun, any ? chosen : ContactLamps{}, true, {});
            expect(plan.count == unsigned(sun) + (any ? chosen.count : 0) && (plan.frames[0].lamp.x == 0) == (sun || !any),
                   "the first light says who writes the depth");
        }

    // Six lamps of similar brightness, with a camera that passes them. Every strength must change in small
    // steps.
    Lamps row;
    for (int i = 0; i < 6; ++i)
        row.add(eye + (4.f + 2.5f * float(i)) * forward + (i % 2 ? 1.5f : -1.5f) * across, 20, 6);
    std::array<float, 6> before{};
    float jump = 0;
    unsigned most = 0;
    std::array<bool, 6> taken{};
    for (int step = 0; step <= 4000; ++step) {
        const glm::vec3 at = eye + 18.f * float(step) / 4000.f * forward;
        glm::mat4 projection = glm::perspectiveRH_ZO(.9f, float(width) / height, .1f, 300.f);
        const auto now = contactLamps(row.lights, row.pages, projection * glm::lookAtRH(at, at + forward, glm::vec3(0, 1, 0)), at, width, height, 4);
        most = std::max(most, now.count);
        for (unsigned i = 0; i < 6; ++i) {
            const float s = strengthOf(now, i);
            taken[i] = taken[i] || s > 0;
            // A lamp contributes nothing when the view is outside its range.
            if (step && glm::dot(row.list[i].position - at, forward) > -5.5f)
                jump = std::max(jump, std::abs(s - before[i]));
            before[i] = s;
        }
    }
    expect(jump < .1f, "a strength jumps by " + std::to_string(jump));
    expect(most == 4 && std::ranges::all_of(taken, [](bool t) { return t; }), "every lamp of a row has its turn");
}
} // namespace

int main() {
    const glm::mat4 perspective = glm::perspectiveRH_ZO(.9f, float(width) / height, .1f, 300.f);
    const float half = 6, side = half * width / height;
    const glm::mat4 parallel = glm::orthoRH_ZO(-side, side, -half, half, .1f, 60.f);
    const glm::vec3 forward = glm::normalize(glm::vec3(9, 1, 4) - eye), across = glm::normalize(glm::cross(forward, glm::vec3(0, 1, 0)));
    struct Sun {
        const char* name;
        glm::vec3 to;
    };
    for (const auto& [name, to] : {Sun{"in front", forward + .1f * across}, Sun{"behind", -forward + glm::vec3(.2f, .5f, 0)}, Sun{"beside", across},
                                   Sun{"above", {0, 1, 0}}, Sun{"low", {-.78f, .1f, .59f}}, Sun{"at the edge", forward + .75f * across}})
        for (const bool reverse : {false, true}) {
            const glm::vec4 sun(glm::normalize(to), 0);
            view(std::string("a sun ") + name + (reverse ? ", reversed" : ""), perspective, reverse, sun);
            view(std::string("a parallel view with a sun ") + name + (reverse ? ", reversed" : ""), parallel, reverse, sun);
        }
    view("a lamp in the picture", perspective, true, {10, 2.5f, 1, 1});
    view("a lamp behind the camera", perspective, true, {13, 6, -12, 1});
    view("a lamp beside the camera", perspective, true, glm::vec4(eye + 3.f * across, 1));

    glm::mat4 reversed = perspective;
    for (int c = 0; c < 4; ++c)
        reversed[c][2] = reversed[c][3] - reversed[c][2];
    choice(reversed * glm::lookAtRH(eye, eye + forward, glm::vec3(0, 1, 0)), forward, across);

    const auto rejects = [&](ContactShadows c, const char* what) {
        try {
            validateContact(c);
            expect(false, what);
        } catch (const std::invalid_argument&) {
        }
    };
    lengths();
    validateContact({});
    rejects({.strength = 1.5f}, "rejects a strength above 1");
    rejects({.thickness = 0}, "rejects no thickness");
    rejects({.thickness = std::nanf("")}, "rejects a thickness that is no number");
    rejects({.length = 0}, "rejects no length");
    rejects({.length = 1.5f}, "rejects a length above the height of the view");
    rejects({.length = std::nanf("")}, "rejects a length that is no number");
    rejects({.lamps = 5}, "rejects more lamps than a pixel holds");
    if (!failures)
        std::puts("contact-shadows: ok");
    return failures != 0;
}
