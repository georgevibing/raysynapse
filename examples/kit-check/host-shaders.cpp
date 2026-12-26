// SPDX-License-Identifier: MIT
// Some pairs of kit-check --behind and --kept in a small player of its own, for a Windows computer without a graphics
// card. host-shaders.mjs chooses the pairs and compares them by the rules of the whole check.
//   kit-check-host-shaders <new folder> [--debug] [--software] behind:<pair> kept:<pair> ...
#include "behind.hpp"
#include "kept.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {
namespace fs = std::filesystem;

// Draws both pictures of the named pairs and leaves what baked.mjs reads. Returns how many failed.
template <class Check>
int draw(const char* kind, const fs::path& shaders, const fs::path& out, const std::vector<std::string>& args, bool debug, bool software) {
    std::set<std::string> pairs, pictures;
    const std::string prefix = std::string(kind) + ':';
    for (const auto& arg : args)
        if (arg.starts_with(prefix))
            pairs.insert(arg.substr(prefix.size()));
    if (pairs.empty())
        return 0;
    Check check(shaders, debug);
    check.software = software, check.width = 640, check.height = 360;
    std::erase_if(check.equal, [&](const auto& pair) { return !pairs.contains(pair[0]); });
    if (check.equal.size() != pairs.size())
        throw std::runtime_error(std::string("Name pairs of kit-check --") + kind);
    for (const auto& pair : check.equal)
        pictures.insert(pair[0]), pictures.insert(pair[1]);
    std::erase_if(check.shots, [&](const auto& shot) { return !pictures.contains(shot.name); });
    fs::create_directories(out / kind);
    int failed = 0;
    for (std::size_t i = 0; i < check.shots.size(); ++i) {
        const auto& name = check.shots[i].name;
        const auto began = std::chrono::steady_clock::now();
        // One that fails does not hide what is wrong with the next.
        try {
            check.draw(i);
            check.pipeline->capture(out / kind / (name + ".png"));
            std::cout << prefix << name << ", " << std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - began).count() << " s" << std::endl;
        } catch (const std::exception& e) {
            ++failed;
            std::cerr << prefix << name << ": " << e.what() << std::endl;
            check.pipeline.reset(), check.current.reset();
        }
    }
    if (check.pipeline)
        std::cout << kind << ' ' << check.pipeline->adapter() << std::endl;
    std::ofstream(out / kind / (std::string(kind) + ".json")) << check.describe();
    return failed;
}
} // namespace

int main(int argc, char** argv) try {
    std::vector<std::string> args(argv + 1, argv + argc);
    const bool debug = std::erase(args, "--debug") > 0, software = std::erase(args, "--software") > 0;
    if (args.size() < 2)
        throw std::runtime_error("Usage: kit-check-host-shaders <new folder> [--debug] [--software] behind:<pair> kept:<pair> ...");
    const fs::path out(args[0]), shaders = fs::absolute(argv[0]).parent_path() / "shaders";
    if (!fs::create_directories(out))
        throw std::runtime_error("Choose a fresh folder");
    const int failed = draw<behindcheck::Check>("behind", shaders, out, args, debug, software) +
                       draw<keptcheck::Check>("kept", shaders, out, args, debug, software);
    return failed ? 1 : 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
