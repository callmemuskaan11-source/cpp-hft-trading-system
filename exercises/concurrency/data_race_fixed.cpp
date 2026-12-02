#include <mutex>
#include <thread>

#include "test_helpers.hpp"

int main() {
    for (int attempt = 0; attempt < 10; ++attempt) {
        int count = 0;
        std::mutex mutex;
        const auto increment = [&] {
            for (int i = 0; i < 10'000; ++i) {
                const std::lock_guard lock(mutex);
                ++count;
            }
        };
        {
            std::jthread first(increment);
            std::jthread second(increment);
        }
        CHECK_EQ(count, 20'000);
    }
    return test::failures == 0 ? 0 : 1;
}
