#include <engine/device/webgpu/field-copies.hpp>
#include <emscripten/emscripten.h>
#include <array>
#include <memory>
#include <stdexcept>

namespace {
std::unique_ptr<engine::webgpu::FieldCopies> copies;
enum Result { pending = 0, success = 1, invalid = -1, wrongData = -2, failed = -3 };
} // namespace

extern "C" {
EMSCRIPTEN_KEEPALIVE int ask(unsigned tag) {
    try {
        if (!copies)
            copies = std::make_unique<engine::webgpu::FieldCopies>();
        auto* slot = copies->available(tag);
        if (!slot)
            return invalid;
        const auto device = wgpu::Device::Acquire(emscripten_webgpu_get_device());
        const auto encoder = device.CreateCommandEncoder();
        const wgpu::BufferDescriptor desc{.usage = wgpu::BufferUsage::Storage | wgpu::BufferUsage::CopySrc,
                                          .size = 257 * sizeof(glm::vec4)};
        const auto source = device.CreateBuffer(&desc);
        const engine::gpu::FieldCopy request{tag, 255, 2};
        slot->encode(device, encoder, source, request);
        const auto commands = encoder.Finish();
        device.GetQueue().Submit(1, &commands);
        slot->submitted(request);
        return success;
    } catch (const std::invalid_argument&) {
        return invalid;
    }
}

EMSCRIPTEN_KEEPALIVE int pollCopy(unsigned tag, unsigned length) {
    const std::array untouched{glm::vec4(-1.f), glm::vec4(-1.f)};
    auto values = untouched;
    if (!copies || length > values.size())
        return invalid;
    try {
        if (!copies->poll(tag, std::span(values).first(length)))
            return values == untouched ? pending : wrongData;
        return values[0].x == 255.f && values[1].x == 256.f ? success : wrongData;
    } catch (const std::invalid_argument&) {
        return values == untouched ? invalid : wrongData;
    } catch (const std::runtime_error&) {
        return values == untouched ? failed : wrongData;
    }
}

EMSCRIPTEN_KEEPALIVE void drop() {
    copies.reset();
}
}
