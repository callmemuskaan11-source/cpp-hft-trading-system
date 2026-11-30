#pragma once

#include <cstddef>
#include <optional>

class FailAllocation {
public:
    explicit FailAllocation(std::size_t successful_allocations) noexcept;
    ~FailAllocation();

    FailAllocation(const FailAllocation&) = delete;
    FailAllocation& operator=(const FailAllocation&) = delete;

private:
    std::optional<std::size_t> previous_;
};
