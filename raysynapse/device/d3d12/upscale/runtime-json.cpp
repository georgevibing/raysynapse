#include "runtime-json.hpp"
#include "runtime.hpp"
#include <algorithm>
#include <array>
#include <fstream>
#include <span>
#include <string>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace raysynapse::gpu::d3d12::upscale::vendor {
namespace {
namespace fs = std::filesystem;
constexpr std::string_view lockName = "upscale-runtime.json";
constexpr std::size_t maxBytes = 64 * 1024, maxEntries = 32, maxString = 256;
constexpr std::array<std::string_view, 4> nvidiaFiles{
    "sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll"};
constexpr std::array<std::string_view, 2> amdFiles{
    "amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll"};
constexpr std::array<std::string_view, 2> nvidiaNotices{"Streamline-LICENSE.txt", "DLSS-LICENSE.txt"};
constexpr std::array<std::string_view, 1> amdNotices{"AMD-LICENSE.txt"};
struct Refusal { Reason reason; std::string detail; };
[[noreturn]] void reject(Reason reason, std::string detail) { throw Refusal{reason, std::move(detail)}; }
[[noreturn]] void malformed(std::string detail) {
    reject(Reason::signatureRejected, std::string(lockName) + ": " + std::move(detail));
}
struct Entry { std::string name, version, hash; };
struct Document {
    std::string provider, signer;
    std::vector<Entry> files, notices;
};
// The lock has a fixed, shallow shape. Parsing that shape directly avoids a
// general JSON tree, recursion, unbounded arrays and ambiguous duplicate keys.
class Reader {
    std::string_view input;
    std::size_t offset = 0;
    void space() {
        while (offset < input.size() && (input[offset] == ' ' || input[offset] == '\n' ||
               input[offset] == '\r' || input[offset] == '\t')) ++offset;
    }
    bool take(char c) {
        space();
        if (offset == input.size() || input[offset] != c) return false;
        ++offset; return true;
    }
    void expect(char c) { if (!take(c)) malformed("expected '" + std::string(1, c) + "' at byte " + std::to_string(offset)); }
    static unsigned hex(char c) {
        if (c >= '0' && c <= '9') return unsigned(c - '0');
        if (c >= 'a' && c <= 'f') return unsigned(c - 'a') + 10;
        if (c >= 'A' && c <= 'F') return unsigned(c - 'A') + 10;
        malformed("invalid string escape");
    }
    std::string string() {
        expect('"'); std::string result;
        while (offset < input.size()) {
            unsigned char c = static_cast<unsigned char>(input[offset++]);
            if (c == '"') return result;
            if (c == '\\') {
                if (offset == input.size()) malformed("incomplete string escape");
                const char escape = input[offset++];
                if (escape == '"' || escape == '\\' || escape == '/') c = static_cast<unsigned char>(escape);
                else if (escape == 'u') {
                    if (input.size() - offset < 4) malformed("incomplete Unicode escape");
                    unsigned value = 0;
                    for (unsigned i = 0; i < 4; ++i) value = value * 16 + hex(input[offset++]);
                    if (value < 32 || value > 126) malformed("lock names and facts must be printable ASCII");
                    c = static_cast<unsigned char>(value);
                } else malformed("lock names and facts must be printable ASCII");
            }
            if (c < 32 || c > 126) malformed("lock names and facts must be printable ASCII");
            if (result.size() == maxString) malformed("string exceeds 256 bytes");
            result += static_cast<char>(c);
        }
        malformed("unterminated string");
    }
    static void seen(unsigned& fields, unsigned bit, std::string_view key) {
        if (fields & bit) malformed("duplicate field: " + std::string(key));
        fields |= bit;
    }
    Entry entry(bool binary) {
        Entry result; unsigned fields = 0;
        expect('{');
        if (!take('}')) for (;;) {
            const auto key = string(); expect(':');
            if (key == "name") { seen(fields, 1, key); result.name = string(); }
            else if (key == "version" && binary) { seen(fields, 2, key); result.version = string(); }
            else if (key == "sha256") { seen(fields, 4, key); result.hash = string(); }
            else malformed("unexpected file field: " + key);
            if (take('}')) break;
            expect(',');
        }
        if (fields != (binary ? 7u : 5u)) malformed("incomplete file entry: " + result.name);
        return result;
    }
    std::vector<Entry> entries(bool binary) {
        std::vector<Entry> result;
        expect('[');
        if (!take(']')) for (;;) {
            if (result.size() == (binary ? 4u : 2u)) malformed("too many " + std::string(binary ? "files" : "licences"));
            result.push_back(entry(binary));
            if (take(']')) break;
            expect(',');
        }
        return result;
    }
  public:
    explicit Reader(std::string_view text) : input(text) {}
    Document read() {
        Document result; unsigned fields = 0;
        expect('{');
        if (!take('}')) for (;;) {
            const auto key = string(); expect(':');
            if (key == "schema") {
                seen(fields, 1, key);
                if (!take('1') || (offset < input.size() && input[offset] != ',' && input[offset] != '}' &&
                    input[offset] != ' ' && input[offset] != '\n' && input[offset] != '\r' && input[offset] != '\t'))
                    malformed("schema must be 1");
            } else if (key == "provider") { seen(fields, 2, key); result.provider = string(); }
            else if (key == "signer") { seen(fields, 4, key); result.signer = string(); }
            else if (key == "files") { seen(fields, 8, key); result.files = entries(true); }
            else if (key == "licences") { seen(fields, 16, key); result.notices = entries(false); }
            else malformed("unexpected field: " + key);
            if (take('}')) break;
            expect(',');
        }
        if (fields != 31) malformed("schema, provider, signer, files and licences are required");
        space(); if (offset != input.size()) malformed("trailing content");
        return result;
    }
};
bool validHash(std::string_view hash) {
    return hash.size() == 64 && std::all_of(hash.begin(), hash.end(), [](char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}
void exactEntries(const std::vector<Entry>& entries, std::span<const std::string_view> required,
                  std::string_view field) {
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& item = entries[i];
        if (std::find(required.begin(), required.end(), item.name) == required.end())
            malformed("unexpected " + std::string(field) + " name: " + item.name);
        if (std::any_of(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(i),
                        [&](const auto& previous) { return item.name == previous.name; }))
            malformed("duplicate " + std::string(field) + " name: " + item.name);
        if (!validHash(item.hash)) malformed("lowercase SHA256 must contain 64 hex digits: " + item.name);
    }
    for (const auto name : required)
        if (std::none_of(entries.begin(), entries.end(), [&](const auto& item) { return item.name == name; }))
            reject(Reason::filesMissing, std::string(lockName) + ": missing " + std::string(name));
}
void regular(const fs::path& path, bool directory) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (error == std::errc::no_such_file_or_directory || (!error && !fs::exists(status)))
        reject(Reason::filesMissing, "Missing runtime path: " + path.string());
    if (error || fs::is_symlink(status) || !(directory ? fs::is_directory(status) : fs::is_regular_file(status)))
        reject(Reason::signatureRejected, "Runtime path must be a regular local " + std::string(directory ? "folder: " : "file: ") + path.string());
#if defined(_WIN32)
    const auto attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
        reject(Reason::signatureRejected, "Redirected runtime path: " + path.string());
#endif
}
void folder(const fs::path& directory) {
    if (directory.empty()) reject(Reason::filesMissing, "Runtime.directory is empty");
    if (!directory.is_absolute() || directory.native().find(fs::path::value_type{}) != fs::path::string_type::npos)
        reject(Reason::signatureRejected, "Runtime.directory must be an absolute local path without NUL");
#if defined(_WIN32)
    if (directory.native().starts_with(L"\\\\") || GetDriveTypeW(directory.root_path().c_str()) != DRIVE_FIXED)
        reject(Reason::signatureRejected, "Runtime.directory must be on a local fixed drive");
#endif
    auto part = directory.root_path(); regular(part, true);
    std::size_t count = 0;
    for (const auto& component : directory.relative_path()) {
        if (++count > 128 || component == "..") reject(Reason::signatureRejected, "Runtime.directory ancestry is invalid");
        if (component.empty() || component == ".") continue;
        part /= component; regular(part, true);
    }
}
std::string lockText(const fs::path& path) {
    regular(path, false);
    const auto size = fs::file_size(path);
    if (!size || size > maxBytes) malformed("file must contain 1..65536 bytes");
    std::ifstream input(path, std::ios::binary);
    if (!input) reject(Reason::filesMissing, "Cannot read " + path.string());
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input.read(bytes.data(), static_cast<std::streamsize>(bytes.size())) || input.peek() != std::char_traits<char>::eof())
        malformed("file changed or could not be read completely");
    return bytes;
}
void fileSet(const fs::path& directory, const Document& lock) {
    std::vector<std::string> found;
    for (const auto& entry : fs::directory_iterator(directory)) {
        if (found.size() == maxEntries) malformed("runtime directory exceeds 32 entries");
        const auto name = entry.path().filename().string();
        const bool known = name == lockName ||
            std::any_of(lock.files.begin(), lock.files.end(), [&](const auto& item) { return item.name == name; }) ||
            std::any_of(lock.notices.begin(), lock.notices.end(), [&](const auto& item) { return item.name == name; });
        if (!known) reject(Reason::signatureRejected, "Unexpected file in dedicated runtime folder: " + name);
        regular(entry.path(), false);
        found.push_back(name);
    }
    for (const auto* entries : {&lock.files, &lock.notices}) for (const auto& entry : *entries) {
        if (std::find(found.begin(), found.end(), entry.name) == found.end())
            reject(Reason::filesMissing, "Missing runtime file: " + entry.name);
        if (fs::file_size(directory / entry.name) == 0)
            reject(Reason::signatureRejected, "Empty runtime file: " + entry.name);
    }
}
}

RuntimeRead readRuntime(const fs::path& directory, std::string_view expectedProvider) try {
    const bool nvidia = expectedProvider == "nvidia";
    if (!nvidia && expectedProvider != "amd")
        return {{}, Reason::providerUnknown, "Runtime provider must be nvidia or amd"};
    folder(directory);
    const auto text = lockText(directory / lockName);
    const auto document = Reader(text).read();
    if (document.provider != expectedProvider) malformed("provider differs from requested " + std::string(expectedProvider));
    const std::string_view signer = nvidia ? "NVIDIA Corporation" : "Advanced Micro Devices";
    if (document.signer != signer) malformed("signer differs from " + std::string(signer));
    const std::span<const std::string_view> files = nvidia ? std::span<const std::string_view>(nvidiaFiles) : std::span<const std::string_view>(amdFiles);
    const std::span<const std::string_view> notices = nvidia ? std::span<const std::string_view>(nvidiaNotices) : std::span<const std::string_view>(amdNotices);
    exactEntries(document.files, files, "files"); exactEntries(document.notices, notices, "licences");
    Runtime runtime; runtime.directory = directory;
    for (const auto& entry : document.files) runtime.files.push_back({entry.name, document.signer, entry.version, entry.hash});
    std::string diagnostic;
    const auto reason = detail::validateRuntimeManifest(runtime, files, diagnostic);
    if (reason != Reason::none) return {{}, reason, std::string(lockName) + ": " + diagnostic};
    fileSet(directory, document);
    return {std::move(runtime), Reason::none, {}};
} catch (const Refusal& failure) {
    return {{}, failure.reason, failure.detail};
} catch (const fs::filesystem_error& failure) {
    return {{}, failure.code() == std::errc::no_such_file_or_directory ? Reason::filesMissing : Reason::signatureRejected,
            std::string(lockName) + ": filesystem inspection failed"};
} catch (const std::system_error&) {
    return {{}, Reason::signatureRejected, std::string(lockName) + ": filename conversion failed"};
} catch (const std::bad_alloc&) {
    return {{}, Reason::memoryRefused, "Runtime lock allocation refused"};
}
} // namespace raysynapse::gpu::d3d12::upscale::vendor
