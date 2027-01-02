#include <raysynapse/render/lod.hpp>
#include <array>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numbers>
#include <string_view>

namespace render = raysynapse::render;

// The example owns its shapes. Duplicate the last column and row so closed
// surfaces keep separate UVs at their seams.
render::Geometry surface(unsigned columns, unsigned rows, auto&& position) {
    std::vector<glm::vec3> points;
    std::vector<glm::vec2> uv;
    std::vector<std::uint32_t> indices;
    for (unsigned y = 0; y <= rows; ++y)
        for (unsigned x = 0; x <= columns; ++x) {
            points.push_back(position(x, y));
            uv.emplace_back(float(x) / float(columns), float(y) / float(rows));
        }
    for (unsigned y = 0; y < rows; ++y)
        for (unsigned x = 0; x < columns; ++x) {
            const auto a = y * (columns + 1) + x, b = a + 1, c = a + columns + 1, d = c + 1;
            indices.insert(indices.end(), {a, b, d, a, d, c});
        }
    return render::triangles(points, indices, uv);
}

render::Geometry dunes(unsigned cells) {
    return surface(cells, cells, [=](unsigned x, unsigned y) {
        const float u = 10 * float(x) / float(cells) - 5, v = 10 * float(y) / float(cells) - 5;
        return glm::vec3(u, .3f * std::sin(1.5f * u) * std::cos(1.1f * v), -v);
    });
}

render::Geometry ring(unsigned around, unsigned across) {
    constexpr float turn = 2 * std::numbers::pi_v<float>;
    return surface(around, across, [=](unsigned x, unsigned y) {
        // Wrap the index so both sides of a seam share exact positions.
        const float a = turn * float(x % around) / float(around),
                    b = turn * float(y % across) / float(across);
        const float reach = 1 + .4f * std::cos(b);
        return glm::vec3(reach * std::cos(a), .4f * std::sin(b), -reach * std::sin(a));
    });
}

render::Perspective lookAtOrigin(glm::vec3 eye) {
    return {eye, glm::normalize(-eye), 1.f, 16.f / 9, .1f, 1000.f};
}

const char* reason(render::LodStop stop) {
    switch (stop) {
    case render::LodStop::levels:
        return "all requested levels";
    case render::LodStop::minimum:
        return "triangle minimum";
    case render::LodStop::errorLimit:
        return "error limit";
    case render::LodStop::noProgress:
        return "borders, seams or topology";
    case render::LodStop::fragile:
        return "kept the last safe level";
    }
    return "unknown";
}

void print(std::string_view name, const render::LodChain& chain) {
    std::cout << name << ", stopped at " << reason(chain.stop) << '\n';
    for (std::size_t i = 0; i < chain.levels.size(); ++i)
        std::cout << "  level " << i << std::setw(8) << chain.levels[i].triangles << " triangles, error "
                  << chain.levels[i].error << '\n';
}

int main() try {
    // Many gentle steps for the ground, few large steps for the prop.
    auto ground = dunes(96);
    const auto half = static_cast<std::uint32_t>(ground.indices.size() / 2);
    const auto dense = render::generateLods(std::move(ground), std::array{half, half},
                                            {.levels = 5, .ratio = .6f, .maxError = .02f});
    const auto sparse =
        render::generateLods(ring(96, 48), {}, {.levels = 3, .ratio = .25f, .maxError = .08f});
    print("Dense dunes", dense);
    print("Sparse ring", sparse);

    try {
        (void)render::generateLods(ring(12, 8), {}, {.ratio = 2});
        return 1;
    } catch (const std::invalid_argument& e) {
        std::cout << "Rejected settings, " << e.what() << '\n';
    }

    render::MeshBuilder builder;
    const auto sand = builder.material({.name = "sand", .base = {.72f, .55f, .34f, 1}});
    const auto clay = builder.material({.name = "clay", .base = {.45f, .18f, .1f, 1}});
    const auto copper =
        builder.material({.name = "copper", .base = {.96f, .53f, .36f, 1}, .roughness = .3f, .metallic = 1});
    const auto groundShape = builder.geometry(dense.geometry, dense.sections);
    const auto ringShape = builder.geometry(sparse.geometry, sparse.sections);
    const auto groundNode = builder.mesh(groundShape, render::lodMaterials(dense, std::array{sand, clay}));
    std::vector<std::uint32_t> rings;
    for (float x : {-2.5f, 0.f, 2.5f})
        rings.push_back(builder
                            .mesh(ringShape, render::lodMaterials(sparse, copper),
                                  glm::translate(glm::mat4(1), glm::vec3(x, 1, 0)))
                            .index());

    const auto scene = builder.finish();
    render::LodSet lods(scene);
    lods.add(groundNode.index(), dense);
    for (auto node : rings)
        lods.add(node, sparse);

    // Each camera owns its renderer and selection history. The set is shared.
    struct Camera {
        std::string_view name;
        render::Perspective lens;
        render::Renderer<> renderer;
        render::LodView selection{render::LodSelection{.pixelError = 1, .hysteresis = .25f}};
    };
    Camera cameras[] = {{"Near", lookAtOrigin({0, 4, 9}), render::Renderer<>(scene)},
                        {"Far", lookAtOrigin({0, 80, 180}), render::Renderer<>(scene)}};
    for (auto& camera : cameras) {
        const auto& frame = camera.renderer.prepare({.camera = camera.lens, .width = 1280, .height = 720}, {},
                                                    render::LodPolicy(lods, camera.selection));
        const auto& stats = camera.selection.stats();
        std::cout << camera.name << " camera, " << frame.opaque.size() << " draws, " << stats.triangles
                  << " triangles, worst error " << stats.worstPixels << " px, levels";
        for (std::uint32_t g = 0; g < stats.groups; ++g)
            std::cout << ' ' << camera.selection.level(g);
        std::cout << '\n';
        if (stats.worstPixels > camera.selection.selection().pixelError)
            return 1;
    }
    if (cameras[0].selection.stats().triangles <= cameras[1].selection.stats().triangles) {
        std::cerr << "Expected the near camera to keep more triangles\n";
        return 1;
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
