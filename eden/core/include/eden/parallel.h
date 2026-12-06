// Minimal portable parallel-for over an index range (std::thread, no OpenMP dependency).
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <thread>
#include <vector>

namespace eden {

inline int hardwareThreads() {
    unsigned n = std::thread::hardware_concurrency();
    return n == 0 ? 4 : int(n);
}

// Calls fn(i) for i in [begin, end). Work is handed out in chunks; fn must be thread safe.
template <class Fn>
void parallelFor(int64_t begin, int64_t end, Fn&& fn, int threads = 0, int64_t chunk = 4096) {
    if (end <= begin) return;
    if (threads <= 0) threads = hardwareThreads();
    int64_t total = end - begin;
    if (threads == 1 || total <= chunk) {
        for (int64_t i = begin; i < end; ++i) fn(i);
        return;
    }
    std::atomic<int64_t> next{begin};
    auto worker = [&]() {
        for (;;) {
            int64_t s = next.fetch_add(chunk);
            if (s >= end) break;
            int64_t e = std::min(end, s + chunk);
            for (int64_t i = s; i < e; ++i) fn(i);
        }
    };
    std::vector<std::thread> pool;
    int n = int(std::min<int64_t>(threads, (total + chunk - 1) / chunk));
    for (int t = 1; t < n; ++t) pool.emplace_back(worker);
    worker();
    for (auto& th : pool) th.join();
}

}  // namespace eden
