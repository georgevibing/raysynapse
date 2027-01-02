// SPDX-License-Identifier: MIT
#include "../../d3d12/scene-traits.hpp"
#include "../../passes/scene-programs.hpp"
#include "../../transport.hpp"
#include "../../vulkan/scene-traits.hpp"
#include "../../webgpu/scene-traits.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace raysynapse::gpu;
namespace pr = passes::programs;
using pr::Look;

void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}

// A pipeline with two host shaders: "paint" can draw its depth first, and "glow" moves its vertices and keeps lobes.
struct Fixture {
    Quality quality;
    pr::Traits traits{.shorter = true, .litVertices = true, .layerVertices = true, .matches = true};
    bool depth = true, thin = false, clusters = false, marks = false;
    std::set<std::string> files{"material-paint-cut-depth-ps", "material-glow-scene-vs", "material-glow-lobes-scene-ps", "surface-ps",
                                "material-paint-surface-ps"};

    Fixture() {
        quality.photometric = true;
        quality.shadowPages = 1024;
        quality.screenReflections = true;
        quality.shaders = {"paint", "glow"};
    }
    [[nodiscard]] std::vector<pr::Program> list() const {
        const pr::Settings settings{.quality = quality, .traits = traits, .depth = depth, .thin = thin, .clusters = clusters, .marks = marks};
        return pr::list(settings, [&](const std::string& name) { return files.contains(name); });
    }
};
const pr::Program* find(const std::vector<pr::Program>& all, Look look, pr::Surface s = {}, pr::Version v = {}) {
    const pr::Program* found = nullptr;
    for (const auto& one : all)
        if (one.look == look && one.surface == s && one.version == v) {
            require(!found, "One look of a surface has two programs");
            found = &one;
        }
    return found;
}

void namesFollowTheSettings() {
    Fixture f;
    const std::string pass = detail::pageProgram(f.quality);
    f.files.insert("bare-physical-" + pass + "-ps");
    auto all = f.list();
    require(find(all, Look::whole)->pixel == "physical-" + pass + "-ps", "The stock camera has another name");
    require(find(all, Look::whole)->vertex == "physical-scene-vs", "The stock camera reads another vertex program");
    require(find(all, Look::whole, {}, {.bare = true})->pixel == "bare-physical-" + pass + "-ps", "The shorter camera has another name");
    require(find(all, Look::depth)->pixel.empty() && find(all, Look::cutDepth)->pixel == "cut-depth-ps", "Depth alone needs no colour");
    require(find(all, Look::whole, {0}, {.plain = true})->pixel == "plain-material-paint-" + pass + "-ps", "The plain host program has another name");
    require(find(all, Look::page, {1})->vertex == "material-glow-page-vs" && find(all, Look::page, {0})->vertex == "page-vs",
            "Only a shader that moves vertices has vertex programs of its own");

    f.quality.weather = f.quality.ambientOcclusion = true;
    f.quality.bakedLight = true;
    all = f.list();
    require(find(all, Look::whole)->pixel == "weather-baked-physical-occlusion-" + pass + "-ps", "The parts of a name stand in another order");
    require(find(all, Look::whole, {1})->vertex == "baked-material-glow-scene-vs", "Baked light comes before the host in a vertex program");
    require(!find(all, Look::whole, {0}, {.plain = true}), "A program that knows baked light is not plain");
    require(find(all, Look::whole)->state.baked && !find(all, Look::page)->state.baked, "Only a camera reads the baked light");

    f.traits.litVertices = false;
    require(find(f.list(), Look::whole)->vertex == "baked-scene-vs", "Without the trait there is one vertex program for all light");
}

void depthDecidesWhatIsWritten() {
    Fixture f;
    f.quality.reversedDepth = true;
    const auto all = f.list();
    for (const auto& one : all) {
        const bool after = one.look == Look::behind || one.look == Look::recordBehind;
        if (after || pr::Names::blends(one.look))
            require(!one.state.writesDepth, "A draw behind its depth, or a blended one, leaves the depth alone");
        else if (one.look != Look::layers && one.look != Look::cutLayers)
            require(one.state.writesDepth, "A solid draw writes its depth");
    }
    require(find(all, Look::behind)->state.test == pr::Test::nearer, "The stock camera takes the same depth or a nearer one");
    require(find(all, Look::behind, {0})->state.test == pr::Test::same, "A host shader draws where the depth is its own");
    f.depth = false;
    require(!find(f.list(), Look::depth) && !find(f.list(), Look::cutDepth) && !find(f.list(), Look::behind), "Nothing is drawn first where depth cannot be");
    require(!find(all, Look::sun)->state.reversed && find(all, Look::page)->state.reversed, "The map of the sun is never reversed, and a page always is");
    require(!find(all, Look::behind, {1}), "A shader without a depth of its own has nothing behind it");
    require(find(all, Look::recordBehind, {0}) && !find(all, Look::record, {1}), "A record exists where its file does");
}

void depthCanGoFirstInsideTheCamera() {
    Fixture f;
    f.traits = {.packs = true, .solidPages = true, .inside = true, .cutsOnce = true, .wholeAir = true};
    f.files = {"material-paint-solid.txt", "material-terrain_layers-solid.txt", "material-glow-scene-vs"};
    f.quality.shaders.emplace_back(terrainLayersShader);
    f.quality.weather = true;
    auto all = f.list();
    require(find(all, Look::whole)->pixel == "physical-" + std::string(detail::pageProgram(f.quality)) + "-ps", "One program knows every kind of air");
    for (const auto look : {Look::depth, Look::cutDepth})
        require(find(all, look)->state.targets == 2 && find(all, look)->state.colours[0].writes == pr::Channels::none &&
                    find(all, look)->state.colours[1].writes == pr::Channels::none,
                "A depth inside the camera pass names its colours and leaves them alone");
    require(find(all, Look::depth, {0}) && !find(all, Look::cutDepth, {0}) && find(all, Look::behind, {0}), "A host shader that never discards needs no depth of its own");
    require(!find(all, Look::depth, {1}), "A host shader without a note can discard");
    require(!find(all, Look::depth, {2}) && !find(all, Look::behind, {2}), "Layered ground draws once");
    f.quality.photometric = f.quality.lobes = true;
    for (const bool lobed : {false, true}) {
        f.traits.lobedEmitters = lobed;
        all = f.list();
        require(find(all, Look::emitter, {0}) && find(all, Look::emitter, {0})->pixel == find(all, Look::blended, {0})->pixel, "A lamp loses the light that its shader gives it");
        require(bool(find(all, Look::emitter, {-1, pr::Lobes::separate})) == lobed, "Lobes add nothing to a lamp");
    }
    f.traits.lobedEmitters = f.quality.lobes = false;
    f.quality.sceneSamples = 4;
    require(find(f.list(), Look::depth) && !find(f.list(), Look::cutDepth), "With samples a cut-out draws once");
    f.depth = false;
    require(!find(f.list(), Look::depth, {0}) && !find(f.list(), Look::behind, {0}), "The note alone does not bring a depth");
    f.quality.shadowPages = 0;
    require(find(f.list(), Look::solidPage), "What keeps rain away is drawn like a page");
}

void blendedDrawsShareTheSamples() {
    Fixture f;
    f.quality.sceneSamples = 4;
    f.quality.separateCoverage = true;
    auto all = f.list();
    const auto &one = find(all, Look::blended)->state, &other = find(all, Look::coverage)->state;
    require((one.mask & other.mask) == 0 && (one.mask | other.mask) == 0xf, "Two programs share all samples and none twice");
    require(!find(all, Look::emitter), "An emitter has no program beside separate coverage");
    require(find(all, Look::blended, {0})->state.mask == ~0u, "A host shader blends on every sample");

    f.quality.separateCoverage = false;
    f.quality.sceneSamples = 1;
    f.quality.upscale = Upscale{UpscaleMode::quality};
    all = f.list();
    const auto& scaled = *find(all, Look::blended, {}, {.scaled = true});
    require(scaled.pixel.starts_with("upscale-camera-blend-") && scaled.state.targets == 3 && scaled.state.colours[2].blend == pr::Blend::most,
            "An upscaler gets the masks of blended surfaces");
    require(scaled.state.colours[1].writes == pr::Channels::none, "A blended surface leaves the motion behind it");
    require(find(all, Look::whole, {}, {.scaled = true})->state == find(all, Look::whole)->state, "A solid surface keeps its state for an upscaler");
    require(!find(all, Look::page, {}, {.scaled = true}), "A shadow does not know the upscaler");
}

void optionsAddPrograms() {
    Fixture f;
    const auto before = f.list().size();
    require(!find(f.list(), Look::thin) && !find(f.list(), Look::marks), "What nobody asked for costs a program");
    f.thin = f.marks = true;
    f.quality.outlineSamples = 4;
    auto all = f.list();
    require(all.size() == before + 1 + 3, "Thin parts need one program, and shapes one for each kind of surface");
    require(find(all, Look::thin)->state.widths && find(all, Look::marks)->state.marks && find(all, Look::marks)->state.samples == 4,
            "The states of thin parts or of shapes are others");

    f.thin = f.marks = false;
    f.clusters = true;
    all = f.list();
    for (const auto& one : all)
        if (one.version.corners != pr::Corners::list) {
            require(!pr::Names::blends(one.look), "Blended surfaces have no clusters");
            require(!one.state.numbers && !one.state.baked, "A program that finds its corners itself reads no vertex stream");
            auto plain = one.version;
            plain.corners = pr::Corners::list;
            require(find(all, one.look, one.surface, plain), "Clusters stand for a program that exists");
        }
    require(find(all, Look::page, {}, {.corners = pr::Corners::clusters}) && !find(all, Look::page, {}, {.corners = pr::Corners::clusterLayer}),
            "A shadow of clusters has no colours");
    require(!find(all, Look::whole, {1}, {.corners = pr::Corners::clusters}), "A shader that moves vertices needs its own program for clusters");

    // A folder that lacks one of them gives none, and the pipeline asks for no file that is not there.
    for (const bool layers : {true, false})
        for (const bool baked : {false, true}) {
            f.traits.layerVertices = layers, f.quality.bakedLight = baked;
            const std::string camera = baked ? "baked-material-glow-" : "material-glow-";
            std::vector<std::string> needed{camera + "cluster-scene-vs", "material-glow-cluster-page-vs"};
            if (layers)
                needed.push_back(camera + "cluster-layer-vs");
            const auto others = f.files;
            f.files.insert(needed.begin(), needed.end());
            const auto moved = [&] {
                std::set<std::string> asked;
                for (const auto& one : f.list())
                    if (one.surface.shader == 1 && one.version.corners != pr::Corners::list)
                        asked.insert(one.vertex);
                return asked;
            };
            require(moved() == std::set<std::string>(needed.begin(), needed.end()), "A shader that moves clusters asks for other programs than it needs");
            for (const auto& name : needed) {
                f.files.erase(name);
                require(moved().empty(), "A shader moves clusters without one of its programs");
                require(find(f.list(), Look::whole, {1}) && find(f.list(), Look::page, {1}), "It no longer draws from its triangles");
                f.files.insert(name);
            }
            f.files = others;
        }
    f.traits.layerVertices = true, f.quality.bakedLight = false;

    f.clusters = false;
    f.quality.lobes = true;
    all = f.list();
    require(find(all, Look::whole, {-1, pr::Lobes::separate}) && find(all, Look::whole, {1, pr::Lobes::separate}) && !find(all, Look::whole, {0, pr::Lobes::separate}),
            "Only a shader staged for lobes keeps them");
    require(!find(all, Look::whole, {-1, pr::Lobes::packed}), "Packed maps need the trait");
    f.traits.packs = true;
    require(find(f.list(), Look::whole, {-1, pr::Lobes::packed}), "The trait brings the programs for packed maps");
    f.traits.shorter = false;
    all = f.list();
    for (const auto& one : all)
        require(!one.version.bare && !one.version.plain && one.look != Look::record, "Without the trait there are no shorter programs");
}

void aTableFindsWhatWasMade() {
    struct Made {
        std::vector<const pr::Program*> forms;
    };
    Fixture f;
    f.clusters = true;
    f.traits.points = pr::Points::file;
    for (const char* first : {"bare-", "points-"})
        f.files.insert(first + std::string("physical-") + detail::pageProgram(f.quality) + "-ps");
    const auto all = f.list();
    pr::Table<Made> made(f.quality.shaders.size());
    for (const auto& one : all)
        made.at(one).forms.push_back(&one);
    const auto table = std::move(made);
    for (const auto& one : all) {
        const auto* const place = table.find(one.look, one.surface, one.version);
        require(place && std::ranges::contains(place->forms, &one), "A program is not where its look, surface and version say");
        for (const auto* form : place->forms)
            require(form->look == one.look && form->surface == one.surface && form->version.points == one.version.points &&
                        form->version.bare == one.version.bare && form->version.plain == one.version.plain,
                    "Two programs share a place");
    }
    require(table.find(Look::whole)->forms.size() == 3, "The clusters stand beside the program they are for");
    require(!table.find(Look::thin) && !table.find(Look::whole, {7}) && !table.find(Look::whole, {1}, {.bare = true, .plain = true}), "A place without a program is empty");
    require(table.find(Look::behind, {}, {.points = true, .bare = true}), "The program for light points is missing");
    const pr::Version brief{.bare = true, .plain = true};
    require(table.pick(Look::whole, {}, brief) == table.find(Look::whole, {}, {.bare = true}), "Stock surfaces have no plain program, and lose the bare one with it");
    // Whatever a view asks for, no other program has more of it.
    const auto version = [](unsigned bits) { return pr::Version{.points = bool(bits & 1), .bare = bool(bits & 2), .plain = bool(bits & 4)}; };
    unsigned chosen = 0;
    for (std::size_t n = 0; n < rhi::looks.size(); ++n)
        for (int shader = -1; shader < int(f.quality.shaders.size()); ++shader)
            for (unsigned asked = 0; asked < 8; ++asked) {
                const auto look = Look(n);
                const auto* const one = table.pick(look, {shader}, version(asked));
                int kept = -1; // The most that any program for it has.
                bool allowed = !one;
                for (unsigned some = 0; some < 8; ++some)
                    if (const auto* const other = table.find(look, {shader}, version(some)); other && (some & asked) == some) {
                        kept = std::max(kept, std::popcount(some));
                        allowed |= other == one;
                    }
                const auto held = one ? one->forms[0]->version : pr::Version{};
                require(allowed && kept == (one ? held.points + held.bare + held.plain : -1), "A longer program draws than the view needs");
                chosen += one != nullptr;
            }
    require(chosen > 100, "There is hardly anything to choose from");
    require(table.pick(Look::whole, {}, {.points = true, .bare = true}) == table.find(Look::whole, {}, {.bare = true}), "The shorter program draws without points");
    require(table.pick(Look::whole, {0}, brief) == table.find(Look::whole, {0}, {.plain = true}), "The plain program of a host draws");
    require(pr::Surface::of({.shader = 3, .host = 0, .lobed = true}) == pr::Surface{0, pr::Lobes::separate} &&
                pr::Surface::of({.shader = 1, .host = 1, .lobed = false}) == pr::Surface{1},
            "A run belongs to another surface");
}

// The traits of an adapter whose commands say whether depth is written, and that makes programs out of parts.
void anAdapterHasItsOwnPrograms() {
    Fixture f;
    f.quality.diffuseGrid = true;
    f.traits = {.points = pr::Points::parts, .setsDepth = true, .holes = true, .lobedEmitters = true};
    auto all = f.list();
    const auto &whole = *find(all, Look::whole), &front = *find(all, Look::whole, {}, {.points = true});
    require(front.pixel == whole.pixel && front.state == whole.state, "Without the search for probes it is the same file and state");
    require(front.parts == (whole.parts & ~unsigned(detail::PART_PROBES)) && front.parts != whole.parts, "Light points leave out the search for probes");
    require(find(all, Look::whole, {0}, {.points = true}), "A host shader stands on light points too");
    require(find(all, Look::page)->parts == 0 && find(all, Look::sun)->parts == 0, "A shadow has no parts of a camera");
    require(!find(all, Look::behind) && !find(all, Look::behind, {0}), "Nothing has a program for draws behind their own depth");
    require(find(all, Look::depth)->pixel.empty() && find(all, Look::depth, {0})->pixel == "material-paint-cut-depth-ps", "The depth of a host shader that discards keeps its holes");
    f.files.insert("material-paint-solid.txt");
    require(find(f.list(), Look::depth, {0})->pixel.empty() && find(f.list(), Look::cutDepth, {0}), "One that never discards needs no pixel program for a solid surface");
    f.files.erase("material-paint-solid.txt");
    require(find(all, Look::emitter, {0}) && find(all, Look::emitter, {0})->state.colours[1].blend == pr::Blend::forget, "An emitter of a host drops the motion behind it");
    require(!find(all, Look::whole)->state.each, "Only what cuts out samples shades each of them");

    f.clusters = true;
    require(find(f.list(), Look::whole, {}, {.corners = pr::Corners::clusterLayer})->parts & detail::PART_CLUSTERS, "The colours of clusters are a part of their own");
    f.clusters = false;

    f.quality.sceneSamples = 4;
    f.quality.sampleCutouts = f.quality.separateCoverage = f.traits.splitBlend = f.quality.layerInspection = true;
    all = f.list();
    require(find(all, Look::cutSamples)->state.each, "What cuts out samples shades each of them");
    require(find(all, Look::depth) && !find(all, Look::cutDepth), "What cuts out samples writes its depth as it draws");
    for (const auto look : {Look::blended, Look::coverage, Look::emitter})
        require(find(all, look)->state.targets == 1, "Where all targets blend alike a blended surface draws one at a time");
    require(find(all, Look::emitter)->state.colours[0].blend == pr::Blend::forget, "And the motion comes last");
    const auto alike = [&] {
        const auto all = f.list();
        const auto& layers = find(all, Look::layers)->state;
        return layers.targets == 2 && layers.colours[0] == layers.colours[1];
    };
    require(alike(), "Both targets of a layer blend alike there");
    f.traits.splitBlend = false;
    require(!alike(), "Elsewhere a layer leaves the motion alone");

    f.quality.sceneSamples = 1;
    f.quality.sampleCutouts = f.quality.separateCoverage = f.quality.layerInspection = false;
    f.quality.upscale = Upscale{UpscaleMode::quality};
    f.thin = true;
    all = f.list();
    constexpr pr::Version scaled{.scaled = true};
    for (const auto surface : {pr::Surface{}, pr::Surface{0}})
        require(find(all, Look::emitter, surface, scaled)->state.colours[1].writes == pr::Channels::none && find(all, Look::emitter, surface)->state.colours[1].writes == pr::Channels::all,
                "An upscaler keeps the motion behind an emitter, and no other picture does");
    require(find(all, Look::thin) && !find(all, Look::thin, {}, scaled), "Thin parts have no program for an upscaler without the trait");
    f.traits.thinScaled = true;
    require(find(f.list(), Look::thin, {}, scaled), "The trait brings it");
}

// What the build stages for each API, with two host shaders. "paint" never discards, and "bent" discards, moves its vertices and
// keeps lobes. Only Direct3D 12 has shorter programs as files.
struct Api {
    const char* name;
    pr::Traits traits;
    std::set<std::string> files;
};
const std::vector<Api>& apis() {
    static const std::set<std::string> noted{"material-paint-solid.txt", "material-bent-scene-vs", "material-bent-lobes-scene-ps"};
    static const std::vector<Api> all{
        {"Direct3D 12", d3d12::sceneTraits,
         {"material-paint-cut-depth-ps", "material-bent-scene-vs", "material-bent-lobes-scene-ps", "surface-ps", "material-paint-surface-ps",
          "material-bent-surface-ps", "bare-physical-center-pages-ps", "bare-grid-physical-center-pages-ps"}},
        {"Vulkan", vk::sceneTraits(true), [] { auto files = noted; files.insert({"material-paint-cut-depth-ps", "material-bent-cut-depth-ps"}); return files; }()},
        {"A browser", raysynapse::webgpu::sceneTraits, noted}};
    return all;
}
// Nothing draws from clusters without all of their programs, and a reason says what to stage. A name too many would switch them
// off in every game, and one too few ends in a program that cannot be loaded. tools/staging.test.mjs compares the same names
// with what the build stages.
void clustersNeedEachOfTheirPrograms() {
    for (const auto& api : apis())
        for (const bool baked : {false, true}) {
            const Quality quality{.photometric = true, .shadowPages = 4, .bakedLight = baked};
            const pr::Settings settings{.quality = quality, .traits = api.traits, .depth = true, .clusters = true};
            const auto names = pr::clusterFiles(settings);
            std::set<std::string> files(names.begin(), names.end()), drawn;
            require(files.size() == names.size(), "A program of the clusters is named twice");
            // What draws them is what the list of the scene asks for.
            for (const auto& one : pr::list(settings, [](const std::string&) { return false; }))
                if (one.version.corners != pr::Corners::list)
                    drawn.insert(one.vertex);
            std::set<std::string> others{"cluster-again", "cluster-retry", "cluster-later", "cluster-step", "cluster-records", "cluster-plan", "cluster-groups",
                                         "cluster-bins", "cluster-indices", "cluster-draws", "depth-pyramid", "depth-pyramid4", "depth-pyramid-reduce"};
            const std::string camera = baked ? "baked-" : "";
            std::set<std::string> vertex{"cluster-page-vs", camera + "cluster-scene-vs"};
            if (api.traits.layerVertices)
                vertex.insert(camera + "cluster-layer-vs");
            require(drawn == vertex, "The list of the scene draws clusters with other programs");
            others.insert(vertex.begin(), vertex.end());
            require(files == others, "The clusters need other programs than they ask for");
            const auto missing = [&] { return pr::missingClusterFile(settings, [&](const std::string& name) { return files.contains(name); }); };
            require(!missing(), "Clusters draw when all of their programs are there");
            for (const auto& name : names) {
                files.erase(name);
                const auto* const reason = missing();
                const std::string call = name.starts_with("baked-") ? "Call raysynapse_stage_baked_light" : "Call raysynapse_stage_virtual_geometry";
                if (!reason || !std::string(reason).contains(call))
                    throw std::runtime_error(std::string(api.name) + " does not say what stages " + name);
                files.insert(name);
            }
        }
}
// The same for the objects behind others. Every API tests them with the same programs.
void hiddenObjectsNeedEachOfTheirPrograms() {
    const auto names = pr::cullingFiles();
    std::set<std::string> files(names.begin(), names.end());
    require(files == std::set<std::string>{"hidden-test", "hidden-starts", "hidden-draws", "depth-pyramid", "depth-pyramid4", "depth-pyramid-reduce"} &&
                files.size() == names.size(),
            "The hidden objects need other programs than they ask for");
    const auto missing = [&] { return pr::missingCullingFile([&](const std::string& name) { return files.contains(name); }); };
    require(!missing(), "Objects are tested when all of their programs are there");
    for (const auto& name : names) {
        files.erase(name);
        const auto* const reason = missing();
        if (!reason || !std::string(reason).contains("Call raysynapse_stage_occlusion_culling"))
            throw std::runtime_error("Nothing says what stages " + name);
        files.insert(name);
    }
}
std::vector<pr::Program> list(const Api& api, const Quality& quality) {
    return pr::list({.quality = quality, .traits = api.traits, .depth = true}, [&](const std::string& name) { return api.files.contains(name); });
}

// A view gets the shortest program that can draw it: the one with all that the view asks for, or else with as much of that as
// there is. A longer one gives the same picture and takes more time, so no picture shows a mistake here. These rows do.
void aViewGetsTheShortestProgram() {
    struct Row {
        std::size_t api;
        bool probes; // Quality::diffuseGrid.
        Look look;
        pr::Surface surface;
        pr::Version asked;
        const char* file;
        bool whole = true; // Nothing is left out of the file.
    };
    constexpr pr::Surface stock{}, paint{0}, bent{1}, coat{-1, pr::Lobes::separate}, bentCoat{1, pr::Lobes::separate}, packedCoat{-1, pr::Lobes::packed};
    // What a view of Direct3D 12 asks for when only the sun casts a shadow, and nothing is reflected or both.
    constexpr pr::Version sun{.bare = true}, still{.plain = true}, both{.bare = true, .plain = true}, points{.points = true};
    const std::vector<Row> rows{
        {0, false, Look::whole, stock, both, "bare-physical-center-pages-ps"},
        {0, false, Look::behind, stock, both, "bare-physical-center-pages-ps"},
        {0, false, Look::whole, stock, sun, "bare-physical-center-pages-ps"},
        {0, false, Look::whole, stock, still, "physical-center-pages-ps"},
        {0, false, Look::blended, stock, both, "physical-center-pages-ps"},
        {0, false, Look::whole, paint, both, "plain-material-paint-center-pages-ps"},
        {0, false, Look::behind, paint, both, "plain-material-paint-center-pages-ps"},
        {0, false, Look::blended, paint, both, "plain-material-paint-center-pages-ps"},
        {0, false, Look::whole, paint, sun, "material-paint-center-pages-ps"},
        {0, false, Look::whole, coat, both, "lobes-center-pages-ps"},
        {0, false, Look::whole, bentCoat, both, "material-bent-lobes-center-pages-ps"},
        {0, false, Look::record, stock, both, "surface-ps"},
        {0, false, Look::recordBehind, paint, both, "material-paint-surface-ps"},
        {0, true, Look::whole, stock, both, "bare-grid-physical-center-pages-ps"},
        {0, true, Look::whole, paint, both, "grid-material-paint-center-pages-ps"},
        {1, true, Look::whole, stock, points, "grid-physical-center-pages-ps", false},
        {1, true, Look::whole, bent, points, "grid-material-bent-center-pages-ps", false},
        {1, true, Look::whole, packedCoat, points, "grid-lobes-packed-center-pages-ps", false},
        {1, true, Look::blended, stock, points, "grid-physical-center-pages-ps"},
        {1, false, Look::whole, stock, points, "physical-center-pages-ps"},
        {2, false, Look::whole, stock, {}, "physical-center-pages-ps"},
        {2, true, Look::behind, paint, {}, "grid-material-paint-center-pages-ps"},
        {2, true, Look::whole, packedCoat, {}, "grid-lobes-packed-center-pages-ps"}};
    Quality quality{.photometric = true, .shadowPages = 4, .shaders = {"paint", "bent"}, .lobes = true, .screenReflections = true};
    std::string other;
    for (const auto& row : rows) {
        quality.diffuseGrid = row.probes;
        const auto& api = apis().at(row.api);
        pr::Table<const pr::Program*> table(quality.shaders.size());
        const auto all = list(api, quality);
        for (const auto& one : all)
            table.at(one) = &one;
        const auto* const chosen = table.pick(row.look, row.surface, row.asked);
        const auto drawn = !chosen ? std::string("nothing") : (*chosen)->pixel;
        const bool whole = !chosen || ((*chosen)->parts & detail::PART_PROBES);
        if (drawn != row.file || whole != row.whole)
            other += std::string("\n") + api.name + " draws " + std::string(rhi::name(row.look)) + " with " + (whole ? "all of " : "a part of ") + drawn + " instead of " + row.file;
    }
    if (!other.empty())
        throw std::runtime_error("A view gets another program" + other);
}

// Each program costs time, before the first picture or at its first draw, and memory afterwards. So more of them is a decision,
// and these numbers say it.
void noProgramComesUnnoticed() {
    struct Scene {
        const char* name;
        Quality quality;
        std::array<std::size_t, 3> programs; // By API. A program for one side counts once.
    };
    const std::vector<Scene> scenes{
        {"a lit scene with shadow pages", {.photometric = true, .shadowPages = 4}, {10, 7, 9}},
        {"host shaders with reflections", {.photometric = true, .shadowPages = 4, .shaders = {"paint", "bent"}, .screenReflections = true}, {33, 21, 21}},
        {"lobes and light points", {.photometric = true, .shadowPages = 4, .shaders = {"paint", "bent"}, .lobes = true, .screenReflections = true, .diffuseGrid = true}, {36, 42, 35}}};
    std::string other;
    for (const auto& scene : scenes)
        for (std::size_t i = 0; i < apis().size(); ++i)
            if (const auto count = list(apis()[i], scene.quality).size(); count != scene.programs[i])
                other += std::string("\n") + apis()[i].name + " lists " + std::to_string(count) + " programs instead of " + std::to_string(scene.programs[i]) + " for " + scene.name;
    if (!other.empty())
        throw std::runtime_error("The number of programs has changed" + other);
}
} // namespace

int main() {
    try {
        namesFollowTheSettings();
        depthDecidesWhatIsWritten();
        depthCanGoFirstInsideTheCamera();
        blendedDrawsShareTheSamples();
        optionsAddPrograms();
        aTableFindsWhatWasMade();
        anAdapterHasItsOwnPrograms();
        aViewGetsTheShortestProgram();
        noProgramComesUnnoticed();
        clustersNeedEachOfTheirPrograms();
        hiddenObjectsNeedEachOfTheirPrograms();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
    std::cout << "scene programs: ok\n";
}
