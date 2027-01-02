#pragma once

#include "io.hpp"
#include <deque>

namespace raysynapse::materials {
// Development-only control surface. dispatch accepts and returns bounded JSON,
// so the browser and native tools can share this exact editing model.
class Editor final {
    Policy& policy;
    Scope scope;
    bool allowRebind, mounted = false, rebind = false;
    size_t selected = 0;
    struct Change {
        size_t slot;
        Surface before, after;
    };
    using Entry = std::vector<Change>;
    std::vector<Surface> original;
    std::optional<std::vector<Surface>> preview;
    std::deque<Entry> history;
    size_t cursor = 0;
    std::optional<Surface> drag;
    [[nodiscard]] std::vector<Surface> snapshot() const;
    void apply(std::span<const Surface> values);
    void record(Entry entry);
    void replace(const Surface& value);
    void finish();
    void move(bool redo);

  public:
    Editor(Policy& p, std::string project, std::string scene, bool permitRebind = false);
    ~Editor();
    Editor(const Editor&) = delete;
    Editor& operator=(const Editor&) = delete;
    [[nodiscard]] bool active() const { return mounted; }
    [[nodiscard]] bool consumeRebind();
    [[nodiscard]] std::string dispatch(std::string_view command);
};
#if defined(__EMSCRIPTEN__)
// Attach one live editor at a time. Destruction detaches it automatically.
void attachEditor(Editor* editor);
#endif
} // namespace raysynapse::materials
