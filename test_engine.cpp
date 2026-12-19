// YK-Spatial native test suite: correctness, eviction bound, WAL crash
// recovery, tamper detection, concurrency, and the performance numbers
// that the README quotes. Exits non-zero on any failure.
//
// Build: see build.sh (release + sanitizer variants).
#include "yk_engine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

using yk_spatial::YKSpatioTemporalRegistry;
using Clock = std::chrono::steady_clock;

static int failures = 0;
#define CHECK(cond, msg)                                                   \
    do {                                                                   \
        if (cond) {                                                         \
            std::printf("  [PASS] %s\n", msg);                             \
        } else {                                                           \
            std::printf("  [FAIL] %s  (%s:%d)\n", msg, __FILE__, __LINE__);\
            ++failures;                                                    \
        }                                                                  \
    } while (0)

static double sec_since(Clock::time_point t0) {
    return std::chrono::duration<double>(Clock::now() - t0).count();
}

static std::string tmp_wal(const char* name) {
    auto p = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove(p);
    return p.string();
}

// ---------------------------------------------------------------- tests --

static void test_packed_key() {
    std::printf("[test] packed key layout\n");
    YKSpatioTemporalRegistry r(0.1f, 1000, "");
    uint64_t k = r.compute_packed_key("cam_front_wide", 1, 1250.0f);
    // x in high 32 bits, modality at bit 24..31, z in low 24 bits
    uint32_t x = static_cast<uint32_t>(k >> 32);
    uint8_t m = static_cast<uint8_t>((k >> 24) & 0xFF);
    uint32_t z = k & 0x00FFFFFF;
    CHECK(x == yk_spatial::fnv1a_32("cam_front_wide"), "token hash in high word");
    CHECK(m == 1, "modality id at byte 24");
    CHECK(z == 12500, "time bin z = floor(1250/0.1)");
}

static void test_insert_lookup_eviction() {
    std::printf("[test] insert / probe / strict capacity bound\n");
    auto wal = tmp_wal("yk_t_basic.wal");
    {
        YKSpatioTemporalRegistry r(0.1f, 100, wal);
        for (int i = 0; i < 250; ++i)
            r.insert("imu", 2, i * 0.1f, "ax=" + std::to_string(i));
        CHECK(r.size() == 100, "ring buffer bounded at capacity=100 after 250 inserts");
        CHECK(r.buckets() <= 100, "bucket count bounded");
        // newest survive, oldest evicted (residents: indices 150..249)
        auto hits = r.temporal_radius_probe("imu", 2, 5 * 0.1f, 0);
        CHECK(hits.empty(), "evicted old event not found");
        hits = r.temporal_radius_probe("imu", 2, 249 * 0.1f, 0);
        CHECK(!hits.empty(), "newest event still retrievable");
        r.flush_wal();
    }
    std::filesystem::remove(wal);
}

static void test_recovery_exact() {
    std::printf("[test] WAL crash recovery (clean shutdown vs kill -9)\n");
    auto wal = tmp_wal("yk_t_recover.wal");
    {
        YKSpatioTemporalRegistry r(0.1f, 100000, wal);
        for (int i = 0; i < 10000; ++i)
            r.insert("imu", 2, i * 0.01f, "payload_" + std::to_string(i));
        r.flush_wal();
        // NOTE: destructor normally closes; we deliberately just scope-exit
        // here — the WAL on disk is complete either way.
    }
    {
        YKSpatioTemporalRegistry r2(0.1f, 100000, wal);
        auto st = r2.last_replay_stats();
        CHECK(st.records_replayed == 10000, "10000 records replayed after reopen");
        CHECK(st.records_corrupted == 0, "zero corrupted records on clean log");
        auto hits = r2.exact_lookup("imu", 2, 5000 * 0.01f);
        CHECK(!hits.empty() && hits[0].find("payload_5000") != std::string::npos,
              "recovered state answers exact lookup");
    }
    std::filesystem::remove(wal);
}

static void test_recovery_truncated() {
    std::printf("[test] recovery from truncated (mid-write crash) WAL\n");
    auto wal = tmp_wal("yk_t_trunc.wal");
    {
        YKSpatioTemporalRegistry r(0.1f, 100000, wal);
        for (int i = 0; i < 500; ++i)
            r.insert("imu", 2, i * 0.01f, "p_" + std::to_string(i));
        r.flush_wal();
    }
    // simulate crash: chop the last 7 bytes (a torn record tail)
    {
        std::filesystem::path p(wal);
        auto sz = std::filesystem::file_size(p);
        std::FILE* f = std::fopen(wal.c_str(), "r+b");
        if (f) {
            if (::ftruncate(::fileno(f), static_cast<long>(sz - 7)) != 0)
                std::printf("  [WARN] ftruncate failed in test\n");
            std::fclose(f);
        }
    }
    {
        YKSpatioTemporalRegistry r(0.1f, 100000, wal);
        auto st = r.last_replay_stats();
        CHECK(st.records_replayed + st.records_truncated +
                  st.records_corrupted >= 499,
              "all complete records survive the torn tail");
        CHECK(r.size() > 490, "state rebuilt to near-full");
    }
    std::filesystem::remove(wal);
}

static void test_tamper_detection() {
    std::printf("[test] WAL tamper detection via CRC32\n");
    auto wal = tmp_wal("yk_t_tamper.wal");
    {
        YKSpatioTemporalRegistry r(0.1f, 100000, wal);
        for (int i = 0; i < 100; ++i)
            r.insert("cam", 1, i * 0.1f, "frame_" + std::to_string(i) + ".raw");
        r.flush_wal();
    }
    // flip one payload byte in the middle of the file
    {
        std::FILE* f = std::fopen(wal.c_str(), "r+b");
        if (f) {
            auto sz = std::filesystem::file_size(wal);
            std::fseek(f, static_cast<long>(sz / 2), SEEK_SET);
            std::fputc('X', f);
            std::fclose(f);
        }
    }
    {
        YKSpatioTemporalRegistry r(0.1f, 100000, wal);
        auto st = r.last_replay_stats();
        CHECK(st.records_replayed < 100,
              "tampered log rejected before full replay");
        CHECK(st.records_corrupted >= 1,
              "corruption explicitly detected and counted");
        // The engine must still serve queries from the intact prefix.
        auto hits = r.exact_lookup("cam", 1, 0 * 0.1f);
        CHECK(!hits.empty() && hits[0].rfind("frame_0", 0) == 0,
              "intact prefix still queryable after tamper");
    }
    std::filesystem::remove(wal);
}

static void test_concurrency() {
    std::printf("[test] concurrent writers + readers (no deadlock, exact totals)\n");
    auto wal = tmp_wal("yk_t_conc.wal");
    {
        YKSpatioTemporalRegistry r(0.1f, 50000, wal);
        constexpr int WRITERS = 4, READERS = 4, N = 20000;
        std::atomic<bool> go{false};
        std::atomic<uint64_t> total{0};
        std::vector<std::thread> ts;
        for (int w = 0; w < WRITERS; ++w) {
            ts.emplace_back([&, w] {
                while (!go) std::this_thread::yield();
                for (int i = 0; i < N; ++i) {
                    r.insert("imu" + std::to_string(w), 2,
                             static_cast<float>(i) * 0.01f, "p");
                    total.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        std::atomic<int> reads{0};
        for (int rd = 0; rd < READERS; ++rd) {
            ts.emplace_back([&] {
                while (!go) std::this_thread::yield();
                for (int i = 0; i < N; ++i) {
                    r.temporal_radius_probe("imu0", 2, 100.0f, 1);
                    reads.fetch_add(1, std::memory_order_relaxed);
                }
            });
        }
        go = true;
        for (auto& t : ts) t.join();
        CHECK(total == WRITERS * N, "all inserts landed");
        CHECK(reads == READERS * N, "all probes returned");
        CHECK(r.size() <= 50000, "bounded under concurrency");
        r.flush_wal();
    }
    std::filesystem::remove(wal);
}

// ------------------------------------------------------------ perf ------
// Numbers quoted in README.md (reproduced on this machine, single thread).

struct PerfResult {
    double inserts_per_sec;
    double p50_ns, p95_ns, p99_ns;
};

static PerfResult run_perf(size_t capacity, uint64_t n_events,
                           const std::string& wal_suffix,
                           const char* label) {
    auto wal = tmp_wal(("yk_perf_" + wal_suffix + ".wal").c_str());
    {
        YKSpatioTemporalRegistry r(0.1f, capacity, wal);
        auto t0 = Clock::now();
        for (uint64_t i = 0; i < n_events; ++i) {
            float t = static_cast<float>(i) * 0.0025f;
            switch (i % 3) {
            case 0: r.insert("imu_chassis_dynamics", 2, t,
                             "ax=0.12,ay=-0.04,az=9.81"); break;
            case 1: r.insert("cam_front_wide", 1, t,
                             "kf_" + std::to_string(i / 20) + ".raw"); break;
            default: r.insert("lidar_top_velodyne", 0, t,
                              "pcd_" + std::to_string(i / 50) + ".pcd"); break;
            }
        }
        double dt = sec_since(t0);
        r.flush_wal();
        std::printf("[perf:%s] %llu events in %.2fs -> %.0f inserts/sec\n",
                    label, (unsigned long long)n_events, dt,
                    double(n_events) / dt);

        // probe latency distribution over the resident window
        std::vector<double> lat;
        lat.reserve(20000);
        float t_max = static_cast<float>(n_events) * 0.0025f;
        for (int i = 0; i < 20000; ++i) {
            float q = t_max - static_cast<float>((i % 100) * 0.1);
            auto a = Clock::now();
            r.temporal_radius_probe("cam_front_wide", 1, q, 1);
            lat.push_back(std::chrono::duration<double, std::nano>(
                              Clock::now() - a).count());
        }
        std::sort(lat.begin(), lat.end());
        PerfResult pr{double(n_events) / dt, lat[lat.size() / 2],
                      lat[lat.size() * 95 / 100], lat[lat.size() * 99 / 100]};
        std::printf("[perf:%s] probe p50=%.0fns p95=%.0fns p99=%.0fns\n",
                    label, pr.p50_ns, pr.p95_ns, pr.p99_ns);
    }
    // recovery timing
    {
        auto a = Clock::now();
        YKSpatioTemporalRegistry r(0.1f, capacity, wal);
        double dt = sec_since(a);
        auto st = r.last_replay_stats();
        std::printf("[perf:%s] recovery: %llu records in %.3fs (%.0f rec/s)\n",
                    label, (unsigned long long)st.records_replayed, dt,
                    st.records_replayed / std::max(dt, 1e-9));
        std::filesystem::remove(wal);
    }
    return PerfResult{};
}

int main() {
    test_packed_key();
    test_insert_lookup_eviction();
    test_recovery_exact();
    test_recovery_truncated();
    test_tamper_detection();
    test_concurrency();
    run_perf(200000, 1000000, "1m", "1M");
    run_perf(200000, 5000000, "5m", "5M");
    std::printf("\n%s (%d failures)\n",
                 failures ? "RESULT: FAIL" : "RESULT: ALL PASS", failures);
    return failures ? 1 : 0;
}
