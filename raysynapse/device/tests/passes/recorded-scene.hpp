// SPDX-License-Identifier: MIT
#pragma once

#include "../../passes/page-steps.hpp"
#include "recorded-draws.hpp"
#include <array>
#include <optional>
#include <string>
#include <string_view>

// A view without a graphics card. It keeps what the steps open and draw, and refuses what an adapter could not record or
// what would show the wrong surface.
namespace raysynapse::gpu::test {

class RecordedScene {
  public:
    struct Programs {
        rhi::Look look;
        int shader; // As detail::LobeRoute numbers them.
    };
    using Recorder = RecordedDraws;
    struct Pass {
        rhi::Opening opening;
        bool on = false; // In the pass before it.
        std::vector<Recorder::Call> calls;
    };
    std::vector<Pass> passes;
    std::vector<std::pair<rhi::Look, int>> asked;  // For programs, in this order.
    std::vector<std::pair<rhi::Look, int>> absent; // There is no such program, or not yet.
    std::vector<std::pair<rhi::Look, unsigned>> waits; // Not yet for a run with this draw, as where its side still compiles.

    RecordedScene(const passes::scene::Shaders& shaders, passes::SceneDraws draws) : split(shaders), list(draws) {}
    RecordedScene(const passes::scene::Shaders&&, passes::SceneDraws) = delete;

    // The number of the program that a material gets. The side is a part of it.
    [[nodiscard]] static int program(rhi::Look look, int shader, bool both = false) {
        return 1 + 1000 * int(look) + 10 * (shader + 1) + both;
    }
    // `passes` has an entry for each opening. One that goes on has `on`.
    Recorder& open(const rhi::Opening& opening) {
        require(opening.label && *opening.label, "A pass without a name");
        require(opening.place == rhi::Place::layer || !opening.layer, "Only the shadow pages have layers");
        const bool on = recorder && rhi::goesOn(started, opening);
        if (on) {
            require((started.colour.after || !opening.colour.after) && (started.depth.after || !opening.depth.after),
                    "A later part of a pass keeps what its start drops");
            stop();
        } else {
            close();
            auto& [colour, depth] = dropped[images(opening.place)];
            require(!(opening.colour.before && colour) && !(opening.depth.before && depth), "A pass goes on with what no pass has kept");
            colour = !opening.colour.after, depth = !opening.depth.after;
            started = opening;
        }
        passes.push_back({opening, on, {}});
        return recorder.emplace(list.plan, list.gathered ? list.gathered->argumentBytes : 0);
    }
    void close() {
        if (recorder)
            stop();
    }
    Programs* programs(rhi::Look look, const passes::material::Program& shader, std::span<const unsigned> run) {
        require(!run.empty(), "A program for nothing");
        require(split.apart || shader.shader == -1, "A list that stays whole has no shader");
        asked.emplace_back(look, shader.shader);
        const bool late = std::ranges::any_of(run, [&](unsigned id) { return std::ranges::contains(waits, std::pair(look, id)); });
        return late || std::ranges::contains(absent, asked.back()) ? nullptr : &(found = {look, shader.shader});
    }
    void surface(Programs& programs, unsigned number, bool gathered, rhi::Surface<Recorder>& surface) const {
        require(recorder.has_value(), "A surface without an open place");
        require(!surface.program.id && !surface.table.id, "A surface that is not empty");
        const auto& material = split.scene.materials.at(number);
        const int own = split.lobes.program(material), shader = programs.look <= rhi::Look::cutDepth ? split.lobes.host(own) : own;
        require(!split.apart || programs.shader == shader, "The program of another shader");
        surface = {{program(programs.look, shader, material.doubleSided), shader + 2, gathered}, {int(number) + 1, shader + 2}};
    }
    [[nodiscard]] passes::SceneDraws draws() const { return list; }
    void done() const { require(!recorder, "A place stays open"); }

  protected:
    Recorder& current() {
        require(recorder.has_value(), "Nothing is open");
        return *recorder;
    }
    static void require(bool ok, const char* message) {
        if (!ok)
            throw std::logic_error(message);
    }

  private:
    void stop() {
        recorder->done();
        passes.back().calls = std::move(recorder->calls);
        recorder.reset();
    }
    // The places that share their images with the camera have one number.
    static std::size_t images(rhi::Place place) {
        using enum rhi::Place;
        return place == mirror ? 1 : place == sun ? 2 : place == layer ? 3 : 0;
    }
    const passes::scene::Shaders& split;
    passes::SceneDraws list;
    rhi::Opening started{};
    std::array<std::pair<bool, bool>, 4> dropped{}; // Colour and depth.
    std::optional<Recorder> recorder;
    Programs found{};
};
static_assert(passes::scene::SceneView<RecordedScene>);

// The layers of the shadow pages. It also refuses an order that loses a caster or keeps one that moves.
// `byLayer`: an adapter that ends each layer. `solid`: one that has rhi::Look::solidPage.
template<bool byLayer, bool solid = false>
class RecordedPages : public RecordedScene {
    enum class Holds { old, still, all }; // What a layer has: that of another frame, what stands still, and what moves too.
    std::vector<Holds> layers;
    bool drawing = false;
    std::optional<unsigned> begun;

  public:
    // C clears a layer and G goes on with it. S saves it and L loads it. P collects clusters and E ends a layer.
    std::string events;
    struct Holes {
        std::vector<bool> cut; // By object.
        bool operator()(unsigned id) const { return cut.at(id); }
    } cutouts;

    RecordedPages(const passes::scene::Shaders& shaders, passes::SceneDraws draws, std::size_t count) : RecordedScene(shaders, draws), layers(count) {}

    Recorder& open(const rhi::Opening& opening) {
        require(opening.place == rhi::Place::layer && !opening.colour.before && opening.depth.after, "Another place than a layer, or its depth is lost");
        auto& holds = at(opening.layer);
        require(opening.depth.before == (holds != Holds::old), holds == Holds::old ? "A layer goes on with the depth of another frame"
                                                                                   : "A layer loses what it has of this frame");
        require(holds != Holds::all, "What moves draws once");
        holds = opening.depth.before ? Holds::all : Holds::still;
        event(opening.depth.before ? 'G' : 'C', opening.layer);
        drawing = true;
        return RecordedScene::open(opening);
    }
    void close() {
        RecordedScene::close();
        drawing = false;
    }
    void copy(const passes::pages::Batch& some) {
        some.copies([&](unsigned layer, bool save) {
            auto& holds = at(layer);
            require(save ? holds != Holds::all : holds == Holds::old, save ? "A copy would keep what moves" : "A copy takes the place of new depth");
            holds = Holds::still;
            event(save ? 'S' : 'L', layer);
        });
    }
    void pick(unsigned turn) {
        require(!drawing && !begun, "Clusters are collected while a layer waits for them");
        event('P', turn);
    }
    void finish(unsigned layer)
        requires byLayer
    {
        at(layer);
        begun.reset();
        event('E', layer);
    }
    const Holes* holes(const passes::material::Program& shader, std::span<const unsigned>)
        requires solid
    {
        return shader.shader < 0 ? &cutouts : nullptr;
    }

  private:
    Holds& at(unsigned layer) {
        require(!drawing, "A layer is still open");
        require(!byLayer || begun.value_or(layer) == layer, "A layer begins before the last one has ended");
        if (byLayer)
            begun = layer;
        return layers.at(layer);
    }
    void event(char what, unsigned number) { events += what + std::to_string(number); }
};
static_assert(passes::scene::DrawsPages<RecordedPages<false>> && !passes::scene::EndsLayers<RecordedPages<false>> && !passes::scene::KnowsHoles<RecordedPages<false>>);
static_assert(passes::scene::EndsLayers<RecordedPages<true>> && passes::scene::KnowsHoles<RecordedPages<true, true>>);

} // namespace raysynapse::gpu::test
