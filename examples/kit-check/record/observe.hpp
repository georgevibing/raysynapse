// SPDX-License-Identifier: MIT
// Included only by the generated kit copy, after all backend includes.
#pragma once
#include "input.hpp"
#include <array>
#include <cstddef>
#include <vector>

namespace kit_record {
// The fields of the camera constants that the resolve reads. Later ones belong to surfaces alone.
using Frame = std::array<unsigned char, offsetof(raysynapse::gpu::detail::Constants, cutaways)>;
struct Prefix {
    Header header;
    Frame frame;
    raysynapse::gpu::detail::OutputFrame output;
};
static_assert(sizeof(Prefix) == 128 + 768 + 112);

// The foreground vertex shader removes jitter using these same constants.
// Only its viewport and capture label differ.
inline Prefix layer(Prefix p) {
    const auto name = std::string("fg-") + p.header.name;
    if (name.size() >= sizeof(p.header.name))
        throw std::invalid_argument("Temporal foreground label too long");
    std::memcpy(p.header.name, name.c_str(), name.size() + 1);
    p.header.sceneWidth = p.header.width;
    p.header.sceneHeight = p.header.height;
    return p;
}

template <class Packet>
Prefix prefix(const Packet& packet, const raysynapse::gpu::detail::Constants& frame,
              const raysynapse::gpu::detail::OutputFrame& output, unsigned w, unsigned h, unsigned samples,
              bool linear) {
    auto head = step;
    if (!head.name[0] || (samples != 1 && samples != 4))
        throw std::invalid_argument("Run the input recorder with --temporal");
    head.width = w;
    head.height = h;
    head.samples = samples;
    head.target = packet.target;
    head.hostCut = packet.hostCut;
    head.reset = packet.view.reset;
    head.linear = linear;
    head.sceneWidth = packet.temporal.width;
    head.sceneHeight = packet.temporal.height;
    Prefix made{.header = head, .output = output};
    std::memcpy(made.frame.data(), &frame, made.frame.size());
    return made;
}

#ifdef __EMSCRIPTEN__
inline void read(const wgpu::Buffer& buffer, Prefix meta) {
    buffer.MapAsync(wgpu::MapMode::Read, 0, meta.header.bytes(), wgpu::CallbackMode::AllowSpontaneous,
                    [buffer, meta](wgpu::MapAsyncStatus result, wgpu::StringView) {
        const auto size = meta.header.bytes();
        std::vector<unsigned char> data(sizeof(meta) + size);
        if (result != wgpu::MapAsyncStatus::Success ||
            buffer.ReadMappedRange(0, data.data() + sizeof(meta), size) != wgpu::Status::Success) {
            EM_ASM({ window.kitReadFailed(); });
            return;
        }
        buffer.Unmap();
        std::memcpy(data.data(), &meta, sizeof(meta));
        EM_ASM({ window.kitRead(HEAPU8.slice($0, $0 + $1)); }, data.data(), data.size());
    });
}
#else
inline void read(ID3D12Resource& buffer, const Prefix& meta) {
    static const auto sink = [] {
        char name[128]{};
        const auto size = GetEnvironmentVariableA("KIT_RECORD_PIPE", name, sizeof(name));
        if (!size || size >= sizeof(name) || !std::string_view(name).starts_with(R"(\\.\pipe\kit-temporal-)"))
            throw std::runtime_error("Run the input recorder through record/capture.mjs");
        return CreateFileA(name, GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    }();
    void* raw = nullptr;
    D3D12_RANGE region{0, meta.header.bytes()};
    if (FAILED(buffer.Map(0, &region, &raw)))
        throw std::runtime_error("Temporal input readback failed");
    DWORD total{};
    const bool sent = WriteFile(sink, &meta, sizeof(meta), &total, nullptr) && total == sizeof(meta) &&
                      WriteFile(sink, raw, meta.header.bytes(), &total, nullptr) && total == meta.header.bytes();
    D3D12_RANGE none{};
    buffer.Unmap(0, &none);
    if (!sent)
        throw std::runtime_error("Lost temporal input receiver");
}
#endif
} // namespace kit_record
