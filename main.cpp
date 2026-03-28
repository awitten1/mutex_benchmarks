#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <iostream>
#include <iomanip>
#include <locale>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <vector>

// A simple spinlock for comparison
class Spinlock {
    std::atomic_flag flag_ = ATOMIC_FLAG_INIT;
public:
    void lock() {
        while (flag_.test_and_set(std::memory_order_acquire)) {
            // Hint to the CPU that we're spinning
            #if defined(__x86_64__) || defined(_M_X64)
                __builtin_ia32_pause();
            #elif defined(__aarch64__)
                asm volatile("yield");
            #endif
        }
    }

    void unlock() {
        flag_.clear(std::memory_order_release);
    }
};

// ---------------------------------------------------------------------------
// Benchmark harness
// ---------------------------------------------------------------------------

struct BenchmarkResult {
    std::string mutex_name;
    int num_threads;
    int64_t total_iterations;
    double elapsed_seconds;
    double ops_per_second;
};

// Sink to prevent the compiler from optimizing out reads.
volatile int64_t do_not_optimize_sink;

enum class Workload { read_only, write_only };

// Lock wrapper: picks shared_lock for read-only on shared mutexes, lock_guard otherwise.
template <typename Mutex, Workload W>
struct ScopedLock {
    std::lock_guard<Mutex> guard;
    explicit ScopedLock(Mutex& m) : guard(m) {}
};

template <>
struct ScopedLock<std::shared_mutex, Workload::read_only> {
    std::shared_lock<std::shared_mutex> guard;
    explicit ScopedLock(std::shared_mutex& m) : guard(m) {}
};

template <typename Mutex, Workload W>
BenchmarkResult run_benchmark(const std::string& name,
                              int num_threads,
                              int64_t iterations_per_thread) {
    Mutex mtx;
    int64_t shared_data = 0;

    auto start = std::chrono::steady_clock::now();

    std::vector<std::thread> threads;
    threads.reserve(num_threads);

    for (int t = 0; t < num_threads; ++t) {
        threads.emplace_back([&] {
            int64_t local_sum = 0;
            for (int64_t i = 0; i < iterations_per_thread; ++i) {
                ScopedLock<Mutex, W> lock(mtx);
                if constexpr (W == Workload::write_only) {
                    ++shared_data;
                } else {
                    local_sum += shared_data;
                }
            }
            do_not_optimize_sink = local_sum;
        });
    }

    for (auto& th : threads) {
        th.join();
    }

    auto end = std::chrono::steady_clock::now();
    double elapsed = std::chrono::duration<double>(end - start).count();
    int64_t total_iters = static_cast<int64_t>(num_threads) * iterations_per_thread;

    return {
        .mutex_name = name,
        .num_threads = num_threads,
        .total_iterations = total_iters,
        .elapsed_seconds = elapsed,
        .ops_per_second = static_cast<double>(total_iters) / elapsed,
    };
}

// ---------------------------------------------------------------------------

// Format an integer with comma separators: 1234567 -> "1,234,567"
std::string format_with_commas(int64_t value) {
    auto s = std::to_string(value);
    int insert_pos = static_cast<int>(s.length()) - 3;
    while (insert_pos > 0) {
        s.insert(insert_pos, ",");
        insert_pos -= 3;
    }
    return s;
}

void print_header() {
    std::cout << std::left
              << std::setw(28) << "Mutex"
              << std::setw(10) << "Threads"
              << std::right
              << std::setw(16) << "Total Ops"
              << std::setw(14) << "Time (s)"
              << std::setw(20) << "Ops/sec"
              << '\n';
    std::cout << std::string(88, '-') << '\n';
}

void print_result(const BenchmarkResult& r) {
    std::cout << std::left
              << std::setw(28) << r.mutex_name
              << std::setw(10) << r.num_threads
              << std::right
              << std::setw(16) << format_with_commas(r.total_iterations)
              << std::fixed << std::setprecision(4)
              << std::setw(14) << r.elapsed_seconds
              << std::setw(20) << format_with_commas(static_cast<int64_t>(r.ops_per_second))
              << '\n';
}

int main(int argc, char* argv[]) {
    constexpr int64_t default_total_ops = 4'000'000;
    int64_t total_ops = default_total_ops;

    if (argc > 1) {
        total_ops = std::stoll(argv[1]);
    }

    const std::vector<int> thread_counts = {1, 2, 4, 8, 16};

    std::cout << "Total operations: " << format_with_commas(total_ops) << "\n\n";

    auto run_suite = [&](auto workload_tag, const char* title) {
        constexpr Workload W = decltype(workload_tag)::value;
        std::cout << title << "\n\n";
        print_header();

        for (int n : thread_counts) {
            if (n > static_cast<int>(std::thread::hardware_concurrency()) * 2) {
                continue;
            }

            int64_t iters_per_thread = total_ops / n;

            print_result(run_benchmark<std::mutex, W>(
                "std::mutex", n, iters_per_thread));
            print_result(run_benchmark<std::shared_mutex, W>(
                W == Workload::read_only ? "std::shared_mutex (shared)" : "std::shared_mutex",
                n, iters_per_thread));
            print_result(run_benchmark<std::recursive_mutex, W>(
                "std::recursive_mutex", n, iters_per_thread));
            print_result(run_benchmark<Spinlock, W>(
                "Spinlock", n, iters_per_thread));

            std::cout << '\n';
        }
    };

    run_suite(std::integral_constant<Workload, Workload::write_only>{},
              "=== WRITE-ONLY (exclusive lock, increment counter) ===");
    run_suite(std::integral_constant<Workload, Workload::read_only>{},
              "=== READ-ONLY (shared_lock where available, read counter) ===");

    return 0;
}
