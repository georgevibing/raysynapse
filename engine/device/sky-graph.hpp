#pragma once
// Compute passes as data: the programs that there are, the images and buffers they share and what one view does with
// them. Both devices run the same list, webgpu/sky-graph.hpp and d3d12/sky-graph.hpp, so a new pass needs no code in
// either. The clouds of Quality::openSky are made of these. GPU-free, so the portable tests check each list.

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

namespace engine::gpu::detail {

// rgba16f, rgba8, rg8 and r32f, then rg32uint and rgba32uint for packed bits. No program writes rg8 in place.
enum class SkyFormat : std::uint8_t { half4, byte4, byte2, single, bits2, bits4 };
inline constexpr bool skyBits(SkyFormat f) { return f == SkyFormat::bits2 || f == SkyFormat::bits4; }
enum class SkyShape : std::uint8_t { flat, layers, volume, numbers }; // The last one is a buffer.
inline constexpr unsigned skyTexelBytes(SkyFormat f) { return f == SkyFormat::bits4 ? 16 : f == SkyFormat::half4 || f == SkyFormat::bits2 ? 8 : f == SkyFormat::byte2 ? 2 : 4; }

// An image or a buffer that lasts from frame to frame. It starts as zeros. Without a size there is none.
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

// One binding of a program. `at` is its number for WebGPU and `slot` its register of Direct3D 12, whose letter follows
// from the kind: b for constants, s for samplers, t for what is read and u for what is written.
enum class SkyBind : std::uint8_t {
    constants,
    smooth, // Linear, ends at the edge.
    wrap,   // Linear, repeats.
    reads,
    exact,  // Read without a filter: r32f, or the depth of the scene.
    many,   // The depth of the scene with four samples.
    bits,   // Packed bits, which nothing can filter.
    writes
};
struct SkyBinding {
    std::uint8_t at = 0;
    SkyBind kind = SkyBind::constants;
    std::uint8_t slot = 0;
    SkyShape shape = SkyShape::flat;
    SkyFormat format = SkyFormat::half4; // Of what is written.
    std::uint8_t stride = 0;             // Bytes of an element of a buffer.
};
struct SkyProgram {
    const char* name = "";  // Of its file, without what the device adds.
    const char* entry = "";
    std::span<const SkyBinding> binds;
};

// What stands at a binding: an item and one of its levels, or bytes from the start of the constants of the list.
struct SkyUse {
    static constexpr std::uint32_t ALL = ~0u;
    std::uint32_t id = 0, level = ALL;
};
struct SkyPass {
    static constexpr std::uint32_t COPY = ~0u; // Copies the first item into the second one, `groups` texels to `origin`.
    static constexpr std::uint32_t FILL = ~1u; // Fills an item with what fill() has put between the constants.
    static constexpr std::uint32_t PLACE = ~2u; // Copies the start of a buffer into one level of an image, in rows of SkyList::row().
    std::uint32_t program = 0, count = 0;
    std::array<SkyUse, 20> uses{}; // In the order of the program's bindings. A sampler has none.
    glm::uvec3 groups{1}, origin{0};
};

// The passes of one view. `before` run ahead of everything that reads the light of the sky, `after` once the surfaces
// have written their depth.
struct SkyList {
    static constexpr std::uint32_t BLOCK = 768; // Bytes that a program may read as one block of constants.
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
    // Bytes that one row of an image takes between the constants, for either device.
    static constexpr std::uint32_t row(unsigned width, SkyFormat format) { return (width * skyTexelBytes(format) + 255) / 256 * 256; }
    // Fills level 0 of a flat image. `texels`: its rows without gaps.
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
    static SkyPass copy(std::uint32_t from, std::uint32_t to, glm::uvec3 size, glm::uvec3 origin) {
        auto p = pass(SkyPass::COPY, {{from, 0}, {to, 0}}, size);
        p.origin = origin;
        return p;
    }
    static SkyPass place(std::uint32_t from, SkyUse to, glm::uvec3 size, glm::uvec3 origin = glm::uvec3(0)) {
        auto p = pass(SkyPass::PLACE, {{from}, to}, size);
        p.origin = origin;
        return p;
    }
};

// Calls each(binding, use) for all but the samplers.
template <class Each>
void skyUses(const SkyProgram& program, const SkyPass& pass, Each&& each) {
    std::uint32_t k = 0;
    for (const auto& bind : program.binds)
        if (bind.kind != SkyBind::smooth && bind.kind != SkyBind::wrap)
            each(bind, pass.uses.at(k++));
}

// What is wrong with a list, or nothing. `given`: the first items, which the device sets itself.
inline std::string skyListFault(const SkyList& list, std::span<const SkyProgram> programs, std::span<const SkyItem> items, std::uint32_t given) {
    for (const auto* passes : {&list.before, &list.after})
        for (const auto& pass : *passes) {
            if (pass.program == SkyPass::COPY) {
                const auto &from = items[pass.uses[0].id], &to = items[pass.uses[1].id];
                if (!from.wanted() || !to.wanted() || from.format != to.format || glm::any(glm::greaterThan(pass.groups, from.size)) ||
                    glm::any(glm::greaterThan(pass.origin + pass.groups, to.size)))
                    return std::string("copy to ") + to.name;
                continue;
            }
            if (pass.program == SkyPass::FILL) {
                const auto& to = items[pass.uses[1].id];
                if (pass.uses[1].id < given || !to.wanted() || to.shape != SkyShape::flat || pass.groups != to.size || pass.uses[0].id % 512 ||
                    pass.uses[0].id + std::size_t(SkyList::row(to.size.x, to.format)) * to.size.y > list.constants.size())
                    return std::string("filling of ") + to.name;
                continue;
            }
            if (pass.program == SkyPass::PLACE) {
                const auto &from = items[pass.uses[0].id], &to = items[pass.uses[1].id];
                const auto level = pass.uses[1].level;
                const auto size = level < to.levels ? glm::max(glm::uvec3(1), glm::uvec3(to.size.x >> level, to.size.y >> level, to.shape == SkyShape::volume ? to.size.z >> level : to.size.z)) : glm::uvec3(0);
                if (!from.wanted() || from.shape != SkyShape::numbers || !to.wanted() || to.shape == SkyShape::numbers ||
                    glm::any(glm::greaterThan(pass.origin + pass.groups, size)) ||
                    std::uint64_t(SkyList::row(pass.groups.x, to.format)) * pass.groups.y * pass.groups.z > from.size.x)
                    return std::string("numbers placed into ") + to.name;
                continue;
            }
            if (pass.program >= programs.size())
                return "a program that is not there";
            const auto& program = programs[pass.program];
            std::string fault;
            std::vector<SkyUse> written, seen;
            std::uint32_t wants = 0;
            skyUses(program, pass, [&](const SkyBinding& bind, const SkyUse& use) {
                ++wants;
                if (bind.kind == SkyBind::constants) {
                    if (use.id % 256 || use.id >= list.constants.size())
                        fault = "constants";
                    return;
                }
                if (use.id >= items.size())
                    fault = "an item that is not there";
                else if (use.id >= given) {
                    const auto& item = items[use.id];
                    if (!item.wanted() || item.shape != bind.shape || (use.level != SkyUse::ALL && use.level >= item.levels) ||
                        (bind.kind == SkyBind::writes && item.shape != SkyShape::numbers && (item.format != bind.format || item.format == SkyFormat::byte2)) ||
                        (bind.kind != SkyBind::writes && item.shape != SkyShape::numbers && skyBits(item.format) != (bind.kind == SkyBind::bits)) ||
                        (bind.kind == SkyBind::writes && item.levels > 1 && use.level == SkyUse::ALL))
                        fault = item.name;
                } else if (bind.kind == SkyBind::writes)
                    fault = "writes what it is given";
                (bind.kind == SkyBind::writes ? written : seen).push_back(use);
            });
            if (pass.count != wants)
                fault = "count of bindings";
            for (const auto& w : written)
                for (const auto& s : seen)
                    if (w.id == s.id && (w.level == s.level || s.level == SkyUse::ALL))
                        fault = std::string("reads and writes ") + items[w.id].name;
            if (glm::any(glm::equal(pass.groups, glm::uvec3(0))) || glm::any(glm::greaterThan(pass.groups, glm::uvec3(65535))))
                fault = "size";
            if (!fault.empty())
                return std::string(program.name) + ": " + fault;
        }
    return {};
}

} // namespace engine::gpu::detail
