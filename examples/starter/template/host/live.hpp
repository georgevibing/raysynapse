#pragma once
// Protocol between ./dev and a running game. ./dev writes a small text file and the game answers in
// a second one. A packaged game gets no file and skips all of this.
//
// Line 1 is a number that grows with every message. Then one command per line.
//   reload all       a shader changed, and perhaps models too
//   reload models    a model or the list of models changed
//   reload look      only values in game.json changed
//   reload sounds    a file in sounds/ changed
//   problem <text>   the last save could not be used. \n separates lines
//   clear            the next save was fine
//   quit <file>      write Game::save() there and close, before a restart

#include "game.hpp"

#include <fstream>
#include <iterator>
#include <system_error>

namespace host {
class Live {
    std::filesystem::path file;
    std::filesystem::file_time_type stamp{};
    long long serial = -1, answered = -1;
    std::string outcome;

    static std::string lines(std::string text) {
        for (std::size_t at = 0; (at = text.find("\\n", at)) != text.npos;)
            text.replace(at, 2, "\n");
        return text;
    }

  public:
    Live() = default;
    explicit Live(std::filesystem::path commands) : file(std::move(commands)) {}

    // Call before update. Returns false when the game should close.
    bool poll(Game& game) {
        if (file.empty())
            return true;
        std::error_code missing;
        const auto now = std::filesystem::last_write_time(file, missing);
        if (missing || now == stamp)
            return true;
        std::ifstream in(file);
        long long number = 0;
        if (!(in >> number) || number == serial)
            return true; // Still being written, or already handled.
        stamp = now, serial = number, outcome = "ok";
        bool open = true;
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            const auto space = line.find(' ');
            const auto word = line.substr(0, space), rest = space == line.npos ? std::string() : line.substr(space + 1);
            if (word == "reload") {
                try {
                    game.reload(rest == "look" ? Saved::values : rest == "models" ? Saved::models : rest == "sounds" ? Saved::sounds : Saved::shaders);
                    game.problem.clear();
                } catch (const Lost&) {
                    throw;
                } catch (const std::exception& error) {
                    // The previous state stays active. Report the reason on screen and to ./dev.
                    game.problem = error.what();
                    outcome = "failed " + game.problem;
                }
            } else if (word == "problem") {
                game.problem = lines(rest);
            } else if (word == "clear") {
                game.problem.clear();
            } else if (word == "quit") {
                std::ofstream out(rest);
                for (const float value : game.save())
                    out << value << ' ';
                open = false;
            }
        }
        return open;
    }
    // Call after draw. Tells ./dev that the frame with the change is on screen.
    void drawn() {
        if (file.empty() || answered == serial)
            return;
        answered = serial;
        const auto shown = file.string() + ".shown";
        {
            std::ofstream out(shown + ".part");
            out << serial << ' ' << outcome << '\n';
        }
        std::error_code ignored;
        std::filesystem::rename(shown + ".part", shown, ignored);
    }
    // Values saved by quit, for Game::restore after the restart.
    static std::vector<float> saved(const std::filesystem::path& from) {
        std::ifstream in(from);
        return {std::istream_iterator<float>(in), {}};
    }
};
} // namespace host
