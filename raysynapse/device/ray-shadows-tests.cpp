// CPU checks for ray-traced shadows: far from the origin a ray must still start above the rendered ground. The
// matrix of a view is rounded, and ray-shadows.slang reconstructs the position of a pixel from it.
#include "ray-shadows.hpp"
#include "../render/camera.hpp"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace {
using namespace raysynapse;
using namespace raysynapse::gpu::detail;
int failures = 0;
void expect(bool ok, const std::string& what) {
    if (!ok) {
        std::fprintf(stderr, "ray-shadows: FAILED %s\n", what.c_str());
        ++failures;
    }
}

// The matrix that a pipeline draws with, for a step of the jitter.
glm::mat4 matrix(const render::Perspective& camera, unsigned width, unsigned height, unsigned step) {
    auto projection = camera.projection();
    const auto jitter = render::haltonJitter(step);
    projection[2][0] += 2 * jitter.x / float(width);
    projection[2][1] += 2 * jitter.y / float(height);
    auto vp = projection * camera.view();
    const double scale = double(camera.nearClip) / (double(camera.farClip) - camera.nearClip);
    for (int c = 0; c < 4; ++c)
        vp[c][2] = float(((c == 3 ? double(camera.farClip) : 0.) - vp[c][3]) * scale);
    return vp;
}

// How far above level ground the lowest ray of a view starts, in metres. The ground lies at y = 0. The pixels and their
// depth come from the matrix in double precision, and the place from the constants, as `lift` in ray-shadows.slang has it.
double lowest(glm::vec3 eye, float pitch, unsigned width, unsigned height, unsigned step) {
    const float down = glm::radians(pitch);
    const render::Perspective camera{eye, {0, std::sin(down), -std::cos(down)}, glm::radians(55.f), float(width) / height, .1f, 1e5f};
    const auto vp = matrix(camera, width, height, step);
    const auto f = rayFrame(vp, eye, width, height, true, 0);
    const glm::dmat4 exact(vp), back = glm::inverse(exact);
    double least = 1e9;
    for (unsigned y = height / 64; y < height; y += height / 32)
        for (unsigned x = 0; x < width; x += width / 6) {
            const glm::dvec2 ndc((x + .5) / width * 2 - 1, 1 - (y + .5) / height * 2);
            const auto at = [&](double depth) {
                const auto h = back * glm::dvec4(ndc, depth, 1);
                return glm::dvec3(h) / h.w;
            };
            const auto from = at(.5), way = at(.25) - from;
            const double t = -from.y / way.y;
            const glm::dvec3 ground = from + way * t;
            const glm::dvec4 clip = exact * glm::dvec4(ground, 1);
            if (clip.w <= 0 || glm::length(ground - glm::dvec3(eye)) > 1000)
                continue;
            const float axial = 1 / (f.centre.w * float(clip.z / clip.w) + f.across.w);
            const float place = (f.centre.y + f.across.y * float(ndc.x) + f.down.y * float(ndc.y)) * axial;
            least = std::min(least, double(place) + eye.y + rayStray(eye) + f.eye.w * axial);
        }
    return least;
}
} // namespace

int main() {
    // Up to 1,048 m the lift is the millimetre of geometric error of a detail level. Beyond, it
    // grows with the rounding.
    expect(rayStray({0, 0, 0}) == .001f && rayStray({600, 20, 800}) == .001f, "the lift stays a millimetre near the origin");
    expect(std::abs(rayStray({0, 0, 32768}) - .03125f) < 1e-6f, "the lift is 3 cm at 32 km");

    // Views over level ground at more than 1,048 m from the origin. The first seven are sensitive to rounding and the
    // last two are not. Closer views are excluded: there this calculation also reports rays below the ground for high
    // cameras whose images are correct.
    struct View {
        const char* name;
        glm::vec3 eye;
        float pitch;
        unsigned width, height;
    };
    for (const auto& v : {View{"2 km out, 100 m up", {390.2f, 100, -2003.2f}, -30, 1920, 1080},
                          View{"2 km out on the other side, 100 m up", {-1242.8f, 100, 1498.8f}, -30, 1920, 1080},
                          View{"8 km out, 100 m up", {5185.2f, 100, -6161.2f}, -30, 1920, 1080},
                          View{"8 km out at eye height", {1432.2f, 1.2f, -7911.2f}, -33, 3840, 2160},
                          View{"16 km out at eye height", {10328.2f, 1.2f, -12290.2f}, -33, 3840, 2160},
                          View{"32 km out at eye height", {24556.2f, 1.2f, 20535.8f}, -33, 3840, 2160},
                          View{"32 km out on the other side", {-24469.8f, 1.2f, -20602.2f}, -33, 3840, 2160},
                          View{"4 km out, nearly level", {-2527.8f, 10, 3030.8f}, -5, 1920, 1080},
                          View{"8 km out, nearly level at eye height", {-5098.8f, 1.7f, 6094.8f}, -5, 1920, 1080}}) {
        double least = 1e9;
        for (unsigned step = 1; step <= 8; ++step)
            least = std::min(least, lowest(v.eye, v.pitch, v.width, v.height, step));
        expect(least > 0, std::string(v.name) + ": a ray starts " + std::to_string(-1000 * least) + " mm below the ground");
    }
    if (!failures)
        std::puts("ray-shadows: ok");
    return failures != 0;
}
