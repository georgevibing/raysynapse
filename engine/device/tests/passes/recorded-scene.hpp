// SPDX-License-Identifier: MIT
#pragma once

#include "../../passes/scene-view.hpp"
#include "recorded-draws.hpp"
#include <optional>
#include <string_view>

// A view without a graphics card. It keeps what the steps open and draw, and refuses what an adapter could not record or
// what would show the wrong surface.
namespace engine::gpu::test {

class RecordedScene {
  public:
    struct Programs {
        rhi::Look look;
        int shader; // As detail::LobeRoute numbers them.
    };
    using Recorder = RecordedDraws;
    struct Pass {
        rhi::Opening opening;
        std::vector<Recorder::Call> calls;
    };
    std::vector<Pass> passes;
    std::vector<std::pair<rhi::Look, int>> asked;  // For programs, in this order.
    std::vector<std::pair<rhi::Look, int>> absent; // There is no such program, or not yet.

    RecordedScene(const passes::scene::Shaders& shaders, passes::SceneDraws draws) : split(shaders), list(draws) {}
    RecordedScene(const passes::scene::Shaders&&, passes::SceneDraws) = delete;

    // The number of the program that a material gets. The side is a part of it.
    [[nodiscard]] static int program(rhi::Look look, int shader, bool both = false) {
        return 1 + 1000 * int(look) + 10 * (shader + 1) + both;
    }
    Recorder& open(const rhi::Opening& opening) {
        require(!recorder, "A place opens while another one is open");
        require(opening.label && *opening.label, "A pass without a name");
        require(opening.place == rhi::Place::layer || !opening.layer, "Only the shadow pages have layers");
        passes.push_back({opening, {}});
        return recorder.emplace();
    }
    void close() {
        require(recorder.has_value(), "No place is open");
        recorder->done();
        passes.back().calls = std::move(recorder->calls);
        recorder.reset();
    }
    const Programs* programs(rhi::Look look, const passes::material::Program& shader, std::span<const unsigned> run) {
        require(!run.empty(), "A program for nothing");
        require(split.apart || shader.shader == -1, "A list that stays whole has no shader");
        asked.emplace_back(look, shader.shader);
        return std::ranges::contains(absent, asked.back()) ? nullptr : &(found = {look, shader.shader});
    }
    void surface(const Programs& programs, unsigned number, bool gathered, rhi::Surface<Recorder>& surface) const {
        require(recorder.has_value(), "A surface without an open place");
        require(!surface.program.id && !surface.table.id, "A surface that is not empty");
        const auto& material = split.scene.materials.at(number);
        const int shader = split.lobes.program(material);
        require(!split.apart || programs.shader == shader, "The program of another shader");
        surface = {{program(programs.look, shader, material.doubleSided), shader + 2, gathered}, {int(number) + 1, shader + 2}};
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }
    void done() const { require(!recorder, "A place stays open"); }

  private:
    static void require(bool ok, const char* message) {
        if (!ok)
            throw std::logic_error(message);
    }
    const passes::scene::Shaders& split;
    passes::SceneDraws list;
    std::optional<Recorder> recorder;
    Programs found{};
};
static_assert(passes::scene::SceneView<RecordedScene>);

} // namespace engine::gpu::test
