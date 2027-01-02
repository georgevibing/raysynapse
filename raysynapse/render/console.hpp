#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

// In-game log and developer console. See docs/console.md.
namespace raysynapse::render {

enum class LogLevel : std::uint8_t { detail, info, warning, error };
[[nodiscard]] inline const char* logLevelName(LogLevel level) {
    constexpr std::array names{"detail", "info", "warning", "error"};
    return names[std::min(std::size_t(level), names.size() - 1)];
}

struct LogLine {
    std::uint64_t number = 0; // Counts all lines since the log was created.
    double seconds = 0;       // Since the log was created.
    LogLevel level = LogLevel::info;
    std::string topic, text;
    unsigned repeats = 1; // Number of consecutive occurrences.
};

namespace detail {
inline void appendQuoted(std::string& out, std::string_view text) { // As a JSON string.
    out += '"';
    for (const char c : text)
        if (c == '"' || c == '\\')
            out += '\\', out += c;
        else if (static_cast<unsigned char>(c) < 32) {
            char code[8];
            std::snprintf(code, sizeof(code), "\\u%04x", unsigned(static_cast<unsigned char>(c)));
            out += code;
        } else
            out += c;
    out += '"';
}
} // namespace detail

// Keeps the most recent lines and forwards each new one to a sink. Thread-safe. The renderer writes to the
// active log. Without a sink, warnings and errors go to stderr.
class Log {
  public:
    using Sink = std::function<void(const LogLine&)>;
    explicit Log(std::size_t lines = 500) : room(std::max<std::size_t>(1, lines)) {}
    ~Log() { stop(); }
    Log(const Log&) = delete;
    Log& operator=(const Log&) = delete;

    void start() { current().store(this); } // Makes this the active log.
    void stop() {
        Log* own = this;
        current().compare_exchange_strong(own, nullptr);
    }
    [[nodiscard]] static Log* active() { return current().load(); }

    void write(LogLevel level, std::string_view topic, std::string_view text) {
        const std::lock_guard guard(mutex);
        const auto asked = least.find(topic);
        if (level < (asked == least.end() ? everything : asked->second))
            return;
        const auto seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - began).count();
        if (!lines.empty() && lines.back().level == level && lines.back().topic == topic && lines.back().text == text) {
            ++lines.back().repeats;
            lines.back().seconds = seconds;
            return; // Repeats are not forwarded.
        }
        if (lines.size() == room)
            lines.pop_front();
        lines.push_back({++count, seconds, level, std::string(topic), std::string(text)});
        if (sink)
            sink(lines.back());
        else if (level >= LogLevel::warning)
            print(topic, text);
    }
    // Minimum level for a topic. Without a topic it applies to all topics that have no level of their own.
    void show(LogLevel from, std::string_view topic = {}) {
        const std::lock_guard guard(mutex);
        if (topic.empty())
            everything = from;
        else
            least.insert_or_assign(std::string(topic), from);
    }
    // Sink for new lines, for example a file or a crash reporter. Calls are serialized and run on the writing
    // thread. The sink must not write to this log. A repeated line is forwarded once.
    void pass(Sink to) {
        const std::lock_guard guard(mutex);
        sink = std::move(to);
    }
    // The most recent lines, oldest first.
    [[nodiscard]] std::vector<LogLine> last(std::size_t most = SIZE_MAX, LogLevel from = LogLevel::detail) const {
        const std::lock_guard guard(mutex);
        std::vector<LogLine> out;
        for (auto line = lines.rbegin(); line != lines.rend() && out.size() < most; ++line)
            if (line->level >= from)
                out.push_back(*line);
        std::ranges::reverse(out);
        return out;
    }
    void clear() {
        const std::lock_guard guard(mutex);
        lines.clear();
    }
    [[nodiscard]] std::string json(std::size_t most = SIZE_MAX, LogLevel from = LogLevel::detail) const {
        std::string out = "[";
        for (const auto& line : last(most, from)) {
            char numbers[80];
            std::snprintf(numbers, sizeof(numbers), "%s{\"number\":%llu,\"seconds\":%.3f,\"level\":\"%s\",\"topic\":", out.size() > 1 ? "," : "",
                          static_cast<unsigned long long>(line.number), line.seconds, logLevelName(line.level));
            out += numbers;
            detail::appendQuoted(out, line.topic);
            out += ",\"text\":";
            detail::appendQuoted(out, line.text);
            out += ",\"repeats\":" + std::to_string(line.repeats) + "}";
        }
        return out + "]";
    }

    static void print(std::string_view topic, std::string_view text) {
        std::fprintf(stderr, "%.*s: %.*s\n", int(topic.size()), topic.data(), int(text.size()), text.data());
    }

  private:
    static std::atomic<Log*>& current() {
        static std::atomic<Log*> log{nullptr};
        return log;
    }
    mutable std::mutex mutex;
    std::deque<LogLine> lines;
    std::map<std::string, LogLevel, std::less<>> least;
    LogLevel everything = LogLevel::info;
    Sink sink;
    std::size_t room;
    std::uint64_t count = 0;
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
};

// Writes to the active log.
inline void writeLog(LogLevel level, std::string_view topic, std::string_view text) {
    if (auto* const active = Log::active())
        active->write(level, topic, text);
    else if (level >= LogLevel::warning)
        Log::print(topic, text);
}

struct ConsoleRange {
    double low = -INFINITY, high = INFINITY;
};
// Named settings and commands for a console line, a file, a script or a tool:
//   fog.density 0.02     sets a value     fog.density      prints value and help
//   spawn crate 3        runs a command   help fog         searches the entries
// Not thread-safe. Referenced variables must outlive their entries.
class Console {
  public:
    using Words = std::span<const std::string>;
    struct Entry {
        std::string help;
        std::function<std::string()> read;          // Current value. Empty for commands.
        std::function<std::string(Words)> run;      // Sets the value or runs the command. Returns the reply.
        std::function<std::vector<std::string>()> choices; // Completion candidates. May be empty.
        std::string kind, first;                    // "number", "switch", "text", "choice" or "command".
        ConsoleRange range;
    };

    Console();
    ~Console() { stop(); }
    Console(const Console&) = delete;
    Console& operator=(const Console&) = delete;

    // Makes this the active console for external tools, such as window.game.console in the starter's page.
    void start() { current() = this; }
    void stop() {
        if (current() == this)
            current() = nullptr;
    }
    [[nodiscard]] static Console* active() { return current(); }

    // Registers a variable as a setting. `changed` is called after each change. Names may contain dots:
    // "sun.height".
    void add(std::string name, bool& value, std::string help = {}, std::function<void()> changed = {});
    void add(std::string name, float& value, std::string help = {}, ConsoleRange range = {}, std::function<void()> changed = {});
    void add(std::string name, int& value, std::string help = {}, ConsoleRange range = {}, std::function<void()> changed = {});
    void add(std::string name, std::string& value, std::string help = {}, std::function<void()> changed = {});
    // A setting with named values, for example an enum.
    template <class T>
    void add(std::string name, T& value, std::vector<std::pair<std::string, T>> names, std::string help = {}, std::function<void()> changed = {});
    // Registers a command. The returned text is the reply. An exception is reported as the reply.
    void command(std::string name, std::string help, std::function<std::string(Words)> work,
                 std::function<std::vector<std::string>()> choices = {});
    void remove(std::string_view name); // Required before the referenced variable is destroyed.

    // Runs one or more commands, separated by ';' or line breaks. '#' starts a comment. `good` receives
    // whether all succeeded.
    std::string run(std::string_view line, bool* good = nullptr);
    // Completions for the last word, best match first.
    [[nodiscard]] std::vector<std::string> suggest(std::string_view line, std::size_t most = 8) const;
    // Commands that restore every setting that differs from its initial value. Can be saved and passed to
    // run().
    [[nodiscard]] std::string changes() const;
    [[nodiscard]] const std::map<std::string, Entry, std::less<>>& entries() const { return all; }
    [[nodiscard]] std::string json() const; // All settings and commands.

  private:
    struct Bad : std::runtime_error {
        using std::runtime_error::runtime_error;
    };
    static Console*& current() {
        static Console* console = nullptr;
        return console;
    }
    std::map<std::string, Entry, std::less<>> all;
    void setting(std::string name, Entry entry);
    template <class T> void number(std::string name, T& value, std::string help, ConsoleRange range, std::function<void()> changed);
    std::string one(const std::vector<std::string>& words);
    [[nodiscard]] std::string describe(const std::string& name, const Entry& entry) const;
    [[nodiscard]] std::string nearest(std::string_view name) const;
    static std::vector<std::vector<std::string>> split(std::string_view text);
    static std::string quoted(const std::string& word);
    template <class T> static std::string text(T value) {
        char out[48];
        const auto end = std::to_chars(out, out + sizeof(out), value).ptr;
        return {out, end};
    }
};

// ---- Implementation ----

inline Console::Console() {
    command("help", "Lists settings and commands. help WORD lists those with the word", [this](Words words) {
        std::string out;
        for (const auto& [name, entry] : all)
            if (words.empty() || name.find(words[0]) != std::string::npos || entry.help.find(words[0]) != std::string::npos)
                out += (out.empty() ? "" : "\n") + describe(name, entry);
        return out.empty() ? "Nothing has \"" + words[0] + "\"" : out;
    });
    command("reset", "Restores the initial value: reset NAME, or reset all", [this](Words words) -> std::string {
        if (words.empty())
            throw Bad("Name a setting: reset NAME, or reset all");
        std::vector<std::string> names;
        for (const auto& [name, entry] : all)
            if (entry.read && (words[0] == "all" || words[0] == name))
                names.push_back(name);
        if (names.empty() && words[0] != "all")
            throw Bad("No setting is called \"" + words[0] + "\"" + nearest(words[0]));
        for (const auto& name : names)
            if (const auto& entry = all.at(name); entry.read() != entry.first)
                entry.run(std::array{entry.first});
        return words[0] == "all" ? "All settings have their initial values" : describe(names[0], all.at(names[0]));
    });
    command("toggle", "Turns a switch on or off: toggle NAME", [this](Words words) -> std::string {
        const auto found = words.empty() ? all.end() : all.find(words[0]);
        if (found == all.end() || found->second.kind != "switch")
            throw Bad(words.empty() ? "Name a setting: toggle NAME" : "\"" + words[0] + "\" is not an on/off setting");
        return found->second.run(std::array<std::string, 1>{found->second.read() == "on" ? "off" : "on"});
    });
    command("changes", "Lists the settings that differ from their initial values", [this](Words) {
        auto out = changes();
        if (!out.empty())
            out.pop_back();
        return out.empty() ? "All settings have their initial values" : out;
    });
    command("log", "Shows the latest messages. log TOPIC LEVEL sets the lowest level to keep for a topic: detail, info, warning or error", [](Words words) -> std::string {
        auto* const active = Log::active();
        if (!active)
            throw Bad("No log is running");
        if (words.size() >= 2) {
            for (const auto level : {LogLevel::detail, LogLevel::info, LogLevel::warning, LogLevel::error})
                if (words[1] == logLevelName(level)) {
                    active->show(level, words[0] == "all" ? std::string_view() : std::string_view(words[0]));
                    return words[0] + " from " + words[1] + " on";
                }
            throw Bad("A level is detail, info, warning or error");
        }
        std::string out;
        for (const auto& line : active->last(20))
            if (words.empty() || line.topic == words[0])
                out += (out.empty() ? "" : "\n") + std::string(logLevelName(line.level)) + " " + line.topic + ": " + line.text;
        return out.empty() ? "The log is empty" : out;
    });
}
inline void Console::setting(std::string name, Entry entry) {
    if (name.empty() || name.find_first_of(" \t\n\r;#\"") != std::string::npos)
        throw std::invalid_argument("A name in the console has no spaces, quotes, ';' or '#': \"" + name + "\"");
    if (all.contains(name))
        throw std::invalid_argument("The console already has \"" + name + "\". Remove it first");
    if (entry.read)
        entry.first = entry.read();
    all.emplace(std::move(name), std::move(entry));
}
inline void Console::remove(std::string_view name) {
    if (const auto found = all.find(name); found != all.end())
        all.erase(found);
}
inline void Console::add(std::string name, bool& value, std::string help, std::function<void()> changed) {
    setting(std::move(name), {.help = std::move(help), .read = [&value] { return std::string(value ? "on" : "off"); },
                              .run = [&value, changed = std::move(changed)](Words words) -> std::string {
                                  const auto& word = words[0];
                                  const bool on = word == "on" || word == "true" || word == "1" || word == "yes";
                                  if (!on && word != "off" && word != "false" && word != "0" && word != "no")
                                      throw Bad("Use on or off, not \"" + word + "\"");
                                  value = on;
                                  if (changed)
                                      changed();
                                  return on ? "on" : "off";
                              },
                              .choices = [] { return std::vector<std::string>{"on", "off"}; }, .kind = "switch", .first = {}, .range = {}});
}
template <class T>
void Console::number(std::string name, T& value, std::string help, ConsoleRange range, std::function<void()> changed) {
    if (!(range.low <= range.high))
        throw std::invalid_argument("The range of \"" + name + "\" is empty");
    setting(std::move(name), {.help = std::move(help), .read = [&value] { return text(value); },
                              .run = [&value, range, changed = std::move(changed)](Words words) -> std::string {
                                  T next{};
                                  const auto& word = words[0];
                                  const auto* const end = word.data() + word.size();
                                  const auto [stopped, problem] = std::from_chars(word.data() + (word.starts_with('+') ? 1 : 0), end, next);
                                  if (problem != std::errc() || stopped != end || !std::isfinite(double(next)))
                                      throw Bad("\"" + word + "\" is not a valid " + (std::is_integral_v<T> ? "whole number" : "number"));
                                  if (double(next) < range.low || double(next) > range.high)
                                      throw Bad(word + " is outside " + text(range.low) + " to " + text(range.high));
                                  value = next;
                                  if (changed)
                                      changed();
                                  return text(value);
                              },
                              .choices = {}, .kind = "number", .first = {}, .range = range});
}
inline void Console::add(std::string name, float& value, std::string help, ConsoleRange range, std::function<void()> changed) {
    number(std::move(name), value, std::move(help), range, std::move(changed));
}
inline void Console::add(std::string name, int& value, std::string help, ConsoleRange range, std::function<void()> changed) {
    number(std::move(name), value, std::move(help), range, std::move(changed));
}
inline void Console::add(std::string name, std::string& value, std::string help, std::function<void()> changed) {
    setting(std::move(name), {.help = std::move(help), .read = [&value] { return value; },
                              .run = [&value, changed = std::move(changed)](Words words) {
                                  value.clear();
                                  for (const auto& word : words)
                                      value += (value.empty() ? "" : " ") + word;
                                  if (changed)
                                      changed();
                                  return value;
                              },
                              .choices = {}, .kind = "text", .first = {}, .range = {}});
}
template <class T>
void Console::add(std::string name, T& value, std::vector<std::pair<std::string, T>> names, std::string help, std::function<void()> changed) {
    if (names.empty())
        throw std::invalid_argument("\"" + name + "\" needs a choice");
    const auto list = std::make_shared<const std::vector<std::pair<std::string, T>>>(std::move(names));
    const auto choices = [list] {
        std::vector<std::string> out;
        for (const auto& choice : *list)
            out.push_back(choice.first);
        return out;
    };
    setting(std::move(name), {.help = std::move(help),
                              .read = [&value, list] {
                                  for (const auto& [word, meaning] : *list)
                                      if (meaning == value)
                                          return word;
                                  return std::string("?");
                              },
                              .run = [&value, list, changed = std::move(changed)](Words words) -> std::string {
                                  std::string known;
                                  for (const auto& [word, meaning] : *list) {
                                      if (word == words[0]) {
                                          value = meaning;
                                          if (changed)
                                              changed();
                                          return word;
                                      }
                                      known += (known.empty() ? "" : ", ") + word;
                                  }
                                  throw Bad("\"" + words[0] + "\" is not valid. Use one of: " + known);
                              },
                              .choices = choices, .kind = "choice", .first = {}, .range = {}});
}
inline void Console::command(std::string name, std::string help, std::function<std::string(Words)> work,
                             std::function<std::vector<std::string>()> choices) {
    if (!work)
        throw std::invalid_argument("\"" + name + "\" does nothing");
    setting(std::move(name), {.help = std::move(help), .read = {}, .run = std::move(work), .choices = std::move(choices), .kind = "command", .first = {}, .range = {}});
}
inline std::string Console::describe(const std::string& name, const Entry& entry) const {
    auto out = name;
    if (entry.read)
        out += " " + quoted(entry.read());
    if (entry.kind == "number" && (std::isfinite(entry.range.low) || std::isfinite(entry.range.high)))
        out += "  (" + text(entry.range.low) + " to " + text(entry.range.high) + ")";
    else if (entry.kind == "choice") {
        out += "  (";
        for (const auto& choice : entry.choices())
            out += (out.ends_with('(') ? "" : ", ") + choice;
        out += ")";
    }
    return entry.help.empty() ? out : out + "  " + entry.help;
}
inline std::string Console::one(const std::vector<std::string>& words) {
    const auto found = all.find(words[0]);
    if (found == all.end())
        throw Bad("There is no setting or command \"" + words[0] + "\"" + nearest(words[0]));
    const auto& [name, entry] = *found;
    if (entry.read && words.size() == 1)
        return describe(name, entry);
    if (entry.read && entry.kind != "text" && words.size() > 2)
        throw Bad(name + " takes one value");
    // The entry may remove itself.
    const auto work = entry.run;
    const auto title = entry.read ? name + " " : std::string();
    return title + work(Words(words).subspan(1));
}
inline std::string Console::run(std::string_view line, bool* good) {
    std::string out;
    if (good)
        *good = true;
    for (const auto& words : split(line)) {
        std::string answer;
        try {
            answer = one(words);
        } catch (const std::exception& problem) {
            answer = problem.what();
            if (good)
                *good = false;
        }
        if (!answer.empty())
            out += (out.empty() ? "" : "\n") + answer;
    }
    return out;
}
inline std::vector<std::vector<std::string>> Console::split(std::string_view line) {
    std::vector<std::vector<std::string>> out;
    std::vector<std::string> words;
    std::string word;
    bool inside = false, begun = false, comment = false;
    const auto endWord = [&] {
        if (begun)
            words.push_back(std::exchange(word, {}));
        begun = false;
    };
    const auto endLine = [&] {
        endWord();
        if (!words.empty())
            out.push_back(std::exchange(words, {}));
    };
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (comment) {
            comment = c != '\n';
            continue;
        }
        if (inside) {
            if (c == '\\' && i + 1 < line.size() && (line[i + 1] == '"' || line[i + 1] == '\\'))
                word += line[++i];
            else if (c == '"')
                inside = false;
            else
                word += c;
        } else if (c == '"')
            inside = begun = true;
        else if (c == '\n' || c == ';')
            endLine();
        else if (c == '#')
            comment = true, endLine();
        else if (c == ' ' || c == '\t' || c == '\r')
            endWord();
        else
            begun = true, word += c;
    }
    endLine();
    return out;
}
inline std::string Console::quoted(const std::string& word) {
    if (!word.empty() && word.find_first_of(" \t\n\r;#\"\\") == std::string::npos)
        return word;
    std::string out = "\"";
    for (const char c : word)
        out += c == '"' || c == '\\' ? std::string{'\\', c} : std::string{c};
    return out + '"';
}
// The name with the smallest edit distance, if it is close.
inline std::string Console::nearest(std::string_view name) const {
    std::string best;
    std::size_t fewest = std::max<std::size_t>(2, name.size() / 3) + 1;
    for (const auto& [other, entry] : all) {
        std::vector<std::size_t> row(other.size() + 1);
        for (std::size_t j = 0; j < row.size(); ++j)
            row[j] = j;
        for (std::size_t i = 1; i <= name.size(); ++i) {
            auto before = std::exchange(row[0], i);
            for (std::size_t j = 1; j < row.size(); ++j) {
                const auto change = before + (name[i - 1] != other[j - 1]);
                before = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1, change});
            }
        }
        if (row.back() < fewest)
            fewest = row.back(), best = other;
    }
    return best.empty() ? std::string() : ". Did you mean \"" + best + "\"?";
}
inline std::vector<std::string> Console::suggest(std::string_view line, std::size_t most) const {
    if (const auto last = line.find_last_of(";\n"); last != std::string_view::npos)
        line = line.substr(last + 1);
    line.remove_prefix(std::min(line.find_first_not_of(' '), line.size()));
    std::vector<std::string> pool, out;
    std::string_view begun = line;
    if (const auto space = line.find(' '); space == std::string_view::npos) {
        for (const auto& entry : all)
            pool.push_back(entry.first);
    } else {
        const auto name = line.substr(0, space);
        begun = line.substr(line.find_last_of(' ') + 1);
        const auto found = all.find(name);
        if (found != all.end() && found->second.choices)
            pool = found->second.choices();
        else if (name == "help" || name == "reset" || name == "toggle")
            for (const auto& [other, entry] : all)
                if (name == "help" || (name == "reset" && entry.read) || entry.kind == "switch")
                    pool.push_back(other);
    }
    // Prefix matches first, then matches elsewhere in the word.
    for (const bool front : {true, false})
        for (const auto& word : pool)
            if (const auto at = word.find(begun); out.size() < most && at != std::string::npos && (at == 0) == front)
                out.push_back(word);
    return out;
}
inline std::string Console::changes() const {
    std::string out;
    for (const auto& [name, entry] : all)
        if (entry.read)
            if (const auto now = entry.read(); now != entry.first)
                out += name + " " + quoted(now) + "\n";
    return out;
}
inline std::string Console::json() const {
    std::string out = "{";
    for (const auto& [name, entry] : all) {
        out += out.size() > 1 ? "," : "";
        detail::appendQuoted(out, name);
        out += ":{\"kind\":\"" + entry.kind + "\"";
        if (entry.read) {
            out += ",\"value\":";
            const auto value = entry.read();
            if (entry.kind == "number")
                out += value.find_first_of("ni") == std::string::npos ? value : "null"; // JSON has no NaN or infinity.
            else if (entry.kind == "switch")
                out += value == "on" ? "true" : "false";
            else
                detail::appendQuoted(out, value);
            out += ",\"changed\":" + std::string(value != entry.first ? "true" : "false");
        }
        if (std::isfinite(entry.range.low))
            out += ",\"low\":" + text(entry.range.low);
        if (std::isfinite(entry.range.high))
            out += ",\"high\":" + text(entry.range.high);
        if (entry.kind == "choice") {
            out += ",\"choices\":[";
            for (const auto& choice : entry.choices())
                out += out.ends_with('[') ? "" : ",", detail::appendQuoted(out, choice);
            out += "]";
        }
        out += ",\"help\":";
        detail::appendQuoted(out, entry.help);
        out += "}";
    }
    return out + "}";
}

} // namespace raysynapse::render
