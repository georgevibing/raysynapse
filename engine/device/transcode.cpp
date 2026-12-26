// SPDX-License-Identifier: MIT
#include "transcode.hpp"

#include <algorithm>
#include <bit>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifdef ENGINE_BASIS_TRANSCODER
#include <basisu_transcoder.h>
#include <basisu_transcoder_uastc.h>
#endif

namespace engine::gpu::detail {
namespace {
using render::CompressionSupport;
using render::Format;
using render::Texture;

void validateSource(const Texture& source, std::string_view path) {
    if (!render::isKnownFormat(source.format))
        throw std::invalid_argument(std::string(path) + " does not support texture format " +
                                    render::formatName(source.format) + " in " + source.name);
    if (!source.width || !source.height || !source.levels ||
        source.levels > static_cast<unsigned>(std::bit_width((std::max)(source.width, source.height))))
        throw std::invalid_argument(std::string(path) + " rejected bad dimensions or mip count in " + source.name);
    if (render::isBlockFormat(source.format) && (source.width % 4 != 0 || source.height % 4 != 0))
        throw std::invalid_argument(std::string(path) + " requires 4x4 block-aligned base dimensions for format " +
                                    render::formatName(source.format) + " in " + source.name);
    const auto expected = render::textureByteSize(source.format, source.width, source.height, source.levels);
    if (source.bytes.size() != expected)
        throw std::invalid_argument(std::string(path) + " rejected mismatched mip bytes for format " +
                                    render::formatName(source.format) + " in " + source.name);
}

#ifdef ENGINE_BASIS_TRANSCODER
void ensureBasisInit() {
    static std::once_flag ready;
    std::call_once(ready, [] { basist::basisu_transcoder_init(); });
}

Texture transcodeUastc(const Texture& source, Format target, std::string_view path) {
    ensureBasisInit();
    Texture out;
    out.name = source.name;
    out.width = source.width;
    out.height = source.height;
    out.levels = source.levels;
    out.format = target;
    out.finer = source.finer;
    const auto totalBytes = render::textureByteSize(target, source.width, source.height, source.levels);
    out.bytes.resize(static_cast<std::size_t>(totalBytes));

    const bool srgb = render::isSrgbFormat(source.format);
    const std::uint8_t* src = source.bytes.data();
    std::uint8_t* dst = out.bytes.data();
    for (std::uint32_t mip = 0; mip < source.levels; ++mip) {
        const std::uint32_t w = (std::max)(source.width >> mip, 1u);
        const std::uint32_t h = (std::max)(source.height >> mip, 1u);
        const std::uint32_t bxCount = (w + 3u) / 4u;
        const std::uint32_t byCount = (h + 3u) / 4u;
        const std::uint64_t blocks = std::uint64_t(bxCount) * byCount;

        if (target == Format::bc7 || target == Format::bc7srgb) {
            for (std::uint64_t i = 0; i < blocks; ++i) {
                basist::uastc_block blk;
                std::memcpy(blk.m_bytes, src + i * 16, 16);
                if (!basist::transcode_uastc_to_bc7(blk, dst + i * 16))
                    throw std::runtime_error(std::string(path) + " failed transcoding uastc to bc7 in " + source.name);
            }
            dst += blocks * 16;
        } else if (target == Format::astc4x4 || target == Format::astc4x4srgb) {
            for (std::uint64_t i = 0; i < blocks; ++i) {
                basist::uastc_block blk;
                std::memcpy(blk.m_bytes, src + i * 16, 16);
                if (!basist::transcode_uastc_to_astc(blk, dst + i * 16))
                    throw std::runtime_error(std::string(path) + " failed transcoding uastc to astc4x4 in " +
                                             source.name);
            }
            dst += blocks * 16;
        } else if (target == Format::etc2 || target == Format::etc2srgb) {
            for (std::uint64_t i = 0; i < blocks; ++i) {
                basist::uastc_block blk;
                std::memcpy(blk.m_bytes, src + i * 16, 16);
                if (!basist::transcode_uastc_to_etc2_rgba(blk, dst + i * 16))
                    throw std::runtime_error(std::string(path) + " failed transcoding uastc to etc2 in " + source.name);
            }
            dst += blocks * 16;
        } else if (target == Format::rgba8 || target == Format::srgb8) {
            for (std::uint32_t by = 0; by < byCount; ++by) {
                for (std::uint32_t bx = 0; bx < bxCount; ++bx) {
                    basist::uastc_block blk;
                    std::memcpy(blk.m_bytes, src + (std::uint64_t(by) * bxCount + bx) * 16, 16);
                    basist::color32 pixels[16];
                    if (!basist::unpack_uastc(blk, pixels, srgb))
                        throw std::runtime_error(std::string(path) + " failed unpacking uastc to rgba8 in " +
                                                 source.name);
                    for (std::uint32_t py = 0; py < 4; ++py) {
                        const std::uint32_t y = by * 4 + py;
                        if (y >= h)
                            continue;
                        for (std::uint32_t px = 0; px < 4; ++px) {
                            const std::uint32_t x = bx * 4 + px;
                            if (x >= w)
                                continue;
                            const auto& c = pixels[py * 4 + px];
                            std::uint8_t* p = dst + (std::uint64_t(y) * w + x) * 4;
                            p[0] = c.r;
                            p[1] = c.g;
                            p[2] = c.b;
                            p[3] = c.a;
                        }
                    }
                }
            }
            dst += std::uint64_t(w) * h * 4;
        } else {
            throw std::invalid_argument(std::string(path) + " cannot transcode uastc to " +
                                        render::formatName(target) + " in " + source.name);
        }
        src += blocks * 16;
    }
    return out;
}
#endif
} // namespace

bool hasBasisTranscoder() noexcept {
#ifdef ENGINE_BASIS_TRANSCODER
    return true;
#else
    return false;
#endif
}

std::pair<Format, std::uint64_t> plannedTextureFormat(const Texture& source, CompressionSupport support,
                                                      std::string_view path) {
    validateSource(source, path);
    if (render::isUniversalFormat(source.format)) {
        if (!hasBasisTranscoder())
            throw std::invalid_argument(std::string(path) + " cannot transcode format " +
                                        render::formatName(source.format) +
                                        ": rebuild with ENGINE_BASIS_TRANSCODER=ON");
        const auto target = render::selectTextureFormat(source.format, support);
        return {target, render::textureByteSize(target, source.width, source.height, source.levels)};
    }
    if (!render::supportsNativeFormat(source.format, support))
        throw std::invalid_argument(std::string(path) + " does not support texture format " +
                                    render::formatName(source.format) + " on this device");
    return {source.format, source.bytes.size()};
}

std::uint64_t measureResolvedMapSet(const MapSet& plan, CompressionSupport support, std::string_view path) {
    std::uint64_t total = 0;
    for (const auto* image : plan.images) {
        const auto [resolvedFormat, resolvedLogical] = plannedTextureFormat(*image, support, path);
        (void)resolvedLogical;
        const std::uint64_t padded =
            render::map_detail::chargeForFormat(image->width, image->height, image->levels, resolvedFormat);
        if (padded > MapSet::limit - total) {
            const auto over = (total <= std::numeric_limits<std::uint64_t>::max() - padded)
                                  ? std::to_string(total + padded)
                                  : std::string("overflow");
            throw std::invalid_argument(std::string(path) + ": resolved map set (" +
                                        std::to_string(plan.images.size()) + " image(s), at least " + over +
                                        " bytes) exceeds upload budget of " + std::to_string(MapSet::limit) + " bytes");
        }
        total += padded;
    }
    return total;
}

ResolvedTexture resolveTexture(const Texture& source, CompressionSupport support, std::string_view path) {
    const auto [target, expectedBytes] = plannedTextureFormat(source, support, path);
    (void)expectedBytes;
    if (!render::isUniversalFormat(source.format))
        return {&source, std::nullopt, false};
#ifdef ENGINE_BASIS_TRANSCODER
    return {nullptr, transcodeUastc(source, target, path), true};
#else
    (void)target;
    throw std::invalid_argument(std::string(path) + " cannot transcode format " +
                                render::formatName(source.format) +
                                ": rebuild with ENGINE_BASIS_TRANSCODER=ON");
#endif
}

struct TexturesAhead::State {
    enum class Step : std::uint8_t { open, claimed, ready, taken };
    struct Slot {
        Step step = Step::taken;
        ResolvedTexture result;
        std::exception_ptr error;
    };
    std::span<const Texture> textures;
    CompressionSupport support;
    std::string_view path;
    std::size_t limit = 0;

    std::mutex mutex;
    std::condition_variable room, done; // For the threads and for take().
    std::vector<Slot> slots;            // Only of what the threads may take is one open.
    std::size_t next = 0, held = 0;     // held: bytes of what they claimed and nobody took yet.
    bool stop = false;
    std::vector<std::thread> threads;

    // No format it turns into is larger than four times its blocks. Close enough for a limit.
    [[nodiscard]] std::size_t size(std::size_t i) const {
        return textures[i].bytes.size() * ((support.bc || support.astc) && !support.forceUncompressed ? 1 : 4);
    }
    void work() {
        std::unique_lock lock(mutex);
        for (;;) {
            room.wait(lock, [&] {
                while (next < slots.size() && slots[next].step != Step::open)
                    ++next;
                return stop || next == slots.size() || !held || held + size(next) <= limit;
            });
            if (stop || next == slots.size())
                return;
            const auto i = next++;
            slots[i].step = Step::claimed;
            held += size(i);
            lock.unlock();
            ResolvedTexture result;
            std::exception_ptr error;
            try {
                result = resolveTexture(textures[i], support, path);
            } catch (...) {
                error = std::current_exception();
            }
            lock.lock();
            slots[i].result = std::move(result), slots[i].error = error, slots[i].step = Step::ready;
            done.notify_all();
        }
    }
};

TexturesAhead::TexturesAhead(std::span<const Texture> textures, CompressionSupport support, std::string_view path,
                             std::size_t waiting)
    : state(std::make_unique<State>()) {
    auto& s = *state;
    s.textures = textures, s.support = support, s.path = path, s.limit = waiting;
#if !defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__)
    const auto universal = std::size_t(std::ranges::count_if(textures, [](const auto& t) { return render::isUniversalFormat(t.format); }));
    const auto count = (std::min)({universal, std::size_t((std::max)(std::thread::hardware_concurrency(), 1u) - 1), std::size_t(16)});
    if (universal < 2 || !count)
        return;
    s.slots.resize(textures.size());
    for (std::size_t i = 0; i < textures.size(); ++i)
        if (render::isUniversalFormat(textures[i].format))
            s.slots[i].step = State::Step::open;
    s.threads.reserve(count); // So that only the system can refuse one.
    try {
        for (std::size_t i = 0; i < count; ++i)
            s.threads.emplace_back([&s] { s.work(); });
    } catch (const std::system_error&) {
        // The system gives no more. Those that run are enough, and take() does what none of them began.
    }
#endif
}

TexturesAhead::~TexturesAhead() {
    {
        const std::lock_guard lock(state->mutex);
        state->stop = true;
    }
    state->room.notify_all();
    for (auto& thread : state->threads)
        thread.join();
}

ResolvedTexture TexturesAhead::take(std::size_t index) {
    using Step = State::Step;
    auto& s = *state;
    if (index >= s.textures.size())
        throw std::out_of_range("Texture");
    if (index < s.slots.size()) {
        std::unique_lock lock(s.mutex);
        auto& slot = s.slots[index];
        if (slot.step == Step::open) // Nobody has begun. The caller does it, and need not wait for room.
            slot.step = Step::taken;
        else if (slot.step != Step::taken) {
            s.done.wait(lock, [&] { return slot.step == Step::ready; });
            slot.step = Step::taken;
            s.held -= s.size(index);
            auto result = std::move(slot.result);
            const auto error = std::exchange(slot.error, nullptr);
            lock.unlock();
            s.room.notify_all();
            if (error)
                std::rethrow_exception(error);
            return result;
        }
    }
    return resolveTexture(s.textures[index], s.support, s.path);
}
} // namespace engine::gpu::detail

namespace engine::gpu {
render::Texture prepareTexture(const render::Texture& source, render::CompressionSupport support,
                               std::string_view path) {
    auto resolved = detail::resolveTexture(source, support, path);
    return resolved.owned ? std::move(*resolved.owned) : source;
}

std::uint32_t prepareSceneTextures(render::Scene& scene, render::CompressionSupport support, std::string_view path) {
    std::uint32_t converted = 0;
    for (auto& tex : scene.textures) {
        if (!render::isUniversalFormat(tex.format))
            continue;
        auto resolved = detail::resolveTexture(tex, support, path);
        if (resolved.owned) {
            tex = std::move(*resolved.owned);
            ++converted;
        }
    }
    return converted;
}
} // namespace engine::gpu
