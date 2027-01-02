// SPDX-License-Identifier: MIT
#pragma once
// The passive transport of shaders/flow.slang on an odd grid with closed cells, against the same step on the
// processor. A refused or paused step leaves slot zero alone, and the next one goes on from there.
#include "host.hpp"
#include "../../flow.hpp"
#include <cstdio>
#include <glm/gtc/type_ptr.hpp>

namespace kernels {
namespace flow = raysynapse::device::flow;

class HostFlow {
    static constexpr unsigned sweeps = 8;
    static constexpr float closed = -2, solid = -1000;
    using Cells = std::vector<glm::vec4>;
    using Pressure = std::vector<glm::vec2>;
    struct State {
        Cells velocity[2], field[2];
        Pressure pressure[2];
    };
    Host& host;
    Path output;
    flow::Params params{{9, 5, 7, .125f}, {0, 0, 0, .05f}, {.25f, 0, 0, 3}, {.5f, 1, 0, 0}};
    flow::Layout plan = flow::layout(params);
    std::array<unsigned, 4> kernels{};
    std::array<unsigned, 2> velocity{}, field{}, pressure{};
    const int nx = 9, ny = 5, nz = 7;

    [[nodiscard]] int at(int x, int y, int z) const { return x + nx * (y + ny * z); }
    template<class Run> void each(Run run) const {
        for (int z = 0; z < nz; ++z)
            for (int y = 0; y < ny; ++y)
                for (int x = 0; x < nx; ++x)
                    run(x, y, z, at(x, y, z));
    }
    [[nodiscard]] State start() const {
        State s;
        for (int i : {0, 1}) {
            s.velocity[i].assign(plan.cells, {});
            s.field[i].assign(plan.cells, {});
            s.pressure[i].assign(plan.cells, {});
        }
        each([&](int x, int y, int z, int i) {
            s.velocity[0][i] = {.25f + .1f * std::sin(y + 2.f * z), .2f * std::cos(1.f * x + z), .15f * std::sin(1.f * x - y), 0};
            if (x == 5 && y >= 1 && y <= 2 && z >= 2 && z <= 4)
                s.velocity[0][i] = {0, 0, 0, closed};
            const glm::vec3 d = glm::vec3(x, y, z) - glm::vec3(2, 2, 3);
            const float blob = std::exp(-.6f * glm::dot(d, d));
            s.field[0][i] = {blob, .5f * blob, float(y) / ny, x == 2 && y == 2 && z == 3 ? 1.f : 0.f};
        });
        return s;
    }

    // The step written again for the processor.
    [[nodiscard]] glm::vec4 sample(const Cells& data, glm::vec3 back, bool correct) const {
        const glm::vec3 n(nx, ny, nz), q = glm::clamp(back, glm::vec3(0), n - 1.f);
        const glm::ivec3 c = glm::min(glm::ivec3(q), glm::ivec3(nx, ny, nz) - 2);
        const glm::vec3 w = q - glm::vec3(c);
        glm::vec4 value(0), low(1e30f), high(-1e30f);
        for (int k = 0; k < 8; ++k) {
            const glm::ivec3 o(k & 1, k >> 1 & 1, k >> 2);
            const auto donor = data[at(c.x + o.x, c.y + o.y, c.z + o.z)];
            value += donor * (o.x ? w.x : 1 - w.x) * (o.y ? w.y : 1 - w.y) * (o.z ? w.z : 1 - w.z);
            low = glm::min(low, donor);
            high = glm::max(high, donor);
        }
        if (!correct)
            return value;
        const glm::ivec3 m = glm::clamp(glm::ivec3(q + .5f), glm::ivec3(1), glm::ivec3(nx, ny, nz) - 2);
        const int i = at(m.x, m.y, m.z), step[]{1, nx, nx * ny};
        auto curved = value;
        for (int a = 0; a < 3; ++a)
            curved -= .5f * w[a] * (1 - w[a]) * (data[i - step[a]] + data[i + step[a]] - 2.f * data[i]);
        curved = glm::clamp(curved, low, high);
        for (int a = 0; a < 4; ++a)
            value[a] = glm::mix(value[a], curved[a], 1 - .42f * glm::smoothstep(.11f, .46f, high[a] - low[a]));
        return value;
    }
    void compute(State& s, flow::Dispatch pass) const {
        const auto &vin = s.velocity[pass.field], &fin = s.field[pass.field];
        const auto& pin = s.pressure[pass.pressure];
        auto &vout = s.velocity[1 - pass.field], &fout = s.field[1 - pass.field];
        auto& pout = s.pressure[1 - pass.pressure];
        const int step[]{1, nx, nx * ny}, size[]{nx, ny, nz};
        each([&](int x, int y, int z, int i) {
            const int cell[]{x, y, z};
            switch (pass.pass) {
            case flow::Kernel::advect: {
                const auto back = glm::vec3(x, y, z) - glm::vec3(vin[i]) * (params.origin.w / params.grid.w);
                vout[i] = sample(vin, back, false);
                fout[i] = sample(fin, back, params.options.y != 0);
                break;
            }
            case flow::Kernel::divergence: {
                if (vin[i].w < -1.5f) {
                    pout[i] = {0, solid};
                    break;
                }
                float sum = 0;
                for (int a = 0; a < 3; ++a) {
                    const bool wall = cell[a] + 1 < size[a] && vin[i + step[a]].w < -1.5f;
                    sum += (wall ? 0 : vin[i][a]) - (cell[a] ? vin[i - step[a]][a] : params.boundary[a]);
                }
                pout[i] = {params.options.x > 0 ? params.options.x * pin[i].x : 0, sum};
                break;
            }
            case flow::Kernel::pressure: {
                const auto p = pin[i];
                pout[i] = p;
                if (p.y == solid)
                    break;
                float sum = 0;
                for (int a = 0; a < 3; ++a) {
                    const auto side = [&](int j) { return pin[j].y == solid ? p.x : pin[j].x; };
                    sum += cell[a] ? side(i - step[a]) : p.x;
                    sum += cell[a] + 1 < size[a] ? side(i + step[a]) : 0;
                }
                pout[i].x = (sum - p.y) / 6;
                break;
            }
            case flow::Kernel::project: {
                const auto p = pin[i];
                auto v = vin[i];
                for (int a = 0; a < 3; ++a) {
                    if (cell[a] + 1 >= size[a])
                        v[a] += p.x;
                    else
                        v[a] = pin[i + step[a]].y == solid ? 0 : v[a] + p.x - pin[i + step[a]].x;
                }
                if (const float limit = params.boundary.w; limit > 0) {
                    const float scale = std::min(1.f, limit / std::max(.001f, glm::length(glm::vec3(v))));
                    v = {glm::vec3(v) * scale, v.w};
                }
                vout[i] = p.y == solid ? glm::vec4(0) : v;
                fout[i] = fin[i];
                break;
            }
            }
        });
    }
    void upload(const State& s) {
        for (unsigned i : {0u, 1u}) {
            host.write(velocity[i], bytes(s.velocity[i]));
            host.write(field[i], bytes(s.field[i]));
            host.write(pressure[i], bytes(s.pressure[i]));
        }
    }
    void tick(unsigned count = sweeps) {
        flow::step(count, [&](flow::Dispatch pass) {
            const std::array bound{velocity[pass.field], field[pass.field], velocity[1 - pass.field], field[1 - pass.field],
                                   pressure[pass.pressure], pressure[1 - pass.pressure]};
            host.dispatch(kernels[unsigned(pass.pass)], bytes(params), bound, {plan.groups.x, plan.groups.y, plan.groups.z});
        });
    }
    // A view reads slot zero. Two views read the same tick.
    std::array<Cells, 2> finish() {
        host.read(velocity[0]);
        host.read(field[0]);
        host.submit();
        return {host.result<glm::vec4>(velocity[0]), host.result<glm::vec4>(field[0])};
    }
    void save(const char* name, const std::array<Cells, 2>& got) const {
        constexpr int scale = 16;
        Picture image{uint32_t(nx * nz * scale), uint32_t(2 * ny * scale)};
        const auto shade = [](float v) { return uint8_t(255 * glm::clamp(v, 0.f, 1.f)); };
        each([&](int x, int y, int z, int i) {
            const int left = (z * nx + x) * scale, top = (ny - 1 - y) * scale;
            const auto f = got[1][i], v = .5f + got[0][i];
            image.fill(left, top, left + scale, top + scale, {shade(f.x), shade(f.y), shade(f.w)});
            image.fill(left, top + ny * scale, left + scale, top + (ny + 1) * scale, {shade(v.x), shade(v.y), shade(v.z)});
        });
        image.save(output / name);
    }
    static float difference(const std::array<Cells, 2>& got, const State& want) {
        float worst = 0;
        for (size_t i = 0; i < got[0].size(); ++i)
            for (int a = 0; a < 4; ++a) {
                require(std::isfinite(got[0][i][a]) && std::isfinite(got[1][i][a]), "The flow is not finite");
                worst = std::max({worst, std::abs(got[0][i][a] - want.velocity[0][i][a]), std::abs(got[1][i][a] - want.field[0][i][a])});
            }
        return worst;
    }
    static bool same(const std::array<Cells, 2>& a, const std::array<Cells, 2>& b) {
        return !std::memcmp(a[0].data(), b[0].data(), a[0].size() * 16) && !std::memcmp(a[1].data(), b[1].data(), a[1].size() * 16);
    }

  public:
    HostFlow(Host& owner, const Path& folder) : host(owner), output(folder) {
        const std::vector<Slot> slots{{1, false, 1}, {2, false, 2}, {3, true, 3}, {4, true, 4}, {5, false, 5}, {6, true, 6}};
        const char* names[]{"flow-advect", "flow-divergence", "flow-pressure", "flow-project"};
        for (unsigned i = 0; i < 4; ++i)
            kernels[i] = host.program(names[i], slots);
        for (unsigned i : {0u, 1u}) {
            velocity[i] = host.buffer(plan.cells * 16, i ? L"Flow velocity one" : L"Flow velocity zero");
            field[i] = host.buffer(plan.cells * 16, i ? L"Flow field one" : L"Flow field zero");
            pressure[i] = host.buffer(plan.cells * 8, i ? L"Flow pressure one" : L"Flow pressure zero");
        }
    }
    void check() {
        constexpr float limit = 2e-5f;
        auto reference = start();
        const auto expect = [&] { flow::step(sweeps, [&](flow::Dispatch pass) { compute(reference, pass); }); };
        host.begin();
        upload(reference);
        tick();
        const auto first = finish();
        expect();
        const float one = difference(first, reference);
        require(one < limit, "The first tick differs from the reference by " + std::to_string(one));
        save("flow-on.png", first);

        // Each refusal comes before the first pass, so the submission holds nothing but the read of a view.
        host.begin();
        for (unsigned count : {0u, 7u, 66u})
            refused("a wrong number of sweeps", [&] { tick(count); });
        for (const glm::vec4 grid : {glm::vec4(2, 5, 7, .125f), glm::vec4(9.5f, 5, 7, .125f), glm::vec4(9, 5, 7, 0)}) {
            auto wrong = params;
            wrong.grid = grid;
            refused("a wrong grid", [&] { (void)flow::layout(wrong); });
        }
        const auto paused = finish();
        require(same(paused, first), "A paused step changed slot zero");
        save("flow-refused.png", paused);

        host.begin();
        tick();
        const auto second = finish();
        expect();
        const float two = difference(second, reference);
        require(two < limit && !same(second, first), "The next tick differs from the reference by " + std::to_string(two));
        save("flow-again.png", second);
        host.begin();
        const auto view = finish();
        require(same(view, second), "A second view of one tick differs");
        save("flow-second-view.png", view);

        host.begin();
        upload(start());
        tick();
        tick();
        const auto straight = finish();
        require(same(straight, second), "Two ticks without the pause differ");
        save("flow-straight.png", straight);
        std::printf("flow over %u cells: within %.1e and %.1e of the reference, a pause and a second view change nothing, 6 refusals\n",
                    plan.cells, one, two);
    }
};
} // namespace kernels
