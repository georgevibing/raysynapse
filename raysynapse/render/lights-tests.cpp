#include "lights.hpp"
#include "renderer.hpp"
#include <chrono>
#include <iomanip>
#include <iostream>
#include <string_view>
#include <utility>

namespace {
using namespace raysynapse::render::lights;
using raysynapse::render::FrameView;
using raysynapse::render::Perspective;
using glm::vec3;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

template <class Op> void rejects(Op&& action, std::string_view words = {}) {
    try {
        action();
        throw std::runtime_error("Invalid local light set went undetected");
    } catch (const std::invalid_argument& error) {
        if (!std::string_view(error.what()).contains(words))
            throw std::runtime_error("The refusal lacks \"" + std::string(words) + "\": " + error.what());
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
    const auto jitter = raysynapse::render::haltonJitter(tick % 32 + 1);
    projection[2][0] += 2 * jitter.x / float(width);
    projection[2][1] += 2 * jitter.y / float(height);
    view.viewProjection = projection * camera.view();
    view.screen = {float(width), float(height), 1.f / width, 1.f / height};
    return view;
}

constexpr Perspective camera{{0, 0, 0}, {0, 0, -1}, 1.f, 1672.f / 941, .01f, 5000.f};

// Independent consumer of the upload. A lane outside the header interval
// is never evaluated by the fragment shader, even if its mask bit is set.
bool contains(std::span<const uint32_t> words, uint32_t id, unsigned x, unsigned y, float w,
              float reconstructed = -1.f) {
    const auto stride = words[1];
    if (!stride)
        return true;
    auto tile = words[6] + ((x >> words[4]) + (y >> words[4]) * words[2]) * stride;
    if (words[tile] == UINT32_MAX)
        return true;
    if (reconstructed < 0)
        reconstructed = w;
    const auto split = std::bit_cast<float>(words[7]);
    if (split > 0 && std::min(w, reconstructed) >= split)
        tile += stride * (words[2] * words[3] + (words[5] ? 256u : 0u));
    auto includes = [&](uint32_t start) {
        require(start + stride <= words.size(), "Light grid exceeds packet");
        const auto lane = id / 32;
        return lane >= (words[start] & 255) && lane < ((words[start] >> 8) & 255) &&
               (words[start + 1 + lane] & (1u << (id % 32)));
    };
    if (!includes(tile))
        return false;
    if (!words[5])
        return true;
    auto depth = [&](float value) {
        int exponent;
        const float mantissa = std::frexp(value, &exponent);
        const int bin = value <= 0 ? 0 : std::clamp((exponent + 9) * 8 + int((mantissa - .5f) * 16), 0, 255);
        return includes(words[5] + uint32_t(bin) * stride);
    };
    return depth(w) || depth(reconstructed);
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
    bad({.bakedLamp = 4});
    bad({.bakedLamp = -2});
    bad({.layers = 1u << 16});
    bad({.layers = ~(1u << 20)});
    auto invalid = view;
    invalid.screen.x = 0;
    rejects([&] { assign(invalid, l); });
    invalid.screen.x = 100.5f;
    rejects([&] { assign(invalid, l); });
    invalid = view;
    invalid.viewProjection[3][2] = inf;
    rejects([&] { assign(invalid, l); });
    invalid.viewProjection = glm::mat4(1);
    invalid.viewProjection[2][2] = 0;
    rejects([&] { assign(invalid, l); });
    invalid.viewProjection[2][2] = 1;
    invalid.eyeTime.x = nan;
    rejects([&] { assign(invalid, l); });
    rejects([&] { assign(view, l, {.tileSize = 45}); },
            "Options::tileSize must be a power of two from 16 to 256, not 45");
    rejects([&] { assign(view, l, {.tileSize = 8}); }, "Options::tileSize");
    rejects([&] { assign(view, l, {.maxPerTile = 0}); }, "Options::maxPerTile must be from 1 to 4096, not 0");
    rejects([&] { assign(view, l, {.method = Method(100)}); }, "Options::method");
    rejects([&] { set.build(view, std::vector<Light>(MAX_LIGHTS + 1)); }, "4097 lights. The limit is 4096");
    require(std::ranges::equal(prior, set.words()), "Failed update mutated previous upload");
    set.build({}, {});
    require(std::ranges::equal(set.words(), std::array<uint32_t, 4>{}) && !set.stats().lights,
            "Light buffer failed to deactivate");
    require(!detail::general(set), "An empty list needs no general walk");
}

void pressure() {
    const auto view = frame(camera, 1);
    std::vector<Light> lights(MAX_LIGHTS,
                              Light{.position = {0, 0, -5}, .range = .5f, .intensity = {1, 1, 1}});
    Set set;
    set.build(view, lights);
    require(!set.stats().gridFallback && !set.stats().overflow && set.stats().maxOverlap == MAX_LIGHTS,
            "Premature fallback or wrong overlap");
    // The fast path of a camera program reads one tile and one slice. Lists that have more, or no tiles,
    // must select the general path.
    require(!detail::general(set), "A full tile alone needs no general walk");
    for (uint32_t i = 0; i < MAX_LIGHTS; ++i)
        require(contains(set.words(), i, 836, 470, 5), "Missing coincident source");
    require(!contains(set.words(), 33, 836, 470, 1), "Depth slice incorrectly includes distant source");
    require(!contains(set.words(), 33, 0, 0, 5), "Tile incorrectly includes central source");
    set.build(view, lights, {.method = Method::tiled});
    require(contains(set.words(), 33, 836, 470, 1), "Two-dimensional control uses depth");
    require(!detail::general(set), "Tiles without slices need no general walk");
    set.build(view, lights, {.maxPerTile = 4});
    require(set.stats().overflow && set.stats().overflow < set.stats().tiles &&
                contains(set.words(), 4095, 836, 470, 1),
            "Per-tile overflow lost the exhaustive fallback");
    require(detail::general(set), "An overfull tile needs the general walk");
    set.build(frame(camera, 0, 16384, 16384), lights, {.tileSize = 16});
    require(set.stats().gridFallback && set.stats().bytes <= MAX_BYTES &&
                contains(set.words(), 4095, 0, 0, 1),
            "Oversized grid failed to fall back");
    require(detail::general(set), "A list too large for tiles needs the general walk");
    set.build(view, lights, {.method = Method::exhaustive});
    require(!set.stats().tiles && !set.stats().gridFallback && !set.words()[1],
            "Exhaustive control built a grid");
    require(detail::general(set), "A list without tiles needs the general walk");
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

// An oblique plane can put the interpolated and ray-plane receivers on
// opposite sides of the split. Test both a pixel centre and a covered sample.
// A spot aimed at the shallow point misses the distant tile. An ordinary
// point source requires the deep slice in that same pixel.
void grazing() {
    const auto view = frame(camera, 0);
    const auto& m = view.viewProjection;
    const auto ray = [&](float offset) {
        const float u = (832.5f + offset) * (2.f / 1672.f) - 1.f;
        return vec3{(u + m[2][0]) / m[0][0], m[2][1] / m[1][1], -1};
    };
    for (float offset : {0.f, .375f}) {
        // Half of one 8-bit raster subpixel at the centre, or a full MSAA
        // sample offset. Both rays intersect in front of the camera.
        const bool centre = offset == 0;
        const auto deepRay = ray(centre ? -1.f / 512 : 0), shallowRay = ray(offset);
        const float interpolated = centre ? 6.275f : 8.f, expected = centre ? 6.225f : 5.f;
        const auto slope = (interpolated / expected - 1) / (shallowRay.x - deepRay.x);
        const auto normal = glm::normalize(vec3{slope, 0, slope * deepRay.x - 1});
        const auto deep = deepRay * interpolated;
        const auto w = glm::dot(normal, deep) / glm::dot(normal, shallowRay);
        require(std::abs(w - expected) < .001f && glm::dot(normal, shallowRay) > 1.e-4f,
                "Invalid grazing plane control");
        const auto nearPoint = shallowRay * w;
        const vec3 tip = centre ? nearPoint + vec3(0, 0, .4f) : vec3(1, 0, 0);
        const std::array<Light, 3> lights{{
            {tip, centre ? .41f : 25.f, vec3(1), .01f, nearPoint - tip, centre ? .45f : .001f},
            {deep, .02f, vec3(1)},
            {{0, 0, 0}, 25, vec3(1), .01f, {0, 0, -1}, .15f},
        }};
        Set set;
        for (auto method : {Method::tiled, Method::clustered}) {
            set.build(view, lights,
                      {.method = method, .reconstructSpots = centre, .spotBounds = true, .farBounds = true});
            auto has = [&](unsigned id, float a, float b) {
                return contains(set.words(), id, 832, 470, a, b);
            };
            const auto split = std::bit_cast<float>(set.words()[7]);
            const auto below = std::nextafter(split, 0.f);
            require(split == 6.25f && has(0, below, below) && !has(0, split, split),
                    "Far tile must activate exactly at the split");
            require(detail::general(set), "A second grid needs the general walk");
            require(!has(0, interpolated, interpolated) && has(0, interpolated, w) && has(0, w, interpolated),
                    "Far tile discarded a shallow intersection");
            if (!centre && method == Method::clustered)
                require(!has(1, w, w) && has(1, 8, w) && has(1, w, 8),
                        "Merged receiver lost the ordinary depth bin");
        }
    }
}

// A constant clip W still needs distinct light slices. Use the actual
// renderer's jitter and the independent picking ray at each covered site.
void parallelCoverage() {
    using namespace raysynapse::render;
    constexpr unsigned width = 321, height = 183;
    constexpr float aspect = float(width) / height;
    Scene scene;
    Renderer<> renderer(scene);
    Set set;
    unsigned checks = 0;
    for (const Perspective lens : {
             Perspective{{17, 81, -6}, {0, -1, 0}, 0, aspect, .01f, 130, {0, 0, -1}, 17},
             Perspective{{-7, 5, 6}, glm::normalize(vec3{.5f, -.3f, -1}), 0, aspect, .01f, 130,
                         {1, 1, 0}, 5}}) {
        for (int tick = 0; tick < 8; ++tick) {
            const auto& view = renderer.prepare({.camera = lens, .width = width, .height = height,
                                                 .sampling = Sampling::temporal}).view;
            const auto at = [&](float x, float y, float z) {
                const auto ray = lens.ray(x / width - view.jitter.x, y / height - view.jitter.y);
                require(ray.has_value(), "Invalid parallel sample");
                return ray->origin + ray->direction * (z - lens.nearClip);
            };
            const auto receiver = at(160.5f, 92.5f, 8);
            const std::array<Light, 4> probes{{
                {receiver, .1f, vec3(1)},
                {at(160.5f, 92.5f, 2), .1f, vec3(1)},
                {at(42.5f, 92.5f, 8), .1f, vec3(1)},
                {lens.eye + 2.f * lens.forward, 1, vec3(1), .01f, -lens.forward, .05f},
            }};
            set.build(view, probes, {.spotBounds = true});
            require(contains(set.words(), 0, 160, 92, 8) && !contains(set.words(), 1, 160, 92, 8) &&
                        !contains(set.words(), 2, 160, 92, 8) && !contains(set.words(), 3, 160, 92, 2.5f),
                    "Parallel screen, depth or cone bounds are wrong");
            require(contains(set.words(), 1, 160, 92, 8, 2), "Parallel sample lost the second depth");
            // Tile edges and 4x sample offsets. Include a beam crossing the eye plane,
            // and force some overlapping depth intervals into later mask words.
            std::vector<Light> lights;
            std::vector<glm::vec3> targets;
            for (float z : {.02f, .5f, 1.f, 3.75f, 8.f, 96.f})
                for (int x : {31, 32, 159, 160, 287, 288})
                    for (float offset : {0.f, -.375f, .375f}) {
                        const auto y = (x & 1) ? 95 : 96;
                        const auto p = at(float(x) + .5f + offset, float(y) + .5f - offset, z);
                        const auto tip = p - lens.forward * .9f;
                        lights.push_back({tip, 1, vec3(1), .01f, lens.forward, .015f});
                        targets.emplace_back(float(x), float(y), z);
                    }
            for (const auto method : {Method::clustered, Method::tiled}) {
                set.build(view, lights, {.method = method, .spotBounds = true, .farBounds = true});
                require(set.words()[7] != 0, "Parallel far-grid control did not activate");
                for (unsigned i = 0; i < targets.size(); ++i) {
                    const auto p = targets[i];
                    require(contains(set.words(), i, unsigned(p.x), unsigned(p.y), p.z),
                            "Missing parallel light at a covered sample");
                    ++checks;
                }
            }
        }
    }
    std::cout << checks << " parallel tile, depth and sample checks\n";
}

void spotPressure() {
    const Light spot{.range = 25, .intensity = vec3(1), .outer = .15f};
    std::vector<Light> lights(MAX_LIGHTS, spot);
    const auto view = frame(camera, 1);
    const Options bounded{.spotBounds = true, .farBounds = true};
    Set set, baseline;
    baseline.build(view, lights);
    set.build(view, lights, {.farBounds = true});
    require(std::ranges::equal(set.words(), baseline.words()), "Far grid needs a cone opt-in");
    // All tips coincide with the eye. A distant corner sees no cone, but
    // ordinary overflow must still select every ID before the far lookup.
    set.build(view, lights, bounded);
    require(!contains(set.words(), 4095, 0, 0, 8), "Insensitive cone test");
    set.build(view, lights, {.maxPerTile = 4, .spotBounds = true, .farBounds = true});
    require(set.stats().overflow && contains(set.words(), 4095, 0, 0, 8), "Lost overflow ID");
    set.build(frame(camera, 1, 4096, 1500), lights, bounded);
    require(!set.words()[7] && set.words()[1] && !set.stats().gridFallback &&
                set.words().size_bytes() <= MAX_BYTES,
            "Extra grid displaced the primary grid");
    set.build(frame(camera, 1, 8192, 4096), lights, bounded);
    require(!set.words()[7] && !set.words()[1] && set.stats().gridFallback, "Missing full grid fallback");
    for (auto& light : lights)
        light.position.z = -12;
    set.build(view, lights, bounded);
    require(!set.words()[7], "Distant lights allocated a second grid");
    require(!detail::general(set), "Bounded spots in one grid need no general walk");
}

// Require every positive incident term under the mathematical cone and
// either float ramp. This oracle uses no builder projection or sector code.
bool illuminated(const Light& light, vec3 point, vec3 eye) {
    const auto ray = glm::dvec3(point) - glm::dvec3(light.position);
    const auto distance = glm::length(ray);
    if ((!light.range || distance < light.range) &&
        (!light.outer || glm::dot(ray, glm::normalize(glm::dvec3(light.direction))) >
                             distance * std::cos(double(light.outer))))
        return true;
    const auto axis = glm::normalize(light.direction);
    for (bool reconstructed : {false, true}) {
        const auto d = reconstructed ? (point - eye) - (light.position - eye) : point - light.position;
        const float d2 = glm::dot(d, d);
        if (!(d2 > 0) || (light.range && d2 >= light.range * light.range))
            continue;
        const auto direction = d * (1.f / std::sqrt(d2));
        if (!light.outer || (!reconstructed && glm::dot(direction, axis) > std::cos(light.outer)))
            return true;
        const double chord = 2 * std::sin(.5 * light.outer);
        const auto diff = direction - axis;
        if (reconstructed && glm::dot(diff, diff) < float(chord * chord))
            return true;
    }
    return false;
}

void spotCoverage(unsigned frames) {
    Random random;
    auto vector = [&] {
        return glm::normalize(vec3{random.signedUnit(), random.signedUnit(), random.signedUnit()});
    };
    constexpr float angles[]{.001f, .05f, .125f, .125001f, .22f, .45f, .8f, 1.57f};
    std::array<Set, 4> sets;
    unsigned required = 0, nearHits = 0, edgeHits = 0;
    for (unsigned tick = 0; tick < frames; ++tick) {
        const auto tile = 16u << (tick % 5);
        const unsigned width = tick % 3 ? 1672 : 1901, height = tick % 3 ? 941 : 1301;
        const auto eye = vector() * (tick % 4 ? 25.f : 10000.f), axis = vector();
        const auto right = glm::normalize(glm::cross(axis, vec3(0, 1, 0)));
        const auto up = glm::cross(right, axis);
        const float fov = .25f + random.next() * 2.2f;
        const Perspective lens{eye, axis, fov, float(width) / height, .001f, 2500.f};
        const auto view = frame(lens, tick, width, height);
        const auto split = 6.25f * glm::length(vec3(glm::transpose(view.viewProjection)[3]));
        std::vector<Light> lights;
        std::vector<glm::vec4> receivers;
        for (unsigned j = 0; j < 511; ++j) {
            auto uv = [&](unsigned dim) {
                const auto edge = unsigned(random.next() * dim) / tile * tile;
                return j % 2 ? random.next() : (edge + .5f * random.signedUnit()) / dim;
            };
            const float u = uv(width), v = uv(height);
            float z = std::exp2(10 * random.next() - 5);
            if (j % 4 == 0)
                z = split * (1 + 1.e-6f * random.signedUnit());
            if (j % 4 == 1)
                z = .03f * (1 + 1.e-6f * random.signedUnit());
            const auto p = eye + z * (axis + std::tan(fov * .5f) *
                                                 (right * ((2 * u - 1) * lens.aspect) + up * (1 - 2 * v)));
            const auto clip = view.viewProjection * glm::vec4(p, 1);
            const auto x = (.5f + .5f * clip.x / clip.w) * width;
            const auto y = (.5f - .5f * clip.y / clip.w) * height;
            if (!(clip.w > 0 && x >= 0 && y >= 0 && x < width && y < height))
                continue;
            auto at = eye + .03f * axis;
            if (j % 7) {
                const auto distance = std::min(18.f, z * (.01f + 1.6f * random.next()));
                at = p + vector() * distance;
            }
            if (glm::length(at - p) < 1.e-6f)
                continue;
            const auto n = glm::normalize(p - at), a = glm::normalize(glm::cross(n, vector()));
            const float outer = angles[(j + tick) % 8];
            const float theta = outer * (j % 5 ? 1 + 1.e-5f * random.signedUnit() : random.next());
            const auto dir = n * std::cos(theta) + a * std::sin(theta);
            const auto range = std::clamp(glm::length(at - p) * (j % 3 ? 1.5f : 1.00001f), .0001f, 24.99f);
            lights.push_back({at, j % 31 == 0 ? 0.f : range, vec3(1), .01f, dir, j % 29 ? outer : 0.f});
            receivers.emplace_back(std::floor(x), std::floor(y), clip.w,
                                   float(illuminated(lights.back(), p, eye)));
        }
        // Force a reproducible 6.25 m split. The other finite ranges are smaller.
        lights.push_back({eye, 25, vec3(1), .01f, axis, .45f});
        for (unsigned i = 0; i < sets.size(); ++i) {
            const bool slab = i >= 2;
            sets[i].build(view, lights,
                          {.method = i % 2 ? Method::clustered : Method::tiled,
                           .tileSize = tile,
                           .reconstructSpots = bool(tick % 2),
                           .spotBounds = true,
                           .farBounds = slab});
            const auto w = sets[i].words();
            require(w[1] && (slab ? std::abs(std::bit_cast<float>(w[7]) - split) < .00001f : !w[7]),
                    "Unexpected far grid depth");
            require(sets[i].stats().bytes == w.size_bytes() && w.size_bytes() <= MAX_BYTES,
                    "Bad spot packet accounting");
        }
        for (unsigned i = 0; i < receivers.size(); ++i) {
            const auto p = receivers[i];
            if (!p.w)
                continue;
            ++required;
            if (std::abs(p.z - split) < .00001f)
                ++edgeHits;
            if (std::abs(p.z - .03f) < .00001f)
                ++nearHits;
            for (const auto& set : sets)
                require(contains(set.words(), i, unsigned(p.x), unsigned(p.y), p.z),
                        "Missed contributing spot");
        }
    }
    require(required > 250 * frames && edgeHits > 30 * frames && nearHits > 30 * frames,
            "Insufficient spotlight coverage");
    std::cout << required << " incident terms including " << edgeHits << " depth split and " << nearHits
              << " near-plane checks\n";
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

void profile(bool spots) {
    using namespace std::chrono;
    std::cout << (spots ? "count layout bounds" : "count overlap method")
              << " trial mean_us p95_us p99_us peak_us bytes refs maxXY overflow"
              << (spots ? " farRefs\n" : "\n");
    Set set;
    std::array<double, 180> us{};
    for (unsigned n : {1, 16, 128, 512})
        for (unsigned layout = 0; layout < (spots ? 3u : 2u); ++layout) {
            auto lights = workload(n, layout == 1);
            if (spots) {
                for (unsigned j = 0; j < n; ++j) {
                    auto& l = lights[j];
                    l.outer = j % 2 ? .125f : .45f;
                    if (layout == 2) {
                        // The eye moves through a fixed bank of overlapping spots.
                        const float angle = float(j) * 2.399963f;
                        l.position = {.12f * std::cos(angle), .12f * std::sin(angle), .03f};
                        l.range = 25;
                    }
                }
            }
            for (unsigned trial = 0; trial < 3; ++trial)
                for (unsigned i = 0; i < 3; ++i) {
                    const auto variant = (i + trial) % 3;
                    const Options options{.method = spots ? Method::clustered : Method(variant),
                                          .reconstructSpots = spots,
                                          .spotBounds = spots && variant > 0,
                                          .farBounds = spots && variant == 2};
                    double sum = 0;
                    for (unsigned tick = 0; tick < us.size() + 30; ++tick) {
                        auto pose = camera;
                        pose.eye.x = .2f * std::sin(tick * .025f);
                        if (layout == 2)
                            pose.eye.z = .52f * std::sin(float(tick) * .035f);
                        const auto view = frame(pose, tick);
                        const auto start = steady_clock::now();
                        set.build(view, lights, options);
                        const auto t = duration<double, std::micro>(steady_clock::now() - start).count();
                        if (tick >= 30) {
                            us[tick - 30] = t;
                            sum += t;
                        }
                    }
                    std::ranges::sort(us);
                    const auto& s = set.stats();
                    std::cout << n << ' ' << layout << ' ' << variant << ' ' << trial << ' ' << std::fixed
                              << std::setprecision(3) << sum / us.size() << ' ' << us[170] << ' ' << us[178]
                              << ' ' << us.back() << ' ' << s.bytes << ' ' << s.references << ' '
                              << s.maxOverlap << ' ' << s.overflow;
                    if (spots) {
                        const auto w = set.words();
                        unsigned refs = 0;
                        if (w[7])
                            for (unsigned p = w[5] + 256 * w[1]; p < w.size(); p += w[1])
                                refs += w[p] >> 16;
                        std::cout << ' ' << refs;
                    }
                    std::cout << '\n';
                }
        }
}
} // namespace

int main(int argc, char** argv) {
    const std::string_view mode = argc == 2 ? argv[1] : "";
    if (mode == "--profile" || mode == "--profile-spots") {
        profile(mode == "--profile-spots");
        return 0;
    }
    {
        const Light spot{.range = 4, .outer = .45f, .inner = .2f};
        Set set;
        const auto one = std::span(&spot, 1);
        set.build(frame(camera, 0), one);
        require(set.words()[8 + 14] == 0, "Default broad spot changed");
        set.build(frame(camera, 0), one, {.reconstructSpots = true});
        const float edge = std::bit_cast<float>(set.words()[8 + 13]);
        const float inverse = std::bit_cast<float>(set.words()[8 + 14]);
        require(std::abs(edge - (2 - 2 * std::cos(double(spot.outer)))) < 1.e-7 &&
                    std::abs(inverse * (edge - (2 - 2 * std::cos(double(spot.inner)))) - 1) < 1.e-6,
                "Reconstructed broad spot must preserve the photometric cone");
    }
    { // The channel of a baked shadow uses a word that was previously zero.
        Set set;
        for (const int channel : {-1, 0, 3}) {
            const Light lamp{.bakedLamp = channel};
            set.build(frame(camera, 0), std::span(&lamp, 1));
            require(set.words()[8 + 15] == uint32_t(channel + 1), "Baked lamp channel");
        }
        // The same word holds the excluded layers, so a light with default layers is unchanged.
        for (const uint32_t layers : {EVERY_LAYER, LAYERS, 1u, ~2u, 0u}) {
            const Light lamp{.bakedLamp = 2, .layers = layers};
            set.build(frame(camera, 0), std::span(&lamp, 1));
            require(set.words()[8 + 15] == (3 | (~layers & 0xffffu) << 16), "Light layers share the word of the baked lamp");
        }
    }
    negatives();
    pressure();
    parallelCoverage();
    coverage();
    spotPressure();
    grazing();
    spotCoverage(mode == "--spot-stress" ? 2000 : 128);
}
