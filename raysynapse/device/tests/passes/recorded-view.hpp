// SPDX-License-Identifier: MIT
#pragma once

#include "recorded-scene.hpp"
#include "recorded.hpp"
#include <algorithm>

// A view whose effects run on the stand-in card. The labels of the card have its passes and its effects in one order.
namespace raysynapse::gpu::test {

class RecordedView : public RecordedScene {
  public:
    using Gpu = Recorded;
    using Image = passes::scene::Image;
    std::vector<std::pair<Image, bool>> loans; // What effects have asked for, and whether they write there.
    passes::mixed::Inputs images;
    passes::mixed::Binding shade;
    std::vector<Image> absent; // This frame does not have them.
    bool atomics = false;      // The next effects write with atomics alone.

    RecordedView(const passes::scene::Shaders& shaders, passes::SceneDraws draws, Recorded& owner, const passes::mixed::View& of)
        : RecordedScene(shaders, draws), card(owner), camera(of) {}

    Recorder& open(const rhi::Opening& opening) {
        card.world->labels.emplace_back(opening.label);
        if (opening.place != rhi::Place::sun && opening.place != rhi::Place::layer && opening.place != rhi::Place::mirror)
            depth = opening.depth.after;
        return RecordedScene::open(opening);
    }
    [[nodiscard]] Gpu& gpu() const { return card; }
    [[nodiscard]] Gpu::Recorder recorder() {
        close();
        Gpu::Recorder made(card);
        made.done(); // The effects before it left everything at rest.
        made.disjoint = atomics;
        return made;
    }
    [[nodiscard]] Gpu::Scene scene() { return {card, camera.samples}; }
    [[nodiscard]] Gpu::Lent lent(Image image, bool written = false) {
        require(!written || image == Image::light || image == Image::air, "An effect writes into a picture of the camera");
        require(image != Image::depth || depth, "An effect reads a depth that no pass has kept");
        loans.emplace_back(image, written);
        return {std::ranges::contains(absent, image) ? Gpu::Source{} : source(image), written};
    }
    [[nodiscard]] static Gpu::Source source(Image image) {
        return {.id = -1 - int(image), .texel = image == Image::depth ? rhi::Texel::exact : rhi::Texel::filtered};
    }
    [[nodiscard]] const Gpu::Source& frame() const { return constants; }
    [[nodiscard]] unsigned slot() const { return camera.slot; }
    [[nodiscard]] unsigned samples() const { return camera.samples; }
    [[nodiscard]] passes::mixed::Inputs inputs() const { return images; }
    [[nodiscard]] passes::mixed::Binding binding() const { return shade; }

  private:
    Recorded& card;
    const passes::mixed::View& camera;
    const Gpu::Source constants{.id = -100};
    bool depth = false; // The last pass of the camera kept it.
};
static_assert(passes::scene::SceneView<RecordedView> && passes::scene::RunsEffects<RecordedView>);

// What a step has borrowed. It can ask in any order, as arguments of a call have none.
[[nodiscard]] inline bool lends(const RecordedView& view, const std::vector<std::pair<passes::scene::Image, bool>>& wanted) {
    return std::ranges::is_permutation(view.loans, wanted);
}

} // namespace raysynapse::gpu::test
