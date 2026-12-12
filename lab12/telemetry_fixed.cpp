#include <iostream>
#include <vector>
#include <thread>
#include <chrono>
#include <cstdint>
#include <atomic>

constexpr int NUM_THREADS = 4;
constexpr uint64_t ITERATIONS = 50000000ULL;

struct alignas(64) ChannelData {
    uint64_t value = 0;

    uint64_t checksum() const {
        return value;
    }
};

void worker(int tid, std::vector<ChannelData>& channels,
            uint64_t iters) {

    for (uint64_t i = 0; i < iters; ++i) {
        auto& ch = channels[tid];

        ch.value += 1;

        asm volatile("" ::: "memory");
    }
}

int main(int argc, char* argv[]) {

    int threads = (argc > 1)
        ? std::stoi(argv[1]) : NUM_THREADS;

    std::vector<ChannelData> channels(threads);

    auto start = std::chrono::high_resolution_clock::now();

    std::vector<std::thread> pool;

    for (int t = 0; t < threads; ++t) {
        pool.emplace_back(worker, t, std::ref(channels),
                          ITERATIONS / threads);
    }

    for (auto& th : pool) {
        th.join();
    }

    auto end = std::chrono::high_resolution_clock::now();

    double elapsed_ms =
        std::chrono::duration<double, std::milli>
        (end - start).count();

    uint64_t total_checksum = 0;

    for (const auto& ch : channels) {
        total_checksum += ch.checksum();
    }

    std::cout << "Threads: " << threads
              << " | sizeof(ChannelData): "
              << sizeof(ChannelData) << " B"
              << " | Time: " << elapsed_ms << " ms"
              << " | Checksum: " << total_checksum
              << std::endl;

    return 0;
}
