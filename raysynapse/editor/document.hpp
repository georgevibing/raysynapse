#pragma once

#include "../render/material.hpp"
#include <nlohmann/json_fwd.hpp>
#include <array>
#include <deque>
#include <functional>
#include <string_view>
#include <vector>

namespace raysynapse::editor {
// Registration owns its metadata. Referenced values must outlive the document
// and stay at stable addresses. All changes happen on the host's UI thread.
struct Field {
    std::string id, label;
    float min, max, step = .01f;
    bool colour = false;
};
struct Setting {
    Field field;
    float& value;
};
struct Light {
    std::string id, label;
    bool& enabled;
    float* softness = nullptr;
};
struct Surface {
    std::string id;
    render::Material& value;
};
struct Registration {
    std::string project, scene;
    std::vector<Setting> settings;
    std::vector<Light> lights;
    std::vector<Surface> materials;
    std::function<void()> invalidate;
    // Optional host migration runs after bounded parsing, before schema validation.
    std::function<void(nlohmann::json&)> migrate;
};

// A binding is independent of UI toolkit, pixel geometry and input device.
struct Slider {
    const Field& field;
    float& value;
    [[nodiscard]] float fraction() const;
    [[nodiscard]] float at(float fraction) const;
};

class Document {
    using Factors = std::array<float, 8>;
    struct Source {
        bool enabled;
        float softness;
        bool operator==(const Source&) const = default;
    };
    struct Look {
        std::vector<float> settings;
        std::vector<Source> lights;
        std::vector<Factors> surfaces;
        bool operator==(const Look&) const = default;
    };
    const Registration model;
    const Look original;
    std::deque<Look> history;
    size_t cursor = 0;
    unsigned depth = 0;
    bool comparing = false;
    [[nodiscard]] Look read() const;
    void apply(const Look&);
    void record();
    void invalidate() const;

  public:
    static constexpr size_t MAX_BYTES = 256 * 1024;
    static const std::array<Field, 8> FACTORS;
    static const Field SOFTNESS;

    explicit Document(Registration);
    Document(const Document&) = delete;
    Document& operator=(const Document&) = delete;
    [[nodiscard]] const Registration& bindings() const { return model; }
    [[nodiscard]] Slider setting(size_t index) const;
    [[nodiscard]] Slider surface(size_t material, size_t index) const;
    [[nodiscard]] float factor(size_t material, size_t index) const { return surface(material, index).value; }
    void set(Slider, float value);
    void setSetting(size_t index, float value);
    void setLight(size_t index, bool enabled, float softness);
    void setFactor(size_t material, size_t index, float value);

    [[nodiscard]] bool canUndo() const { return cursor && !comparing; }
    [[nodiscard]] bool canRedo() const { return cursor + 1 < history.size() && !comparing; }
    [[nodiscard]] bool showingOriginal() const { return comparing; }
    [[nodiscard]] bool changed() const { return history[cursor] != original; }
    [[nodiscard]] size_t changedMaterials() const;
    [[nodiscard]] bool modified(size_t index) const;
    void begin() { ++depth; }
    void end();
    void undo();
    void redo();
    void compare(bool showOriginal);
    void reset();
    void clear();
    void restore(size_t index);
    template <class Edit> void edit(Edit operation) {
        if (comparing)
            return;
        operation();
        invalidate();
        if (!depth)
            record();
    }
    [[nodiscard]] std::string describe() const;
    [[nodiscard]] std::string serialize() const;
    [[nodiscard]] std::string load(std::string_view json);
};
} // namespace raysynapse::editor
