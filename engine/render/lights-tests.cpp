#include "lights.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <utility>

namespace {
using namespace engine::render::lights;
using engine::render::FrameView;
using engine::render::Perspective;
using glm::vec3;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class Op> void rejects(Op&& action) {
    try {
        action();
        throw std::runtime_error("Invalid local light set went undetected");
    } catch (const std::invalid_argument&) {
    }
}

struct Random {
    uint32_t state = 0xbadbeef;
    float next() {
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        return float(state >> 8) * (1.f / 16777216);
    }
    float signedUnit() { return 2 * next() - 1; }
};

FrameView frame(const Perspective& camera, unsigned tick, unsigned width = 1672, unsigned height = 941) {
    FrameView view;
    auto projection = camera.projection();
    const auto jitter = engine::render::haltonJitter(tick % 32 + 1);
    projection[2][0] += 2 * jitter.x / float(width);
    projection[2][1] += 2 * jitter.y / float(height);
    view.viewProjection = projection * camera.view();
    view.screen = {float(width), float(height), 1.f / width, 1.f / height};
    return view;
}

constexpr Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 1672.f / 941, .01f, 5000.f};

// Independent consumer of the upload. A lane outside the header interval
// is never evaluated by the fragment shader, even if its mask bit is set.
bool contains(std::span<const uint32_t> words, uint32_t id, unsigned x, unsigned y, float w) {
    const auto stride = words[1];
    if (!stride)
        return true;
    const auto tile = words[6] + ((x >> words[4]) + (y >> words[4]) * words[2]) * stride;
    if (words[tile] == UINT32_MAX)
        return true;
    auto includes = [&](uint32_t start) {
        const auto lane = id / 32;
        return lane >= (words[start] & 255) && lane < ((words[start] >> 8) & 255) &&
               (words[start + 1 + lane] & (1u << (id % 32)));
    };
    if (!includes(tile))
        return false;
    if (!words[5])
        return true;
    int exponent;
    const float mantissa = std::frexp(w, &exponent);
    const int bin = std::clamp((exponent + 9) * 8 + int((mantissa - .5f) * 16), 0, 255);
    return includes(words[5] + uint32_t(bin) * stride);
}

void negatives() {
    const auto view = frame(camera, 0);
    Light l{.intensity = vec3(100)};
    Set set;
    auto assign = [&](const FrameView& frame, Light value, Options options = {}) {
        set.build(frame, std::span(&value, 1), options);
    };
    assign(view, l);
    const auto prior = std::vector<uint32_t>(set.words().begin(), set.words().end());
    auto bad = [&](Light value) { rejects([&] { assign(view, value); }); };
    constexpr auto inf = std::numeric_limits<float>::infinity();
    constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
    bad({.position = {0, 0, nan}});
    bad({.range = inf});
    bad({.range = -1});
    bad({.intensity = {0, 1, -1}});
    bad({.intensity = {inf, 1, 1}});
    bad({.radius = 0});
    bad({.direction = {}, .outer = .12f});
    bad({.direction = {inf, 1, 1}, .outer = .12f});
    bad({.outer = .1f, .inner = .1f});
    bad({.outer = 2});
    bad({.outer = .01f, .inner = .2f});
    bad({.outer = .2f, .inner = -.1f});
    bad({.outer = 1.e-10f});
    auto invalid = view;
    invalid.screen.x = 0;
    rejects([&] { assign(invalid, l); });
    invalid.screen.x = 100.5f;
    rejects([&] { assign(invalid, l); });
    invalid = view;
    invalid.viewProjection[3][2] = inf;
    rejects([&] { assign(invalid, l); });
    rejects([&] { assign(view, l, {.tileSize = 45}); });
    rejects([&] { assign(view, l, {.tileSize = 8}); });
    rejects([&] { assign(view, l, {.maxPerTile = 0}); });
    rejects([&] { assign(view, l, {.method = Method(100)}); });
    rejects([&] { set.build(view, std::vector<Light>(MAX_LIGHTS + 1)); });
    require(std::ranges::equal(prior, set.words()), "Failed update mutated previous upload");
    set.build({}, {});
    require(std::ranges::equal(set.words(), std::array<uint32_t, 4>{}) && !set.stats().lights,
            "Light buffer failed to deactivate");
}

void pressure() {
    const auto view = frame(camera, 1);
    std::vector<Light> lights(MAX_LIGHTS,
                              Light{.position = {0, 0, -5}, .range = .5f, .intensity = {1, 1, 1}});
    Set set;
    set.build(view, lights);
    require(!set.stats().gridFallback && !set.stats().overflow && set.stats().maxOverlap == MAX_LIGHTS,
            "Premature fallback or wrong overlap");
    for (uint32_t i = 0; i < MAX_LIGHTS; ++i)
        require(contains(set.words(), i, 836, 470, 5), "Missing coincident source");
    require(!contains(set.words(), 33, 836, 470, 1), "Depth slice incorrectly includes distant source");
    require(!contains(set.words(), 33, 0, 0, 5), "Tile incorrectly includes central source");
    set.build(view, lights, {.method = Method::tiled});
    require(contains(set.words(), 33, 836, 470, 1), "Two-dimensional control uses depth");
    set.build(view, lights, {.maxPerTile = 4});
    require(set.stats().overflow && set.stats().overflow < set.stats().tiles &&
                contains(set.words(), 4095, 836, 470, 1),
            "Per-tile overflow lost the exhaustive fallback");
    set.build(frame(camera, 0, 16384, 16384), lights, {.tileSize = 16});
    require(set.stats().gridFallback && set.stats().bytes <= MAX_BYTES &&
                contains(set.words(), 4095, 0, 0, 1),
            "Oversized grid failed to fall back");
    set.build(view, lights, {.method = Method::exhaustive});
    require(!set.stats().tiles && !set.stats().gridFallback && !set.words()[1],
            "Exhaustive control built a grid");
}

// Construct lights from known visible receivers at and around tile/slice
// boundaries. Every paired light contains its receiver including at grazing,
// off-screen and through the near/eye plane. Avoid relying on opaque depth.
void coverage() {
    Random random;
    Set set;
    std::vector<Light> lights;
    std::vector<glm::vec4> receivers;
    uint32_t checks = 0;
    for (unsigned tick = 0; tick < 96; ++tick) {
        const unsigned width = 1 + unsigned(random.next() * 1919),
                       height = 1 + unsigned(random.next() * 1079);
        const uint32_t tile = 16u << (tick % 5);
        const vec3 eye =
            tick % 3 ? vec3{random.signedUnit(), random.signedUnit(), random.signedUnit()} * 80.f : vec3(0);
        const auto axis = glm::normalize(vec3{random.signedUnit(), random.signedUnit(), -.5f});
        const auto right = glm::normalize(glm::cross(axis, vec3(0, 1, 0)));
        const auto up = glm::cross(right, axis);
        const float h = .025f + random.next() * 2.9f;
        const Perspective lens{eye, axis, h, float(width) / height, .0001f, 1.e8f};
        const auto view = frame(lens, tick, width, height);
        lights.clear();
        receivers.clear();
        const float tangent = std::tan(h * .5f);
        for (unsigned j = 0; j < 512; ++j) {
            auto uv = [&](unsigned dim) {
                if (j % 3 == 0)
                    return std::min(dim - 1, (unsigned(random.next() * dim) / tile) * tile) / float(dim);
                return random.next();
            };
            const float edge = 1.f + float(j % 8) / 8;
            const float depth =
                tick % 2 ? std::exp2(random.next() * 20.f - 6) : std::ldexp(edge, int(j % 31) - 10);
            const float u = uv(width), v = uv(height);
            const auto dir =
                axis + right * ((2 * u - 1) * tangent * lens.aspect) + up * ((1 - 2 * v) * tangent);
            const auto p = eye + dir * depth;
            const auto clip = view.viewProjection * glm::vec4(p, 1);
            const float x = (.5f + .5f * clip.x / clip.w) * width;
            const float y = (.5f - .5f * clip.y / clip.w) * height;
            if (!(clip.w > 0 && x >= 0 && x < width && y >= 0 && y < height))
                continue;
            const auto toward =
                glm::normalize(vec3{random.signedUnit(), random.signedUnit(), random.signedUnit()});
            const float distance = depth * std::exp2(random.next() * 12.f - 10.f);
            const auto at = p + distance * toward;
            const auto range = std::max(.0001f, glm::length(at - p) * 1.00001f);
            lights.push_back({at, j % 31 == 0 ? 0.f : range, vec3(100), .01f, -toward, j % 2 ? .5f : 0.f});
            receivers.emplace_back(std::floor(x), std::floor(y), clip.w, 0);
        }
        for (const auto method : {Method::clustered, Method::tiled}) {
            set.build(view, lights, {.method = method, .tileSize = tile});
            require(set.stats().bytes == set.words().size_bytes(), "Incorrect upload size");
            for (uint32_t i = 0; i < lights.size(); ++i) {
                const auto p = receivers[i];
                require(contains(set.words(), i, unsigned(p.x), unsigned(p.y), p.z), "Missed touching light");
                ++checks;
            }
        }
    }
    require(checks > 85000, "Insufficient coverage samples");
    std::cout << checks << " near, edge and depth boundary checks\n";
}

std::vector<Light> workload(unsigned count, bool overlap) {
    Random random;
    std::vector<Light> lights;
    lights.reserve(count);
    for (unsigned j = 0; j < count; ++j) {
        const float depth = std::exp2(random.next() * 5 + 1);
        const auto p =
            overlap ? vec3(0, 0, -5) : vec3{random.signedUnit() * .9f, random.signedUnit() * .5f, -1} * depth;
        const float range = overlap ? .25f : depth * (.01f + random.next() * .15f);
        lights.push_back({p, range, vec3(100.f / count), .01f, {0, 0, -1}, j % 2 ? .5f : 0.f});
    }
    return lights;
}

void profile() {
    using namespace std::chrono;
    std::cout << "count overlap method trial mean_us p95_us p99_us peak_us bytes refs maxXY overflow\n";
    Set set;
    std::array<double, 180> us{};
    for (unsigned n : {1, 16, 128, 512})
        for (bool overlap : {false, true}) {
            auto lights = workload(n, overlap);
            for (unsigned trial = 0; trial < 3; ++trial)
                for (unsigned i = 0; i < 3; ++i) {
                    const auto method = Method((i + trial) % 3);
                    double sum = 0;
                    for (unsigned tick = 0; tick < us.size() + 30; ++tick) {
                        auto pose = camera;
                        pose.eye.x = .2f * std::sin(tick * .025f);
                        const auto view = frame(pose, tick);
                        const auto start = steady_clock::now();
                        set.build(view, lights, {.method = method});
                        const auto t = duration<double, std::micro>(steady_clock::now() - start).count();
                        if (tick >= 30) {
                            us[tick - 30] = t;
                            sum += t;
                        }
                    }
                    std::ranges::sort(us);
                    const auto& s = set.stats();
                    std::cout << n << ' ' << overlap << ' ' << int(method) << ' ' << trial << ' '
                              << std::fixed << std::setprecision(3) << sum / us.size() << ' ' << us[170]
                              << ' ' << us[178] << ' ' << us.back() << ' ' << s.bytes << ' ' << s.references
                              << ' ' << s.maxOverlap << ' ' << s.overflow << '\n';
                }
        }
}
} // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string_view(argv[1]) == "--profile") {
        profile();
        return 0;
    }
    negatives();
    pressure();
    coverage();
}
