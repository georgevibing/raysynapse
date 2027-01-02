#include "runtime-json.hpp"
#include "runtime.hpp"
#include <chrono>
#include <fstream>
#include <iostream>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using namespace raysynapse::gpu::d3d12::upscale::vendor;
void require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void write(const fs::path& path, std::string_view bytes) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    require(bool(file), "test file write failed");
}
struct Fixture {
    fs::path path;
    std::string provider, signer, json;
    std::vector<std::string> files, notices;
    Fixture(const fs::path& root, std::string name) : path(root / name), provider(std::move(name)) {
        const bool nvidia = provider == "nvidia";
        signer = nvidia ? "NVIDIA Corporation" : "Advanced Micro Devices";
        files = nvidia ? std::vector<std::string>{"sl.interposer.dll", "sl.common.dll", "sl.dlss.dll", "nvngx_dlss.dll"}
                       : std::vector<std::string>{"amd_fidelityfx_loader_dx12.dll", "amd_fidelityfx_upscaler_dx12.dll"};
        notices = nvidia ? std::vector<std::string>{"Streamline-LICENSE.txt", "DLSS-LICENSE.txt"}
                         : std::vector<std::string>{"AMD-LICENSE.txt"};
        fs::create_directory(path);
        json = "{\"schema\":1,\"provider\":\"" + provider + "\",\"signer\":\"" + signer + "\",\"files\":[";
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (i) json += ',';
            json += "{\"name\":\"" + files[i] + "\",\"version\":\"1.2.3.4\",\"sha256\":\"" + std::string(64, 'a') + "\"}";
            write(path / files[i], "Invented file; not a PE or vendor program: " + files[i]);
        }
        json += "],\"licences\":[";
        for (std::size_t i = 0; i < notices.size(); ++i) {
            if (i) json += ',';
            json += "{\"name\":\"" + notices[i] + "\",\"sha256\":\"" + std::string(64, 'b') + "\"}";
            write(path / notices[i], "Invented notice");
        }
        json += "]}";
        save(json);
    }
    void save(std::string_view text) const { write(path / "upscale-runtime.json", text); }
    RuntimeRead read() const { return readRuntime(path, provider); }
    void rejectText(std::string text, Reason reason, std::string_view detail) const {
        save(text); const auto result = read();
        require(!result && result.reason == reason && result.runtime.files.empty(), "parser refusal reason or empty result changed");
        require(result.detail.find(detail) != std::string::npos, "parser refusal must name the affected field/file");
        save(json);
    }
};
std::string replace(std::string text, std::string_view from, std::string_view to) {
    const auto at = text.find(from); require(at != std::string::npos, "replacement missing from test fixture");
    text.replace(at, from.size(), to); return text;
}
void parser(const fs::path& root) {
    Fixture amd(root, "amd"), nvidia(root, "nvidia");
    for (const auto* fixture : {&amd, &nvidia}) {
        const auto result = fixture->read();
        require(bool(result) && result.runtime.directory == fixture->path && result.runtime.files.size() == fixture->files.size(),
                "complete packaged lock did not become the exact Runtime");
        for (std::size_t i = 0; i < result.runtime.files.size(); ++i) {
            const auto& file = result.runtime.files[i];
            require(file.name == fixture->files[i] && file.signer == fixture->signer && file.version == "1.2.3.4" && file.sha256 == std::string(64, 'a'),
                    "packaged DLL facts changed during parsing");
        }
        // Native observations are injectable pure data for portable tests. This
        // proves rejection after parsing without claiming trust in invented PE
        // bytes or reimplementing Windows signature/version/hash inspection.
        const auto& file = result.runtime.files.front(); std::string detail;
        require(detail::verifyFileIdentity(file, true, true, file.signer, file.version, file.sha256, detail) == Reason::none,
                "matching native observations refused");
        require(detail::verifyFileIdentity(file, true, true, file.signer, file.version, std::string(64, 'c'), detail) == Reason::signatureRejected &&
                detail.find(file.name) != std::string::npos, "changed DLL bytes must reject against the parsed pin");
        require(detail::verifyFileIdentity(file, true, true, "Wrong signer", file.version, file.sha256, detail) == Reason::signatureRejected,
                "wrong native signer accepted");
        require(detail::verifyFileIdentity(file, true, true, file.signer, "1.2.3.5", file.sha256, detail) == Reason::versionRejected,
                "changed native version accepted");
    }
    const auto signature = Reason::signatureRejected;
    amd.rejectText(replace(amd.json, "\"schema\":1", "\"schema\":2"), signature, "schema");
    amd.rejectText(replace(amd.json, "\"schema\":1", "\"schema\":10"), signature, "schema");
    amd.rejectText(replace(amd.json, "\"schema\":1", "\"schema\":1.5"), signature, "schema");
    amd.rejectText(replace(amd.json, "\"schema\":1", "\"schema\":1,\"schema\":1"), signature, "duplicate");
    amd.rejectText(replace(amd.json, "\"schema\":1", "\"schema\":1,\"\\u0073chema\":1"), signature, "duplicate");
    amd.rejectText(replace(amd.json, "\"schema\":1", "\"schema\":1,\"other\":{}"), signature, "unexpected");
    amd.rejectText(replace(amd.json, "\"provider\":\"amd\"", "\"provider\":\"nvidia\""), signature, "provider");
    amd.rejectText(replace(amd.json, amd.signer, "Wrong signer"), signature, "signer");
    amd.rejectText(replace(amd.json, amd.files[0], "../" + amd.files[0]), signature, "name");
    amd.rejectText(replace(amd.json, amd.files[0], "AMD_fidelityfx_loader_dx12.dll"), signature, "name");
    amd.rejectText(replace(amd.json, amd.files[1], amd.files[0]), signature, "duplicate");
    amd.rejectText(replace(amd.json, "\"version\":\"1.2.3.4\"", "\"version\":\"1.2.3.4\",\"name\":\"again\""), signature, "duplicate");
    amd.rejectText(replace(amd.json, "1.2.3.4", "1.2.3"), Reason::versionRejected, amd.files[0]);
    amd.rejectText(replace(amd.json, "1.2.3.4", "01.2.3.4"), Reason::versionRejected, amd.files[0]);
    amd.rejectText(replace(amd.json, "1.2.3.4", "1.2.3.65536"), Reason::versionRejected, amd.files[0]);
    amd.rejectText(replace(amd.json, std::string(64, 'a'), std::string(64, 'A')), signature, amd.files[0]);
    amd.rejectText(replace(amd.json, std::string(64, 'a'), "1234"), signature, amd.files[0]);
    amd.rejectText(replace(amd.json, amd.notices[0], "different-notice.txt"), signature, "licences");
    amd.rejectText(replace(amd.json, "\"licences\":[", "\"licences\":[{\"name\":\"wrong\",\"version\":\"1.2.3.4\",\"sha256\":\"x\"},"), signature, "version");
    amd.rejectText(replace(amd.json, amd.signer, "Advanced\\u0000Micro Devices"), signature, "ASCII");
    amd.rejectText(replace(amd.json, amd.signer, std::string(257, 'x')), signature, "256");
    amd.rejectText(amd.json + "{}", signature, "trailing");
    amd.rejectText(amd.json.substr(0, amd.json.size() - 1), signature, "expected");
    amd.rejectText("", signature, "65536");
    amd.rejectText(std::string(65537, ' '), signature, "65536");
    amd.rejectText("{\"schema\":1,\"provider\":\"amd\",\"signer\":\"Advanced Micro Devices\",\"files\":[],\"licences\":[]}",
                   Reason::filesMissing, amd.files[0]);
    amd.save(replace(amd.json, "\"schema\"", "\"\\u0073chema\""));
    require(bool(amd.read()), "valid ASCII JSON escape rejected"); amd.save(amd.json);
    for (const auto& name : {amd.files[0], amd.notices[0], std::string("upscale-runtime.json")}) {
        fs::rename(amd.path / name, root / "held");
        const auto missing = amd.read();
        require(missing.reason == Reason::filesMissing && missing.detail.find(name) != std::string::npos, "missing runtime file did not name refusal");
        fs::rename(root / "held", amd.path / name);
    }
    write(amd.path / "extra.dll", "invented");
    require(amd.read().reason == signature, "extra DLL accepted"); fs::remove(amd.path / "extra.dll");
    write(amd.path / amd.notices[0], "");
    require(amd.read().reason == signature, "empty notice accepted"); write(amd.path / amd.notices[0], "Invented notice");
    require(readRuntime(root / "absent", "amd").reason == Reason::filesMissing, "missing folder should refuse");
    require(readRuntime({}, "amd").reason == Reason::filesMissing, "empty folder should refuse");
    require(readRuntime("relative", "amd").reason == signature, "relative runtime folder accepted");
    require(readRuntime(amd.path / ".." / "amd", "amd").reason == signature, "parent path escape accepted");
    require(readRuntime(amd.path, "other").reason == Reason::providerUnknown, "unknown requested provider accepted");
    std::error_code error;
    fs::create_directory_symlink(amd.path, root / "linked", error);
    if (!error) {
        require(readRuntime(root / "linked", "amd").reason == signature, "linked runtime folder accepted");
        fs::remove(root / "linked");
        fs::rename(amd.path / amd.files[0], root / "held");
        fs::create_symlink(root / "held", amd.path / amd.files[0], error);
        if (!error) {
            require(amd.read().reason == signature, "linked DLL accepted");
            fs::remove(amd.path / amd.files[0]);
        }
        fs::rename(root / "held", amd.path / amd.files[0]);
    } else std::cout << "Link refusal fixture unavailable: " << error.message() << '\n';
    require(bool(amd.read()), "valid package failed to recover after refused input");
}
}
int main(int argc, char** argv) {
    fs::path temporary;
    try {
        require(argc == 2, "pass a test output directory");
        fs::create_directories(argv[1]);
        temporary = fs::canonical(argv[1]) / ("lock-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directory(temporary);
        parser(temporary);
        fs::remove_all(temporary);
        std::cout << "Packaged runtime locks: parser, file sets, native identity decisions and recovery passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::error_code ignored; if (!temporary.empty()) fs::remove_all(temporary, ignored);
        std::cerr << error.what() << '\n'; return 1;
    }
}
