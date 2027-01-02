#include "body-shade.hpp"
#include "camera.hpp"
#include <iostream>
#include <string_view>

namespace {
using namespace raysynapse::render;
using glm::vec3;
constexpr float pi = std::numbers::pi_v<float>;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
template <class Error, class Op> void rejects(Op&& action, std::string_view part) {
    try {
        action();
    } catch (const Error& e) {
        require(std::string_view(e.what()).find(part) != std::string_view::npos, "The message must name the cause");
        return;
    }
    throw std::runtime_error("A bad capsule went undetected");
}
bool hit(const shade::Capsule& c, vec3 p, vec3 d) {
    // March along the distance to the limb. Every test starts outside.
    for (float t = 0; t < 40;) {
        const vec3 q = p + d * t, u = c.b - c.a;
        const float s = glm::dot(u, u) > 0 ? glm::clamp(glm::dot(q - c.a, u) / glm::dot(u, u), 0.f, 1.f) : 0.f;
        const float gap = glm::distance(q, c.a + s * u) - c.radius;
        if (gap < 1.e-4f)
            return true;
        t += gap;
    }
    return false;
}
// Hidden share of an even sky, traced on a regular cosine weighted grid.
float traced(const shade::Capsule& c, vec3 p, vec3 n) {
    const vec3 x = glm::normalize(glm::cross(std::abs(n.y) < .9f ? vec3(0, 1, 0) : vec3(1, 0, 0), n)), y = glm::cross(n, x);
    constexpr int side = 160;
    int hits = 0;
    for (int i = 0; i < side; ++i)
        for (int j = 0; j < side; ++j) {
            const float a = 2 * pi * (float(i) + .5f) / side, r = std::sqrt((float(j) + .5f) / side);
            hits += hit(c, p, r * std::cos(a) * x + r * std::sin(a) * y + std::sqrt(1 - r * r) * n);
        }
    return float(hits) / (side * side);
}

void sky() {
    const vec3 up(0, 1, 0);
    // Beside and below a limb, a horizontal limb, a sphere and an inclined capsule, at relevant distances.
    const shade::Capsule leg{{0, .1f, 0}, .06f, {0, .9f, 0}}, lying{{-.5f, .2f, 0}, .08f, {.5f, .2f, 0}},
        ball{{0, .5f, 0}, .2f, {0, .5f, 0}}, trunk{{0, .9f, 0}, .16f, {.15f, 1.4f, .1f}};
    float worst = 0;
    for (const auto& c : {leg, lying, ball, trunk})
        for (const float x : {.0f, .12f, .25f, .5f, 1.f, 2.f})
            for (const float z : {0.f, .3f}) {
                const vec3 p(x, 0, z);
                const float want = traced(c, p, up), got = shade::hiddenSky(c, p, up);
                worst = std::max(worst, std::abs(want - got));
            }
    std::cout << "sky, largest miss " << worst << std::endl;
    require(worst < .09f, "The hidden sky must follow the traced value");
    // A wall sees half of the limb that crosses its horizon. A limb behind the surface hides nothing.
    const vec3 wall(1, 0, 0);
    require(std::abs(traced(lying, {-.2f, .5f, 0}, wall) - shade::hiddenSky(lying, {-.2f, .5f, 0}, wall)) < .09f, "Horizon");
    require(shade::hiddenSky(lying, {0, .28f, 0}, up) == 0, "The top of a limb must not shade itself");
    // Inside a limb, on its axis and on its end the value stays finite and in range.
    for (const vec3 p : {vec3(0, .5f, 0), vec3(0, .1f, 0), vec3(.03f, .4f, 0), vec3(0, 1, 0), vec3(0, -1, 0)})
        for (const vec3 n : {up, -up, wall}) {
            const float v = shade::hiddenSky(leg, p, n);
            require(v >= 0 && v <= 1, "Finite inside a limb");
        }
}

// A capsule inside a wider sleeve. A body occludes its own surface less than the floor and other bodies.
void own() {
    const std::vector<shade::Capsule> body{{{0, .9f, 0}, .16f, {0, 1.4f, 0}, 1}, {{.31f, 1.3f, 0}, .14f, {.6f, 1.2f, 0}, 1}};
    const auto open = [](std::span<const shade::Capsule> list, vec3 p, vec3 n, float self) {
        return shade::openSky(list, p, n, {.self = self});
    };
    const vec3 side(1, 0, 0), up(0, 1, 0), trunk(.16f, 1.25f, 0);
    const float full = open(body, trunk, side, 1);
    require(full < .4f, "The sleeve lies on the trunk");
    require(std::abs(open(body, trunk, side, .5f) - .5f * (1 + full)) < 1.e-4f && open(body, trunk, side, 0) > .999f, "Half on its own surface");
    // Cloth that hangs inside the sleeve faces the limb.
    require(open(body, {.4f, 1.2f, 0}, up, 0) > .999f && open(body, {.4f, 1.2f, 0}, up, 1) < .3f, "Cloth inside a limb");
    // The floor below, a wall behind and another body keep the whole shade.
    for (const auto& [p, n] : {std::pair{vec3(.2f, .6f, 0), up}, {vec3(.3f, 1.2f, -.3f), vec3(0, 0, 1)}})
        require(open(body, p, n, 0) == open(body, p, n, 1) && open(body, p, n, 1) < .9f, "Another surface near the body");
    auto pair = body;
    pair[1].body = 2;
    require(std::abs(open(pair, trunk, side, 0) - full) < 1.e-3f, "The arm of another body");
}

// At a distance a single capsule replaces the limbs and must occlude the same amount, for any shape.
void afar() {
    const auto limb = [](vec3 a, vec3 b, float r) { return shade::Capsule{a, r, b, 1}; };
    const std::vector<std::vector<shade::Capsule>> shapes{
        {limb({0, 1, 0}, {0, 1.4f, 0}, .16f), limb({0, 1.65f, 0}, {0, 1.65f, 0}, .11f), limb({.1f, .9f, 0}, {.12f, .1f, .2f}, .07f),
         limb({-.1f, .9f, 0}, {-.12f, .1f, -.2f}, .07f), limb({.2f, 1.4f, 0}, {.3f, .85f, .1f}, .05f), limb({-.2f, 1.4f, 0}, {-.3f, .85f, .1f}, .05f)},
        {limb({-.4f, .6f, 0}, {.4f, .6f, 0}, .16f), limb({.6f, .8f, 0}, {.7f, .8f, 0}, .1f), limb({.4f, .5f, .1f}, {.4f, .05f, .1f}, .04f),
         limb({.4f, .5f, -.1f}, {.4f, .05f, -.1f}, .04f), limb({-.4f, .5f, .1f}, {-.4f, .05f, .1f}, .04f), limb({-.4f, .5f, -.1f}, {-.4f, .05f, -.1f}, .04f)},
        {limb({0, .5f, 0}, {0, .5f, 0}, .5f)},
        {limb({0, .1f, 0}, {0, 1.7f, 0}, .2f)}};
    for (std::size_t shape = 0; shape < shapes.size(); ++shape) {
        const auto& parts = shapes[shape];
        const auto body = shade::detail::group(parts)[0];
        for (const auto& c : parts)
            require(body.away(c.a) + c.radius <= body.tight * 1.0001f && body.away(c.b) + c.radius <= body.tight * 1.0001f, "The capsule must hold every limb");
        float worst = 0;
        for (float out = body.start; out < 4; out += .1f)
            for (int turn = 0; turn < 24; ++turn)
                for (const float y : {0.f, 1.f}) {
                    const float a = float(turn) * pi / 12;
                    const vec3 to(std::cos(a), 0, std::sin(a)), p = to * out + vec3(0, y, 0);
                    for (const vec3 n : {vec3(0, 1, 0), -to}) {
                        float open = 1;
                        const float weight = body.fade(p, 4);
                        for (const auto& c : parts)
                            open *= 1 - weight * shade::hiddenSky(c, p, n);
                        worst = std::max(worst, std::abs(open - shade::openSky(parts, p, n)));
                    }
                }
        std::cout << "afar, shape " << shape << " starts at " << body.start << " m, largest miss " << worst << std::endl;
        require(worst < .02f, "The one capsule must hide what the limbs hide");
    }
}

void lamp() {
    const shade::Capsule leg{{0, 0, 0}, .1f, {0, 1.6f, 0}};
    const shade::Options options{.softness = .05f};
    const std::array one{leg};
    // A lamp at three metres up and four to the left throws the shade to the right.
    const vec3 lamp(-4, 3, 0);
    require(shade::openLamp(one, {.8f, 0, 0}, lamp, options) < .1f, "Behind the limb");
    require(shade::openLamp(one, {-.8f, 0, 0}, lamp, options) == 1, "In front of the limb");
    require(shade::openLamp(one, {.8f, 0, .6f}, lamp, options) == 1, "Beside the limb");
    // The lit side of the limb and a lamp between the ground and the limb stay lit.
    require(shade::openLamp(one, {-.1f, .8f, 0}, lamp, options) == 1, "The limb must not shade its lit side");
    require(shade::openLamp(one, {.8f, 0, 0}, {.4f, .3f, 0}, options) == 1, "A lamp in front of the limb");
    // The mark widens and fades with the distance behind the limb.
    const auto width = [&](float x) {
        float sum = 0;
        for (float z = -2; z <= 2; z += .01f)
            sum += shade::openLamp(one, {x, 0, z}, lamp, options) < .98f ? .01f : 0;
        return sum;
    };
    require(width(1.6f) > width(.4f) * 1.1f, "The half shadow must widen");
    require(shade::openLamp(one, {0, 0, 0}, vec3(0), options) == 1, "A lamp at the point itself");
    require(shade::openLamp(one, {.8f, 0, 0}, lamp, {.lamps = 0}) == 1, "Zero strength");
    // Joined parts give one even mark: no point is darker than a full shadow or brighter than none.
    require(shade::openSky(one, {30, 0, 0}, {0, 1, 0}) == 1, "Out of reach");
}

void lists() {
    std::vector<shade::Capsule> crowd;
    for (unsigned body = 0; body < 40; ++body)
        for (unsigned part = 0; part < 3; ++part) {
            const vec3 at(float(body % 8) * 3 - 12, float(part) * .5f, -4 - float(body / 8) * 5);
            crowd.push_back({at, .1f, at + vec3(0, .5f, 0), body});
        }
    shade::Set set;
    std::vector<std::uint32_t> words{1, 2, 3, 4};
    const auto start = set.append(words, crowd);
    require(start == 4 && words[0] == 1 && words[3] == 4, "The list follows the lights");
    require(set.stats().bodies == 40 && set.stats().capsules == 120 && set.stats().bytes == (words.size() - 4) * 4, "Stats");
    const auto number = [&](std::uint32_t at) { return std::bit_cast<float>(words[at]); };
    require(words[start] == 40 && number(start + 6) == 1 && number(start + 9) == .25f && number(start + 10) == .5f, "Header");
    for (unsigned body = 0; body < 40; ++body) {
        const auto at = start + shade::detail::HEADER + body * shade::detail::BODY;
        const vec3 center = .5f * (vec3(number(at), number(at + 1), number(at + 2)) +
                                   vec3(number(at + 4), number(at + 5), number(at + 6)));
        require(glm::distance(center, crowd[body * 3].a + vec3(0, .75f, 0)) < 1.e-4f && words[at + 9] - words[at + 8] == 24, "Body record");
    }
    // Every point that a body can dim must find it on the map. Points far from it must not.
    const auto listed = [&](vec3 p, unsigned body) {
        const float x = (p.x - number(start + 4)) * number(start + 12), z = (p.z - number(start + 11)) * number(start + 12);
        if (x < 0 || z < 0 || x >= float(words[start + 2]) || z >= float(words[start + 3]))
            return false;
        const auto area = words[start + 5] + words[start + 1] * (unsigned(x) + unsigned(z) * words[start + 2]);
        require(area + words[start + 1] <= words.size(), "Outside the list");
        return (words[area + body / 32] >> (body % 32) & 1) != 0;
    };
    const auto groups = shade::detail::group(crowd);
    unsigned near = 0, far = 0, kept = 0;
    for (float x = -20; x < 20; x += .37f)
        for (float z = -32; z < 4; z += .41f)
            for (unsigned body = 0; body < 40; ++body) {
                const vec3 p(x, .3f, z);
                const float gap = groups[body].away(p) - groups[body].tight;
                if (gap < 4)
                    require(listed(p, body), "A body in reach is missing from the map"), ++near;
                else if (gap > 6)
                    kept += listed(p, body), ++far;
            }
    require(near > 10000 && far > 10000 && kept == 0, "The map must drop far bodies");
    // A crowd wider than 64 squares of a metre gets larger squares.
    std::vector<std::uint32_t> wide;
    const std::vector<shade::Capsule> apart{{{0, 0, 0}, .2f, {0, 1, 0}, 1}, {{640, 0, 0}, .2f, {640, 1, 0}, 2}};
    require(set.append(wide, apart) == 0 && set.stats().bodies == 2 && wide[2] == 64 && std::bit_cast<float>(wide[12]) < .11f, "Large squares");
    require(set.append(words, {}) == 0 && set.stats().bodies == 0, "Empty turns it off");
    require(set.append(words, crowd, {.ambient = 0, .lamps = 0}) == 0, "Zero strengths turn it off");

    rejects<std::invalid_argument>([&] { shade::validate(crowd, {.reach = 0}); }, "reach");
    auto bad = crowd;
    bad[7].radius = 0;
    rejects<std::invalid_argument>([&] { shade::validate(bad); }, "capsule 7");
    bad = crowd, bad[2].b.y = NAN;
    rejects<std::invalid_argument>([&] { shade::validate(bad); }, "capsule 2");
    rejects<std::invalid_argument>([&] { shade::validate(std::vector<shade::Capsule>(17)); }, "more than 16");
    rejects<std::invalid_argument>([&] { shade::validate(crowd, {.self = 1.1f}); }, "strengths from 0 to 1");
    bad = crowd;
    for (unsigned i = 0; i < 65; ++i)
        bad.push_back({{}, .1f, {}, 100 + i});
    rejects<std::invalid_argument>([&] { shade::validate(bad); }, "at most 64");
    shade::validate(crowd);
}
} // namespace

int main() {
    try {
        sky();
        own();
        afar();
        lamp();
        lists();
        std::cout << "Body shade tests passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
