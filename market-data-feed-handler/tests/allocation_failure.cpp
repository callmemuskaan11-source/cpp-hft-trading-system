#include "allocation_failure.hpp"

#include <cstdlib>
#include <new>
#include <utility>

namespace {

thread_local std::optional<std::size_t> allocations_before_failure;

} // namespace

FailAllocation::FailAllocation(std::size_t successful_allocations) noexcept
    : previous_(std::exchange(allocations_before_failure, successful_allocations)) {}

FailAllocation::~FailAllocation() {
    allocations_before_failure = previous_;
}

// Test-executable replacement for the ordinary scalar allocations used by
// the book's map, list, and index. Fail once, only inside an armed scope.
void* operator new(std::size_t size) {
    if (allocations_before_failure) {
        if (*allocations_before_failure == 0) {
            allocations_before_failure.reset();
            throw std::bad_alloc{};
        }
        --*allocations_before_failure;
    }
    if (auto* memory = std::malloc(size == 0 ? 1 : size)) {
        return memory;
    }
    throw std::bad_alloc{};
}

void operator delete(void* memory) noexcept {
    std::free(memory);
}

void operator delete(void* memory, std::size_t) noexcept {
    ::operator delete(memory);
}
