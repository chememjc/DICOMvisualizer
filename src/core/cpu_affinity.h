// cpu_affinity.h - hybrid CPU (P-core / E-core) detection, thread pinning, thread pool.
//
// Core selection can be overridden with the environment variable DV_CORES=p|e|all
// (p = performance cores, e = efficiency cores, all = every logical CPU) or in code
// with set_default_core_class() (the CLI option --cores does this and wins over the
// environment).
//
// OpenMP: omp_configure() sets the number of OpenMP threads to the number of CPUs of
// the chosen class and pins each OpenMP thread to one of them. Alternatively use the
// standard OpenMP environment, e.g. for 8 P-cores with hyperthreads (CPUs 0-15):
//     export OMP_NUM_THREADS=16 OMP_PLACES="{0}:16" OMP_PROC_BIND=close
// On macOS pinning is a no-op and all cores are reported as performance cores.
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dicom {

enum class CoreClass { Performance, Efficiency, Any };

std::vector<int> performance_cpus();  // logical CPU ids of P-cores (all CPUs if not hybrid)
std::vector<int> efficiency_cpus();   // logical CPU ids of E-cores (empty if not hybrid)
std::vector<int> all_cpus();
// CPUs for a class; Efficiency falls back to all CPUs if there are no E-cores.
std::vector<int> cpus_for(CoreClass c);

// Parse "p"/"e"/"all" (also "performance", "efficiency", "any"). ok may be null.
CoreClass parse_core_class(const std::string& s, bool* ok = nullptr);
const char* core_class_name(CoreClass c);
// Default class: explicit set_default_core_class() > DV_CORES env > Performance.
CoreClass default_core_class();
void set_default_core_class(CoreClass c);

// Pin the calling thread to the given CPUs (no-op on non-Linux or empty list).
void pin_current_thread(const std::vector<int>& cpus);

// Number of worker threads to use by default for a class (0 -> cpus_for(c).size()).
int default_thread_count(CoreClass c);

class ThreadPool {
public:
    // nthreads <= 0: one worker per CPU of the class. Worker i is pinned to CPU
    // cpus[i % cpus.size()] when pin is true.
    explicit ThreadPool(CoreClass c = default_core_class(), int nthreads = 0, bool pin = true);
    ~ThreadPool();
    ThreadPool(const ThreadPool&) = delete;
    ThreadPool& operator=(const ThreadPool&) = delete;

    int size() const { return (int)workers_.size(); }

    // Run fn(i) for i in [begin,end), in chunks of `grain` indices. Blocks until done.
    // Exceptions thrown by fn are rethrown in the caller (first one). Calling from a
    // worker thread (nested) runs serially.
    void parallel_for(int64_t begin, int64_t end, const std::function<void(int64_t)>& fn,
                      int64_t grain = 1);
    // Chunked variant: fn(chunkBegin, chunkEnd).
    void parallel_for_range(int64_t begin, int64_t end,
                            const std::function<void(int64_t, int64_t)>& fn, int64_t grain = 1);

private:
    struct Job {
        const std::function<void(int64_t, int64_t)>* fn = nullptr;
        int64_t end = 0, grain = 1;
        std::atomic<int64_t> next{0};
        std::exception_ptr error;
        std::mutex errMutex;
    };
    void workerLoop();
    std::vector<std::thread> workers_;
    std::mutex callMutex_;
    std::mutex m_;
    std::condition_variable cv_, doneCv_;
    Job* job_ = nullptr;
    uint64_t generation_ = 0;
    int remaining_ = 0;
    bool stop_ = false;
};

// Lazily created process-wide pool using default_core_class(). Configure before first use.
ThreadPool& global_pool();
void configure_global_pool(CoreClass c, int nthreads);  // replaces the pool (not thread safe)

// Configure OpenMP (if compiled in): num threads = CPUs of class (or nthreads if >0)
// and pin each OpenMP thread. Returns the OpenMP thread count (1 without OpenMP).
int omp_configure(CoreClass c = default_core_class(), int nthreads = 0);

}  // namespace dicom
