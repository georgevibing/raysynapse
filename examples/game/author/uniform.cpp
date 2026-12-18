// SPDX-License-Identifier: MIT
// Optional Blender authoring bridge. Dump the exact bind mesh in Y-up metres.
#include "../props.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage uniform OUTPUT.txt\n";
        return 2;
    }
    namespace p = shift::props;
    p::Builder b;
    auto parts = p::uniform(p::finishes(b, b.texture(p::emblem())));
    for (unsigned i = 0; i < parts.size(); ++i)
        parts[i].bake(b).place(b, p::clerk::names[i]);
    const auto scene = b.finish();
    std::ofstream out(argv[1]);
    out << std::setprecision(9);
    for (auto v : scene.vertices)
        out << "v " << v.position.x << ' ' << v.position.y << ' ' << v.position.z << '\n';
    for (auto draw : scene.draws) {
        const auto color = scene.materials[draw.material].base;
        out << "g " << scene.nodes[draw.node].name << ' ' << draw.material << ' ' << color.x << ' ' << color.y
            << ' ' << color.z << '\n';
        for (auto i = draw.firstIndex; i < draw.firstIndex + draw.indexCount; i += 3)
            out << "f " << scene.indices[i] << ' ' << scene.indices[i + 1] << ' ' << scene.indices[i + 2]
                << '\n';
    }
    if (!out.flush()) {
        std::cerr << "Cannot write " << argv[1] << '\n';
        return 1;
    }
    std::cout << scene.indices.size() / 3 << " triangles on " << parts.size() << " joints\n";
}
