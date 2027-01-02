// SPDX-License-Identifier: MIT
#include "transport.hpp"
#include "passes/temporal.hpp"

namespace raysynapse::gpu::passes::temporal {

void enlarge(std::span<const RenderTarget> views, std::span<std::uint64_t> shares, std::uint64_t& available,
             TemporalHistory tier, std::uint64_t limit, std::uint64_t unit, std::uint64_t larger) {
    std::uint64_t taken = 0;
    for (const auto each : shares)
        taken += pairBytes(each, unit);
    for (std::size_t i = 0; i < views.size(); ++i) {
        const auto own = pairBytes(shares[i], unit);
        const auto most = own + std::min(available, larger > taken ? larger - taken : 0);
        shares[i] = detail::temporalBytes(tier, views[i].width, views[i].height, limit, most - most % (2 * unit));
        const auto more = pairBytes(shares[i], unit) - own;
        available -= more;
        taken += more;
    }
}

std::vector<std::uint64_t> shareTargets(std::span<const RenderTarget> views, std::uint64_t& available,
                                        TemporalHistory tier, std::uint64_t limit, std::uint64_t unit) {
    std::vector<std::uint64_t> shares(views.size());
    for (const auto round : {TemporalHistory::output, tier})
        enlarge(views, shares, available, round, limit, unit);
    return shares;
}

std::uint64_t historyBytes(const RenderTarget& view, TemporalHistory tier, std::uint64_t limit, std::uint64_t unit,
                           std::uint64_t available, std::uint64_t larger) {
    const std::span one(&view, 1);
    auto shares = shareTargets(one, available, TemporalHistory::output, limit, unit);
    enlarge(one, shares, available, tier, limit, unit, larger);
    return shares[0];
}

} // namespace raysynapse::gpu::passes::temporal
