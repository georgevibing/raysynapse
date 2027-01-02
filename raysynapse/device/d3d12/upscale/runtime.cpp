#include "runtime.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cctype>
#include <limits>
#include <system_error>

#if defined(_WIN32) && (defined(RAYSYNAPSE_ENABLE_FSR_SIGNED) || defined(RAYSYNAPSE_ENABLE_STREAMLINE))
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wintrust.h>
#include <softpub.h>
#include <bcrypt.h>
#include <winver.h>
#endif

namespace raysynapse::gpu::d3d12::upscale::vendor::detail {
namespace {
bool equalName(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
        return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
    });
}
bool versionSyntax(std::string_view v) {
    unsigned parts = 0;
    while (!v.empty()) {
        const auto dot = v.find('.');
        const auto part = v.substr(0, dot);
        if (part.empty() || part.size() > 5) return false;
        unsigned n = 0;
        for (char c : part) { if (c < '0' || c > '9') return false; n = n * 10 + unsigned(c - '0'); }
        if (n > 65535 || (part.size() > 1 && part.front() == '0')) return false;
        ++parts;
        if (dot == std::string_view::npos) return parts == 4;
        v.remove_prefix(dot + 1);
    }
    return false;
}
}
Reason validateRuntimeManifest(const Runtime& runtime, std::span<const std::string_view> required,
                               std::string& diagnostic) {
    const auto fail = [&](Reason reason, std::string message) { diagnostic = std::move(message); return reason; };
    if (runtime.directory.empty()) return fail(Reason::filesMissing, "Runtime.directory is empty");
    if (!runtime.directory.is_absolute() || runtime.directory.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos)
        return fail(Reason::signatureRejected, "Runtime.directory must be an absolute local path without NUL");
    if (required.empty() || runtime.files.size() != required.size())
        return fail(Reason::filesMissing, "Runtime.files must declare the exact provider file set");
    for (const auto name : required) {
        const RuntimeFile* match = nullptr;
        for (const auto& file : runtime.files) if (equalName(file.name, name)) {
            if (match) return fail(Reason::signatureRejected, "Duplicate runtime file: " + file.name);
            match = &file;
        }
        if (!match) return fail(Reason::filesMissing, "Runtime.files is missing " + std::string(name));
        const auto& file = *match;
        if (file.name.find_first_of("/\\:\0", 0, 4) != std::string::npos || file.name != name)
            return fail(Reason::signatureRejected, "Runtime filename must match exactly: " + std::string(name));
        if (file.signer.empty() || file.signer.find('\0') != std::string::npos)
            return fail(Reason::signatureRejected, "Runtime signer is missing or malformed: " + file.name);
        if (!versionSyntax(file.version))
            return fail(Reason::versionRejected, "Runtime file version must have four unsigned 16-bit components: " + file.name);
        if (file.sha256.size() != 64 || !std::all_of(file.sha256.begin(), file.sha256.end(), [](unsigned char c) { return std::isxdigit(c) != 0; }))
            return fail(Reason::signatureRejected, "Runtime SHA256 must contain 64 hex digits: " + file.name);
    }
    diagnostic.clear();
    return Reason::none;
}

Reason verifyFileIdentity(const RuntimeFile& expected, bool embedded, bool chainTrusted,
    std::string_view actualSigner, std::string_view actualVersion, std::string_view actualHash,
    std::string& diagnostic) {
    if (!embedded || !chainTrusted || actualSigner != expected.signer) {
        diagnostic = "Offline embedded signature or exact signer rejected: " + expected.name;
        return Reason::signatureRejected;
    }
    if (actualVersion != expected.version) {
        diagnostic = "File version rejected: " + expected.name; return Reason::versionRejected;
    }
    if (actualHash.size() != 64 || !equalName(actualHash, expected.sha256)) {
        diagnostic = "SHA256 rejected: " + expected.name; return Reason::signatureRejected;
    }
    diagnostic.clear(); return Reason::none;
}

#if defined(_WIN32) && (defined(RAYSYNAPSE_ENABLE_FSR_SIGNED) || defined(RAYSYNAPSE_ENABLE_STREAMLINE))
namespace {
struct File {
    HANDLE handle = INVALID_HANDLE_VALUE;
    File() = default;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    File(File&& other) noexcept : handle(other.handle) { other.handle = INVALID_HANDLE_VALUE; }
    ~File() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
};
std::string utf8(const wchar_t* text, int length) {
    const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, length, nullptr, 0, nullptr, nullptr);
    if (!size) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, length, out.data(), size, nullptr, nullptr) != size) return {};
    return out;
}
struct Signature { bool embedded = false, trusted = false; std::string signer; };
Signature signature(const std::filesystem::path& path, HANDLE handle) {
    Signature observed;
    // Require a signature embedded in this exact PE, not catalog-only trust.
    HCERTSTORE store = nullptr; HCRYPTMSG message = nullptr;
    observed.embedded = CryptQueryObject(CERT_QUERY_OBJECT_FILE, path.c_str(),
        CERT_QUERY_CONTENT_FLAG_PKCS7_SIGNED_EMBED, CERT_QUERY_FORMAT_FLAG_BINARY,
        0, nullptr, nullptr, nullptr, &store, &message, nullptr) != FALSE;
    if (message) CryptMsgClose(message);
    if (store) CertCloseStore(store, 0);
    if (!observed.embedded) return observed;
    WINTRUST_FILE_INFO file{}; file.cbStruct = sizeof(file); file.pcwszFilePath = path.c_str(); file.hFile = handle;
    WINTRUST_DATA data{}; data.cbStruct = sizeof(data); data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE; data.dwUnionChoice = WTD_CHOICE_FILE; data.pFile = &file;
    data.dwStateAction = WTD_STATEACTION_VERIFY; data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    if (WinVerifyTrust(nullptr, &policy, &data) == ERROR_SUCCESS) {
        observed.trusted = true;
        auto* state = WTHelperProvDataFromStateData(data.hWVTStateData);
        auto* signer = state ? WTHelperGetProvSignerFromChain(state, 0, FALSE, 0) : nullptr;
        auto* cert = signer ? WTHelperGetProvCertFromChain(signer, 0) : nullptr;
        if (cert && cert->pCert) {
            const auto count = CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, nullptr, 0);
            if (count > 1 && count <= 4096) {
                std::vector<wchar_t> text(count);
                if (CertGetNameStringW(cert->pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, text.data(), count) == count)
                    observed.signer = utf8(text.data(), static_cast<int>(count - 1));
            }
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE; WinVerifyTrust(nullptr, &policy, &data);
    return observed;
}
std::string fileVersion(const std::filesystem::path& path) {
    DWORD ignored = 0;
    const auto size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size || size > 1024 * 1024) return {};
    std::vector<std::byte> bytes(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, bytes.data())) return {};
    VS_FIXEDFILEINFO* info = nullptr; UINT length = 0;
    if (!VerQueryValueW(bytes.data(), L"\\", reinterpret_cast<void**>(&info), &length) ||
        !info || length < sizeof(*info) || info->dwSignature != 0xfeef04bd) return {};
    return std::to_string(HIWORD(info->dwFileVersionMS)) + '.' + std::to_string(LOWORD(info->dwFileVersionMS)) + '.' +
           std::to_string(HIWORD(info->dwFileVersionLS)) + '.' + std::to_string(LOWORD(info->dwFileVersionLS));
}
std::string fileHash(HANDLE handle) {
    struct Hash {
        BCRYPT_ALG_HANDLE algorithm = nullptr; BCRYPT_HASH_HANDLE value = nullptr;
        std::vector<UCHAR> object; // Must outlive BCryptDestroyHash.
        ~Hash() { if (value) BCryptDestroyHash(value); if (algorithm) BCryptCloseAlgorithmProvider(algorithm, 0); }
    } hash;
    if (BCryptOpenAlgorithmProvider(&hash.algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    DWORD objectSize = 0, received = 0;
    if (BCryptGetProperty(hash.algorithm, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objectSize), sizeof(objectSize), &received, 0) < 0 || !objectSize || objectSize > 1024 * 1024) return {};
    hash.object.resize(objectSize);
    if (BCryptCreateHash(hash.algorithm, &hash.value, hash.object.data(), objectSize, nullptr, 0, 0) < 0) return {};
    LARGE_INTEGER start{}; if (!SetFilePointerEx(handle, start, nullptr, FILE_BEGIN)) return {};
    std::array<UCHAR, 65536> block{};
    for (;;) {
        DWORD count = 0; if (!ReadFile(handle, block.data(), static_cast<DWORD>(block.size()), &count, nullptr)) return {};
        if (!count) break;
        if (BCryptHashData(hash.value, block.data(), count, 0) < 0) return {};
    }
    std::array<UCHAR, 32> digest{};
    if (BCryptFinishHash(hash.value, digest.data(), static_cast<ULONG>(digest.size()), 0) < 0) return {};
    std::string out; out.reserve(64); constexpr char hex[] = "0123456789abcdef";
    for (auto v : digest) { out += hex[v >> 4]; out += hex[v & 15]; }
    return out;
}
bool samePath(const std::filesystem::path& a, const std::filesystem::path& b) {
    return _wcsicmp(a.lexically_normal().c_str(), b.lexically_normal().c_str()) == 0;
}
}
struct RuntimeLease::Impl { std::vector<File> files; };
Reason RuntimeLease::verify(const Runtime& runtime, std::span<const std::string_view> required, std::string& diagnostic) try {
    impl.reset();
    const auto fail = [&](Reason reason, std::string message) { diagnostic = std::move(message); return reason; };
    if (const auto syntax = validateRuntimeManifest(runtime, required, diagnostic); syntax != Reason::none) return syntax;
    const auto folder = runtime.directory.lexically_normal();
    if (folder.native().starts_with(L"\\\\") || GetDriveTypeW(folder.root_path().c_str()) != DRIVE_FIXED)
        return fail(Reason::signatureRejected, "Runtime.directory must be on a local fixed drive");
    auto candidate = std::make_unique<Impl>();
    // Retain every ancestor too: locking only the PE would still permit a
    // parent-directory rename/reparse between verification and LoadLibrary.
    auto part = folder.root_path();
    for (const auto& name : folder.relative_path()) {
        part /= name;
        File held;
        held.handle = CreateFileW(part.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (held.handle == INVALID_HANDLE_VALUE) {
            const auto code = GetLastError();
            return fail(code == ERROR_PATH_NOT_FOUND || code == ERROR_FILE_NOT_FOUND ? Reason::filesMissing : Reason::signatureRejected,
                        "Cannot lock runtime directory ancestry");
        }
        FILE_ATTRIBUTE_TAG_INFO info{};
        if (!GetFileInformationByHandleEx(held.handle, FileAttributeTagInfo, &info, sizeof(info)) ||
            !(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return fail(Reason::signatureRejected, "Runtime directory contains a reparse point or non-directory");
        candidate->files.push_back(std::move(held));
    }
    std::array<wchar_t, 32768> executable{};
    const auto exeLength = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!exeLength || exeLength >= executable.size()) return fail(Reason::signatureRejected, "Cannot verify executable-directory conflicts");
    const auto exeFolder = std::filesystem::path(executable.data()).parent_path();
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        const auto filename = entry.path().filename().string();
        if (equalName(entry.path().extension().string(), ".dll") &&
            std::none_of(required.begin(), required.end(), [&](auto name) { return equalName(name, filename); }))
            return fail(Reason::signatureRejected, "Unexpected DLL in dedicated runtime folder: " + filename);
    }
    if (ec) return fail(Reason::filesMissing, "Cannot inspect runtime directory");
    for (const auto name : required) {
        const auto path = folder / std::string(name);
        if (GetModuleHandleW(path.filename().c_str()))
            return fail(Reason::sessionMismatch, "Runtime module was already loaded: " + std::string(name));
        const auto besideExe = exeFolder / path.filename();
        if (!samePath(path, besideExe) && GetFileAttributesW(besideExe.c_str()) != INVALID_FILE_ATTRIBUTES)
            return fail(Reason::signatureRejected, "Conflicting runtime beside executable: " + std::string(name));
        const auto attr = GetFileAttributesW(path.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES) return fail(Reason::filesMissing, "Missing runtime: " + std::string(name));
        if (attr & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY))
            return fail(Reason::signatureRejected, "Redirected runtime: " + std::string(name));
        File held; held.handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (held.handle == INVALID_HANDLE_VALUE) return fail(Reason::signatureRejected, "Cannot lock runtime for reading: " + std::string(name));
        FILE_ATTRIBUTE_TAG_INFO actual{};
        if (!GetFileInformationByHandleEx(held.handle, FileAttributeTagInfo, &actual, sizeof(actual)) ||
            (actual.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
            return fail(Reason::signatureRejected, "Runtime handle is redirected: " + std::string(name));
        const auto& manifest = *std::find_if(runtime.files.begin(), runtime.files.end(), [&](const auto& f) { return f.name == name; });
        const auto signedFile = signature(path, held.handle);
        const auto identity = verifyFileIdentity(manifest, signedFile.embedded, signedFile.trusted,
            signedFile.signer, fileVersion(path), fileHash(held.handle), diagnostic);
        if (identity != Reason::none) return identity;
        candidate->files.push_back(std::move(held));
    }
    impl = std::move(candidate); diagnostic.clear(); return Reason::none;
} catch (const std::filesystem::filesystem_error& error) {
    impl.reset(); diagnostic = "Runtime directory inspection or filename conversion failed";
    return error.code() == std::errc::no_such_file_or_directory ? Reason::filesMissing : Reason::signatureRejected;
} catch (const std::system_error&) {
    impl.reset(); diagnostic = "Runtime directory inspection or filename conversion failed";
    return Reason::signatureRejected;
} catch (const std::bad_alloc&) {
    impl.reset(); diagnostic = "Runtime verification allocation refused"; return Reason::memoryRefused;
}
#else
struct RuntimeLease::Impl {};
Reason RuntimeLease::verify(const Runtime&, std::span<const std::string_view>, std::string& diagnostic) {
    diagnostic = "Native vendor trust is not built"; return Reason::notBuilt;
}
#endif
RuntimeLease::RuntimeLease() = default;
RuntimeLease::~RuntimeLease() = default;
} // namespace raysynapse::gpu::d3d12::upscale::vendor::detail
