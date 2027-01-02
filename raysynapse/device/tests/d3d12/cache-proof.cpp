// Opt-in hardware check for the pipeline cache. Pass the staged shader directory
// with the forward and culling programs, then optionally --debug.
#include "../../d3d12/cache.hpp"
#include "../../d3d12/pipeline.hpp"
#include <cstdio>
#include <cstring>
#include <stdexcept>

using namespace raysynapse::gpu::d3d12;
namespace fs = std::filesystem;

namespace {
void require(bool ok, const char* what) {
    if (ok)
        return;
    const auto s = cache::stats();
    std::fprintf(stderr,
                 "hits %llu, misses %llu, stores %llu, rejected %llu, evicted %llu, bypassed %llu, "
                 "failures %llu\n",
                 static_cast<unsigned long long>(s.hits), static_cast<unsigned long long>(s.misses),
                 static_cast<unsigned long long>(s.stores), static_cast<unsigned long long>(s.rejected),
                 static_cast<unsigned long long>(s.evicted), static_cast<unsigned long long>(s.bypassed),
                 static_cast<unsigned long long>(s.failures));
    throw std::runtime_error(what);
}

void select(const wchar_t* directory) {
    require(SetEnvironmentVariableW(L"RAYSYNAPSE_PSO_CACHE", directory) != FALSE, "Set the cache directory");
}

struct Directory {
    fs::path path;
    Directory() {
        path = fs::temp_directory_path() / ("raysynapse-proof-" + std::to_string(GetCurrentProcessId()) +
                                            "-" + std::to_string(GetTickCount64()));
        require(fs::create_directory(path), "Create a fresh test directory");
    }
    ~Directory() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Directory(const Directory&) = delete;
    Directory& operator=(const Directory&) = delete;
};

// New root signatures and shader buffers each time, as in a new process.
Pipeline forward(Context& context, const fs::path& shaders, INT depthBias = 0) {
    const D3D12_DESCRIPTOR_RANGE maps{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 1, 0, 0};
    D3D12_ROOT_PARAMETER draw{};
    draw.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    draw.Constants = {1, 0, 1};
    const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), draw,
                            descriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0), table(maps)};
    const std::array samplers{sampler(0, D3D12_FILTER_MIN_MAG_MIP_LINEAR, D3D12_TEXTURE_ADDRESS_MODE_WRAP)};
    const auto root = signature(*context.gpu.Get(), params, samplers);
    const Shader vs(shaders / "forward-vs.dxil"), ps(shaders / "forward-ps.dxil");
    auto desc = graphics(root.Get(), vs, ps.code(), false);
    desc.NumRenderTargets = 1;
    desc.RTVFormats[0] = OUTPUT_FORMAT;
    desc.RasterizerState.DepthBias = depthBias;
    return build(context, desc);
}

Pipeline compute(Context& context, const fs::path& shaders, bool identified = true) {
    const auto srv = D3D12_ROOT_PARAMETER_TYPE_SRV;
    const std::array params{descriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0), descriptor(srv, 0),
                            descriptor(srv, 1), descriptor(srv, 2),
                            descriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0)};
    ComPtr<ID3D12RootSignature> root;
    if (identified) {
        root = signature(*context.gpu.Get(), params, {});
    } else {
        // Different flags keep this distinct from the identified signature.
        const D3D12_ROOT_SIGNATURE_DESC layout{static_cast<UINT>(params.size()), params.data(), 0, nullptr,
                                               D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ComPtr<ID3DBlob> blob, error;
        check(D3D12SerializeRootSignature(&layout, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &error),
              "Serialize test root signature");
        check(context.gpu->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(),
                                               IID_PPV_ARGS(&root)),
              "Create test root signature");
    }
    const Shader shader(shaders / "cull.dxil");
    D3D12_COMPUTE_PIPELINE_STATE_DESC desc{};
    desc.pRootSignature = root.Get();
    desc.CS = shader.code();
    return build(context, desc);
}

std::byte digit(char c) {
    return static_cast<std::byte>(c <= '9' ? c - '0' : c - 'a' + 10);
}

void run(const fs::path& shaders, bool debug) {
    Context context({.validate = debug});
    const Directory directory;
    cache::Stats expected;
    const auto matches = [&](const char* what) { require(cache::stats() == expected, what); };

    select(nullptr);
    require(forward(context, shaders) && compute(context, shaders), "Build with the cache disabled");
    matches("The disabled path changes no counter");

    select(directory.path.c_str());
    require(forward(context, shaders) != nullptr, "First graphics build");
    require(compute(context, shaders) != nullptr, "First compute build");
    expected.misses = expected.stores = 2;
    matches("Two misses and two stores");
    require(forward(context, shaders) && compute(context, shaders), "Cached builds");
    expected.hits = 2;
    matches("Two hits from fresh root signatures and shader buffers");

    require(forward(context, shaders, 7) != nullptr, "Changed raster state");
    ++expected.misses;
    ++expected.stores;
    matches("Changed state misses");

    require(compute(context, shaders, false) != nullptr, "Unidentified root signature");
    ++expected.bypassed;
    matches("An unidentified root signature bypasses the cache");

    // Damage every file, then rebuild one pipeline.
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(directory.path))
        files.push_back(entry.path());
    for (const auto& path : files) {
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        file.seekp(0);
        file.put('X');
        file.close();
        require(static_cast<bool>(file), "Damage an entry");
    }
    require(forward(context, shaders) != nullptr, "Build over a corrupt entry");
    ++expected.rejected;
    ++expected.misses;
    ++expected.stores;
    matches("A corrupt entry is replaced");
    require(forward(context, shaders) != nullptr, "Use the replacement");
    ++expected.hits;
    matches("The replacement hits");

    // Intact files whose payload is not a driver blob reach the runtime and are refused.
    const std::array<std::byte, 64> foreign{};
    for (const auto& path : files) {
        const auto name = path.stem().string();
        cache::Digest key{};
        require(name.size() == 2 * key.size(), "Entry name");
        for (size_t i = 0; i < key.size(); ++i)
            key[i] = digit(name[2 * i]) << 4 | digit(name[2 * i + 1]);
        require(cache::store(directory.path, key, foreign).status == cache::Store::written,
                "Write a foreign blob");
    }
    require(forward(context, shaders) != nullptr, "Build over a refused blob");
    ++expected.rejected;
    ++expected.misses;
    ++expected.stores;
    matches("A refused blob is replaced");
    require(forward(context, shaders) != nullptr, "Use the second replacement");
    ++expected.hits;
    matches("The second replacement hits");

    select(L"relative");
    require(forward(context, shaders) != nullptr, "Build with an invalid setting");
    ++expected.failures;
    matches("An invalid setting is counted");
    select(files.front().c_str());
    require(forward(context, shaders) != nullptr, "Build with an unusable directory");
    ++expected.misses;
    ++expected.failures;
    matches("An unusable directory is counted");
    select(nullptr);
    std::printf("pipeline-cache-proof: all checks passed on %s\n", context.name.c_str());
}
} // namespace

int main(int argc, char** argv) {
    const bool debug = argc == 3 && std::strcmp(argv[2], "--debug") == 0;
    if (argc != 2 && !debug) {
        std::fprintf(stderr, "Usage: raysynapse-pipeline-cache-proof <shader directory> [--debug]\n");
        return 2;
    }
    try {
        run(argv[1], debug);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "pipeline-cache-proof: %s\n", e.what());
        return 1;
    }
    return 0;
}
