#pragma once

#include "../render/renderer.hpp"
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <string_view>

namespace raysynapse::materials {
namespace detail {
struct Snapshot;
}
enum class Alpha { opaque, mask, blend };

struct Surface {
    glm::vec4 base{1};     // Linear reflectance and opacity.
    glm::vec3 emissive{0}; // Linear radiance.
    float roughness = 1, metallic = 0, normalScale = 1, coat = 0;
    // Anisotropic highlight along `rotation`, independent of gpu::Quality::lobes. A value above 0 replaces the glTF
    // anisotropy (render::MaterialLobes::anisotropy). That one is not a library setting and otherwise stays as
    // imported.
    float anisotropy = 0, rotation = 0; // Angle in radians about the shading normal.
    Alpha alpha = Alpha::opaque;
    float cutoff = .5f;
    bool doubleSided = false, unlit = false;
    std::string albedo, normal, orm; // Scene texture names. Empty means unmapped.
    // The other render::MaterialLobes fields, with the same units, defaults and ranges.
    // Drawn with gpu::Quality::lobes. Written as engine.materials.v2 when any differs.
    float transmission = 0, ior = 1.5f, thickness = 0;
    glm::vec3 attenuationColour{1};
    float attenuationDistance = std::numeric_limits<float>::infinity(); // Metres. JSON 0 means infinite.
    glm::vec3 sheenColour{0};
    float sheenRoughness = 0, specular = 1;
    glm::vec3 specularColour{1};
    // Roughness of the clear coat, or -1 to use `roughness`. Set it for a smooth coat over a rough or bumpy base.
    // Textures of an imported coat are used only with a separate coat roughness.
    float coatRoughness = -1;
    // Subsurface scattering for skin, wax and marble: the scattered share of the diffuse light, and the distance in
    // metres for red, green and blue. `thickness` adds transmission from behind. The scatter texture of a material is
    // used only while `scatter` is above 0.
    float scatter = 0;
    glm::vec3 scatterDistance{.001f};
    // Eye, see render::MaterialLobes. `iris` is the radius of the iris in texture coordinates. Values above 0 enable
    // it. The following lengths are in iris radii.
    float iris = 0;
    glm::vec2 irisCentre{.5f};
    float irisDepth = .61f;
    glm::vec3 corneaShape{.3817f, .0356f, .0401f};
    float pupilPainted = .35f, pupil = 0, limbus = .1f;
    // Hair, see render::MaterialLobes. `hair` is the distance in metres over which direct light falls to about a third.
    // Values above 0 enable it.
    float hair = 0, hairAcross = .3f, hairTilt = .035f, hairRotation = 0;
    bool operator==(const Surface&) const = default;
};
// The surface's lobes, brush included.
[[nodiscard]] render::MaterialLobes lobes(const Surface&);

// Omitted fields inherit. An explicitly empty map removes an inherited map.
struct Patch {
    std::optional<glm::vec4> base;
    std::optional<glm::vec3> emissive;
    std::optional<float> roughness, metallic, normalScale, coat, anisotropy, rotation;
    std::optional<Alpha> alpha;
    std::optional<float> cutoff;
    std::optional<bool> doubleSided, unlit;
    std::optional<std::string> albedo, normal, orm;
    std::optional<float> transmission, ior, thickness;
    std::optional<glm::vec3> attenuationColour;
    std::optional<float> attenuationDistance;
    std::optional<glm::vec3> sheenColour;
    std::optional<float> sheenRoughness, specular;
    std::optional<glm::vec3> specularColour;
    std::optional<float> coatRoughness, scatter;
    std::optional<glm::vec3> scatterDistance;
    std::optional<float> iris;
    std::optional<glm::vec2> irisCentre;
    std::optional<float> irisDepth;
    std::optional<glm::vec3> corneaShape;
    std::optional<float> pupilPainted, pupil, limbus;
    std::optional<float> hair, hairAcross, hairTilt, hairRotation;
    [[nodiscard]] bool hasLobes() const; // Any field beyond engine.materials.v1.
    [[nodiscard]] Surface apply(Surface inherited = {}) const;
    [[nodiscard]] static Patch complete(const Surface&);
};

void validate(const Surface&);
[[nodiscard]] glm::vec3 linearFromSrgb(glm::vec3 srgb);
[[nodiscard]] bool accepts(render::Format format, bool colour);

struct Definition {
    std::string parent;
    Patch values;
};

class Library final {
    std::map<std::string, Definition, std::less<>> entries;

  public:
    void define(std::string id, Patch values, std::string parent = {});
    void include(const Library& other);
    [[nodiscard]] Surface resolve(std::string_view id) const;
    [[nodiscard]] const auto& definitions() const { return entries; }
    void validateAll() const;
};

// One policy per loaded scene. All name resolution happens during authoring
// or binding. The renderer uses only compact precomputed values per slot.
class Policy : public render::ScenePolicy {
    struct Extra {
        glm::vec2 axis{};
        float strength = 0, rotation = 0, cutoff = .5f;
        bool unlit = false, masked = false;
        // Coat and scatter textures of the source material. Kept while the surface does not use them, so that undo
        // restores them.
        std::array<int, 3> coatMaps{-1, -1, -1};
        float coatNormalScale = 1;
        int scatterMap = -1;
    };
    render::Scene& source;
    std::vector<Extra> extra;
    // The slot for split i is base count + i. Recording its predecessor
    // also preserves earlier clones when one draw is split repeatedly.
    struct Split {
        size_t draw;
        uint32_t previous;
    };
    std::vector<Split> splits;
    friend struct detail::Snapshot;
    void install(const Library&, std::span<const std::pair<size_t, std::string>> instances);
    std::map<std::string, int, std::less<>> images;
    [[nodiscard]] int findMap(std::string_view name, bool colour) const;
    void checkTopology() const;
    struct Prepared;
    [[nodiscard]] Prepared prepare(const Surface& value) const;

  public:
    // Construct before the first device upload. Ignore fallback images added by that upload.
    explicit Policy(render::Scene& scene);
    [[nodiscard]] std::span<const render::Texture> textures() const;
    Policy(const Policy&) = delete;
    Policy& operator=(const Policy&) = delete;
    [[nodiscard]] const render::Scene& scene() const { return source; }
    [[nodiscard]] Surface read(size_t slot) const;
    void checkBindings() const;
    // Returns true if immutable bindings changed. Recreate devices before
    // drawing in that case. Disallow the change for hosts unable to rebuild.
    bool apply(size_t slot, const Surface&, bool permitRebind = true);
    bool apply(std::span<const Surface> values, bool permitRebind = true);
    // Split a draw off into its own slot before creating the renderer or device.
    size_t instantiate(size_t draw, std::string name, const Patch& overrides);

    void begin(const render::FrameView&, const render::Frustum&) const { checkTopology(); }
    void configure(unsigned id, const render::Material& material, render::DrawStyle& style) const {
        const auto& data = extra[source.draws[id].material];
        // Without the library anisotropy, the glTF anisotropy and the strand direction of hair in Material::lobes
        // apply.
        if (!(material.lobes.hair > 0) && (data.axis != glm::vec2(0) || !(material.lobes.anisotropy > 0))) {
            style.detail.x = data.axis.x;
            style.detail.y = data.axis.y;
        }
        style.detail.w = data.unlit ? 1.f : 0.f;
    }
};

[[nodiscard]] Library capture(const Policy& policy);
// Resolve every slot by name. Parents and unused definitions are allowed.
[[nodiscard]] std::vector<Surface> resolveSlots(const Policy& policy, const Library& library);
} // namespace raysynapse::materials
