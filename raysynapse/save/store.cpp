// Schedules the serialization, writing, reading and listing of saves. Native builds use a thread. In a browser update()
// does a part of the work in every frame, because threads are usually not available.
#include "pack.hpp"
#include "storage.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <deque>
#include <map>
#include <set>
#include <stdexcept>
#include <thread>

namespace raysynapse::save {
using namespace detail;

const char* name(Status status) {
    constexpr std::array names{"good", "recovered", "missing", "damaged", "newer", "changed", "replaced", "noSpace", "unavailable"};
    return std::size_t(status) < names.size() ? names[std::size_t(status)] : "unknown";
}

// ---- Parts ----
namespace detail {
bool Part::press() {
    const std::scoped_lock hold(lock);
    if (done)
        return true;
    const auto from = blocks.size() * blockSize;
    if (from < raw.size()) {
        const auto piece = std::span(raw).subspan(from, std::min(blockSize, raw.size() - from));
        auto small = detail::press(piece);
        const bool pressed = !small.empty();
        blocks.push_back({pressed ? std::move(small) : Bytes(piece.begin(), piece.end()), pressed});
    }
    done = blocks.size() == count(size);
    if (done)
        Bytes().swap(raw);
    return done;
}
std::optional<Bytes> Part::bytes() const {
    const std::scoped_lock hold(lock);
    if (!done)
        return raw;
    Bytes out;
    out.resize(std::size_t(size));
    std::size_t at = 0;
    for (const auto& block : blocks) {
        const auto to = std::span(out).subspan(at, std::min(blockSize, out.size() - at));
        if (block.pressed ? !unpress(block.bytes, to) : block.bytes.size() != to.size())
            return std::nullopt;
        if (!block.pressed && !to.empty())
            std::memcpy(to.data(), block.bytes.data(), to.size());
        at += to.size();
    }
    return out;
}
bool goodName(std::string_view name) {
    constexpr std::array taken{"con", "prn", "aux", "nul"}; // Reserved device names on Windows, in addition to com1 and lpt1.
    return !name.empty() && name.size() <= 64 && std::ranges::find(taken, name) == taken.end() &&
           !(name.size() == 4 && (name.starts_with("com") || name.starts_with("lpt"))) &&
           name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_") == name.npos;
}
} // namespace detail

namespace {
auto place(std::span<const std::shared_ptr<Part>> all, std::string_view name) {
    return std::ranges::lower_bound(all, name, {}, [](const auto& part) { return std::string_view(part->name); }) - all.begin();
}
} // namespace
void Parts::packed(std::string_view name, Bytes bytes) {
    const auto at = all.begin() + place(all, name);
    const auto sum = fingerprint(bytes);
    if (at != all.end() && (*at)->name == name && (*at)->size == bytes.size() && (*at)->sum == sum)
        return; // Unchanged, so the compressed blocks stay valid.
    auto part = std::make_shared<Part>();
    part->name = name, part->size = bytes.size(), part->sum = sum, part->raw = std::move(bytes);
    if (at != all.end() && (*at)->name == name)
        *at = std::move(part);
    else
        all.insert(at, std::move(part));
}
std::optional<Bytes> Parts::packed(std::string_view name) const {
    const auto at = all.begin() + place(all, name);
    return at != all.end() && (*at)->name == name ? (*at)->bytes() : std::nullopt;
}
bool Parts::has(std::string_view name) const {
    const auto at = all.begin() + place(all, name);
    return at != all.end() && (*at)->name == name;
}
bool Parts::remove(std::string_view name) {
    const auto at = all.begin() + place(all, name);
    if (at == all.end() || (*at)->name != name)
        return false;
    all.erase(at);
    return true;
}
std::vector<std::string> Parts::names() const {
    std::vector<std::string> out;
    for (const auto& part : all)
        out.push_back(part->name);
    return out;
}

// ---- File header ----
namespace detail {
constexpr std::string_view magic = "RSSAVE1\n";
struct Look { // Encoding of the thumbnail.
    Picture picture;
};
void fields(Fields& f, Head::Stored& s) {
    f("name", s.name), f("size", s.size), f("bytes", s.bytes), f("sums", s.sums), f("pressed", s.pressed);
}
void fields(Fields& f, Look& look) {
    auto& p = look.picture;
    f("width", p.width), f("height", p.height);
    const auto size = std::size_t(p.width) * p.height * 4;
    auto pixels = std::as_bytes(std::span(p.pixels));
    Bytes stored = f.loading() ? Bytes() : press(pixels);
    bool pressed = !stored.empty();
    if (!f.loading() && !pressed)
        stored.assign(pixels.begin(), pixels.end());
    f("pressed", pressed), f("pixels", stored);
    if (!f.loading())
        return;
    p.pixels.clear();
    if (p.width <= 4096 && p.height <= 4096 && (pressed || stored.size() == size))
        p.pixels.resize(size);
    const auto to = std::as_writable_bytes(std::span(p.pixels));
    if (pressed ? !unpress(stored, to) : to.empty())
        p = {};
    else if (!pressed)
        std::ranges::copy(stored, to.begin());
}
void fields(Fields& f, Head& h) {
    auto& e = h.entry;
    f("turn", h.turn), f("version", e.version), f("at", e.at), f("title", e.title), f("place", e.place), f("played", e.played);
    f("kind", e.kind, {"manual", "automatic", "quick"}), f("more", e.more), f("parts", h.parts);
    Look look{std::move(e.picture)};
    f("picture", look);
    e.picture = std::move(look.picture);
}
Bytes writeHead(const Head& head) {
    const auto body = pack(head);
    Bytes out(headStart);
    std::memcpy(out.data(), magic.data(), magic.size());
    const auto size = std::uint32_t(body.size());
    const auto sum = fingerprint(body);
    std::memcpy(out.data() + 8, &size, 4);
    std::memcpy(out.data() + 12, &sum, 8);
    out.insert(out.end(), body.begin(), body.end());
    return out;
}
std::uint32_t headLength(std::span<const std::byte> start) {
    if (start.size() < headStart || std::memcmp(start.data(), magic.data(), magic.size()))
        return 0;
    const auto size = load<std::uint32_t>(start.data() + 8);
    return size > largestHead ? 0 : size + std::uint32_t(headStart);
}
std::optional<Head> readHead(std::span<const std::byte> bytes, std::uint64_t fileSize) {
    const auto end = headLength(bytes);
    if (!end || end > bytes.size())
        return std::nullopt;
    const auto body = bytes.subspan(headStart, end - headStart);
    Head head;
    if (fingerprint(body) != load<std::uint64_t>(bytes.data() + 12) || !unpack(body, head))
        return std::nullopt;
    head.end = end;
    head.entry.bytes = fileSize;
    std::uint64_t left = fileSize - std::min<std::uint64_t>(fileSize, end);
    for (const auto& part : head.parts) {
        const auto count = Part::count(part.size);
        if (part.size > (std::uint64_t(1) << 40) || part.bytes.size() != count || part.sums.size() != count || part.pressed.size() != count)
            return std::nullopt;
        for (const auto size : part.bytes) {
            if (size > left || size > blockSize * 2)
                return std::nullopt;
            left -= size;
        }
    }
    return left ? std::nullopt : std::optional(std::move(head));
}
} // namespace detail

// ---- The queue ----
namespace {
struct Job {
    enum class What : std::uint8_t { save, load, list, remove, restore, removeAll, take, give } what = What::list;
    std::string slot;
    std::vector<std::shared_ptr<Part>> parts;
    Head head;
    bool automatic = false, force = false, silent = false;
    Loaded loaded; // Also holds the result of the other types of job.
    std::vector<Entry> entries;
    Bytes file;
    std::function<void(Job&)> done;

    // Progress.
    unsigned stage = 0, tries = 0;
    std::size_t part = 0;
    Bytes start;
    std::vector<Bytes> sealed;
    std::vector<std::pair<Head, Copy>> copies; // Newest first.
};
using Clock = std::chrono::steady_clock;
std::string size(std::uint64_t bytes) {
    return bytes < 1 << 20 ? std::to_string((bytes + 1023) >> 10) + " kB" : std::to_string((bytes + (1 << 20) - 1) >> 20) + " MB";
}
constexpr const char* autoName = "auto-";
} // namespace

namespace detail {
struct Core {
    Store::Options options;
    std::unique_ptr<Storage> storage;
    std::mutex lock;
    std::condition_variable changed;
    std::deque<std::shared_ptr<Job>> waiting; // The first one is in progress when `working` is set.
    std::vector<std::shared_ptr<Job>> finished;
    bool working = false, closing = false, now = false;
    Clock::time_point lastSave = Clock::now();
    std::vector<std::string> told;
#ifndef __EMSCRIPTEN__
    std::thread worker;
#endif

    // Accessed only by the thread that processes the queue.
    struct Known {
        std::uint64_t turn = 0;
        std::int64_t at = 0;
        bool damaged = false;
    };
    std::map<std::string, std::uint64_t, std::less<>> seen; // The last turn of each slot known to the game.
    std::map<std::string, Known, std::less<>> autos;        // The contents of the autosave slots.
    std::set<std::string, std::less<>> broken;              // Slots whose current copy is damaged.
    bool scanned = false;

    // ---- Work ----
    static void fail(Job& job, Status status, std::string message) {
        job.loaded.status = status, job.loaded.message = std::move(message);
    }
    static std::vector<std::shared_ptr<Part>> all(const Parts& parts) { return parts.all; }
    void choose(Job& job) const { // Selects the oldest autosave. A pending one counts as the newest.
        auto oldest = INT64_MAX;
        for (unsigned i = 1; i <= std::max(options.autosaves, 1u); ++i) {
            auto slot = autoName + std::to_string(i);
            const auto at = autos.find(slot);
            const bool taken = std::ranges::any_of(waiting, [&](const auto& other) { return other->what == Job::What::save && other->slot == slot; });
            const auto age = taken ? INT64_MAX - 1 : at == autos.end() ? INT64_MIN : at->second.at;
            if (age < oldest)
                oldest = age, job.slot = std::move(slot);
        }
    }
    // Groups the copies by save and determines the status of each.
    std::map<std::string, std::vector<std::pair<Head, Copy>>> sorted(const std::vector<Found>& found, std::set<std::string>* slots) const {
        std::map<std::string, std::vector<std::pair<Head, Copy>>> out;
        for (const auto& one : found) {
            if (slots)
                slots->insert(one.slot);
            auto head = readHead(one.head, one.size);
            if (!head)
                continue;
            head->entry.slot = one.slot;
            if (one.turn)
                head->turn = one.turn;
            out[one.slot].emplace_back(std::move(*head), one.copy);
        }
        for (auto& [slot, copies] : out) {
            const bool bad = broken.contains(slot) || std::ranges::none_of(copies, [](const auto& c) { return c.second != Copy::before; });
            std::ranges::stable_sort(copies, std::ranges::greater(), [](const auto& c) { return c.first.turn; });
            for (auto& [head, copy] : copies)
                head.entry.status = head.entry.version > options.version ? Status::newer : bad ? Status::recovered : Status::good;
        }
        return out;
    }
    void learn(const std::vector<Found>& found) {
        autos.clear();
        std::set<std::string> slots;
        for (auto& [slot, copies] : sorted(found, &slots))
            if (slot.starts_with(autoName))
                autos[slot] = {copies[0].first.turn, copies[0].first.entry.at, false};
        for (const auto& slot : slots)
            if (slot.starts_with(autoName))
                autos.try_emplace(slot, Known{0, 0, true}); // Damaged autosaves are overwritten first.
        scanned = true;
    }
    bool verify(Job& job, Head head, const Bytes& file) const {
        std::uint64_t total = 0;
        for (const auto& part : head.parts)
            total += part.size;
        if (total > options.largest) {
            fail(job, Status::damaged, "The save \"" + job.slot + "\" claims to be larger than Options::largest");
            return false;
        }
        std::size_t at = head.end;
        std::vector<std::shared_ptr<Part>> parts;
        for (auto& stored : head.parts) {
            auto part = std::make_shared<Part>();
            part->name = std::move(stored.name), part->size = stored.size, part->done = true;
            for (std::size_t i = 0; i < stored.bytes.size(); ++i) {
                const auto piece = std::span(file).subspan(at, stored.bytes[i]);
                Bytes bytes(piece.begin(), piece.end());
                if (fingerprint(bytes) != stored.sums[i] || (options.open && !options.open(bytes)))
                    return false;
                at += piece.size();
                part->blocks.push_back({std::move(bytes), stored.pressed[i] != 0});
            }
            parts.push_back(std::move(part));
        }
        std::ranges::stable_sort(parts, {}, [](const auto& part) { return std::string_view(part->name); });
        job.loaded.parts.all = std::move(parts);
        head.entry.slot = job.slot;
        job.head = head;
        job.loaded.entry = std::move(head.entry);
        return true;
    }

    // Continues a job until it is done, waits for the storage, or the time is over. Returns true when it is done.
    bool step(Job& job, Clock::time_point until) {
        switch (job.what) {
        case Job::What::list:
            return ask(job, {}) && listed(job);
        case Job::What::remove:
        case Job::What::restore:
        case Job::What::removeAll: {
            Ask question{.what = job.what == Job::What::remove ? Ask::What::remove : job.what == Job::What::restore ? Ask::What::restore : Ask::What::removeAll,
                         .slot = job.slot};
            Answer answer;
            if (!ask(job, question, &answer))
                return false;
            if (answer.status == Status::good) {
                if (job.what == Job::What::removeAll)
                    seen.clear(), broken.clear(), autos.clear();
                else {
                    seen.erase(job.slot), broken.erase(job.slot), autos.erase(job.slot);
                    scanned = scanned && job.what == Job::What::remove; // A restored save can be an autosave.
                }
            }
            return true;
        }
        case Job::What::load:
        case Job::What::take:
            return read(job);
        case Job::What::give:
            if (job.stage == 0) {
                const auto head = readHead(job.file, job.file.size());
                if (!head || !verify(job, *head, job.file)) {
                    if (job.loaded.status == Status::good)
                        fail(job, Status::damaged, "The file is damaged or is not a save");
                    return true;
                }
                if (head->entry.version > options.version) {
                    fail(job, Status::newer, "A newer version of the game made this save");
                    return true;
                }
                job.parts = std::move(job.loaded.parts.all);
                job.stage = 1;
            }
            return write(job, until);
        case Job::What::save:
            return write(job, until);
        }
        return true;
    }
    bool asked = false;
    bool leaving = false; // Options::leaving was called.
    // Sends a request once. Returns true when the answer is available.
    bool ask(Job& job, const Ask& question, Answer* out = nullptr) {
        if (!std::exchange(asked, true))
            storage->ask(question);
        Answer own;
        auto& answer = out ? *out : own;
        if (!storage->answered(answer))
            return false;
        asked = false;
        if (answer.status != Status::good)
            fail(job, answer.status, answer.message);
        if (!out && question.what == Ask::What::scan)
            learn(answer.found), last = std::move(answer.found);
        return true;
    }
    std::vector<Found> last;

    bool listed(Job& job) {
        if (!job.loaded)
            return true;
        std::set<std::string> slots;
        for (auto& [slot, copies] : sorted(last, &slots)) {
            if (!job.silent)
                seen[slot] = copies[0].first.turn;
            job.entries.push_back(std::move(copies[0].first.entry));
            slots.erase(slot);
        }
        for (const auto& slot : slots) { // No copy of these slots is readable.
            Entry entry;
            entry.slot = slot, entry.status = Status::damaged;
            job.entries.push_back(std::move(entry));
        }
        last.clear();
        std::ranges::stable_sort(job.entries, std::ranges::greater(), &Entry::at);
        return true;
    }
    bool read(Job& job) {
        if (job.stage == 0) {
            Answer answer;
            if (!ask(job, {.what = Ask::What::scan, .slot = job.slot}, &answer))
                return false;
            if (!job.loaded)
                return true;
            auto found = sorted(answer.found, nullptr);
            job.copies = std::move(found[job.slot]);
            job.stage = 1;
            if (answer.found.empty())
                return fail(job, Status::missing, "Nothing is saved in \"" + job.slot + "\""), true;
            if (!job.copies.empty())
                seen[job.slot] = job.copies[0].first.turn;
        }
        for (; job.part < job.copies.size(); ++job.part) {
            auto& [head, copy] = job.copies[job.part];
            if (head.entry.status == Status::newer)
                return fail(job, Status::newer, "A newer version of the game made the save \"" + job.slot + "\""), true;
            Answer answer;
            if (!ask(job, {.what = Ask::What::read, .slot = job.slot, .copy = copy}, &answer))
                return false;
            const bool there = answer.status == Status::good && answer.bytes.size() == head.entry.bytes && readHead(answer.bytes, answer.bytes.size());
            job.loaded.status = Status::good, job.loaded.message.clear();
            const auto status = head.entry.status;
            if (there && verify(job, std::move(head), answer.bytes)) {
                if (copy == Copy::before || status == Status::recovered) {
                    fail(job, Status::recovered, "The newest copy of \"" + job.slot + "\" is damaged, so the previous copy was loaded");
                    job.loaded.entry.status = Status::recovered;
                }
                if (job.what == Job::What::take)
                    job.file = std::move(answer.bytes);
                return true;
            }
            if (!job.loaded)
                return true;
            if (copy != Copy::before)
                broken.insert(job.slot);
        }
        return fail(job, Status::damaged, "The save \"" + job.slot + "\" is damaged, and there is no older copy"), true;
    }
    bool write(Job& job, Clock::time_point until) {
        for (; job.part < job.parts.size(); ++job.part)
            while (!job.parts[job.part]->press())
                if (Clock::now() >= until)
                    return false;
        if (job.automatic && job.slot.empty()) {
            if (!scanned && !ask(job, {}))
                return false;
            if (!job.loaded)
                return true;
        }
        if (!arrange(job))
            return true;
        const auto question = toWrite(job);
        Answer answer;
        if (!ask(job, question, &answer))
            return false;
        if (answer.status == Status::changed && job.automatic && ++job.tries < 4) { // Another instance used this autosave slot. Tries the next one.
            scanned = false;
            job.loaded.status = Status::good, job.loaded.message.clear();
            job.slot.clear(), job.start.clear();
            return write(job, until);
        }
        if (answer.status == Status::noSpace) {
            std::uint64_t total = 0;
            for (const auto& piece : question.pieces)
                total += piece.size();
            fail(job, Status::noSpace, "There is no space for the save. It needs " + size(total));
        }
        if (answer.status == Status::good) {
            seen[job.slot] = answer.turn;
            broken.erase(job.slot);
            if (job.slot.starts_with(autoName))
                autos[job.slot] = {answer.turn, job.head.entry.at, false};
            job.loaded.entry.slot = job.slot;
        }
        return true;
    }
    Ask toWrite(const Job& job) const {
        Ask out{.what = Ask::What::write, .slot = job.slot, .turn = job.head.turn, .version = options.version, .force = job.force,
                .backup = options.backup, .damaged = broken.contains(job.slot), .now = now};
        if (const auto at = seen.find(job.slot); at != seen.end())
            out.seen = at->second;
        out.pieces.emplace_back(job.start);
        std::size_t i = 0;
        for (const auto& part : job.parts)
            for (const auto& block : part->blocks)
                out.pieces.emplace_back(options.seal ? job.sealed[i++] : block.bytes);
        return out;
    }
    // Assigns the slot and creates the header after all blocks are done. `before` is the turn of an earlier pending
    // write.
    bool arrange(Job& job, std::uint64_t before = 0) {
        if (!job.start.empty())
            return true;
        if (job.slot.empty()) {
            choose(job);
            if (const auto at = autos.find(job.slot); at != autos.end() && !at->second.damaged)
                seen[job.slot] = at->second.turn;
        }
        auto& head = job.head;
        head.parts.clear(), job.sealed.clear();
        std::uint64_t total = 0;
        for (const auto& part : job.parts) {
            auto& stored = head.parts.emplace_back();
            stored.name = part->name, stored.size = part->size, total += part->size;
            for (const auto& block : part->blocks) {
                const Bytes* bytes = &block.bytes;
                if (options.seal) {
                    options.seal(job.sealed.emplace_back(block.bytes));
                    bytes = &job.sealed.back();
                }
                stored.bytes.push_back(std::uint32_t(bytes->size()));
                stored.sums.push_back(fingerprint(*bytes));
                stored.pressed.push_back(block.pressed);
            }
        }
        if (total > options.largest)
            return fail(job, Status::noSpace, "The save has " + size(total) + ", which is more than Options::largest"), false;
        if (const auto at = seen.find(job.slot); at != seen.end())
            before = std::max(before, at->second);
        head.turn = std::max(std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()), before + 1);
        head.entry.version = options.version;
        job.start = writeHead(head);
        return true;
    }

    // ---- Browser and native scheduling ----
#ifdef __EMSCRIPTEN__
    void work(Clock::time_point until) {
        while (!waiting.empty()) {
            working = true;
            const auto job = waiting.front();
            if (!step(*job, until))
                return;
            waiting.pop_front();
            working = false;
            finished.push_back(job);
            if (Clock::now() >= until)
                return;
        }
    }
    void start() {}
    void finish() { // The page may be closing. Starts one write and stores small copies of all pending saves.
        now = true;
        work(Clock::time_point::max());
        std::map<std::string, std::uint64_t> before;
        for (const auto& job : waiting) {
            std::uint64_t total = 0;
            for (const auto& part : job->parts)
                total += part->size;
            if (job->what != Job::What::save || total > largestLate || (job->slot.empty() && !scanned))
                continue;
            for (const auto& part : job->parts)
                while (!part->press()) {}
            if (!arrange(*job, job->slot.empty() ? 0 : before[job->slot]))
                continue;
            auto& other = before[job->slot];
            storage->late(toWrite(*job), other);
            other = job->head.turn;
        }
        now = false;
    }
    void stop() { finish(); }
#else
    void start() {
        worker = std::thread([this] {
            std::unique_lock hold(lock);
            for (;;) {
                changed.wait(hold, [&] { return closing || !waiting.empty(); });
                if (waiting.empty())
                    return;
                working = true;
                const auto job = waiting.front();
                hold.unlock();
                while (!step(*job, Clock::time_point::max())) {}
                hold.lock();
                waiting.pop_front();
                working = false;
                finished.push_back(job);
                changed.notify_all();
            }
        });
    }
    void wait() {
        std::unique_lock hold(lock);
        changed.wait(hold, [&] { return waiting.empty(); });
    }
    void stop() {
        {
            const std::scoped_lock hold(lock);
            closing = true;
        }
        changed.notify_all();
        worker.join();
    }
#endif
    void add(std::shared_ptr<Job> job) {
        const bool writes = job->what == Job::What::save;
        if (!goodName(job->slot) && !(job->slot.empty() && (job->automatic || job->what == Job::What::list || job->what == Job::What::removeAll))) {
            fail(*job, Status::unavailable, "\"" + job->slot.substr(0, 80) + "\" is not a valid slot name. Use 1 to 64 lowercase letters, digits, - and _, and no Windows device name such as con");
            const std::scoped_lock hold(lock);
            finished.push_back(std::move(job));
            return;
        }
        {
            const std::scoped_lock hold(lock);
            for (std::size_t i = working ? 1 : 0; writes && i < waiting.size();)
                if (auto& other = *waiting[i]; other.what == Job::What::save && other.slot == job->slot && other.automatic == job->automatic) {
                    fail(other, Status::replaced, "A newer save for the same slot replaced this one");
                    finished.push_back(waiting[i]);
                    waiting.erase(waiting.begin() + std::ptrdiff_t(i));
                } else
                    ++i;
            waiting.push_back(std::move(job));
        }
        changed.notify_all();
    }
    void tell(const std::string& message) { // Logs each message once, in case the application ignores the result.
        if (std::ranges::find(told, message) != told.end() || told.size() >= 100)
            return;
        told.push_back(message);
        std::fprintf(stderr, "Save: %s\n", message.c_str());
    }
};
} // namespace detail

Store::Store(Options options) : core(std::make_unique<Core>()) {
    if (options.game.empty())
        throw std::invalid_argument("Store::Options::game is empty. Saves are found by the name of the game");
    core->options = std::move(options);
    auto* c = core.get();
    core->storage = core->options.memory ? openMemory() : openStorage(
        core->options,
        [c] {
#ifdef __EMSCRIPTEN__
            c->now = true;
            c->work(Clock::time_point::max());
            c->now = false;
#else
            (void)c;
#endif
        },
        [this] { leave(); });
    auto job = std::make_shared<Job>(); // Determines the existing autosaves before the first one is written.
    job->silent = true;
    core->add(std::move(job));
    core->start();
}
Store::~Store() {
    core->stop();
}

void Store::save(std::string_view slot, const Parts& parts, Facts facts, Done done, bool force) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::save, job->slot = slot, job->parts = Core::all(parts), job->force = force;
    static_cast<Facts&>(job->head.entry) = std::move(facts);
    job->head.entry.at = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (done)
        job->done = [done = std::move(done)](Job& j) { done(j.loaded); };
    core->add(std::move(job));
}
void Store::autosave(const Parts& parts, Facts facts, Done done) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::save, job->parts = Core::all(parts), job->automatic = true;
    static_cast<Facts&>(job->head.entry) = std::move(facts);
    job->head.entry.kind = Kind::automatic;
    job->head.entry.at = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (done)
        job->done = [done = std::move(done)](Job& j) { done(j.loaded); };
    core->add(std::move(job));
}
void Store::load(std::string_view slot, std::function<void(Loaded&)> done) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::load, job->slot = slot;
    job->done = [done = std::move(done)](Job& j) { done(j.loaded); };
    core->add(std::move(job));
}
void Store::list(std::function<void(const Result&, std::span<const Entry>)> done) {
    auto job = std::make_shared<Job>();
    job->done = [done = std::move(done)](Job& j) { done(j.loaded, j.entries); };
    core->add(std::move(job));
}
void Store::remove(std::string_view slot, Done done) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::remove, job->slot = slot;
    if (done)
        job->done = [done = std::move(done)](Job& j) { done(j.loaded); };
    core->add(std::move(job));
}
void Store::restore(std::string_view slot, Done done) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::restore, job->slot = slot;
    if (done)
        job->done = [done = std::move(done)](Job& j) { done(j.loaded); };
    core->add(std::move(job));
}
void Store::removeAll(Done done) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::removeAll;
    if (done)
        job->done = [done = std::move(done)](Job& j) { done(j.loaded); };
    core->add(std::move(job));
}
void Store::take(std::string_view slot, std::function<void(const Result&, Bytes)> done) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::take, job->slot = slot;
    job->done = [done = std::move(done)](Job& j) { done(j.loaded, std::move(j.file)); };
    core->add(std::move(job));
}
void Store::give(std::string_view slot, Bytes file, Done done) {
    auto job = std::make_shared<Job>();
    job->what = Job::What::give, job->slot = slot, job->file = std::move(file);
    if (done)
        job->done = [done = std::move(done)](Job& j) { done(j.loaded); };
    core->add(std::move(job));
}

void Store::update() {
#ifdef __EMSCRIPTEN__
    core->work(Clock::now() + std::chrono::milliseconds(2));
#endif
    std::vector<std::shared_ptr<Job>> ready;
    {
        const std::scoped_lock hold(core->lock);
        ready.swap(core->finished);
    }
    for (const auto& job : ready) {
        const bool good = bool(job->loaded);
        if (good && job->what == Job::What::save) {
            core->lastSave = Clock::now();
            if (core->options.persist && job->head.entry.kind != Kind::automatic)
                core->storage->persist();
        }
        if (job->done)
            job->done(*job);
        else if (!good && job->loaded.status != Status::replaced && !job->silent)
            core->tell(job->loaded.message);
    }
}
void Store::finish() {
#ifdef __EMSCRIPTEN__
    core->finish();
#else
    core->wait();
    update();
#endif
}
void Store::leave() {
    if (!core->leaving && core->options.leaving)
        core->options.leaving();
    core->leaving = true; // A browser can interrupt this call and make it again.
    finish();
    core->leaving = false;
}
bool Store::busy() const {
    const std::scoped_lock hold(core->lock);
    return std::ranges::any_of(core->waiting, [](const auto& job) { return job->what != Job::What::load && job->what != Job::What::list && job->what != Job::What::take; });
}
double Store::sinceSave() const {
    return std::chrono::duration<double>(Clock::now() - core->lastSave).count();
}
std::filesystem::path Store::folder() const {
    return core->storage->folder();
}
bool Store::persistent() const {
    return core->storage->persistent();
}
} // namespace raysynapse::save
