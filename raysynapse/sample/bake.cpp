// Offline reference lights. The only required input is a choice of radiance function.
#include <raysynapse/materials/environment.hpp>
#include <raysynapse/render/atmosphere.hpp>
#include <filesystem>
#include <fstream>
#include <iostream>

int main(int argc, char** argv) try {
    if (argc != 3 || std::filesystem::exists(argv[2]))
        throw std::invalid_argument("raysynapse-bake white|strip|clear|hazy NEW_FILE");
    const std::string kind(argv[1]);
    if (kind == "clear" || kind == "hazy") {
        raysynapse::render::atmosphere::Profile profile{};
        if (kind == "hazy")
            profile.aerosolExtinction *= 2;
        const auto data = raysynapse::render::atmosphere::bake(profile);
        const auto size = data.rgba16f.size() * sizeof(uint16_t);
        std::ofstream out(argv[2], std::ios::binary);
        if (!out.write(reinterpret_cast<const char*>(data.rgba16f.data()), size).flush())
            throw std::runtime_error("Cannot write atmosphere");
        std::cout << kind << " " << size << " bytes\n";
        return 0;
    }
    if (kind != "white" && kind != "strip")
        throw std::invalid_argument("Unknown radiance function");
    const unsigned w = kind == "white" ? 1 : 1024, h = kind == "white" ? 1 : 512;
    std::vector<glm::vec3> source(w * h, glm::vec3(1));
    if (w > 1)
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x) {
                const double u = (x + .5) / w, v = (y + .5) / h;
                const auto radiance = u > .60 && u < .73 && v > .34 && v < .38 ? glm::vec3(32, 27, 21)
                                      : u > .79 && u < .81 && v > .25 && v < .64
                                          ? glm::vec3(12, 16, 22)
                                          : glm::vec3(.07f, .08f, .11f);
                source[y * w + x] = radiance;
            }
    using namespace raysynapse::materials;
    const auto bytes = encodeEnvironment(bakeEnvironment(w, h, source, 128, 512));
    std::ofstream out(argv[2], std::ios::binary);
    if (!out.write(reinterpret_cast<const char*>(bytes.data()), bytes.size()).flush())
        throw std::runtime_error("Cannot write atlas");
    std::cout << kind << " " << bytes.size() << " bytes\n";
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
