#pragma once

#include <cstdint>
#include <limits>

namespace hft {

constexpr std::uint64_t saturating_counter_sum(std::uint64_t count,
                                              std::uint64_t delta) noexcept {
    constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
    return delta > maximum - count ? maximum : count + delta;
}

constexpr void add_to_counter(std::uint64_t& count, std::uint64_t delta = 1) noexcept {
    count = saturating_counter_sum(count, delta);
}

} // namespace hft
