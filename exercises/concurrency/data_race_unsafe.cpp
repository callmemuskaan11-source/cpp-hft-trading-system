#include <iostream>
#include <latch>
#include <thread>

int main() {
    // Intentionally undefined behavior. Run only as a sanitizer demonstration.
    int count = 0;
    std::latch ready(2);
    const auto increment = [&] {
        ready.arrive_and_wait();
        for (int i = 0; i < 10'000; ++i) {
            ++count;
        }
    };
    {
        std::jthread first(increment);
        std::jthread second(increment);
    }
    std::cout << "Unsynchronized result: " << count << '\n';
}
