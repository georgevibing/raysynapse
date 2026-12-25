#pragma once

#include "../render/console.hpp"
#include "../render/debug-draw.hpp"
#include "stage.hpp"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace engine::stage {
// What a ray has met, in a few lines for a person: the model, the part, its triangles, material and images.
[[nodiscard]] inline std::string describe(const Stage& stage, const Hit& hit) {
    const auto info = stage.info(hit.object);
    const auto part = stage.part(hit.object, hit.part);
    if (!info || !part)
        return "It is gone";
    char text[200];
    std::string out = info->modelName.empty() ? "A model without a name" : std::string(info->modelName);
    std::snprintf(text, sizeof(text), "\nPart %u of %u, %.2f m away\nAt %.2f %.2f %.2f", hit.part + 1, part->parts, double(hit.distance), double(hit.position.x), double(hit.position.y), double(hit.position.z));
    out += text;
    if (part->clusters)
        std::snprintf(text, sizeof(text), "\n%u triangles in clusters", part->triangles);
    else if (part->drawn != part->triangles)
        std::snprintf(text, sizeof(text), "\n%u of %u triangles, level %u of %u", part->drawn, part->triangles, part->level, part->levels);
    else
        std::snprintf(text, sizeof(text), "\n%u triangles", part->triangles);
    out += text;
    if (info->animated) {
        out += info->driven ? "\nPosed by the game" : info->clip < 0 ? "\nNo clip" : "\nClip " + std::string(info->clipName);
        if (!info->driven && info->clip >= 0)
            std::snprintf(text, sizeof(text), " at %.2f s", info->clipTime), out += text;
    }
    const auto& m = *part->material;
    std::snprintf(text, sizeof(text), "\nRoughness %.2f, metal %.2f", double(m.roughness), double(m.metallic));
    out += "\nMaterial " + (m.name.empty() ? "without a name" : m.name) + text;
    if (m.shader >= 0)
        out += ", shader " + std::to_string(m.shader);
    out += m.blend ? ", see-through" : m.cutoff > 0 ? ", cut out" : "";
    for (const auto& [kind, image] : {std::pair{"Colour", part->colour}, std::pair{"Normal", part->normal}, std::pair{"Surface", part->surface}})
        if (image)
            std::snprintf(text, sizeof(text), "\n%s image %u x %u, %s", kind, image->width, image->height, render::formatName(image->format).c_str()), out += text;
    return out;
}

// Draws a box around the copy, an arrow where it was hit and the words in a corner of the picture, in pixels.
inline void draw(render::DebugDraw& draws, const Stage& stage, const Hit& hit, glm::vec2 corner = {16, 96}, const render::DebugStyle& style = {}) {
    const auto info = stage.info(hit.object);
    glm::vec3 low, high;
    if (!info || !stage.bounds(info->model, low, high))
        return;
    draws.box(low, high, info->world, style);
    draws.arrow(hit.position, hit.position + hit.normal * .3f, style);
    const auto words = describe(stage, hit);
    constexpr float size = 12, line = 18, edge = 8; // A letter is as wide as its size.
    std::size_t longest = 0, lines = 0;
    for (std::size_t from = 0; from <= words.size(); ++lines) {
        const auto end = std::min(words.find('\n', from), words.size());
        longest = std::max(longest, end - from), from = end + 1;
    }
    draws.screenBox(corner, corner + glm::vec2(float(longest) * size, float(lines) * line) + 2 * edge, {.color = {0, 0, 0, .7f}, .width = 0, .fill = 1});
    float y = corner.y + edge;
    for (std::size_t from = 0; from <= words.size(); y += line) {
        const auto end = std::min(words.find('\n', from), words.size());
        draws.screenText({corner.x + edge, y}, std::string_view(words).substr(from, end - from), {.color = style.color}, size);
        from = end + 1;
    }
}

// Adds `what`, which describes the thing that the ray meets, such as the middle of the picture. The stage and
// all that the ray needs must outlive the console.
inline void addCommands(render::Console& console, Stage& stage, std::function<std::optional<render::Ray>()> ray) {
    if (!ray)
        throw std::invalid_argument("addCommands needs a ray");
    console.command("what", "Says what is in the middle of the picture", [&stage, ray = std::move(ray)](render::Console::Words) {
        const auto way = ray();
        const auto hit = way ? stage.pick(*way) : std::nullopt;
        return hit ? describe(stage, *hit) : std::string("Nothing");
    });
}
} // namespace engine::stage
