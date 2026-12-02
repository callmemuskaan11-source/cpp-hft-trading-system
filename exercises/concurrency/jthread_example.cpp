#include <array>
#include <thread>

#include "test_helpers.hpp"

int main() {
    // Scope the workers inside the lifetime of the storage they borrow.
    std::array<int, 2> results{};
    {
        std::jthread first([&] { results[0] = 20; });
        std::jthread second([&] { results[1] = 22; });
    }
    CHECK_EQ(results[0] + results[1], 42);
    return test::failures == 0 ? 0 : 1;
}
