// cpu_affinity.cpp
#include "cpu_affinity.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>

#ifdef __linux__
#include <pthread.h>
#include <sched.h>
#endif
#ifdef DV_HAVE_OPENMP
#include <omp.h>
#endif

namespace dicom {

namespace {

#ifdef __linux__
std::vector<int> parse_cpu_list(const std::string& s) {
    std::vector<int> r;
    std::stringstream ss(s);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        size_t a = tok.find_first_of("0123456789");
        if (a == std::string::npos) continue;
        int lo = std::atoi(tok.c_str() + a), hi = lo;
        size_t d = tok.find('-', a);
        if (d != std::string::npos) hi = std::atoi(tok.c_str() + d + 1);
        for (int i = lo; i <= hi && i < 4096; i++) r.push_back(i);
    }
    std::sort(r.begin(), r.end());
    r.erase(std::unique(r.begin(), r.end()), r.end());
    return r;
}

bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path);
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}
#endif

struct Topology {
    std::vector<int> all, perf, eff;
};

int logical_cpu_count() {
    unsigned n = std::thread::hardware_concurrency();
    return n ? (int)n : 1;
}

Topology detect() {
    Topology t;
#ifdef __linux__
    std::string s;
    // Hybrid Intel: explicit sysfs lists.
    std::vector<int> core, atom;
    if (read_file("/sys/devices/cpu_core/cpus", s)) core = parse_cpu_list(s);
    if (read_file("/sys/devices/cpu_atom/cpus", s)) atom = parse_cpu_list(s);
    // All present CPUs.
    if (read_file("/sys/devices/system/cpu/present", s)) t.all = parse_cpu_list(s);
    if (t.all.empty()) {
        for (int i = 0; i < logical_cpu_count(); i++) t.all.push_back(i);
    }
    if (!core.empty() && !atom.empty()) {
        t.perf = core;
        t.eff = atom;
        return t;
    }
    // Fallback: group by cpuinfo_max_freq.
    std::map<long, std::vector<int>> groups;
    for (int c : t.all) {
        char path[128];
        std::snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
        if (read_file(path, s)) groups[std::atol(s.c_str())].push_back(c);
    }
    if (groups.size() >= 2) {
        long maxf = groups.rbegin()->first, minf = groups.begin()->first;
        // Treat as hybrid only if the spread is substantial (> 15 percent).
        if (maxf > 0 && (double)(maxf - minf) / (double)maxf > 0.15) {
            for (auto& g : groups) {
                if (g.first == maxf) t.perf = g.second;
                else t.eff.insert(t.eff.end(), g.second.begin(), g.second.end());
            }
            std::sort(t.eff.begin(), t.eff.end());
            return t;
        }
    }
    t.perf = t.all;
    return t;
#else
    for (int i = 0; i < logical_cpu_count(); i++) t.all.push_back(i);
    t.perf = t.all;
    return t;
#endif
}

const Topology& topo() {
    static const Topology t = detect();
    return t;
}

bool g_class_set = false;
CoreClass g_class = CoreClass::Performance;

thread_local bool tl_is_worker = false;

}  // namespace

std::vector<int> performance_cpus() { return topo().perf; }
std::vector<int> efficiency_cpus() { return topo().eff; }
std::vector<int> all_cpus() { return topo().all; }

std::vector<int> cpus_for(CoreClass c) {
    switch (c) {
        case CoreClass::Performance: return performance_cpus();
        case CoreClass::Efficiency: {
            auto e = efficiency_cpus();
            return e.empty() ? all_cpus() : e;
        }
        default: return all_cpus();
    }
}

CoreClass parse_core_class(const std::string& s0, bool* ok) {
    std::string s;
    for (char c : s0) s += (char)std::tolower((unsigned char)c);
    if (ok) *ok = true;
    if (s == "p" || s == "perf" || s == "performance") return CoreClass::Performance;
    if (s == "e" || s == "eff" || s == "efficiency") return CoreClass::Efficiency;
    if (s == "all" || s == "any" || s == "a") return CoreClass::Any;
    if (ok) *ok = false;
    return CoreClass::Performance;
}

const char* core_class_name(CoreClass c) {
    switch (c) {
        case CoreClass::Performance: return "performance";
        case CoreClass::Efficiency: return "efficiency";
        default: return "all";
    }
}

CoreClass default_core_class() {
    if (g_class_set) return g_class;
    if (const char* e = std::getenv("DV_CORES")) {
        bool ok = false;
        CoreClass c = parse_core_class(e, &ok);
        if (ok) return c;
    }
    return CoreClass::Performance;
}

void set_default_core_class(CoreClass c) {
    g_class = c;
    g_class_set = true;
}

void pin_current_thread(const std::vector<int>& cpus) {
#ifdef __linux__
    if (cpus.empty()) return;
    cpu_set_t set;
    CPU_ZERO(&set);
    for (int c : cpus)
        if (c >= 0 && c < CPU_SETSIZE) CPU_SET(c, &set);
    pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
#else
    (void)cpus;
#endif
}

int default_thread_count(CoreClass c) {
    int n = (int)cpus_for(c).size();
    return n > 0 ? n : 1;
}

// ------------------------------------------------------------------ ThreadPool
ThreadPool::ThreadPool(CoreClass c, int nthreads, bool pin) {
    std::vector<int> cpus = cpus_for(c);
    int n = nthreads > 0 ? nthreads : (int)cpus.size();
    if (n < 1) n = 1;
    for (int i = 0; i < n; i++) {
        int cpu = (pin && !cpus.empty()) ? cpus[i % cpus.size()] : -1;
        workers_.emplace_back([this, cpu] {
            tl_is_worker = true;
            if (cpu >= 0) pin_current_thread(std::vector<int>{cpu});
            workerLoop();
        });
    }
}

ThreadPool::~ThreadPool() {
    {
        std::lock_guard<std::mutex> lk(m_);
        stop_ = true;
    }
    cv_.notify_all();
    for (auto& t : workers_) t.join();
}

void ThreadPool::workerLoop() {
    uint64_t seen = 0;
    for (;;) {
        Job* j;
        {
            std::unique_lock<std::mutex> lk(m_);
            cv_.wait(lk, [&] { return stop_ || generation_ != seen; });
            if (stop_) return;
            seen = generation_;
            j = job_;
        }
        for (;;) {
            int64_t b = j->next.fetch_add(j->grain);
            if (b >= j->end) break;
            int64_t e = std::min(b + j->grain, j->end);
            try {
                (*j->fn)(b, e);
            } catch (...) {
                std::lock_guard<std::mutex> lk(j->errMutex);
                if (!j->error) j->error = std::current_exception();
                j->next.store(j->end);
            }
        }
        {
            std::lock_guard<std::mutex> lk(m_);
            if (--remaining_ == 0) doneCv_.notify_all();
        }
    }
}

void ThreadPool::parallel_for_range(int64_t begin, int64_t end,
                                    const std::function<void(int64_t, int64_t)>& fn, int64_t grain) {
    if (end <= begin) return;
    if (grain < 1) grain = 1;
    if (tl_is_worker || workers_.empty()) {
        for (int64_t b = begin; b < end; b += grain) fn(b, std::min(b + grain, end));
        return;
    }
    std::lock_guard<std::mutex> call(callMutex_);
    Job job;
    job.fn = &fn;
    job.end = end;
    job.grain = grain;
    job.next.store(begin);
    {
        std::lock_guard<std::mutex> lk(m_);
        job_ = &job;
        remaining_ = (int)workers_.size();
        generation_++;
    }
    cv_.notify_all();
    {
        std::unique_lock<std::mutex> lk(m_);
        doneCv_.wait(lk, [&] { return remaining_ == 0; });
        job_ = nullptr;
    }
    if (job.error) std::rethrow_exception(job.error);
}

void ThreadPool::parallel_for(int64_t begin, int64_t end, const std::function<void(int64_t)>& fn,
                              int64_t grain) {
    parallel_for_range(
        begin, end,
        [&fn](int64_t b, int64_t e) {
            for (int64_t i = b; i < e; i++) fn(i);
        },
        grain);
}

// ------------------------------------------------------------------ global pool
namespace {
std::mutex g_poolMutex;
std::unique_ptr<ThreadPool> g_pool;
}  // namespace

ThreadPool& global_pool() {
    std::lock_guard<std::mutex> lk(g_poolMutex);
    if (!g_pool) g_pool.reset(new ThreadPool(default_core_class(), 0, true));
    return *g_pool;
}

void configure_global_pool(CoreClass c, int nthreads) {
    std::lock_guard<std::mutex> lk(g_poolMutex);
    g_pool.reset(new ThreadPool(c, nthreads, true));
}

int omp_configure(CoreClass c, int nthreads) {
#ifdef DV_HAVE_OPENMP
    std::vector<int> cpus = cpus_for(c);
    int n = nthreads > 0 ? nthreads : (int)cpus.size();
    if (n < 1) n = 1;
    omp_set_num_threads(n);
#pragma omp parallel num_threads(n)
    {
        int tid = omp_get_thread_num();
        if (!cpus.empty()) pin_current_thread(std::vector<int>{cpus[tid % cpus.size()]});
    }
    return n;
#else
    (void)c;
    (void)nthreads;
    return 1;
#endif
}

}  // namespace dicom
