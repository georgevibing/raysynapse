#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>

namespace engine::render::detail {

// A binary file for reading. A standard stream would bring 90 kB of text and locale code into a
// browser module that has no other use for it, such as the one of the TypeScript package.
class InputFile {
    struct Close {
        void operator()(std::FILE* open) const noexcept { std::fclose(open); }
    };
    std::unique_ptr<std::FILE, Close> file;
    std::uint64_t bytes{};

    static std::FILE* open(const std::filesystem::path& path) noexcept {
#ifdef _WIN32
        std::FILE* made = nullptr;
        return _wfopen_s(&made, path.c_str(), L"rb") == 0 ? made : nullptr;
#else
        return std::fopen(path.c_str(), "rb");
#endif
    }
    static bool seek(std::FILE* at, std::int64_t offset, int from) noexcept {
#ifdef _WIN32
        return _fseeki64(at, offset, from) == 0;
#else
        return fseeko(at, static_cast<off_t>(offset), from) == 0;
#endif
    }
    static std::int64_t tell(std::FILE* at) noexcept {
#ifdef _WIN32
        return _ftelli64(at);
#else
        return static_cast<std::int64_t>(ftello(at));
#endif
    }

  public:
    InputFile() = default;
    // Closed when the path is no file that can be read.
    explicit InputFile(const std::filesystem::path& path) {
        std::error_code unknown;
        if (std::filesystem::is_directory(path, unknown))
            return;
        file.reset(open(path));
        if (!file)
            return;
        const auto end = seek(file.get(), 0, SEEK_END) ? tell(file.get()) : -1;
        if (end < 0 || !seek(file.get(), 0, SEEK_SET))
            file.reset();
        else
            bytes = static_cast<std::uint64_t>(end);
    }

    [[nodiscard]] explicit operator bool() const noexcept { return file != nullptr; }
    [[nodiscard]] std::uint64_t size() const noexcept { return bytes; }
    // False unless every byte arrived.
    [[nodiscard]] bool read(void* out, std::size_t count) noexcept {
        return file && std::fread(out, 1, count, file.get()) == count;
    }
    [[nodiscard]] bool skip(std::size_t count) noexcept {
        return file && seek(file.get(), static_cast<std::int64_t>(count), SEEK_CUR);
    }
};

} // namespace engine::render::detail
