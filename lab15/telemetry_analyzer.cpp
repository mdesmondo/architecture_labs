#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <random>
#include <vector>

// Структура телеметрического пакета (AoS с избыточными "холодными" полями = 216 байт)
struct TelemetryPacket {
    uint64_t packet_id;
    char sensor_tag[48];           // Холодное поле: идентификатор датчика
    double calibration_matrix[16]; // Холодное поле: 128 байт матрицы калибровки
    double x;                      // Горячее поле: координата X
    double y;                      // Горячее поле: координата Y
    double amplitude;              // Горячее поле: амплитуда сигнала
    uint32_t status_flags;         // Горячее поле: битовые флаги состояния
    uint32_t padding_crc;
};

struct ProcessingStats {
    double total_energy;
    uint64_t anomaly_count;
};

// УЗКОЕ МЕСТО №1: Вычислительная избыточность в критическом цикле
__attribute__((noinline))
double compute_signal_energy(double x, double y, double amp) {
    // Избыточная тригонометрия: sin^2(a) + cos^2(a) == 1.0, но CPU тратит десятки тактов
    double phase = std::atan2(y, x);
    double harmonic = std::sin(phase) * std::sin(phase) + std::cos(phase) * std::cos(phase);
    // Тяжелый квадратный корень и гипотенуза на каждом пакете
    double radius = std::hypot(x, y);
    return (amp * harmonic) / (1.0 + radius * 0.001);
}

// Выделенная функция горячего цикла для чистого анализа в perf report / perf annotate
__attribute__((noinline))
ProcessingStats process_telemetry(const std::vector<TelemetryPacket*>& stream, double threshold) {
    double total_energy = 0.0;
    uint64_t anomaly_count = 0;

    for (size_t i = 0; i < stream.size(); ++i) {
        const TelemetryPacket* pkt = stream[i];
        double energy = compute_signal_energy(pkt->x, pkt->y, pkt->amplitude);

        // УЗКОЕ МЕСТО №3: Непредсказуемые ветвления по случайным данным
        if (energy > threshold) {
            if ((pkt->status_flags & 0x01) != 0) {
                total_energy += energy * 1.25;
                anomaly_count++;
            } else if ((pkt->status_flags & 0x02) != 0) {
                total_energy += energy * 0.75;
                anomaly_count++;
            }
        } else {
            if ((pkt->status_flags & 0x03) == 0x03) {
                total_energy -= energy * 0.10;
            }
        }
    }
    return {total_energy, anomaly_count};
}

int main(int argc, char* argv[]) {
    if (argc < 4) {
        std::cerr << "Usage: " << argv[0]
                  << " <num_events> <noise_percent> <threshold>\n";
        return 1;
    }

    const size_t num_events = std::stoull(argv[1]);
    const int noise_percent = std::stoi(argv[2]);
    const double threshold = std::stod(argv[3]);

    std::mt19937_64 rng(42);
    std::uniform_real_distribution<double> coord_dist(-500.0, 500.0);
    std::uniform_real_distribution<double> amp_dist(0.0, 100.0);
    std::uniform_int_distribution<int> pct_dist(0, 99);

    // Единый пул памяти избавляет от миллионов системных вызовов malloc/free при старте,
    // но перемешанный массив указателей сохраняет эффект Pointer Chasing (УЗКОЕ МЕСТО №2)
    std::vector<TelemetryPacket> pool(num_events);
    std::vector<TelemetryPacket*> stream(num_events);

    for (size_t i = 0; i < num_events; ++i) {
        pool[i].packet_id = i;
        std::snprintf(pool[i].sensor_tag, sizeof(pool[i].sensor_tag), "GYRO_CH_%zu", i % 16);
        pool[i].x = coord_dist(rng);
        pool[i].y = coord_dist(rng);
        pool[i].amplitude = amp_dist(rng);
        uint32_t f = 0;
        if (pct_dist(rng) < noise_percent) f |= 0x01;
        if (pct_dist(rng) < noise_percent) f |= 0x02;
        pool[i].status_flags = f;
        stream[i] = &pool[i];
    }

    std::shuffle(stream.begin(), stream.end(), rng);

    // --- НАЧАЛО ПРОФИЛИРУЕМОГО УЧАСТКА ---
    auto t_start = std::chrono::high_resolution_clock::now();
    ProcessingStats stats = process_telemetry(stream, threshold);
    auto t_end = std::chrono::high_resolution_clock::now();
    // --- КОНЕЦ ПРОФИЛИРУЕМОГО УЧАСТКА ---

    double elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
    double m_events_per_sec = (static_cast<double>(num_events) / 1e6) / (elapsed_ms / 1000.0);

    std::cout << std::fixed << std::setprecision(3);
    std::cout << "Processed events : " << num_events << "\n";
    std::cout << "Elapsed time (ms): " << elapsed_ms << "\n";
    std::cout << "Throughput       : " << m_events_per_sec << " M events/sec\n";
    std::cout << "Anomalies found  : " << stats.anomaly_count
              << " (Energy checksum: " << stats.total_energy << ")\n";
    return 0;
}