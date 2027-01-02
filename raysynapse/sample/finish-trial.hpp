#pragma once
#include <raysynapse/materials/editor.hpp>
#include <nlohmann/json.hpp>

// Exercise the host-facing command surface without embedding a UI in the runtime.
namespace raysynapse::sample {
class FinishTrial {
    using Json = nlohmann::json;
    materials::Editor editor;
    std::string saved;
    unsigned next = 50;

    Json command(Json request, bool reject = false) {
        const auto result = Json::parse(editor.dispatch(request.dump()));
        if (result.contains("error") != reject || editor.consumeRebind())
            throw std::runtime_error("Unexpected material command result: " + result.dump());
        return result;
    }

  public:
    explicit FinishTrial(materials::Policy& policy) : editor(policy, "instrument", "turntable") {}
    void advance(unsigned shot) {
        if (shot != next)
            throw std::invalid_argument("Run material lifecycle frames 50 to 61 in order");
        ++next;
        switch (shot) {
        case 50:
            command({{"op", "attach"}});
            command({{"op", "select"}, {"slot", 0}});
            break;
        case 51:
            command({{"op", "begin"}});
            command({{"op", "set"}, {"patch", {{"coat", .75}, {"roughness", .15}}}});
            command({{"op", "set"},
                     {"patch",
                      {{"coat", .85},
                       {"roughness", .22},
                       {"anisotropy", .65},
                       {"rotation", std::numbers::pi_v<float> / 2}}}});
            command({{"op", "end"}});
            break;
        case 52:
            command({{"op", "set"}, {"patch", {{"roughness", 1.01}}}}, true);
            break;
        case 53:
        case 58:
            command({{"op", "undo"}});
            break;
        case 54:
        case 59:
            command({{"op", "redo"}});
            break;
        case 55:
            saved = command({{"op", "export"}}).at("text").get<std::string>();
            command({{"op", "reset"}});
            break;
        case 56:
            command({{"op", "load"}, {"text", saved}});
            if (command({{"op", "export"}}).at("text") != saved)
                throw std::runtime_error("Material import changed the serialized library");
            break;
        case 57:
            command({{"op", "load"}, {"text", saved.substr(0, saved.size() / 2)}}, true);
            break;
        case 60:
            command({{"op", "restore"}});
            break;
        case 61:
            command({{"op", "detach"}});
            break;
        default:
            throw std::invalid_argument("Unrecognized editor step");
        }
    }
};
} // namespace raysynapse::sample
