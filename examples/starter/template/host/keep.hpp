// How host::keep and host::kept store small texts. Only the file with the loop includes this, after all others.
#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <emscripten/em_js.h>
#endif

#ifdef _WIN32
namespace host {
namespace detail {
inline std::filesystem::path keptAt(std::string_view name) {
    const auto plain = [](std::string_view text) { // A title such as "Who?" is no name of a folder.
        auto out = std::filesystem::path(std::u8string(text.begin(), text.end())).wstring();
        for (auto& c : out)
            if (c < L' ' || std::wstring_view(L"\\/:*?\"<>|.").find(c) != std::wstring_view::npos)
                c = L'_';
        return out;
    };
    PWSTR folder = nullptr;
    const bool found = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder) == S_OK;
    const auto out = found ? std::filesystem::path(folder) / plain(GAME_TITLE) / (plain(name) + L".txt") : std::filesystem::path();
    CoTaskMemFree(folder);
    return out;
}
} // namespace detail

bool keep(std::string_view name, std::string_view text) {
    const auto file = quiet ? std::filesystem::path() : detail::keptAt(name);
    if (file.empty())
        return false;
    std::error_code error;
    std::filesystem::create_directories(file.parent_path(), error);
    auto fresh = file;
    fresh += L".new"; // A crash while writing must not cost the old one.
    {
        std::ofstream out(fresh, std::ios::binary | std::ios::trunc);
        if (!out.write(text.data(), std::streamsize(text.size())).flush())
            return false;
    }
    return MoveFileExW(fresh.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}
std::string kept(std::string_view name) {
    if (quiet)
        return "";
    std::ifstream in(detail::keptAt(name), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
} // namespace host
#else
// clang-format off
EM_JS_DEPS(kept_texts, "$UTF8ToString,$stringToNewUTF8");
EM_JS(int, storeText, (const char* name, const char* text), {
  try { localStorage.setItem('kept:' + location.pathname + ':' + UTF8ToString(name), UTF8ToString(text)); return 1; }
  catch { return 0; } // The storage is full, or the player turned it off.
});
EM_JS(char*, storedText, (const char* name), {
  try { return stringToNewUTF8(localStorage.getItem('kept:' + location.pathname + ':' + UTF8ToString(name)) ?? ''); }
  catch { return 0; }
});
// clang-format on

namespace host {
bool keep(std::string_view name, std::string_view text) {
    return !quiet && storeText(std::string(name).c_str(), std::string(text).c_str());
}
std::string kept(std::string_view name) {
    const std::unique_ptr<char, decltype(&std::free)> text(quiet ? nullptr : storedText(std::string(name).c_str()), &std::free);
    return text ? text.get() : "";
}
} // namespace host
#endif
