// Saves on a disk. "slot.save" is the save, "slot.old" the one before it, "slot.new" one that is being written
// and "slot.gone" one that the player deleted. No system promises to replace a file in one step whatever happens,
// so nothing here relies on it: a new file is complete and on the disk before it takes the name of the old one,
// and loading takes the newest copy that is whole.
#include "storage.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <system_error>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commdlg.h>
#include <shlobj.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>
#endif

namespace engine::save::detail {
int stepsLeft = -1;

namespace {
namespace fs = std::filesystem;

// For tests of a crash. False from the moment at which the program would be gone.
bool alive() {
    if (stepsLeft > 0)
        --stepsLeft;
    return stepsLeft != 0;
}

struct Problem {
    Status status = Status::good;
    std::string message;
    explicit operator bool() const { return status != Status::good; }
};
#ifdef _WIN32
using Code = DWORD;
Code lastCode() { return GetLastError(); }
bool full(Code code) { return code == ERROR_DISK_FULL || code == ERROR_HANDLE_DISK_FULL || code == ERROR_DISK_QUOTA_EXCEEDED; }
bool busy(Code code) { // A virus scanner or a cloud service has the file open for a moment.
    return code == ERROR_SHARING_VIOLATION || code == ERROR_ACCESS_DENIED || code == ERROR_LOCK_VIOLATION || code == ERROR_USER_MAPPED_FILE ||
           code == ERROR_UNABLE_TO_REMOVE_REPLACED || code == ERROR_UNABLE_TO_MOVE_REPLACEMENT;
}
#else
using Code = int;
Code lastCode() { return errno; }
bool full(Code code) { return code == ENOSPC || code == EDQUOT; }
#endif
Problem problem(Code code, const char* what) { // Without the path, which has the name of the player in it.
    return {full(code) ? Status::noSpace : Status::unavailable, std::string("The system refused to ") + what + " (" + std::to_string(code) + ")"};
}
#ifdef _WIN32
// Once more for up to a second while somebody else has the file.
template <class F> Code patiently(F call) {
    for (int i = 0;; ++i) {
        const Code code = call();
        if (!code || !busy(code) || i == 40)
            return code;
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
}
#endif

// Writes a whole file and does not return before the disk has it.
Problem create(const fs::path& path, std::span<const std::span<const std::byte>> pieces) {
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
    const auto opened = patiently([&]() -> Code {
        file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        return file == INVALID_HANDLE_VALUE ? lastCode() : 0;
    });
    if (opened)
        return problem(opened, "make a file");
    Code code = 0;
    for (auto piece : pieces)
        while (!piece.empty() && !code) {
            DWORD done = 0;
            if (!alive() || !WriteFile(file, piece.data(), DWORD(std::min<std::size_t>(piece.size(), 1 << 24)), &done, nullptr) || !done)
                code = lastCode() ? lastCode() : ERROR_WRITE_FAULT;
            piece = piece.subspan(done);
        }
    if (!code && alive() && !FlushFileBuffers(file))
        code = lastCode();
    CloseHandle(file);
#else
    const int file = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (file < 0)
        return problem(lastCode(), "make a file");
    Code code = 0;
    for (auto piece : pieces)
        while (!piece.empty() && !code) {
            const auto done = alive() ? ::write(file, piece.data(), std::min<std::size_t>(piece.size(), 1 << 24)) : -1;
            if (done < 0)
                code = lastCode() ? lastCode() : EIO;
            else
                piece = piece.subspan(std::size_t(done));
        }
    if (!code && alive() && ::fsync(file))
        code = lastCode();
    ::close(file);
#endif
    if (stepsLeft == 0)
        return {Status::unavailable, "stopped"};
    if (!code)
        return {};
    std::error_code ignored;
    fs::remove(path, ignored);
    return problem(code, "write a file");
}
Code move(const fs::path& from, const fs::path& to) {
    if (!alive())
        return 0;
#ifdef _WIN32
    return patiently([&]() -> Code { return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : lastCode(); });
#else
    return ::rename(from.c_str(), to.c_str()) ? lastCode() : 0;
#endif
}
void drop(const fs::path& path) {
    std::error_code ignored;
    if (alive())
        fs::remove(path, ignored);
}
bool there(const fs::path& path) {
    std::error_code ignored;
    return fs::is_regular_file(path, ignored);
}
// Puts `fresh` in the place of `path`, whose file becomes `old`.
Code swap(const fs::path& fresh, const fs::path& path, const fs::path& old) {
#ifdef _WIN32
    if (!alive())
        return 0;
    // With a name for the old file every failure of this call leaves it somewhere. Without one it can be lost.
    const auto code = patiently([&]() -> Code { return ReplaceFileW(path.c_str(), fresh.c_str(), old.c_str(), 0, nullptr, nullptr) ? 0 : lastCode(); });
    if (!code)
        return 0;
    if (code != ERROR_UNABLE_TO_MOVE_REPLACEMENT_2) // Otherwise the old one has moved already.
        if (const auto first = move(path, old))
            return first;
    return move(fresh, path);
#else
    if (const auto first = move(path, old))
        return first;
    return move(fresh, path);
#endif
}
#ifndef _WIN32
void settle(const fs::path& folder) { // The names are on the disk after this.
    if (!alive())
        return;
    if (const int file = ::open(folder.c_str(), O_RDONLY); file >= 0) {
        (void)::fsync(file);
        ::close(file);
    }
}
#else
void settle(const fs::path&) {}
#endif
// Up to `most` bytes from the start.
std::optional<Bytes> readFile(const fs::path& path, std::uint64_t most, std::uint64_t* size = nullptr) {
#ifdef _WIN32
    HANDLE file = INVALID_HANDLE_VALUE;
    patiently([&]() -> Code { // Others may read and even delete it in the meantime.
        file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        return file == INVALID_HANDLE_VALUE ? lastCode() : 0;
    });
    LARGE_INTEGER whole{};
    if (file == INVALID_HANDLE_VALUE)
        return std::nullopt;
    if (!GetFileSizeEx(file, &whole))
        return CloseHandle(file), std::nullopt;
    const auto length = std::uint64_t(whole.QuadPart);
    const auto take = [&](std::byte* to, std::size_t bytes) -> std::size_t {
        DWORD done = 0;
        return ReadFile(file, to, DWORD(std::min<std::size_t>(bytes, 1 << 24)), &done, nullptr) ? done : 0;
    };
#else
    const int file = ::open(path.c_str(), O_RDONLY);
    if (file < 0)
        return std::nullopt;
    const auto whole = ::lseek(file, 0, SEEK_END);
    ::lseek(file, 0, SEEK_SET);
    const auto length = whole < 0 ? std::uint64_t(0) : std::uint64_t(whole);
    const auto take = [&](std::byte* to, std::size_t bytes) -> std::size_t {
        const auto done = ::read(file, to, std::min<std::size_t>(bytes, 1 << 24));
        return done < 0 ? 0 : std::size_t(done);
    };
#endif
    if (size)
        *size = length;
    Bytes out(std::size_t(std::min(length, most)));
    std::size_t at = 0;
    while (at < out.size())
        if (const auto done = take(out.data() + at, out.size() - at))
            at += done;
        else
            break;
#ifdef _WIN32
    CloseHandle(file);
#else
    ::close(file);
#endif
    out.resize(at);
    return out;
}

fs::path named(std::string_view text) { // A title such as "Who?" is no name of a folder.
    std::u8string out(text.begin(), text.end());
    for (auto& c : out)
        if (c < 32 || std::u8string_view(u8"\\/:*?\"<>|").contains(c))
            c = u8'_';
    while (!out.empty() && (out.back() == u8'.' || out.back() == u8' ')) // Windows would leave them out.
        out.pop_back();
    return fs::path(out.empty() ? std::u8string(u8"_") : out);
}
fs::path playersFolder([[maybe_unused]] bool device) {
#ifdef _WIN32
    PWSTR found = nullptr;
    fs::path out;
    if (SHGetKnownFolderPath(device ? FOLDERID_LocalAppData : FOLDERID_SavedGames, KF_FLAG_CREATE, nullptr, &found) == S_OK)
        out = found;
    CoTaskMemFree(found);
    return out;
#else
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && *data)
        return data;
    const char* home = std::getenv("HOME");
    return home ? fs::path(home) / ".local/share" : fs::path();
#endif
}
fs::path folderOf(const fs::path& own, const std::string& studio, const std::string& game, bool device) {
    if (!own.empty())
        return own;
    auto out = playersFolder(device);
    if (out.empty())
        return out;
    if (!studio.empty())
        out /= named(studio);
    return out / named(game);
}

class Files final : public Storage {
  public:
    explicit Files(const Store::Options& options) : home(folderOf(options.folder, options.studio, options.game, false)) {}
    fs::path folder() const override { return home; }
    bool answered(Answer& to) override {
        to = std::move(answer);
        return true;
    }
    void ask(const Ask& ask) override {
        answer = {};
        if (home.empty())
            return refuse({Status::unavailable, "The system names no folder for saved games"});
        switch (ask.what) {
        case Ask::What::scan: return scan(ask.slot);
        case Ask::What::read: return read(ask);
        case Ask::What::write: return write(ask);
        case Ask::What::remove: return remove(ask.slot);
        case Ask::What::restore: return restore(ask.slot);
        case Ask::What::removeAll: return removeAll();
        }
    }

  private:
    fs::path home;
    Answer answer;

    fs::path at(std::string_view slot, const char* end) const { return home / (std::string(slot) + end); }
    fs::path at(std::string_view slot, Copy copy) const { return at(slot, copy == Copy::current ? ".save" : copy == Copy::before ? ".old" : ".new"); }
    void refuse(Problem why) { answer.status = why.status, answer.message = std::move(why.message); }

    std::optional<Found> look(std::string_view slot, Copy copy) const {
        const auto path = at(slot, copy);
        if (!there(path))
            return std::nullopt;
        Found found{.slot = std::string(slot), .copy = copy, .turn = 0, .size = 0, .head = {}};
        const auto start = readFile(path, headStart, &found.size);
        const auto length = start ? headLength(*start) : 0;
        if (length && length <= found.size)
            found.head = readFile(path, length).value_or(Bytes());
        return found;
    }
    void look(std::string_view slot) {
        for (const auto copy : {Copy::fresh, Copy::current, Copy::before})
            if (auto found = look(slot, copy)) {
                // One that was being written when the program ended is no damaged save. It never was one.
                if (copy == Copy::fresh && !readHead(found->head, found->size))
                    continue;
                answer.found.push_back(std::move(*found));
            }
    }
    void scan(const std::string& slot) {
        if (!slot.empty())
            return look(slot);
        std::map<std::string, bool> slots;
        std::error_code error;
        for (fs::directory_iterator file(home, error), end; !error && file != end; file.increment(error))
            if (const auto kind = file->path().extension(); kind == ".save" || kind == ".old" || kind == ".new")
                if (const auto name = file->path().stem().u8string(); goodName({reinterpret_cast<const char*>(name.data()), name.size()}))
                    slots[{reinterpret_cast<const char*>(name.data()), name.size()}] = true;
        for (const auto& [name, unused] : slots)
            look(name);
    }
    void read(const Ask& ask) {
        if (auto bytes = readFile(at(ask.slot, ask.copy), UINT64_MAX))
            answer.bytes = std::move(*bytes);
        else
            refuse(problem(lastCode(), "read a file"));
    }
    void write(const Ask& ask) {
        std::error_code error;
        fs::create_directories(home, error);
        if (error)
            return refuse({Status::unavailable, "The system refused to make the folder for saved games (" + std::to_string(error.value()) + ")"});
        const auto path = at(ask.slot, Copy::current), fresh = at(ask.slot, Copy::fresh), old = at(ask.slot, Copy::before);
        const auto headOf = [&](Copy copy) {
            const auto found = look(ask.slot, copy);
            return found ? readHead(found->head, found->size) : std::nullopt;
        };
        auto head = headOf(Copy::current);
        // When the program ended after a new file was whole and before it had its name, it gets it now.
        if (auto left = headOf(Copy::fresh); left && (!head || left->turn > head->turn))
            if (!(head ? swap(fresh, path, old) : move(fresh, path)))
                head = std::move(left);
        if (head && !ask.force) {
            answer.turn = head->turn;
            if (head->entry.version > ask.version)
                return refuse({Status::newer, "A newer version of the game made the save \"" + ask.slot + "\", so it is not overwritten"});
            if (ask.seen && *ask.seen != head->turn)
                return refuse({Status::changed, "Somebody else saved in \"" + ask.slot + "\" in the meantime, so it is not overwritten"});
        }
        if (const auto wrong = create(fresh, ask.pieces))
            return refuse(wrong);
        // The copy before stays when the current one is of no use.
        const auto code = head && !ask.damaged ? swap(fresh, path, old) : move(fresh, path);
        settle(home);
        if (code)
            return refuse(problem(code, "put the new file in place"));
        if (!ask.backup)
            drop(old);
        drop(at(ask.slot, ".gone"));
        answer.turn = ask.turn;
    }
    void remove(const std::string& slot) {
        for (const auto copy : {Copy::current, Copy::before})
            if (there(at(slot, copy))) {
                if (const auto code = move(at(slot, copy), at(slot, ".gone")))
                    return refuse(problem(code, "delete the save"));
                drop(at(slot, Copy::before));
                return drop(at(slot, Copy::fresh));
            }
        refuse({Status::missing, "Nothing is saved in \"" + slot + "\""});
    }
    void restore(const std::string& slot) {
        if (there(at(slot, Copy::current)) || !there(at(slot, ".gone")))
            return refuse({Status::missing, "There is nothing to bring back in \"" + slot + "\""});
        if (const auto code = move(at(slot, ".gone"), at(slot, Copy::current)))
            refuse(problem(code, "bring the save back"));
    }
    void removeAll() { // Only what this library wrote. The folder may have other files of the game.
        std::error_code error;
        std::vector<fs::path> files;
        for (fs::directory_iterator file(home, error), end; !error && file != end; file.increment(error))
            if (const auto kind = file->path().extension(); kind == ".save" || kind == ".old" || kind == ".new" || kind == ".gone")
                if (const auto name = file->path().stem().u8string(); goodName({reinterpret_cast<const char*>(name.data()), name.size()}))
                    files.push_back(file->path());
        for (const auto& path : files) {
            fs::remove(path, error);
            if (error)
                refuse({Status::unavailable, "The system refused to delete a save (" + std::to_string(error.value()) + ")"});
        }
    }
};
fs::path textAt(const Place& place, bool before) {
    const auto folder = folderOf(place.folder, place.studio, place.game, place.device);
    return folder.empty() ? folder : folder / (place.name + (before ? ".json.old" : ".json"));
}
} // namespace

std::unique_ptr<Storage> openStorage(const Store::Options& options, std::function<void()>, std::function<void()>) {
    return std::make_unique<Files>(options);
}
std::string readText(const Place& place, bool before) {
    const auto path = textAt(place, before);
    const auto bytes = path.empty() ? std::nullopt : readFile(path, 16 << 20);
    return bytes ? std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size()) : std::string();
}
bool writeText(const Place& place, const std::string& text) {
    const auto path = textAt(place, false);
    if (path.empty())
        return false;
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    auto fresh = path;
    fresh += ".new";
    const std::array pieces{std::as_bytes(std::span(text))};
    if (error || create(fresh, pieces))
        return false;
    const bool good = !(there(path) ? swap(fresh, path, textAt(place, true)) : move(fresh, path));
    settle(path.parent_path());
    return good;
}
} // namespace engine::save::detail

namespace engine::save {
#ifdef _WIN32
namespace {
// The dialog of Windows. It stops the game while it is open, as the player expects.
std::filesystem::path choose(std::string_view name, bool toSave) {
    std::array<wchar_t, 1024> path{};
    if (!name.empty())
        std::ranges::copy(detail::named(name).wstring().substr(0, 200), path.begin());
    OPENFILENAMEW ask{};
    ask.lStructSize = sizeof(ask), ask.hwndOwner = GetActiveWindow(), ask.lpstrFile = path.data(), ask.nMaxFile = DWORD(path.size());
    ask.lpstrFilter = L"Saved game (*.save)\0*.save\0All files\0*.*\0", ask.lpstrDefExt = L"save";
    ask.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | (toSave ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
    return (toSave ? GetSaveFileNameW(&ask) : GetOpenFileNameW(&ask)) ? std::filesystem::path(path.data()) : std::filesystem::path();
}
} // namespace
bool offerFile(std::string_view name, std::span<const std::byte> file) {
    const auto path = choose(name, true);
    const std::array pieces{file};
    return !path.empty() && !detail::create(path, pieces);
}
bool askForFile(std::function<void(Bytes)> done) {
    const auto path = choose("", false);
    auto bytes = path.empty() ? std::nullopt : detail::readFile(path, UINT64_MAX);
    if (bytes)
        done(std::move(*bytes));
    return bytes.has_value();
}
#else
bool offerFile(std::string_view, std::span<const std::byte>) {
    return false;
}
bool askForFile(std::function<void(Bytes)>) {
    return false;
}
#endif
} // namespace engine::save
