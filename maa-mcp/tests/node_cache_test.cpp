/**
 * @file node_cache_test.cpp
 * @brief Device-free unit test of JIT-3 pipeline node-name cache (NodeCache).
 *
 * Pure logic only: no Session, no MaaFramework, no filesystem, no clock. It
 * exercises the exact NodeCache / PipelineStamp / NodeSet helpers that
 * Progressive::pipeline_nodes layers on top of load_pipeline_nodes().
 *
 * Covers:
 *   - same stamp hit (identical set returned)
 *   - stamp miss when files / total_bytes / max_mtime each change by one
 *   - distinct directories never collide
 *   - clear() makes the next get miss
 *   - bump_generation() invalidates old-generation entries lazily
 *   - snapshot() only reports live (current-generation) entries
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/node_cache_test.cpp \
 *       -o maa-mcp/build/node_cache_test.exe
 *   maa-mcp/build/node_cache_test.exe
 */

#include "maa_mcp/node_cache.hpp"

#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

maa::PipelineStamp stamp(size_t files, uint64_t bytes, int64_t mtime)
{
    maa::PipelineStamp s;
    s.files = files;
    s.total_bytes = bytes;
    s.max_mtime = mtime;
    return s;
}

maa::NodeSet set_of(std::vector<std::string> names)
{
    maa::NodeSet s;
    s.names = std::move(names);
    return s;
}

bool same(const maa::NodeSet& a, const maa::NodeSet& b)
{
    return a.names == b.names;
}

const char* kDirA = "tools/alas2maa/out/pipeline";
const char* kDirB = "maa-mcp/tests/fixtures/pipeline";

} // namespace

int main()
{
    // ---- 1. hit: same dir + same stamp returns the stored set ----
    {
        maa::NodeCache cache;
        const auto st = stamp(48, 886300, 1000);
        cache.put(kDirA, st, set_of({ "A_NODE", "B_NODE", "C_NODE" }));

        maa::NodeSet got;
        const bool hit = cache.get(kDirA, st, got);
        check(hit, "same dir + same stamp must hit");
        check(same(got, set_of({ "A_NODE", "B_NODE", "C_NODE" })), "hit returns the stored set verbatim");
        check(cache.size() == 1, "one entry after one put");
    }

    // ---- 2. stamp miss: each component alone invalidates ----
    {
        maa::NodeCache cache;
        const auto st = stamp(48, 886300, 1000);
        cache.put(kDirA, st, set_of({ "X" }));

        maa::NodeSet got;
        // files changed
        check(!cache.get(kDirA, stamp(49, 886300, 1000), got), "files+1 must miss");
        // bytes changed
        check(!cache.get(kDirA, stamp(48, 886301, 1000), got), "bytes+1 must miss");
        // mtime changed
        check(!cache.get(kDirA, stamp(48, 886300, 1001), got), "mtime+1 must miss");
        // untouched stamp still hits (misses above must not evict)
        check(cache.get(kDirA, st, got), "original stamp still hits after misses");
        check(same(got, set_of({ "X" })), "value intact after misses");
    }

    // ---- 3. different dirs never collide ----
    {
        maa::NodeCache cache;
        const auto st = stamp(3, 100, 7);
        cache.put(kDirA, st, set_of({ "ONLY_A" }));
        cache.put(kDirB, st, set_of({ "ONLY_B" }));

        maa::NodeSet a;
        maa::NodeSet b;
        check(cache.get(kDirA, st, a) && same(a, set_of({ "ONLY_A" })), "dir A keeps its own set");
        check(cache.get(kDirB, st, b) && same(b, set_of({ "ONLY_B" })), "dir B keeps its own set");
        check(cache.size() == 2, "two distinct dirs -> two entries");

        check(!cache.get("nope", st, a), "unknown dir misses");
    }

    // ---- 4. clear() drops everything immediately ----
    {
        maa::NodeCache cache;
        const auto st = stamp(1, 10, 1);
        cache.put(kDirA, st, set_of({ "N" }));
        cache.clear();
        maa::NodeSet got;
        check(!cache.get(kDirA, st, got), "clear() must make get miss");
        check(cache.size() == 0, "clear() empties entries");
    }

    // ---- 5. generation bump invalidates old-generation entries lazily ----
    {
        maa::NodeCache cache;
        const auto st = stamp(2, 20, 2);
        cache.put(kDirA, st, set_of({ "OLD" }));

        cache.bump_generation();
        maa::NodeSet got;
        check(!cache.get(kDirA, st, got), "bump_generation() invalidates even with identical stamp");
        check(cache.size() == 0, "stale entry is erased lazily on the first get");

        cache.put(kDirA, st, set_of({ "NEW" }));
        check(cache.get(kDirA, st, got) && same(got, set_of({ "NEW" })), "re-put under new generation hits");
        check(cache.generation() == 1, "generation counter advanced exactly once");
    }

    // ---- 6. snapshot reports only live entries ----
    {
        maa::NodeCache cache;
        const auto st = stamp(5, 50, 5);
        cache.put(kDirA, st, set_of({ "A1", "A2" }));
        cache.bump_generation();
        cache.put(kDirB, st, set_of({ "B1" }));

        const std::vector<maa::NodeCache::EntryInfo> live = cache.snapshot();
        check(live.size() == 1, "snapshot skips stale-generation entries");
        if (live.size() == 1) {
            check(live[0].dir == kDirB, "snapshot reports the live dir");
            check(live[0].names == 1, "snapshot reports name count");
            check(live[0].stamp.files == 5 && live[0].stamp.total_bytes == 50
                  && live[0].stamp.max_mtime == 5, "snapshot reports the stamp");
        }
    }

    // ---- 7. empty set is a legitimate cached value (not a miss marker) ----
    {
        maa::NodeCache cache;
        const auto st = stamp(0, 0, 0);
        cache.put(kDirA, st, set_of({}));
        maa::NodeSet got;
        got.names = { "sentinel" };
        check(cache.get(kDirA, st, got), "empty set still hits");
        check(got.names.empty(), "hit overwrites out with the empty cached set");
    }

    if (failures == 0) {
        std::printf("node_cache_test: PASS\n");
        return 0;
    }
    std::printf("node_cache_test: %d FAILURE(S)\n", failures);
    return 1;
}
