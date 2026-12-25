// Saves that end with the program, for Options::memory.
#include "storage.hpp"

#include <map>

namespace engine::save::detail {
namespace {
class Memory final : public Storage {
  public:
    void ask(const Ask& ask) override {
        answer = {};
        switch (ask.what) {
        case Ask::What::scan:
            for (const auto& [slot, save] : saves)
                if (ask.slot.empty() || ask.slot == slot) {
                    find(slot, Copy::current, save.current);
                    find(slot, Copy::before, save.before);
                }
            break;
        case Ask::What::read: answer.bytes = ask.copy == Copy::current ? saves[ask.slot].current : saves[ask.slot].before; break;
        case Ask::What::write: write(ask); break;
        case Ask::What::remove:
        case Ask::What::restore: {
            auto& [current, before, gone] = saves[ask.slot];
            const bool remove = ask.what == Ask::What::remove;
            if (current.empty() != remove && !(remove ? current : gone).empty()) {
                (remove ? gone : current) = std::exchange(remove ? current : gone, {});
                before.clear();
            } else
                answer.status = Status::missing, answer.message = (remove ? "Nothing is saved in \"" : "There is nothing to bring back in \"") + ask.slot + "\"";
            break;
        }
        case Ask::What::removeAll: saves.clear(); break;
        }
    }
    bool answered(Answer& to) override {
        to = std::move(answer);
        return true;
    }

  private:
    struct Save {
        Bytes current, before, gone;
    };
    std::map<std::string, Save, std::less<>> saves;
    Answer answer;

    void find(const std::string& slot, Copy copy, const Bytes& file) {
        if (!file.empty())
            answer.found.push_back({.slot = slot, .copy = copy, .turn = 0, .size = file.size(),
                                    .head = Bytes(file.begin(), file.begin() + std::ptrdiff_t(std::min<std::size_t>(headLength(file), file.size())))});
    }
    void write(const Ask& ask) {
        auto& [current, before, gone] = saves[ask.slot];
        if (const auto head = readHead(current, current.size()); head && !ask.force && head->entry.version > ask.version) {
            answer.status = Status::newer, answer.turn = head->turn;
            answer.message = "A newer version of the game made the save \"" + ask.slot + "\", so it is not overwritten";
            return;
        }
        before = ask.backup ? std::move(current) : Bytes();
        current.clear(), gone.clear();
        for (const auto& piece : ask.pieces)
            current.insert(current.end(), piece.begin(), piece.end());
        answer.turn = ask.turn;
    }
};
} // namespace
std::unique_ptr<Storage> openMemory() {
    return std::make_unique<Memory>();
}
} // namespace engine::save::detail
