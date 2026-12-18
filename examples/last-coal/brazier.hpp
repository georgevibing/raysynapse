// SPDX-License-Identifier: MIT
#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <utility>
#include <vector>

namespace coal {
struct Vertex {
    glm::vec3 position, normal;
    glm::vec2 uv;
    glm::vec4 appearance;
};

struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
};

struct Log {
    glm::vec3 a, b;
    float radius;
};

// End planes and mean radius of the split billets, in metres.
inline const std::array<Log, 3> logs{{
    {{-.210f, .307f, .107f}, {.228f, .307f, .071f}, .047f},
    {{-.225f, .309f, -.119f}, {.189f, .309f, -.072f}, .049f},
    {{-.145f, .393f, -.179f}, {.121f, .389f, .183f}, .036f},
}};

namespace smithy {
using glm::vec2;
using glm::vec3;
using glm::vec4;
using Index = std::uint32_t;
constexpr float tau = 6.28318530718f;
const vec3 up(0, 1, 0), east(1, 0, 0);

enum Finish { Iron, Brass, Bark, Split, End, Char, Ember, Ash, Stone, Water, Mortar };

inline vec4 iron(float wear = 1.f) {
    return {vec3(.105f, .097f, .091f) * wear, Iron};
}
inline vec4 brass(float wear = 1.f) {
    return {vec3(.619f, .351f, .112f) * wear, Brass};
}
inline vec4 ember(float h) {
    return {h, .091f * h, .009f * h, Ember};
}
inline vec3 radial(float a) {
    return vec3(std::cos(a), 0, -std::sin(a));
}

// A fixed bitstream avoids a library-specific uniform_real_distribution.
struct Random {
    Index state;
    float operator()(float lo, float hi) {
        state = state * 1664525u + 1013904223u;
        return lo + (hi - lo) * static_cast<float>(state >> 8) * (1.f / 16777216.f);
    }
};

struct Shop {
    Mesh mesh;
    Random random{1559};

    Index next() const { return static_cast<Index>(mesh.vertices.size()); }
    Index point(vec3 p, vec4 color, vec2 uv = vec2(0)) {
        const Index id = next();
        mesh.vertices.push_back({p, vec3(0), uv, color});
        return id;
    }

    void face(Index a, Index b, Index c) {
        auto& v = mesh.vertices;
        vec3 n = glm::normalize(
            glm::cross(v[b].position - v[a].position, v[c].position - v[a].position));
        v[a].normal += n;
        v[b].normal += n;
        v[c].normal += n;
        mesh.indices.insert(mesh.indices.end(), {a, b, c});
    }

    void join(Index a, Index b, Index count) {
        for (Index i = 0; i < count; ++i) {
            Index j = (i + 1) % count;
            face(a + i, a + j, b + j);
            face(a + i, b + j, b + i);
        }
    }

    void cap(Index start, Index count, Index center, bool bottom = false) {
        for (Index i = 0; i < count; ++i) {
            Index j = (i + 1) % count;
            if (bottom)
                face(start + j, start + i, center);
            else
                face(start + i, start + j, center);
        }
    }

    // A profile proceeds outwards across the underside, up the exterior and
    // inwards over the top. Keep rolled returns and rail sockets fully solid.
    void turn(vec3 center, vec3 axis, std::initializer_list<vec2> profile, vec4 color, Index n,
              bool hollow = false, float hammer = 0) {
        auto u = glm::normalize(glm::cross(axis, std::abs(axis.y) < .85f ? up : east));
        auto v = glm::cross(axis, u);
        Index first = next();
        for (auto row : profile) {
            float r = row.x, h = row.y;
            Index base = next();
            for (Index i = 0; i < n; ++i) {
                float a = tau * i / n;
                float dent =
                    hammer * (.4f * std::sin(7 * a + 4 * h) + .23f * std::sin(16 * a - 37 * h) +
                              .22f * std::sin(61 * a + 30 * h) + .15f * std::sin(32 * a - 87 * h));
                vec3 normal = u * std::cos(a) + v * std::sin(a);
                point(center + axis * h + (r + dent) * normal, color, {a * r, h});
            }
            if (base != first)
                join(base - n, base, n);
        }
        Index last = next() - n;
        if (hollow)
            join(last, first, n);
        else {
            cap(first, n, point(center + axis * profile.begin()->y, color), true);
            cap(last, n, point(center + axis * (profile.end() - 1)->y, color));
        }
    }

    void stud(vec3 p, vec3 dir, float r, vec4 color) {
        turn(p, dir,
             {{r * .9f, -.001f},
              {r, 0},
              {.95f * r, .24f * r},
              {.7f * r, .47f * r},
              {.32f * r, .61f * r}},
             color, 16);
    }

    struct Knot {
        vec3 p;
        float depth, width;
    };
    // Sweep a softened rectangular or round bar along a planar centreline.
    void bend(const std::vector<Knot>& path, vec3 side, vec4 color, bool flat = true) {
        constexpr Index n = 12;
        Index first = next();
        for (size_t j = 0; j < path.size(); ++j) {
            vec3 tangent =
                glm::normalize(path[std::min(j + 1, path.size() - 1)].p - path[j - (j > 0)].p);
            vec3 outward = glm::normalize(glm::cross(side, tangent));
            Index base = next();
            auto [p, d, w] = path[j];
            for (Index i = 0; i < n; ++i) {
                float a = tau * i / n;
                float x = std::cos(a), y = std::sin(a);
                if (flat) {
                    x = std::clamp(x * 1.13f, -.95f, .95f);
                    y = std::clamp(y * 1.13f, -.95f, .95f);
                }
                point(p + outward * (x * d) + side * (y * w), color);
            }
            if (j)
                join(base - n, base, n);
        }
        Index last = next() - n;
        cap(first, n, point(path.front().p, color), true);
        cap(last, n, point(path.back().p, color));
    }

    void vessel();
    void hardware();
    void billet(int id);
    void charcoal();
    void pavement();
};
inline void Shop::vessel() {
    // Dish with a foot ring, a raised ash lip and through-draft beneath the grate.
    turn({}, up, {{.073f, .115f}, {.104f, .115f}, {.135f, .123f}, {.166f, .134f}, {.193f, .148f},
                  {.215f, .163f}, {.236f, .184f}, {.249f, .204f}, {.253f, .206f}, {.257f, .208f},
                  {.258f, .212f}, {.257f, .215f}, {.254f, .217f}, {.245f, .217f}, {.242f, .214f},
                  {.238f, .205f}, {.227f, .189f}, {.205f, .168f}, {.186f, .156f}, {.16f, .143f},
                  {.13f, .132f},  {.097f, .125f}, {.07f, .125f}},
         iron(.81f), 160, true, .0009f);
    turn({}, up, {{.074f, .112f}, {.078f, .114f}, {.078f, .124f}, {.074f, .126f}}, iron(.68f), 72);
    turn({}, up,
         {{.084f, .106f},
          {.09f, .106f},
          {.092f, .108f},
          {.092f, .116f},
          {.082f, .116f},
          {.082f, .108f}},
         iron(), 96, true);
    // Air slots. The fin ends sit inside the two beads.
    for (int i = 0; i < 32; ++i) {
        vec3 r = radial(tau * (i + .5f) / 32), s = glm::cross(up, r);
        bend({{.248f * r + .211f * up, .006f, .012f},
              {.254f * r + .222f * up, .006f, .011f},
              {.260f * r + .232f * up, .006f, .009f},
              {.269f * r + .243f * up, .006f, .012f},
              {.274f * r + .250f * up, .006f, .013f}},
             s, iron(.84f));
    }
    // Rail, grate seat and doubled-over top rim. The shallow beads catch
    // separate highlights above and below the rivet line.
    turn({}, up, {{.263f, .244f}, {.268f, .241f}, {.277f, .241f}, {.282f, .244f}, {.283f, .248f},
                  {.282f, .251f}, {.281f, .254f}, {.29f, .265f},  {.296f, .278f}, {.301f, .298f},
                  {.302f, .303f}, {.307f, .305f}, {.311f, .310f}, {.312f, .314f}, {.311f, .318f},
                  {.308f, .321f}, {.303f, .322f}, {.299f, .321f}, {.296f, .318f}, {.294f, .314f},
                  {.293f, .305f}, {.286f, .28f},  {.277f, .267f}, {.266f, .26f},  {.26f, .26f},
                  {.258f, .258f}, {.258f, .25f}},
         iron(), 192, true, .0014f);
    turn({}, up,
         {{.297f, .297f},
          {.302f, .297f},
          {.303f, .298f},
          {.303f, .3f},
          {.302f, .301f},
          {.297f, .301f}},
         brass(.78f), 192, true, .0014f);
    turn({}, up,
         {{.288f, .269f},
          {.293f, .269f},
          {.2945f, .2705f},
          {.2945f, .272f},
          {.293f, .273f},
          {.289f, .273f}},
         iron(1.35f), 192, true, .0014f);
    for (int i = 0; i < 24; ++i) {
        vec3 d = radial(tau * i / 24), axis = glm::normalize(d - .255f * up);
        vec3 c = .297f * d + .285f * up;
        turn(c, axis,
             {{.010f, -.002f}, {.011f, .001f}, {.010f, .002f}, {.003f, .002f}, {.003f, -.002f}},
             iron(1.35f), 16, true);
        stud(c + .0018f * axis, axis, .0074f, brass(random(.65f, 1.f)));
    }
    // Grate rods run across the two lower billets. Socket bores are
    // embedded in the rim, so the rod ends cannot be seen in a gap.
    for (int i = -8; i <= 8; ++i) {
        float x = .029f * i;
        float z = std::sqrt(.268f * .268f - x * x);
        turn({x, .253f, 0}, {0, 0, 1},
             {{.006f, -z}, {.007f, -z + .002f}, {.007f, z - .002f}, {.006f, z}}, iron(.62f), 12);
    }
}

inline void Shop::hardware() {
    for (int i = 0; i < 4; ++i) {
        vec3 d = radial(i * tau / 4), side = glm::cross(up, d);
        auto at = [&](float r, float y) { return r * d + y * up; };
        // Riveted straps follow the dish, then flare into splayed legs.
        bend({{at(.285f, .261f), .006f, .020f},
              {at(.285f, .252f), .009f, .019f},
              {at(.276f, .235f), .009f, .016f},
              {at(.259f, .214f), .010f, .014f},
              {at(.249f, .194f), .011f, .014f},
              {at(.241f, .171f), .011f, .015f},
              {at(.237f, .148f), .011f, .016f},
              {at(.238f, .119f), .010f, .014f},
              {at(.246f, .095f), .009f, .012f},
              {at(.26f, .07f), .009f, .012f},
              {at(.283f, .045f), .009f, .014f},
              {at(.296f, .031f), .011f, .016f},
              {at(.3f, .016f), .012f, .02f}},
             side, iron(1.1f));
        stud(at(.291f, .251f), glm::normalize(d - .40f * up), .008f, brass());
        stud(at(.266f, .211f), glm::normalize(d - .45f * up), .006f, iron(1.6f));
        turn(.30f * d, up,
             {{.022f, 0},
              {.026f, .001f},
              {.027f, .004f},
              {.026f, .007f},
              {.022f, .009f},
              {.021f, .012f},
              {.021f, .016f},
              {.019f, .019f}},
             iron(), 32);
        turn(.30f * d, up,
             {{.018f, .010f},
              {.021f, .010f},
              {.022f, .011f},
              {.022f, .013f},
              {.021f, .014f},
              {.018f, .014f}},
             brass(.61f), 32, true);
        // Scrolled knee brace, turned out of a tapered strap.
        std::vector<Knot> spiral{{at(.238f, .150f), .006f, .012f},
                                 {at(.224f, .132f), .006f, .011f}};
        for (int j = 0; j <= 32; ++j) {
            float t = j / 32.f, a = -.42f - 6.15f * t, radius = .047f - .034f * t;
            spiral.push_back({at(.182f + radius * std::cos(a), .128f + radius * std::sin(a)),
                              .0058f - .0034f * t, .010f - .004f * t});
        }
        bend(spiral, side, iron(.94f));
        turn(spiral.back().p, side,
             {{.004f, -.007f}, {.006f, -.005f}, {.006f, .005f}, {.004f, .007f}}, brass(.69f), 12);
        // Ears and raised carrying bails on opposite sides.
        if (i % 2)
            continue;
        std::vector<Knot> handle;
        for (int j = 0; j <= 24; ++j) {
            float a = tau * j / 48;
            vec3 p = at(.28f + .110f * std::sin(a), .28f + .035f * std::sin(a)) +
                     .078f * side * std::cos(a);
            handle.push_back({p, .008f, .008f});
        }
        auto plane = glm::normalize(up - .035f / .110f * d);
        bend(handle, plane, iron(1.3f), false);
        for (int sign : {-1, 1}) {
            vec3 base = at(.285f, .280f) + (.078f * sign) * side;
            vec3 dir = glm::normalize(d + .32f * up);
            turn(base, dir,
                 {{.016f, -.008f},
                  {.016f, .003f},
                  {.015f, .005f},
                  {.012f, .008f},
                  {.012f, .015f},
                  {.011f, .016f}},
                 iron(), 28);
            turn(base, dir,
                 {{.009f, .010f},
                  {.012f, .010f},
                  {.013f, .011f},
                  {.013f, .013f},
                  {.012f, .014f},
                  {.009f, .014f}},
                 brass(.7f), 28, true);
        }
    }
}

inline void Shop::billet(int id) {
    // Give each stick its own stream so changing the coal bed leaves it intact.
    random.state = std::array{3257174327u, 4123041483u, 3559369423u}[id];
    auto log = logs[id];
    const vec3 d = glm::normalize(log.b - log.a), front = glm::normalize(glm::cross(d, up));
    const vec3 high = glm::cross(front, d);
    const float r = log.radius, length = glm::length(log.b - log.a);
    // Vary the width of the cleft faces and let grain flow around the knot.
    // Carbon breaks into plates. In the unrolled bark the difference between
    // distances to neighbouring seeds gives a tapering groove at each edge.
    constexpr int n = 128, rows = 99;
    constexpr int bands = 20, courses = 16;
    struct Sample {
        vec3 p;
        vec2 uv;
        float split, burn, hot, grain;
    };
    std::vector<std::array<Sample, n>> shell(rows);
    std::array<std::array<vec2, bands>, courses + 4> centres;
    for (auto& row : centres)
        for (auto& p : row) {
            p.x = random(.12f, .88f);
            p.y = random(.09f, .91f);
        }
    auto fracture = [&](float angle, float t) {
        vec2 q(angle * (bands / tau) + .21f * std::sin(35 * t + angle * 4),
               t * courses + 1.5f + .3f * std::sin(angle * 5 + t * 9));
        float first = 10, second = 10;
        int x = static_cast<int>(std::floor(q.x)), y = static_cast<int>(q.y);
        for (int j = y - 1; j <= y + 1; ++j) {
            for (int i = x - 1; i <= x + 1; ++i) {
                vec2 delta = vec2(i, j) + centres[j][(i + bands) % bands] - q;
                float dist = glm::dot(delta, delta);
                second = std::min(second, std::max(first, dist));
                first = std::min(first, dist);
            }
        }
        return 1.f - glm::smoothstep(.012f, .19f, std::sqrt(second) - std::sqrt(first));
    };
    std::array<float, n> grain, split, check{};
    for (int i = 0; i < n; ++i) {
        grain[i] = random(-1, 1);
        bool furrow = random(0, 1) > .79f;
        split[i] = furrow ? random(.31f, 1.f) : random(0, .13f);
    }
    for (int i = 0; i < 6; ++i) {
        float depth = random(.48f, 1.f);
        int notch = static_cast<int>(random(4, 17));
        check[notch + i * 21] = depth;
    }
    const int row = std::array{70, 23, 72}[id], column = std::array{28, 99, 118}[id];
    const float cut = std::array{-1.58f, 1.52f, .34f}[id];
    for (int j = 0; j < rows; ++j) {
        float t = std::clamp((j - 1.f) / (rows - 3), 0.f, 1.f);
        float bevel = (j == 0 || j == rows - 1) ? 1.f : 0.f;
        float middle = 4 * t * (1 - t);
        for (int i = 0; i < n; ++i) {
            float a = tau * i / n;
            float offset = a - tau * column / n;
            float knot = std::exp(10.f * (std::cos(offset) - 1) - .009f * (j - row) * (j - row));
            float drift = .061f * std::sin(12 * t + id + 3 * a) + .027f * std::sin(17 * t - 2 * a);
            float theta =
                a + drift + .012f * std::sin(43 * t + 6 * a) + .38f * std::sin(offset) * knot;
            float y = std::cos(theta), z = std::sin(theta);
            float sa = std::cos(theta - cut - .52f) / (.59f + .076f * std::sin(9 * t + id));
            float sb = std::cos(theta - cut + .49f) / (.67f + .074f * std::sin(12 * t - id));
            float splitSide = std::max(sa, sb);
            float wave = .5f + .5f * std::sin(t * 21 + id + 3 * a + .46f * grain[i]);
            float cleft = glm::smoothstep(.95f, 1.09f, splitSide);
            float rough = grain[i] * (.00055f + .0013f * wave) + random(-.00056f, .00056f);
            rough += .0022f * std::sin(7 * a + 4 * t + id) + .0014f * std::sin(4 * a - 13 * t);
            rough += .0013f * std::sin(19 * a + 1.4f * std::sin(15 * t + id));
            rough *= 1.f - .63f * cleft;
            rough += .003f * knot;
            float toward = (id == 0 ? -z : id == 1 ? z : -y);
            float burn = .85f * middle + .20f * toward + .11f * std::sin(6 * a - 8 * t + id);
            burn += .09f * std::sin(11 * a + 16 * t) + .04f * grain[i] + .10f * wave;
            float carbon = glm::smoothstep(.40f, .79f, burn);
            float crack = fracture(a, t) * carbon;
            float checkHeat = 0;
            // A forked check opens to the camera. Its branches splay apart
            // along the fibres and die out independently under intact bark.
            if (id == 0) {
                float span = std::max(0.f, 1.f - 23.f * (t - .37f) * (t - .37f));
                float line = 1.09f + .065f * std::sin(t * 24) + .032f * std::sin(t * 66);
                float distance = std::abs(a - line);
                float branch = std::abs(a - line - 1.64f * (t - .34f));
                float width = .07f + .037f * std::sin(t * 94);
                float seam = 1 - glm::smoothstep(.007f, width, distance);
                float fork = 1 - glm::smoothstep(.005f, .063f, branch);
                checkHeat = span * std::max(seam, .84f * fork);
                burn += span * std::max(0.f, .61f - 1.32f * std::min(distance, branch));
                crack = std::max(crack, checkHeat);
            }
            float damage = check[i] * std::pow(std::abs(2 * t - 1), 8.f);
            float depth = .0032f * split[i] * (.25f + wave) + (.002f + .0038f * carbon) * crack +
                          .009f * damage + .0021f * carbon;
            float radius = r / std::max(1.f, splitSide) + rough - depth - .0015f * bevel;
            float joint = std::abs(t - (id ? .37f : .60f));
            float bearing = y < 0.f ? 1.f : id == 2 ? 0.f : 1 - glm::smoothstep(.05f, .11f, joint);
            float shoulder = 1 - glm::smoothstep(.34f, .61f, std::abs(z));
            radius = glm::mix(radius, r, shoulder * bearing * (1 - cleft));
            float height = std::max(-r, radius * y);
            // Flatten only the loaded heel and the two bearing patches. Preserve
            // the rough shoulders and unladen length on either side of the joint.
            float seat = 1 - glm::smoothstep(.31f, .42f, std::abs(z));
            if (y < -.9f && splitSide < 1.f)
                height = glm::mix(height, -r, seat);
            float saw = (.0017f * std::sin(5 * a + id) + .0007f * grain[i] +
                         .0026f * std::sin(2 * a) + .0016f * damage) *
                        std::pow(std::abs(2 * t - 1), 6.f);
            float along = .002f + t * (length - .004f) + saw + bevel * (t - .5f) * .004f;
            float pulse = .68f + .19f * std::sin(17 * a + 78 * t) + .13f * grain[i];
            if (y > .87f && id != 2) {
                // Plane of the upper log's flattened underside, including pitch.
                vec3 axis = glm::normalize(logs[2].b - logs[2].a);
                vec3 foot = glm::normalize(up - axis * axis.y);
                vec3 p = log.a + d * along + front * (radius * z);
                float top = (glm::dot(logs[2].a - p, foot) - logs[2].radius) / foot.y;
                float contact = 1 - glm::smoothstep(.145f, .21f, joint);
                height = glm::mix(height, std::min(height, top), contact);
                height = glm::mix(height, top, seat * bearing);
            }
            float heat =
                std::max(checkHeat * .86f, crack * pulse * glm::smoothstep(.58f, 1.07f, burn));
            shell[j][i] = {log.a + d * along + high * height + front * (radius * z),
                           {r * a, along},
                           splitSide,
                           burn,
                           heat,
                           grain[i] - .8f * crack};
        }
    }

    // Shared vertices within one material, hard boundaries at split planes
    // and at the lips of carbonised cracks. The material index is flat.
    using Corner = std::array<Index, 4>;
    std::vector<Corner> cache(rows * (n + 1));
    for (int j = 0; j < rows - 1; ++j) {
        for (int i = 0; i < n; ++i) {
            int k = (i + 1) % n;
            auto& a = shell[j][i];
            auto& b = shell[j + 1][k];
            float hot = std::max({a.hot, b.hot, shell[j][k].hot, shell[j + 1][i].hot});
            float burn = (a.burn + b.burn) * .5f;
            Finish mat = hot > .23f                ? Ember
                         : burn > .62f             ? Char
                         : (a.split + b.split) > 2 ? Split
                                                   : Bark;
            auto corner = [&](int row, int column) {
                Index& v = cache[row * (n + 1) + column][mat == Bark    ? 0
                                                         : mat == Split ? 1
                                                         : mat == Char  ? 2
                                                                        : 3];
                if (!v) {
                    auto& s = shell[row][column % n];
                    float grain = std::clamp(.96f + .38f * s.grain - .65f * s.burn, .21f, 1.33f);
                    vec3 base = mat == Char    ? vec3(.039f, .028f, .024f)
                                : mat == Split ? vec3(.295f, .148f, .062f)
                                               : vec3(.098f, .055f, .031f);
                    float black = std::clamp((s.burn - .41f) * 3.9f, 0.f, 1.f);
                    base = glm::mix(base, vec3(.039f, .028f, .024f), black);
                    auto color = mat == Ember ? ember(std::clamp(.016f + s.hot, .016f, .98f))
                                              : vec4(grain * base, mat);
                    vec2 uv = s.uv;
                    if (column == n)
                        uv.x = tau * r;
                    v = 1 + point(s.p, color, uv);
                }
                return v - 1;
            };
            auto a0 = corner(j, i), a1 = corner(j, i + 1), b0 = corner(j + 1, i),
                 b1 = corner(j + 1, i + 1);
            face(a0, a1, b1);
            face(a0, b1, b0);
        }
    }

    // Radial drying checks carve into the sawn ends. Their outer edges
    // share the full irregular perimeter, including the chamfer above.
    for (int side : {-1, 1}) {
        auto& ring = shell[side < 0 ? 0 : rows - 1];
        vec3 center = side < 0 ? log.a : log.b;
        vec3 sideAxis = static_cast<float>(side) * d;
        // The split faces meet towards the missing heart of the trunk.
        // Carry the same eccentric rings through the two cuts, with shallow
        // relief in the softer earlywood and short torn fibres at the rim.
        vec2 heart = r * vec2(.93f * std::sin(cut), .87f * std::cos(cut));
        auto latewood = [&](vec2 uv) {
            float radius = glm::length(uv * vec2(1.09f, .96f));
            float wave = radius * 921 + .84f * std::sin(190 * radius + id) +
                         .89f * std::sin(103 * uv.y + 52 * uv.x);
            return glm::smoothstep(-.46f, .98f, std::cos(wave));
        };
        std::array<std::array<float, n>, 5> fibres;
        for (auto& strip : fibres)
            for (float& fibre : strip)
                fibre = random(-1, 1);
        const vec3 sapwood(.42f, .226f, .103f);
        Index last = 0, first = next();
        constexpr int steps = 18;
        for (int step = steps; step > 0; --step) {
            float f = float(step) / steps;
            Index start = next();
            for (int l = 0; l < n; ++l) {
                int i = side > 0 ? l : (n - l) % n;
                vec3 p = glm::mix(center, ring[i].p, f);
                vec2 uv = vec2(dot(p - center, front), dot(p - center, high)) - heart;
                float line = latewood(uv);
                float tear = fibres[step % fibres.size()][i] * f * f;
                float splitDepth = check[i] * glm::smoothstep(.58f - .42f * check[i], .86f, f);
                float rim = glm::smoothstep(.76f, 1.f, f);
                float bark = rim * (ring[i].split < 1.f ? .89f : .34f);
                if (step < steps) {
                    // The saw runout belongs to the edge. Extending it
                    // to the centre would crease the whole cut into spokes.
                    float runout = dot(p - center, sideAxis);
                    p += sideAxis * (.0006f + .00016f * line - (1 - rim) * runout +
                                     (.00011f + .00065f * rim) * tear -
                                     (.006f + .0008f * tear) * splitDepth);
                }
                float albedo = (.88f - .21f * line + .11f * tear + .083f * grain[i] * rim) *
                               (1.f - .98f * splitDepth) * (1 - bark);
                point(p, vec4(albedo * sapwood, End), uv);
            }
            if (last)
                join(last, start, n);
            last = start;
        }
        float heartLine = latewood(-heart);
        cap(last, n, point(center + sideAxis * (.0006f + .00016f * heartLine),
                           vec4((.88f - .21f * heartLine) * sapwood, End), -heart));
        // A broad saw cut is nearly planar even on deeply checked edges.
        // Blend away the radial fan introduced by polar tessellation.
        for (Index i = first; i < next(); ++i)
            mesh.vertices[i].normal = glm::normalize(mesh.vertices[i].normal) + 1.6f * sideAxis;
    }

    // Lift small strips from the bark. The first section starts under the
    // surface, the thin outer edge curls away from the underlying ridges.
    for (int i = 1; i < n; i += 3) {
        int begin = static_cast<int>(random(4, rows - 21));
        int count = static_cast<int>(random(6, 18));
        if (shell[begin][i].split > .96f || std::abs(std::cos(tau * i / n)) > .85f)
            continue;
        vec3 outward = std::cos(tau * i / n) * high + std::sin(tau * i / n) * front;
        float lift = random(.0014f, .0043f);
        vec4 color = shell[begin][i].burn > .62f ? vec4(.022f, .016f, .012f, Char)
                                                 : vec4(.14f, .076f, .048f, Bark);
        Index first = next();
        for (int j = 0; j <= count; ++j) {
            float t = static_cast<float>(j) / count, h = lift * t * t - .0017f * (1.f - t);
            auto& x = shell[begin + j][i - 1];
            auto& y = shell[begin + j][i + 1];
            vec3 mid = (x.p + y.p) * .5f + outward * h;
            vec3 w = (y.p - x.p) * (.52f - .22f * t);
            Index base = next();
            vec3 lip = .00043f * outward;
            point(mid - w + lip, color, x.uv);
            point(mid + w + lip, color, y.uv);
            point(mid + w - lip, color, y.uv);
            point(mid - w - lip, color, x.uv);
            if (j)
                join(base - 4, base, 4);
        }
        face(first, first + 2, first + 1);
        face(first, first + 3, first + 2);
        Index e = next() - 4;
        face(e, e + 1, e + 2);
        face(e, e + 2, e + 3);
    }

    // A small branch collar breaks the long parallel fibres. The cambium
    // around its lip is twisted into the bark and the heart is recessed.
    auto axis = glm::normalize(std::cos(tau * column / n) * high +
                               std::sin(tau * column / n) * front + .22f * d);
    auto collar = shell[row][column].p;
    auto bitangent = glm::normalize(glm::cross(axis, d));
    auto tangent = glm::cross(bitangent, axis);
    float width = id == 0 ? .015f : .010f;
    Index last = 0;
    for (auto ring : std::array<vec2, 7>{{{1.f, -.010f},
                                          {1.08f, -.004f},
                                          {.83f, .001f},
                                          {.58f, .004f},
                                          {.45f, .005f},
                                          {.32f, .004f},
                                          {.28f, .002f}}}) {
        Index first = next();
        for (Index j = 0; j < 20; ++j) {
            float a = tau * j / 20;
            float speed =
                width * (1 + .074f * std::cos(5 * a + id) + .041f * std::sin(7 * a)) * ring.x;
            vec2 uv(speed * std::cos(a), speed * std::sin(a));
            auto q = collar + 1.36f * uv.x * tangent + uv.y * bitangent +
                     (ring.y + .00087f * std::cos(a + id)) * axis;
            point(q, vec4(vec3(.091f, .046f, .025f) * random(.44f, 1.16f), Bark), uv);
        }
        if (last)
            join(last, first, 20);
        last = first;
    }
    cap(last, 20, point(collar, vec4(.019f, .012f, .008f, Bark)));

    // Calcined patches curl away from the darker scales beneath them.
    // Keep them tied to surface samples rather than floating billboards.
    for (int k = 0; k < 480; ++k) {
        int j = static_cast<int>(random(4, rows - 5));
        int i = static_cast<int>(random(2, n - 2));
        auto& root = shell[j][i];
        float side = std::cos(tau * i / n);
        if (root.burn < .62f || root.hot > .22f || side < -.85f || (id != 2 && side > .85f))
            continue;
        auto normal = glm::normalize(glm::cross(shell[j][i + 2].p - shell[j][i - 2].p, d));
        auto across = glm::cross(normal, d);
        bool pale = random(0, 1) < .30f;
        float size = random(.0013f, .0057f);
        auto base = root.p - .0013f * normal;
        vec4 color = pale ? vec4(vec3(.35f, .31f, .263f) * random(.34f, .85f), Ash)
                          : vec4(vec3(.037f, .031f, .027f) * random(.46f, 1.2f), Char);
        Index start = next();
        for (Index layer = 0; layer < 2; ++layer) {
            for (Index m = 0; m < 7; ++m) {
                float a = tau * m / 7;
                vec2 uv =
                    vec2(1.64f * std::cos(a), .76f * std::sin(a)) * size * random(.68f, 1.06f);
                float lift =
                    layer == 0 ? -.0008f : .0025f + .13f * uv.x + random(-.00034f, .00034f);
                point(base + uv.x * d + uv.y * across + lift * normal, color,
                      root.uv + vec2(-uv.y, uv.x));
            }
        }
        join(start, start + 7, 7);
        cap(start + 7, 7, point(base + .0029f * normal, color, root.uv));
    }
}

inline void Shop::pavement() {
    // Shared course boundaries allow mixed lengths without open joints.
    // The worn parts of a few stones dip through a level film of water.
    auto depression = [](float x, float z) {
        float a = x - .473f, b = z - .973f;
        float c = x + .72f, f = z + .09f;
        float wobble = .07f * std::sin(x * 15 + z * 9) + .09f * std::sin(z * 16 - x * 7);
        float high = std::max(1.22f - 4.9f * a * a - 5.2f * b * b, 1 - 6 * c * c - 11 * f * f);
        float u = x - .69f, v = z + .18f;
        high = std::max(high, 1 - 21 * u * u - 5 * v * v);
        high = std::max(high, 1 - 6 * (x + .21f) * (x + .21f) - 13 * (z + .9f) * (z + .9f));
        wobble += .09f * std::sin(x*42 - z*29) * std::cos(z*36 + x*22);
        return std::clamp(std::max(high, .31f * std::sin(5 * x + 3 * z) * std::sin(4 * z - x)) +
                              wobble,
                          0.f, 1.f);
    };
    constexpr int half = 30;
    for (int j = -half; j <= half; ++j) {
        for (int i = -half; i <= half; ++i) {
            float x = .145f * i, z = -.145f * j;
            Index a = point({x, -.0058f - .010f * depression(x, z), z},
                            vec4(.079f, .067f, .054f, Mortar), {x, z});
            if (i > -half && j > -half) {
                Index b = a - (2 * half + 1);
                face(b - 1, b, a);
                face(b - 1, a, a - 1);
            }
        }
    }
    auto row = [](int j) {
        return .15f * (j - .5f) + (std::abs(j) < 4 ? 0.f : .013f * std::sin(1.38f * j));
    };
    for (int j = -26; j <= 26; ++j) {
        float z = (row(j) + row(j + 1)) * .5f;
        float halfZ = (row(j + 1) - row(j)) * .5f;
        float shift = j == 0 ? .5f : std::abs(j) == 2 ? 0.f : random(-.43f, .43f);
        float left = .2f * (-19.5f + shift);
        for (int i = -19; i <= 19; ++i) {
            float right = .2f * (i + .5f + shift) + random(-.034f, .034f);
            float x = (left + right) * .5f, halfX = (right - left) * .5f;
            left = right;
            bool foot =
                (j == 0 && std::abs(std::abs(x) - .3f) < .05f) || (std::abs(j) == 2 && i == 0);
            float wet = depression(x, z);
            float y = foot ? 0.f : random(-.0009f, .0028f);
            vec3 tint =
                glm::mix(vec3(.135f, .14f, .15f), vec3(.178f, .132f, .108f), random(0, .82f));
            tint *= random(.66f, 1.14f) * (1.f - .35f * wet);
            bool close = x * x + z * z < 3.f;
            std::array<vec2, 12> outline{{{.98f, .84f},
                                          {.93f, .92f},
                                          {.78f, .98f},
                                          {-.78f, .98f},
                                          {-.93f, .92f},
                                          {-.98f, .84f},
                                          {-.98f, -.84f},
                                          {-.93f, -.92f},
                                          {-.78f, -.98f},
                                          {.78f, -.98f},
                                          {.93f, -.92f},
                                          {.98f, -.84f}}};
            for (auto& p : outline) {
                p.x = p.x * halfX + random(-.0011f, .0011f);
                p.y = p.y * halfZ + random(-.0011f, .0011f);
            }
            Index last = 0;
            Index n = close ? 12 : 8;
            float tilt = foot ? 0.f : random(-.012f, .012f);
            auto height = [&](vec2 p) {
                float puddle = depression(x + p.x, z - p.y);
                return foot ? 0.f : y + tilt * p.x - .0137f * puddle * puddle;
            };
            for (int ring = 0; ring <= (close ? 5 : 3); ++ring) {
                if (!close && ring == 2)
                    continue;
                Index start = next();
                for (int k = 0; k < 12; ++k) {
                    if (!close && k % 3 == 1)
                        continue;
                    float inset = ring == 0   ? .99f
                                  : ring == 1 ? 1.f
                                  : ring == 2 ? .985f
                                  : ring == 3 ? random(.87f, .961f)
                                  : ring == 4 ? random(.56f, .73f)
                                              : random(.22f, .38f);
                    vec2 p = outline[k] * inset;
                    float h = ring == 0 ? -.019f
                                        : height(p) - (ring == 1   ? .0053f
                                                       : ring == 2 ? .0018f
                                                                   : 0.f);
                    h += foot ? 0.f : random(-.0009f, .0009f);
                    vec3 q = {x + p.x, h, z - p.y};
                    point(q, vec4(tint * random(.82f, 1.13f), Stone), {q.x, q.z});
                }
                if (last)
                    join(last, start, n);
                last = start;
            }
            cap(last, n, point({x, height(vec2(0)), z}, vec4(tint, Stone), {x, z}));
        }
    }
    Index i = next();
    for (auto s : std::array<vec2, 4>{{{-4, 4}, {4, 4}, {4, -4}, {-4, -4}}})
        point({s.x, -.008f, s.y}, vec4(.012f, .02f, .025f, Water), s);
    face(i, i + 1, i + 2);
    face(i, i + 2, i + 3);
}

inline void Shop::charcoal() {
    // Fine ash slopes into the lower pan. Larger broken fragments collect
    // below the grating, with the smaller hot coals on top.
    constexpr Index bed = 48;
    Index last = 0;
    for (float radius : {.224f, .212f, .176f, .114f, .058f}) {
        Index start = next();
        for (Index i = 0; i < bed; ++i) {
            float y = radius > .22f ? .181f : radius > .19f ? .195f : .204f;
            auto p = radial(tau * i / bed) * radius + up * (y + random(-.005f, .005f));
            point(p, vec4(random(.25f, .82f) * vec3(.11f, .1f, .092f), Ash), {p.x, p.z});
        }
        if (last)
            join(last, start, bed);
        last = start;
    }
    cap(last, bed, point(up * .205f, vec4(.055f, .05f, .046f, Ash)));
    for (int i = 0; i < 155; ++i) {
        float angle = random(0, tau);
        float radius = std::sqrt(random(0, .041f));
        vec3 p = radial(angle) * radius + .197f * up;
        Index n = static_cast<Index>(random(5, 10));
        float width = random(.012f, .026f);
        float height = random(.016f, .044f);
        bool live = random(0, 1) < .23f;
        float value = random(0, 1);
        vec4 color = live           ? ember(.17f + .57f * value)
                     : value < .68f ? vec4(.024f, .018f, .016f, Char)
                                    : vec4(.199f, .174f, .132f, Ash);
        Index base = next();
        for (Index j = 0; j < n; ++j) {
            vec3 q = p + radial(tau * j / n) * width * random(.69f, 1.08f) - .005f * up;
            point(q, color, {q.x, q.z});
        }
        for (Index j = 0; j < n; ++j) {
            float scale = random(.53f, .95f);
            float lift = random(.56f, .95f);
            vec3 q = p + radial(tau * j / n) * width * scale + up * height * lift;
            point(q, color, {q.x, q.z});
        }
        // The small fragments have collapsed into the powder. Roughen the
        // hot band at the ash line and round over to a cooler broken crown.
        Random chip{random.state};
        auto coating = [&](float glow, float dust) {
            if (live)
                return ember(color.x * glow);
            return vec4(glm::mix(vec3(color), vec3(.32f, .283f, .238f), dust), color.w);
        };
        Index band = next();
        for (Index j = 0; j < n; ++j) {
            vec3 q = mesh.vertices[base + j].position;
            vec3 top = mesh.vertices[base + n + j].position;
            float level = chip(.42f, .73f);
            vec3 shoulder = glm::mix(q, top, level);
            shoulder += radial(tau * j / n) * (width * chip(-.09f, .12f));
            point(shoulder, coating(chip(.25f, 1.08f), 0), {shoulder.x, shoulder.z});
            float dust = chip(0, .35f);
            mesh.vertices[base + n + j].appearance = coating(chip(.03f, .47f), dust * dust);
        }
        join(base, band, n);
        join(band, base + n, n);
        Index crown = next();
        for (Index j = 0; j < n; ++j) {
            vec3 top = mesh.vertices[base + n + j].position;
            float scale = chip(.36f, .75f);
            vec3 q = glm::mix(p + height * up, top, scale);
            q.y += height * chip(-.12f, .077f);
            float dust = chip(0, .51f);
            point(q, coating(chip(.04f, .33f), dust * dust), {q.x, q.z});
        }
        join(base + n, crown, n);
        cap(crown, n, point(p + height * up, coating(.12f, .032f), {p.x, p.z}));
    }
    // Fragments lie on a single rod or bridge a pair. The two sides of
    // a fracture meet in a recessed seam, with individual heights, broken
    // tips and runs of powder on the upper facets. Keep the rod contacts
    // and the separation between adjacent rows independent of the split.
    for (int bar = -8; bar <= 8;) {
        bool pair = bar < 8 && random(0, 1) > .50f;
        float x = .029f * (bar + (pair ? .5f : 0.f));
        bar += pair ? 2 : 1;
        float edgeX = std::abs(x) + (pair ? .029f : .0145f);
        float edgeZ = std::sqrt(.255f * .255f - edgeX * edgeX);
        for (float nextZ = -edgeZ + random(0, .008f); nextZ < edgeZ;) {
            float extent = std::min(random(.007f, .019f), .5f * (edgeZ - nextZ));
            float z = nextZ + extent;
            nextZ += 2 * extent + random(.0002f, .0016f);
            if (extent < .004f)
                continue;
            float w = random(.012f, .01445f) * (pair ? 2.f : 1.f);
            // Bound the shoulders inside the projection of the two lower
            // billets. Leave narrow slivers in the gaps under the corners.
            float room = .04f;
            for (int i = 0; i < 2; ++i) {
                const auto& log = logs[i];
                float t = std::clamp((x - log.a.x) / (log.b.x - log.a.x), 0.f, 1.f);
                auto q = glm::mix(log.a, log.b, t);
                vec2 clear = glm::max(glm::abs(vec2(x - q.x, z - q.z)) - vec2(w, extent + w * .12f),
                                      vec2(0));
                float horizontal = glm::length(clear);
                float r = log.radius + .008f;
                if (horizontal < r) {
                    float rise = std::sqrt(r * r - horizontal * horizontal);
                    room = std::min(room, q.y - .260f - rise);
                }
            }
            if (room < .006f)
                continue;
            float h = std::min(room, (extent + w) * random(.64f, 1.36f));
            float heat = random(.56f, .99f) * (1.f - .34f * std::abs(z) / .25f);
            bool live = random(0, 1) < .68f;
            float angle = random(0, tau);
            vec3 along = radial(angle), across = glm::cross(up, along);
            vec3 base(x, .26f, z);
            float slant = random(-.26f, .26f);
            float ridge = random(-.16f, .16f);
            bool bleached = random(0, 1) > .71f;
            float width = random(.065f, .34f);
            constexpr Index spans = 6, ribs = 7;
            struct Flake {
                vec3 p;
                float glow, shade, chalk;
            };
            std::array<std::array<Flake, ribs>, spans> cage;
            for (Index i = 0; i < spans; ++i) {
                float t = -1 + i * (2.f / (spans - 1));
                float a = t * .76f;
                float edge = .75f - .14f * t * t;
                float left = -edge * random(.81f, 1.f);
                float right = edge * random(.81f, 1.f);
                float crack = slant * t + random(-.11f, .11f);
                std::array<float, ribs> cuts = {left,
                                               .86f * left,
                                               glm::mix(crack, left, width),
                                               crack,
                                               glm::mix(crack, right, width),
                                               .85f * right,
                                               right};
                float crest = .78f + t * ridge + random(-.12f, .07f);
                float hot = heat * random(.4f, 1.f);
                for (Index j = 0; j < ribs; ++j) {
                    float b = cuts[j];
                    float s = a + .09f * b * std::sin(2 * t + angle);
                    // Round the corners before rotating the split, then
                    // expand the shoulders within the allotted footprint.
                    float u = 1.19f * s, v = 1.32f * b;
                    vec3 shape = along * (u * std::sqrt(1 - .5f * v * v)) +
                                 across * (v * std::sqrt(1 - .5f * u * u));
                    float dx = shape.x * (1 + .43f * shape.z * shape.z);
                    float dz = shape.z * (1 + .43f * shape.x * shape.x);
                    vec3 offset(dx * w, 0, dz * extent);
                    float height = crest + b * .16f + random(-.08f, .08f);
                    if (i == 0 || i == spans - 1)
                        height *= .57f + .17f * std::sin(angle + 4 * b + t);
                    if (j == 0 || j == ribs - 1)
                        height *= .53f + .16f * std::sin(5 * t + angle + b);
                    if (j == 3)
                        height *= live ? .48f : .73f;
                    auto p = base + offset + up * (std::min(.96f, height) * h);
                    cage[i][j] = {p, j == 3 ? hot : .023f, random(.55f, 1.19f), 0};
                }
            }
            // Powder collects on the exposed shoulders. Interpolate the
            // deposits over several facets so the edges thin into the char.
            for (Index i = 0; i + 1 < spans; ++i)
                for (Index j = 0; j + 1 < ribs; ++j)
                    cage[i][j].chalk = bleached && j < 3 ? .94f : random(0, 1);

            // Refine each chip independently from its seat and neighbours.
            // Round the ridges on either side of the check. A shorter crack
            // runs across the grain, usually breaking only one shoulder.
            Random detail{random.state};
            constexpr Index rows = 2 * spans - 1, cols = 2 * ribs - 1;
            std::array<std::array<Flake, cols>, rows> piece;
            float cross = detail(2.1f, 7.9f);
            float tilt = detail(-.38f, .38f);
            bool right = detail(0, 1) > .5f;
            auto blend = [](Flake a, Flake b) {
                return Flake{(a.p + b.p) * .5f, (a.glow + b.glow) * .5f,
                             (a.shade + b.shade) * .5f, (a.chalk + b.chalk) * .5f};
            };
            for (Index i = 0; i < rows; ++i) {
                for (Index j = 0; j < cols; ++j) {
                    auto interpolate = [&](Index row) {
                        return blend(cage[row][j / 2], cage[row][(j + 1) / 2]);
                    };
                    auto v = blend(interpolate(i / 2), interpolate((i + 1) / 2));
                    float side = (float(j) - 6) * (right ? 1.f : -1.f);
                    float distance = std::abs(float(i) - cross - tilt * side + detail(-.27f, .27f));
                    float fork = glm::smoothstep(-.4f, 1.3f, side) *
                                 (1 - glm::smoothstep(.06f, 1.34f, distance));
                    float bevel = (i == 1 || i == rows - 2 || j == 1 || j == cols - 2) ? .088f : 0;
                    float relief = bevel + detail(-.057f, .058f) - .24f * fork;
                    v.p.y = std::clamp(v.p.y + relief * h, base.y + .094f * h, base.y + .96f * h);
                    v.glow = std::max(v.glow, heat * fork * .82f);
                    v.shade *= detail(.77f, 1.17f) * (1 - .63f * fork);
                    v.chalk = glm::smoothstep(.43f, .93f, v.chalk + detail(-.16f, .13f));
                    piece[i][j] = v;
                }
            }
            // Duplicate only at a change of finish. Interpolate the glow
            // from the exposed core to zero just inside each broken lip.
            std::array<std::array<std::array<Index, 3>, cols>, rows> cache{};
            auto vertex = [&](Index i, Index j, Finish material) {
                auto& index = cache[i][j][material - Char];
                if (!index) {
                    const auto& v = piece[i][j];
                    vec3 albedo = glm::mix(vec3(.032f, .027f, .024f), vec3(.235f, .212f, .184f),
                                           v.chalk * v.chalk);
                    vec4 color =
                        material == Ember ? ember(v.glow) : vec4(v.shade * albedo, material);
                    index = point(v.p, color, {v.p.x, v.p.z});
                }
                return index;
            };
            for (Index i = 0; i + 1 < rows; ++i) {
                for (Index j = 0; j + 1 < cols; ++j) {
                    auto& p = piece[i][j];
                    auto& q = piece[i + 1][j + 1];
                    bool seam = live && std::max({p.glow, q.glow, piece[i + 1][j].glow,
                                                  piece[i][j + 1].glow}) > .073f;
                    bool ash = p.chalk + q.chalk > 1.1f;
                    Finish mat = seam ? Ember : ash ? Ash : Char;
                    auto a = vertex(i, j, mat);
                    auto b = vertex(i + 1, j, mat);
                    auto c = vertex(i + 1, j + 1, mat);
                    auto d = vertex(i, j + 1, mat);
                    face(a, b, c);
                    face(a, c, d);
                }
            }
            // Tiny broken scales of ash curl above the darker crust. Bury
            // their roots at actual surface samples, clear of the hot core.
            for (int flake = 0; flake < 10; ++flake) {
                Index i = Index(detail(2, rows - 2)), j = Index(detail(2, cols - 2));
                const auto& root = piece[i][j];
                if (root.glow > .09f || root.chalk < .08f)
                    continue;
                float size = std::min({detail(.00076f, .0032f), extent * .21f, h * .11f});
                float phase = detail(0, tau);
                float slope = detail(-.29f, .29f);
                vec3 ash = vec3(.36f, .33f, .30f) * detail(.42f, 1.05f);
                Index start = next();
                for (Index layer = 0; layer < 2; ++layer) {
                    for (Index k = 0; k < 6; ++k) {
                        float a = phase + tau * k / 6;
                        float s = std::cos(a), t = std::sin(a);
                        float lift = layer ? .25f + s * slope + .22f * t * t : -.35f;
                        vec3 p = root.p + size * ((s * along + .57f * t * across) *
                                                  detail(.54f, 1.f) + lift * up);
                        p.y = std::min(p.y, base.y + h);
                        point(p, vec4(ash * (layer ? 1.f : .28f), Ash), {p.x, p.z});
                    }
                }
                join(start, start + 6, 6);
                cap(start + 6, 6, point(root.p + size * .29f * up, vec4(ash, Ash),
                                        {root.p.x, root.p.z}));
                cap(start, 6, point(root.p - size * .35f * up, vec4(.25f * ash, Ash),
                                    {root.p.x, root.p.z}), true);
            }
            // Trace the same broken boundary down to a bevel and a flat
            // seat. Only the underside touches the rod.
            constexpr Index perimeter = 2 * (cols + rows - 2);
            Index top = next();
            vec4 charred(.028f, .022f, .021f, Char);
            auto rim = [&](Index i, Index j) {
                vec3 p = piece[i][j].p;
                point(p, charred, {p.x, p.z});
            };
            for (Index i = 0; i + 1 < rows; ++i)
                rim(i, 0);
            for (Index j = 0; j + 1 < cols; ++j)
                rim(rows - 1, j);
            for (Index i = rows - 1; i > 0; --i)
                rim(i, cols - 1);
            for (Index j = cols - 1; j > 0; --j)
                rim(0, j);
            Index shoulder = next();
            for (Index k = 0; k < perimeter; ++k) {
                auto p = glm::mix(base, mesh.vertices[top + k].position, detail(.93f, 1.f));
                p.y = glm::mix(base.y, p.y, detail(.31f, .73f));
                point(p, vec4(vec3(charred) * detail(.4f, 1.4f), Char), {p.x, p.z});
            }
            join(shoulder, top, perimeter);
            Index foot = next();
            for (Index k = 0; k < perimeter; ++k) {
                auto p = glm::mix(base, mesh.vertices[top + k].position, .85f);
                p.y = base.y;
                point(p, charred, {p.x, p.z});
            }
            join(foot, shoulder, perimeter);
            cap(foot, perimeter, point(base, charred, {x, z}), true);
        }
    }
}

} // namespace smithy

inline Mesh brazier() {
    smithy::Shop work;
    work.mesh.vertices.reserve(215000);
    work.mesh.indices.reserve(1050000);
    work.vessel();
    work.hardware();
    work.charcoal();
    for (int i = 0; i < 3; ++i)
        work.billet(i);
    // Freeze the original paving stream when the amount of fuel detail changes.
    work.random.state = 3200773649u;
    work.pavement();
    auto& vertices = work.mesh.vertices;
    auto& indices = work.mesh.indices;
    for (auto& v : vertices)
        v.normal = glm::normalize(v.normal);
    // At a deep fold the two flanks can nearly face each other. Split a
    // corner whenever averaging the adjacent normals turns it inside out.
    for (std::size_t i = 0; i < indices.size(); i += 3) {
        auto a = vertices[indices[i]].position;
        auto b = vertices[indices[i + 1]].position;
        auto c = vertices[indices[i + 2]].position;
        auto n = glm::normalize(glm::cross(b - a, c - a));
        for (std::size_t j = i; j < i + 3; ++j) {
            auto& index = indices[j];
            if (glm::dot(n, vertices[index].normal) >= 0)
                continue;
            auto crease = vertices[index];
            crease.normal = n;
            index = work.next();
            vertices.push_back(crease);
        }
    }
    return std::move(work.mesh);
}
} // namespace coal
