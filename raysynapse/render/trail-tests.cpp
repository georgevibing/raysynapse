#include "trail.hpp"

#include <limits>
#include <stdexcept>

namespace fx = raysynapse::render::fx;

void check(bool good) {
    if (!good)
        throw std::runtime_error("trail check failed");
}
void reject(auto f) {
    try {
        f();
    } catch (const std::invalid_argument &) {
        return;
    }
    check(false);
}

int main() {
    fx::Geometry mesh;
    fx::Trail path(4);
    fx::TrailView view{.eye = {0, 0, 1},
                       .seconds = 3,
                       .lifetime = 4,
                       .repeatMetres = 2,
                       .tailScale = 0,
                       .tailOpacity = 0,
                       .node = 5,
                       .material = 2};
    path.build(view, mesh);
    check(mesh.empty());
    path.push({{0, 0, 0}, 0});
    path.push({{1, 0, 0}, 1});
    path.push({{1, 0, 0}, 1});
    path.build(view, mesh);
    check(path.size() == 2 && mesh.vertices.size() == 4 && mesh.indices.size() == 6);
    check(mesh.vertices[0].color.a == .25f && mesh.vertices[2].uv.x == .5f);
    check(mesh.minimum.y == -.25f && mesh.maximum.y == .25f && mesh.material == 2 && mesh.node == 5);
    check(mesh.vertices[0].normal.z == 1 && mesh.vertices[1].position.y == .125f);
    path.push({.position = {2, 0, 0}, .seconds = 2, .cut = true});
    path.push({.position = {2, 0, 0}, .seconds = 2});
    path.push({{2, 0, 1}, 3});
    path.build(view, mesh);
    check(mesh.indices.size() == 12 && mesh.indices[6] == 4 && mesh.vertices[4].uv.x == 0);
    path.push({{2, 0, 0}, 3});
    path.build(view, mesh);
    check(path.size() == 4 && mesh.vertices.size() == 6);
    view.eye = {2, 0, 1};
    path.build(view, mesh);
    for (const auto &v : mesh.vertices)
        check(std::abs(glm::length(v.normal) - 1) < 1e-5f && std::isfinite(v.position.x));
    view.seconds = 7;
    path.build(view, mesh);
    check(mesh.empty());
    reject([&] { path.push({{3, 0, 0}, 2}); });
    reject([&] { path.push({{3, 0, 0}, 4, -1}); });
    reject([&] { path.push({{std::numeric_limits<float>::quiet_NaN(), 0, 0}, 4}); });
    reject([&] { path.build({.seconds = 2}, mesh); });
    reject([] { fx::Trail invalid(1); });
    fx::Trail tiny(4);
    tiny.push({{0, 0, 0}, 0});
    tiny.push({{1.1e-7f, 0, 0}, 1});
    tiny.push({{5.e-8f, 0, 0}, 2});
    tiny.push({{0, 0, 0}, 3});
    tiny.build({.seconds = 3, .lifetime = 4}, mesh);
    for (const auto &v : mesh.vertices)
        check(std::isfinite(v.normal.x));
    path.clear();
    for (int i = 0; i < 2048; ++i)
        path.push({{float(i), 0, 0}, i / 60.});
    path.build({.seconds = 2048 / 60., .repeatMetres = 3}, mesh);
    check(std::abs(mesh.vertices.front().uv.x - 1.f / 3.f) < 1e-4f);
    check(mesh.indices.size() == 18 && mesh.maximum.x == 2047);
}
