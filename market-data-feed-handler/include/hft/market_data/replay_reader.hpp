#pragma once

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

#include "hft/common/market_event.hpp"

namespace hft::market_data {

// Decode one complete LF-terminated CSV message. Invalid input returns nullopt.
[[nodiscard]] std::optional<MarketEvent> decode_market_message(std::string_view message) noexcept;

// Reads the headerless CSV format documented in event_writer.hpp.
class ReplayReader {
public:
    explicit ReplayReader(const std::filesystem::path& path);

    // Returns nullopt at clean EOF. Throws std::runtime_error on I/O or parse failure.
    std::optional<MarketEvent> next();

    // Read the original bytes of one message, including its LF when present.
    // The returned view lasts until the next read. Invalid records remain raw.
    std::optional<std::string_view> next_message();

private:
    std::filesystem::path path_;
    std::ifstream input_;
    std::string line_;
    std::size_t line_number_{};
};

} // namespace hft::market_data
