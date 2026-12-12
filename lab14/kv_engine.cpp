#include <iostream>
#include <vector>
#include <string>
#include <utility>
#include <mutex>
#include <thread>
#include <chrono>
#include <random>
#include <algorithm>
#include <iomanip>

// Упрощенный in-memory движок Key-Value хранилища "AetherKV" (версия v0.1-legacy)
class AetherKVStore {
private:
    // ДЕФЕКТ №1: Линейное хранение пар в векторе -> поиск и обновление занимают O(N)
    std::vector<std::pair<std::string, std::string>> storage_;
    // ДЕФЕКТ №3: Одна грубая глобальная блокировка на все операции чтения и записи
    std::mutex global_mtx_;

public:
    explicit AetherKVStore(size_t expected_keys = 1024) {
        (void)expected_keys;
    }

    // ДЕФЕКТ №2: Передача строк по значению вызывает лишние аллокации в куче и копирования
    void put(std::string key, std::string value) {
        std::lock_guard<std::mutex> lock(global_mtx_);
        for (size_t i = 0; i < storage_.size(); ++i) {
            // Линейное сравнение строк с провоцированием промахов кэша (pointer chasing)
            if (storage_[i].first == key) {
                storage_[i].second = value;
                return;
            }
        }
        // Отсутствие reserve() приводит к периодическим реаллокациям всего массива
        storage_.push_back(std::make_pair(key, value));
    }

    // Возврат копии std::string вместо записи результата по ссылке
    std::string get(std::string key) {
        std::lock_guard<std::mutex> lock(global_mtx_);
        for (size_t i = 0; i < storage_.size(); ++i) {
            if (storage_[i].first == key) {
                return storage_[i].second;
            }
        }
        return "";
    }

    size_t size() {
        std::lock_guard<std::mutex> lock(global_mtx_);
        return storage_.size();
    }
};

struct BenchConfig {
    size_t num_keys = 10000;
    int read_pct = 80;
    int num_threads = 4;
    size_t ops_per_thread = 25000;
};

int main(int argc, char* argv[]) {
    BenchConfig cfg;
    if (argc >= 2) cfg.num_keys = std::stoull(argv[1]);
    if (argc >= 3) cfg.read_pct = std::stoi(argv[2]);
    if (argc >= 4) cfg.num_threads = std::stoi(argv[3]);
    if (argc >= 5) cfg.ops_per_thread = std::stoull(argv[4]);

    // Предварительная генерация пула ключей и значений для чистоты замеров
    std::vector<std::string> keys_pool(cfg.num_keys);
    for (size_t i = 0; i < cfg.num_keys; ++i) {
        keys_pool[i] = "sector_node_telemetry_key_" + std::to_string(i);
    }
    std::vector<std::string> vals_pool(1024);
    for (size_t i = 0; i < vals_pool.size(); ++i) {
        vals_pool[i] = "updated_telemetry_packet_block_" + std::to_string(i * 13) + "_ok";
    }

    AetherKVStore store(cfg.num_keys);

    std::cout << "[INIT] Loading " << cfg.num_keys << " keys into AetherKV..." << std::endl;
    for (size_t i = 0; i < cfg.num_keys; ++i) {
        store.put(keys_pool[i], "payload_block_data_stream_hex_" + std::to_string(i * 17) + "_end");
    }

    std::cout << "[RUN ] Threads: " << cfg.num_threads
              << " | Workload: " << cfg.read_pct << "% GET / " << (100 - cfg.read_pct) << "% SET"
              << " | Total ops: " << (cfg.num_threads * cfg.ops_per_thread) << std::endl;

    std::vector<std::thread> workers;
    std::vector<std::vector<double>> thread_latencies(cfg.num_threads);
    std::vector<size_t> thread_checksums(cfg.num_threads, 0);

    auto t_start = std::chrono::high_resolution_clock::now();

    for (int t = 0; t < cfg.num_threads; ++t) {
        workers.emplace_back([&, t]() {
            std::mt19937 rng(42 + t);
            std::uniform_int_distribution<size_t> key_dist(0, cfg.num_keys - 1);
            std::uniform_int_distribution<int> op_dist(1, 100);

            auto& lats = thread_latencies[t];
            lats.reserve(cfg.ops_per_thread);
            size_t local_checksum = 0;

            for (size_t op = 0; op < cfg.ops_per_thread; ++op) {
                const std::string& k = keys_pool[key_dist(rng)];
                bool is_read = (op_dist(rng) <= cfg.read_pct);

                auto op_t0 = std::chrono::high_resolution_clock::now();
                if (is_read) {
                    std::string val = store.get(k);
                    local_checksum += val.size();
                } else {
                    store.put(k, vals_pool[op & 1023]);
                }
                auto op_t1 = std::chrono::high_resolution_clock::now();

                double us = std::chrono::duration<double, std::micro>(op_t1 - op_t0).count();
                lats.push_back(us);
            }
            thread_checksums[t] = local_checksum;
        });
    }

    for (auto& w : workers) w.join();
    auto t_end = std::chrono::high_resolution_clock::now();

    double total_sec = std::chrono::duration<double>(t_end - t_start).count();
    size_t total_ops = cfg.num_threads * cfg.ops_per_thread;
    double rps = total_ops / total_sec;

    size_t total_checksum = 0;
    for (size_t cs : thread_checksums) total_checksum += cs;

    std::vector<double> all_lats;
    all_lats.reserve(total_ops);
    double sum_us = 0.0;
    for (const auto& lats : thread_latencies) {
        for (double v : lats) {
            all_lats.push_back(v);
            sum_us += v;
        }
    }
    std::sort(all_lats.begin(), all_lats.end());
    double avg_us = sum_us / all_lats.size();
    double p99_us = all_lats[static_cast<size_t>(all_lats.size() * 0.99)];

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "================ BENCHMARK RESULT ================" << std::endl;
    std::cout << "Elapsed Time : " << total_sec << " s" << std::endl;
    std::cout << "Throughput   : " << rps << " ops/sec (RPS)" << std::endl;
    std::cout << "Avg Latency  : " << avg_us << " us" << std::endl;
    std::cout << "p99 Latency  : " << p99_us << " us" << std::endl;
    std::cout << "Checksum     : " << total_checksum << " (keys: " << store.size() << ")" << std::endl;
    std::cout << "==================================================" << std::endl;
    return 0;
}