#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <system_error>

namespace raysynapse::render::detail {

// A binary file for reading. Uses C stdio, because iostreams would pull formatting and locale code
// into small WebAssembly modules.
class InputFile {
    struct Close {
        void operator()(std::FILE* open) const noexcept { std::fclose(open); }
    };
    std::unique_ptr<std::FILE, Close> file;
    std::uint64_t bytes{};
    std::error_code problem;

    static std::FILE* open(const std::filesystem::path& path, std::error_code& why) noexcept {
        std::FILE* made = nullptr;
#ifdef _WIN32
        const int code = _wfopen_s(&made, path.c_str(), L"rb");
#else
        made = std::fopen(path.c_str(), "rb");
        const int code = made ? 0 : errno;
#endif
        why = std::error_code(code, std::generic_category());
        return made;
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
    // Evaluates to false if the path is not a readable file.
    explicit InputFile(const std::filesystem::path& path) {
        std::error_code unknown;
        if (std::filesystem::is_directory(path, unknown)) {
            problem = std::make_error_code(std::errc::is_a_directory);
            return;
        }
        file.reset(open(path, problem));
        if (!file)
            return;
        const auto end = seek(file.get(), 0, SEEK_END) ? tell(file.get()) : -1;
        if (end < 0 || !seek(file.get(), 0, SEEK_SET)) {
            problem = std::error_code(errno, std::generic_category());
            file.reset();
        } else
            bytes = static_cast<std::uint64_t>(end);
    }

    [[nodiscard]] explicit operator bool() const noexcept { return file != nullptr; }
    // Why the file could not be opened, as the system reports it.
    [[nodiscard]] std::error_code error() const noexcept { return problem; }
    [[nodiscard]] std::uint64_t size() const noexcept { return bytes; }
    // Returns false if fewer than `count` bytes were read.
    [[nodiscard]] bool read(void* out, std::size_t count) noexcept {
        return file && std::fread(out, 1, count, file.get()) == count;
    }
    [[nodiscard]] bool skip(std::size_t count) noexcept {
        return file && seek(file.get(), static_cast<std::int64_t>(count), SEEK_CUR);
    }
};

} // namespace raysynapse::render::detail
