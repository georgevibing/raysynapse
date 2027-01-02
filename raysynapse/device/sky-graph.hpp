#pragma once
// Compute passes as data: the available programs, the images and buffers that they share and the passes of one view.
// D3D12, Vulkan and WebGPU execute the same list for the clouds of Quality::openSky.

#include <glm/glm.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace raysynapse::gpu::detail {

// rgba16f, rgba8, rg8 and r32f, then rg32uint and rgba32uint for packed bits. No program writes rg8 in place.
enum class SkyFormat : std::uint8_t { half4, byte4, byte2, single, bits2, bits4 };
inline constexpr bool skyBits(SkyFormat f) { return f == SkyFormat::bits2 || f == SkyFormat::bits4; }
enum class SkyShape : std::uint8_t { flat, layers, volume, numbers }; // The last one is a buffer.
inline constexpr unsigned skyTexelBytes(SkyFormat f) { return f == SkyFormat::bits4 ? 16 : f == SkyFormat::half4 || f == SkyFormat::bits2 ? 8 : f == SkyFormat::byte2 ? 2 : 4; }

// A persistent image or buffer, initially zero. With a zero size it is not created.
struct SkyItem {
    const char* name = "";
    SkyShape shape = SkyShape::flat;
    SkyFormat format = SkyFormat::half4;
    glm::uvec3 size{0}; // Texels, then layers or depth. A buffer has its bytes in x.
    unsigned levels = 1;
    [[nodiscard]] bool wanted() const { return size.x > 0; }
    [[nodiscard]] bool same(const SkyItem& o) const { return shape == o.shape && format == o.format && size == o.size && levels == o.levels; }
    [[nodiscard]] std::uint64_t bytes() const {
        if (shape == SkyShape::numbers)
            return size.x;
        std::uint64_t sum = 0;
        for (unsigned i = 0; i < levels && wanted(); ++i)
            sum += std::uint64_t(std::max(1u, size.x >> i)) * std::max(1u, size.y >> i) *
                   (shape == SkyShape::volume ? std::max(1u, size.z >> i) : size.z) * skyTexelBytes(format);
        return sum;
    }
};

// One binding of a program. `at` is its WebGPU binding number and `slot` its Direct3D 12 register, whose class follows
// from the kind: b for constants, s for samplers, t for reads and u for writes.
enum class SkyBind : std::uint8_t {
    constants,
    smooth, // Linear, clamps to the edge.
    wrap,   // Linear, repeats.
    reads,
    exact,  // Unfiltered: r32f, or the depth of the scene.
    many,   // The multisampled depth of the scene, with four samples.
    bits,   // Packed bits, which cannot be filtered.
    writes
};
inline constexpr unsigned skyReads = 20, skyWrites = 3; // Registers that the Direct3D 12 root signature reserves for a pass.
struct SkyBinding {
    std::uint8_t at = 0;
    SkyBind kind = SkyBind::constants;
    std::uint8_t slot = 0;
    SkyShape shape = SkyShape::flat;
    SkyFormat format = SkyFormat::half4; // Of what is written.
    std::uint8_t stride = 0;             // Bytes of an element of a buffer.
};
struct SkyProgram {
    const char* name = "";  // File name without the suffix of the backend.
    const char* entry = "";
    std::span<const SkyBinding> binds;
};

// Resource at a binding: an item and one of its levels, or a byte offset into the constants of the list.
struct SkyUse {
    static constexpr std::uint32_t ALL = ~0u;
    std::uint32_t id = 0, level = ALL;
};
struct SkyPass {
    static constexpr std::uint32_t COPY = ~0u; // Copies the first item into the second one, `groups` texels to `origin`.
    static constexpr std::uint32_t FILL = ~1u; // Fills an item with data that fill() stored among the constants.
    static constexpr std::uint32_t PLACE = ~2u; // Copies the start of a buffer into one level of an image, in rows of SkyList::row().
    std::uint32_t program = 0, count = 0;
    std::array<SkyUse, 20> uses{}; // In the order of the program's bindings. Samplers have no entry.
    glm::uvec3 groups{1}, origin{0};
    std::uint32_t layer = 0; // First layer that COPY reads.
};

// The passes of one view. `before` runs ahead of everything that reads the light of the sky, `after` once the
// surfaces have written their depth.
struct SkyList {
    static constexpr std::uint32_t BLOCK = 768; // Maximum bytes of one constant block of a program.
    std::vector<std::byte> constants;
    std::vector<SkyPass> before, after;

    void clear() {
        constants.clear();
        before.clear();
        after.clear();
    }
    [[nodiscard]] bool empty() const { return before.empty() && after.empty(); }
    template <class T>
    std::uint32_t add(const T& block) {
        static_assert(sizeof(T) <= BLOCK);
        const auto at = constants.size();
        constants.resize(at + (sizeof(T) + 255) / 256 * 256);
        std::memcpy(constants.data() + at, &block, sizeof(T));
        return std::uint32_t(at);
    }
    // Row pitch in bytes of image data among the constants, valid for every backend.
    static constexpr std::uint32_t row(unsigned width, SkyFormat format) { return (width * skyTexelBytes(format) + 255) / 256 * 256; }
    // Fills level 0 of a flat image. `texels`: its rows, tightly packed.
    SkyPass fill(std::uint32_t id, const SkyItem& item, std::span<const std::byte> texels) {
        const std::size_t line = item.size.x * skyTexelBytes(item.format), step = row(item.size.x, item.format);
        if (item.shape != SkyShape::flat || texels.size() != line * item.size.y)
            throw std::logic_error("An image of the sky does not fit what it is filled with");
        const auto at = (constants.size() + 511) / 512 * 512;
        constants.resize(at + step * item.size.y);
        for (std::size_t y = 0; y < item.size.y; ++y)
            std::memcpy(constants.data() + at + y * step, texels.data() + y * line, line);
        return pass(SkyPass::FILL, {{std::uint32_t(at)}, {id, 0}}, item.size);
    }
    static SkyPass pass(std::uint32_t program, std::initializer_list<SkyUse> uses, glm::uvec3 groups) {
        SkyPass p;
        p.program = program;
        p.groups = groups;
        if (uses.size() > p.uses.size())
            throw std::logic_error("A pass of the sky has too many bindings");
        std::ranges::copy(uses, p.uses.begin());
        p.count = std::uint32_t(uses.size());
        return p;
    }
    static SkyPass copy(std::uint32_t from, std::uint32_t to, glm::uvec3 size, glm::uvec3 origin, std::uint32_t layer = 0) {
        auto p = pass(SkyPass::COPY, {{from, 0}, {to, 0}}, size);
        p.origin = origin, p.layer = layer;
        return p;
    }
    static SkyPass place(std::uint32_t from, SkyUse to, glm::uvec3 size, glm::uvec3 origin = glm::uvec3(0)) {
        auto p = pass(SkyPass::PLACE, {{from}, to}, size);
        p.origin = origin;
        return p;
    }
};

// Calls each(binding, use) for every binding except samplers.
template <class Each>
void skyUses(const SkyProgram& program, const SkyPass& pass, Each&& each) {
    std::uint32_t k = 0;
    for (const auto& bind : program.binds)
        if (bind.kind != SkyBind::smooth && bind.kind != SkyBind::wrap)
            each(bind, pass.uses.at(k++));
}

// Returns the first error in a list, or an empty string. `given`: the leading items, which the
// device supplies itself.
inline std::string skyListFault(const SkyList& list, std::span<const SkyProgram> programs, std::span<const SkyItem> items, std::uint32_t given) {
    if (given > items.size())
        return "missing external sky items";
    const auto fits = [](glm::uvec3 origin, glm::uvec3 extent, glm::uvec3 bounds) {
        return glm::all(glm::lessThanEqual(origin, bounds)) && glm::all(glm::lessThanEqual(extent, bounds - origin));
    };
    for (const auto* passes : {&list.before, &list.after})
        for (const auto& pass : *passes) {
            if (pass.count > pass.uses.size() || glm::any(glm::equal(pass.groups, glm::uvec3(0))))
                return "invalid sky binding count or empty dispatch";
            if (pass.program == SkyPass::COPY || pass.program == SkyPass::PLACE || pass.program == SkyPass::FILL) {
                const auto source = pass.uses[0].id, target = pass.uses[1].id;
                if (pass.count != 2 || target < given || target >= items.size() ||
                    (pass.program != SkyPass::FILL && (source == target || source >= items.size())))
                    return "invalid sky transfer bindings";
            }
            if (pass.program == SkyPass::COPY) {
                const auto &from = items[pass.uses[0].id], &to = items[pass.uses[1].id];
                if (!from.wanted() || !to.wanted() || from.format != to.format ||
                    !fits({0, 0, pass.layer}, pass.groups, from.size) || !fits(pass.origin, pass.groups, to.size))
                    return std::string("copy to ") + to.name;
                continue;
            }
            if (pass.program == SkyPass::FILL) {
                const auto& to = items[pass.uses[1].id];
                if (!to.wanted() || to.shape != SkyShape::flat || pass.groups != to.size || pass.uses[0].id % 512 ||
                    to.size.x > (UINT32_MAX - 255u) / skyTexelBytes(to.format) ||
                    pass.uses[0].id + std::uint64_t(SkyList::row(to.size.x, to.format)) * to.size.y > list.constants.size())
                    return std::string("filling of ") + to.name;
                continue;
            }
            if (pass.program == SkyPass::PLACE) {
                const auto &from = items[pass.uses[0].id], &to = items[pass.uses[1].id];
                const auto level = pass.uses[1].level;
                if (level >= 32 || pass.groups.x > (UINT32_MAX - 255u) / skyTexelBytes(to.format))
                    return "invalid sky transfer level or width";
                const auto size = level < to.levels ? glm::max(glm::uvec3(1), glm::uvec3(to.size.x >> level, to.size.y >> level, to.shape == SkyShape::volume ? to.size.z >> level : to.size.z)) : glm::uvec3(0);
                if (!from.wanted() || from.shape != SkyShape::numbers || !to.wanted() || to.shape == SkyShape::numbers ||
                    !fits(pass.origin, pass.groups, size) ||
                    SkyList::row(pass.groups.x, to.format) > from.size.x / pass.groups.y / pass.groups.z)
                    return std::string("numbers placed into ") + to.name;
                continue;
            }
            if (pass.program >= programs.size())
                return "a pass names an unknown program";
            const auto& program = programs[pass.program];
            std::string fault;
            std::array<SkyUse, SkyPass{}.uses.size()> written, seen;
            std::size_t writes = 0, reads = 0;
            std::uint32_t wants = 0;
            skyUses(program, pass, [&](const SkyBinding& bind, const SkyUse& use) {
                ++wants;
                if (bind.kind == SkyBind::constants) {
                    if (use.id % 256 || use.id >= list.constants.size())
                        fault = "constants";
                    return;
                }
                if (use.id >= items.size())
                    fault = "an unknown item";
                else if (use.id >= given) {
                    const auto& item = items[use.id];
                    if (!item.wanted() || item.shape != bind.shape || (use.level != SkyUse::ALL && use.level >= item.levels) ||
                        (bind.kind == SkyBind::writes && item.shape != SkyShape::numbers && (item.format != bind.format || item.format == SkyFormat::byte2)) ||
                        (bind.kind != SkyBind::writes && item.shape != SkyShape::numbers && skyBits(item.format) != (bind.kind == SkyBind::bits)) ||
                        (bind.kind == SkyBind::writes && item.levels > 1 && use.level == SkyUse::ALL))
                        fault = item.name;
                } else if (bind.kind == SkyBind::writes)
                    fault = "writes to a read-only input";
                if (bind.kind == SkyBind::writes)
                    written[writes++] = use;
                else
                    seen[reads++] = use;
            });
            if (pass.count != wants)
                fault = "count of bindings";
            for (const auto& w : std::span(written).first(writes))
                for (const auto& s : std::span(seen).first(reads))
                    if (w.id < items.size() && w.id == s.id && (w.level == s.level || s.level == SkyUse::ALL || w.level == SkyUse::ALL))
                        fault = std::string("reads and writes ") + items[w.id].name;
            if (glm::any(glm::equal(pass.groups, glm::uvec3(0))) || glm::any(glm::greaterThan(pass.groups, glm::uvec3(65535))))
                fault = "size";
            if (!fault.empty())
                return std::string(program.name) + ": " + fault;
        }
    return {};
}

} // namespace raysynapse::gpu::detail
