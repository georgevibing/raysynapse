// CPU checks for contact shadows: the lines that contact-shadows.slang walks cover every pixel, aim at
// the light, and follow the way of a real ray through the depth of the picture.
#include "contact-shadows.hpp"
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <cstdio>
#include <string>

namespace {
using namespace engine::gpu;
using namespace engine::gpu::detail;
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

    // Every pixel has a line but the one that holds the light. Lines meet near the light, where some have two.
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

    // A real ray from a place toward the light passes the pixels and depths that the march expects.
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
    if (f.depth.w > 0) { // Half a percent of what the picture shows from top to bottom.
        const glm::dvec4 a = glm::dmat4(vp) * glm::dvec4(9, 1, 4, 1);
        const glm::dvec3 forward = glm::normalize(glm::dvec3(glm::vec3(9, 1, 4) - eye));
        const glm::dvec4 b = glm::dmat4(vp) * glm::dvec4(glm::dvec3(9, 1, 4) + .005 * 12. * forward, 1);
        expect(std::abs(std::abs(b.z - a.z) - double(f.depth.w)) < .01 * f.depth.w, name + " measures the thickness");
    }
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

    const auto rejects = [&](ContactShadows c, const char* what) {
        try {
            validateContact(c);
            expect(false, what);
        } catch (const std::invalid_argument&) {
        }
    };
    validateContact({});
    rejects({.strength = 1.5f}, "rejects a strength above 1");
    rejects({.thickness = 0}, "rejects no thickness");
    rejects({.thickness = std::nanf("")}, "rejects a thickness that is no number");
    if (!failures)
        std::puts("contact-shadows: ok");
    return failures != 0;
}
