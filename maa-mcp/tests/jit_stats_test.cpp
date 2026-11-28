/**
 * @file jit_stats_test.cpp
 * @brief Device-free unit test of JIT-4 unified hit/miss/eviction counters.
 *
 * Pure logic only: no Session, no MaaFramework, no filesystem, no clock, no
 * locks. Exercises the exact JitStats header the server links.
 *
 * Covers:
 *   - initial state is all zero (four fixed keys present)
 *   - hit / miss / eviction accumulate independently
 *   - different keys never collide
 *   - reset() zeroes every counter but keeps the key shape
 *   - snapshot() returns a copy (mutating it does not affect the source)
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/jit_stats_test.cpp \
 *       -o maa-mcp/build/jit_stats_test.exe
 *   maa-mcp/build/jit_stats_test.exe
 */

#include "maa_mcp/jit_stats.hpp"

#include <cstdio>

namespace {

int failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

} // namespace

int main()
{
    using maa::JitStats;

    // ---- 1. initial state: four fixed keys, all counters zero ----
    {
        JitStats s;
        const auto snap = s.snapshot();
        check(snap.size() == 4, "snapshot exposes the four fixed keys");
        for (const auto& kv : snap) {
            check(kv.second.hits == 0 && kv.second.misses == 0 && kv.second.evictions == 0,
                  "initial counters are all zero");
        }
        check(snap.count(JitStats::kTaskIndex) == 1, "task_index key present");
        check(snap.count(JitStats::kRoute) == 1, "route key present");
        check(snap.count(JitStats::kNodeSet) == 1, "node_set key present");
        check(snap.count(JitStats::kJsonCache) == 1, "json_cache key present");
    }

    // ---- 2. hit / miss accumulate only on their own bump ----
    {
        JitStats s;
        s.bump_hit(JitStats::kTaskIndex);
        s.bump_hit(JitStats::kTaskIndex);
        s.bump_miss(JitStats::kTaskIndex);
        const auto snap = s.snapshot();
        check(snap.at(JitStats::kTaskIndex).hits == 2, "hits accumulate only on bump_hit");
        check(snap.at(JitStats::kTaskIndex).misses == 1, "misses accumulate only on bump_miss");
        check(snap.at(JitStats::kTaskIndex).evictions == 0, "hit/miss do not touch evictions");
    }

    // ---- 3. different keys never collide ----
    {
        JitStats s;
        s.bump_hit(JitStats::kRoute);
        s.bump_miss(JitStats::kNodeSet);
        s.bump_eviction(JitStats::kTaskIndex);
        const auto snap = s.snapshot();
        check(snap.at(JitStats::kRoute).hits == 1, "route hit isolated");
        check(snap.at(JitStats::kRoute).misses == 0, "route hit did not leak misses");
        check(snap.at(JitStats::kNodeSet).misses == 1, "node_set miss isolated");
        check(snap.at(JitStats::kNodeSet).hits == 0, "node_set miss did not leak hits");
        check(snap.at(JitStats::kTaskIndex).evictions == 1, "task_index eviction isolated");
        check(snap.at(JitStats::kTaskIndex).hits == 0 && snap.at(JitStats::kTaskIndex).misses == 0,
              "eviction did not leak into hit/miss");
    }

    // ---- 4. eviction counted independently ----
    {
        JitStats s;
        s.bump_eviction(JitStats::kRoute);
        s.bump_eviction(JitStats::kRoute);
        s.bump_hit(JitStats::kRoute);
        const auto snap = s.snapshot();
        check(snap.at(JitStats::kRoute).evictions == 2, "evictions accumulate independently");
        check(snap.at(JitStats::kRoute).hits == 1, "hit counted alongside eviction");
        check(snap.at(JitStats::kRoute).misses == 0, "eviction does not count as miss");
    }

    // ---- 5. reset() zeroes every counter but keeps the key shape ----
    {
        JitStats s;
        s.bump_hit(JitStats::kTaskIndex);
        s.bump_miss(JitStats::kRoute);
        s.bump_eviction(JitStats::kNodeSet);
        s.reset();
        const auto snap = s.snapshot();
        check(snap.size() == 4, "reset keeps the four keys");
        for (const auto& kv : snap) {
            check(kv.second.hits == 0 && kv.second.misses == 0 && kv.second.evictions == 0,
                  "reset zeroes every counter");
        }
        s.bump_hit(JitStats::kTaskIndex);
        check(s.snapshot().at(JitStats::kTaskIndex).hits == 1, "counting works after reset");
    }

    // ---- 6. snapshot() returns a copy, not a live view ----
    {
        JitStats s;
        s.bump_hit(JitStats::kTaskIndex);
        auto copy = s.snapshot();
        copy[JitStats::kTaskIndex].hits = 999;
        copy[JitStats::kRoute].misses = 42;
        const auto fresh = s.snapshot();
        check(fresh.at(JitStats::kTaskIndex).hits == 1, "mutating snapshot copy does not change source hits");
        check(fresh.at(JitStats::kRoute).misses == 0, "mutating snapshot copy does not inject keys into source");
    }

    if (failures == 0) {
        std::printf("jit_stats_test: PASS\n");
        return 0;
    }
    std::printf("jit_stats_test: %d FAILURE(S)\n", failures);
    return 1;
}
