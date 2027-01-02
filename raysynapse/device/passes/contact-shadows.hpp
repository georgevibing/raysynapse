// SPDX-License-Identifier: MIT
#pragma once

#include "../rhi/effects.hpp"
#include "mixed.hpp"
#include <array>
#include <utility>

namespace raysynapse::gpu::passes::mixed {

// The sample count of the depth image is part of the binding.
template<bool four>
inline constexpr std::array<rhi::Slot, 3> contactBindings{{
    {0, rhi::BindingAccess::uniform},
    {.number = 1, .access = rhi::BindingAccess::sample, .texel = rhi::Texel::exact, .multisampled = four},
    {3, rhi::BindingAccess::storageReadWrite}, // The light buffer, from which the camera reads the coverage.
}};

// Quality::contactShadows: contact shadows of the sun and selected lamps. Compute passes between the depth and the colour
// of a view. See shaders/contact-shadows.slang.
template<rhi::EffectDevice Gpu>
class ContactPass {
  public:
    static constexpr unsigned lights = 1 + detail::contactSlots; // Per view: the sun and its lamps.

    // Creates the programs for a camera with this sample count.
    void add(Gpu& gpu, unsigned views, unsigned samples) {
        const bool four = samples > 1;
        const std::span<const rhi::Slot> slots = four ? contactBindings<true> : contactBindings<false>;
        constexpr auto bytes = unsigned(sizeof(detail::ContactFrame));
        if (!tables.ready())
            tables.create(gpu, views, lights, slots, bytes);
        const auto program = [&](const char* file) {
            return gpu.kernel({file, "contactPass", "Contact shadows", slots, bytes});
        };
        kinds[four] = {program(four ? "contact-clear4" : "contact-clear"), program(four ? "contact-shadows4" : "contact-shadows"), true};
    }
    [[nodiscard]] bool ready(unsigned samples) const { return kinds[samples > 1].ready; }

    // Call after the depth draws of the view.
    void record(Gpu& gpu, typename Gpu::Recorder& recorder, unsigned view, unsigned samples, const typename Gpu::Lent& depth,
                const typename Gpu::Lent& light, const Contacts& plan) {
        const auto& kind = kinds[samples > 1];
        const std::array sources{depth.source, light.source};
        std::array<unsigned, lights> table{};
        for (unsigned i = 0; i < plan.frames.size(); ++i)
            table[i] = tables.bind(gpu, view, i, kind.march, std::as_bytes(plan.frames.subspan(i, 1)), sources);
        const std::array loans{&depth, &light};
        recorder.borrow(loans);
        recorder.begin("Contact shadows");
        // The marches write with atomics only, so they need a barrier after the clear but not between each other.
        bool cleared = false;
        for (const auto& step : plan.dispatches()) {
            if (std::exchange(cleared, step.clear))
                recorder.again(light);
            recorder.dispatch(step.clear ? kind.clear : kind.march, tables.tables, table[step.frame], {step.x, step.y});
        }
        recorder.end();
        recorder.give(loans);
    }
    void release(unsigned view) { tables.release(view); }
    void unbind() { tables.unbind(); } // Call when the light buffer is replaced.

  private:
    struct Kind {
        typename Gpu::Kernel clear, march;
        bool ready = false;
    };
    std::array<Kind, 2> kinds; // For one sample, then for four.
    rhi::LiveTables<Gpu> tables;
};

} // namespace raysynapse::gpu::passes::mixed
