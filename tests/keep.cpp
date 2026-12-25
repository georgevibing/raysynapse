// The texts that a new game keeps on Windows, written and read for real.
#include <cstdio>
#include <string>
#include <string_view>
namespace host {
inline bool quiet = false;
}
#define GAME_TITLE "Kept: \"a test\"?"
#include "../examples/starter/template/host/keep.hpp"

int main() {
    int failures = 0;
    const auto check = [&](bool good, const char* what) {
        if (!good)
            std::fprintf(stderr, "FAILED: %s\n", what), ++failures;
    };
    const auto file = host::detail::keptAt("con/trols");
    check(file.filename() == L"con_trols.txt" && file.parent_path().filename() == L"Kept_ _a test__", "safe names");
    std::error_code error;
    std::filesystem::remove(file, error);
    check(host::kept("con/trols").empty(), "nothing at first");
    const std::string text = "controls 1\nbind jump: KeyF\n\xC3\xA9\xE2\x82\xAC\r\n";
    check(host::keep("con/trols", text) && host::kept("con/trols") == text, "the same bytes");
    check(host::keep("con/trols", "short") && host::kept("con/trols") == "short", "a new text takes the place of the old one");
    check(!std::filesystem::exists(file.wstring() + L".new"), "nothing is left behind");
    host::quiet = true;
    check(!host::keep("con/trols", "a test run") && host::kept("con/trols").empty(), "scripted runs keep and find nothing");
    host::quiet = false;
    check(host::kept("con/trols") == "short", "and leave the player's text alone");
    std::filesystem::remove(file, error);
    std::filesystem::remove(file.parent_path(), error); // Only when it is empty.
    if (!failures)
        std::puts("Kept texts passed");
    return failures;
}
