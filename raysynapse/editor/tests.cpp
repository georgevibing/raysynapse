#include "panel.hpp"
#include <cmath>
#include <nlohmann/json.hpp>
#include <limits>
#include <stdexcept>

namespace {
using namespace raysynapse;
using Json = nlohmann::json;
void check(bool value) {
    if (!value)
        throw std::runtime_error("Editor contract failed");
}

// A second host with its own renderer state, field domain, optional lights,
// and stable IDs independent of display names and vector order.
struct Studio {
    float bias = -.5f, haze = 0, width = 2;
    bool key = true, rim = false;
    render::Material paper, ink;
    int revisions = 0;

    editor::Registration controls() {
        return {.project = "print",
                .scene = "studio",
                .settings = {{{"bias", "Bias", -2, 2, .25f}, bias}, {{"haze", "Haze", 0, 100, 1}, haze}},
                .lights = {{"rim", "Rim", rim}, {"key", "Key", key, &width}},
                .materials = {{"paper", paper}, {"ink", ink}},
                .invalidate = [this] { ++revisions; },
                .migrate = {}};
    }
};
void repeatedInput() {
    Studio host;
    editor::Document doc(host.controls());
    const auto saved = doc.serialize();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float inf = std::numeric_limits<float>::infinity();
    doc.begin();
    for (unsigned i = 0; i < 420; ++i)
        doc.setFactor(0, 0, 1.f);
    doc.end();
    if (host.revisions)
        throw std::runtime_error("Unchanged roughness invalidated the frame");
    doc.set(doc.setting(0), host.bias);
    doc.setSetting(1, -3.f);
    doc.setFactor(0, 0, 2.f);
    doc.setLight(0, false, 5.f);
    doc.setLight(1, true, host.width);
    doc.setSetting(1, nan);
    doc.setFactor(0, 0, -inf);
    doc.setLight(1, false, inf);
    doc.setSetting(2, 1.f);
    doc.setLight(2, true, 1.f);
    doc.setFactor(0, 8, 1.f);
    doc.setFactor(2, 0, 1.f);
    check(host.revisions == 0 && !doc.canUndo() && doc.serialize() == saved);

    // Compare with live values throughout a drag. A return to the initial value is a real change.
    doc.begin();
    doc.begin();
    doc.setFactor(0, 0, .5f);
    doc.setFactor(0, 0, .5f);
    doc.end();
    check(host.revisions == 1 && host.paper.roughness == .5f && !doc.canUndo());
    doc.setFactor(0, 0, 1.f);
    doc.end();
    check(host.revisions == 2 && !doc.canUndo() && doc.serialize() == saved);

    doc.begin();
    doc.set(doc.setting(0), 3.f);
    doc.setSetting(0, 4.f);
    doc.setFactor(0, 0, -2.f);
    doc.setFactor(0, 0, -3.f);
    doc.setLight(1, false, host.width);
    doc.setLight(1, false, 12.f);
    doc.setLight(1, false, 15.f);
    doc.setLight(0, true, nan); // An unbound softness has no effect on a switch.
    doc.setLight(0, true, 5.f);
    doc.end();
    check(host.revisions == 7 && host.bias == 2 && host.width == 10 && !host.key && host.rim &&
          host.paper.roughness == 0);
    const auto edited = doc.serialize();
    doc.undo();
    doc.setFactor(0, 0, 1.f);
    doc.setLight(1, true, 2.f);
    check(host.revisions == 8 && !doc.canUndo() && doc.canRedo() && doc.serialize() == saved);
    doc.redo();
    check(host.revisions == 9 && doc.serialize() == edited);
    doc.compare(true);
    doc.setSetting(0, 1.f);
    doc.setLight(1, false, 3.f);
    doc.compare(false);
    check(host.revisions == 11 && doc.serialize() == edited);
    doc.reset();
    doc.reset();
    doc.edit([] {});
    check(host.revisions == 14 && doc.serialize() == saved);
    const float adjacent = std::nextafter(host.bias, 0.f);
    doc.setSetting(0, adjacent);
    check(host.revisions == 15 && host.bias == adjacent);
}
void roundTrip() {
    Studio first, second;
    editor::Document a(first.controls());
    const auto firstPage = editor::page(13, 6, 0), lastPage = editor::page(13, 6, 2);
    check(firstPage.end == 5 && lastPage.first == 10 && lastPage.end == 13 && lastPage.count == 3);
    check(!editor::resolve(a, editor::Section::softness, 0, 0) &&
          editor::resolve(a, editor::Section::softness, 0, 1));
    check(!editor::resolve(a, editor::Section::material, 8, 2));
    const auto schema = Json::parse(a.describe());
    check(schema["settings"][0]["step"] == .25 && schema["lights"][0]["softness"] == false);
    check(a.setting(0).at(.16f) == -1.25f && a.setting(0).fraction() == .375f);
    a.begin();
    a.setSetting(0, 1.25f);
    a.setSetting(1, 120);
    a.setFactor(1, 0, .4f);
    a.setLight(0, true, 1);
    a.setLight(1, false, 3);
    a.end();
    check(first.revisions == 5 && first.haze == 100 && first.rim && !first.key);
    const auto saved = a.serialize();
    a.undo();
    check(!a.canUndo() && first.bias == -.5f && first.ink.roughness == 1);
    auto reordered = second.controls();
    // References stay attached to their own variables when rows are reordered.
    reordered.settings.clear();
    reordered.settings.push_back({{"haze", "Mist", 0, 100, 1}, second.haze});
    reordered.settings.push_back({{"bias", "Offset", -2, 2, .25f}, second.bias});
    reordered.lights.clear();
    reordered.lights.push_back({"key", "Key", second.key, &second.width});
    reordered.lights.push_back({"rim", "Rim", second.rim});
    reordered.materials.clear();
    reordered.materials.push_back({"ink", second.ink});
    reordered.materials.push_back({"paper", second.paper});
    editor::Document b(std::move(reordered));
    check(b.load(saved).empty() && b.serialize() == saved);
    check(second.width == 3 && !second.key && second.rim && second.bias == 1.25f &&
          second.ink.roughness == .4f);
    check(first.ink.roughness == 1 && first.width == 2 && !first.rim && first.key);
    b.compare(true);
    b.setSetting(0, 50);
    b.compare(false);
    check(b.serialize() == saved);
    b.setSetting(0, std::numeric_limits<float>::quiet_NaN());
    b.setFactor(99, 0, 1);
    check(b.serialize() == saved);
    for (auto field : {"project", "scene"}) {
        auto doc = Json::parse(saved);
        doc[field] = "other";
        check(!a.load(doc.dump()).empty() && a.canRedo() && !a.changed());
    }
    check(!a.load("{\"format\":1," + saved.substr(1)).empty());
    a.redo();
    check(a.serialize() == saved);
}
void reject(editor::Registration model) {
    try {
        editor::Document doc(std::move(model));
    } catch (const std::invalid_argument&) {
        return;
    }
    throw std::runtime_error("Bad registration accepted");
}
} // namespace

int main() {
    repeatedInput();
    roundTrip();
    Studio host;
    auto model = host.controls();
    model.scene = "../bad";
    reject(std::move(model));
    auto duplicate = host.controls();
    duplicate.lights[1].id = "rim";
    reject(std::move(duplicate));
    auto alias = host.controls();
    alias.settings.push_back({{"also", "Alias", 0, 1}, host.haze});
    reject(std::move(alias));
    auto range = host.controls();
    range.settings[0].field.step = 0;
    reject(std::move(range));
    editor::Document empty({.project = "test",
                            .scene = "empty",
                            .settings = {},
                            .lights = {},
                            .materials = {},
                            .invalidate = {},
                            .migrate = {}});
    check(empty.load(empty.serialize()).empty() && !empty.canUndo());
}
