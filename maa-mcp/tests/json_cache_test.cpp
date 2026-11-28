/**
 * @file json_cache_test.cpp
 * @brief Device-free unit test of the JSON table cache (lazy load, TTL sweep, clear).
 *
 * Uses an injectable fake clock so eviction is fully deterministic: no wall-clock,
 * no file system, no framework. Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/json_cache_test.cpp \
 *       -o maa-mcp/build/json_cache_test.exe
 *   maa-mcp/build/json_cache_test.exe
 */

#include "maa_mcp/json_cache.hpp"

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

// --- injectable fake clock ---------------------------------------------------
int64_t fake_now = 0;
int64_t fake_clock()
{
    return fake_now;
}

// --- fake loaders ------------------------------------------------------------
bool fake_loader(const std::string& path, mjson::Value& out, std::string& err)
{
    (void)err;
    out = mjson::Value::object();
    out.set("path", path);
    out.set("n", 1);
    return true;
}

bool fail_loader(const std::string& path, mjson::Value& out, std::string& err)
{
    (void)out;
    (void)path;
    err = "boom";
    return false;
}

} // namespace

int main()
{
    using namespace maa;

    // 1. load on first use; subsequent hits return cached value.
    JsonCache cache(fake_clock, 1000); // ttl 1000 ms
    mjson::Value v;
    std::string err;
    fake_now = 0;
    check(cache.get("/a.json", fake_loader, v, err), "get loads /a.json");
    check(v.find("n") != nullptr && v.find("path") != nullptr, "loaded value carries payload");
    check(cache.contains("/a.json"), "contains after load");
    check(cache.size() == 1, "size == 1 after one load");

    // 2. touch refreshes last_used.
    fake_now = 500;
    cache.touch("/a.json");

    // 3. sweep BEFORE ttl: now=1000, last_used=500, age=500 < 1000 -> keep.
    std::vector<std::string> removed = cache.sweep(1000);
    check(removed.empty(), "no eviction before ttl expires");

    // 4. sweep AFTER ttl: now=2000, age=1500 > 1000 -> evict.
    removed = cache.sweep(2000);
    check(removed.size() == 1 && removed[0] == "/a.json", "evicted after ttl expires");
    check(cache.size() == 0, "empty after eviction");

    // 5. reload after sweep works and resets timestamps.
    fake_now = 2000;
    mjson::Value v2;
    check(cache.get("/a.json", fake_loader, v2, err), "reload after sweep");
    check(cache.size() == 1, "size == 1 after reload");

    // 6. stats: age_ms == now - loaded_at.
    fake_now = 2500;
    std::vector<JsonCache::Stat> stats = cache.stats(2500);
    check(stats.size() == 1 && stats[0].age_ms == 500, "stats age_ms == 500");

    // 7. clear drops everything and reports the count.
    int64_t cleared = cache.clear();
    check(cleared == 1, "clear returns count");
    check(cache.size() == 0, "empty after clear");

    // 8. multiple entries: only stale ones are swept.
    fake_now = 0;
    mjson::Value ignore;
    check(cache.get("/fresh.json", fake_loader, ignore, err), "load /fresh.json");
    check(cache.get("/stale.json", fake_loader, ignore, err), "load /stale.json");
    fake_now = 100;
    cache.touch("/fresh.json");
    // now=2000: /fresh last_used=100 (age 1900) vs /stale last_used=0 (age 2000) -> both > 1000
    removed = cache.sweep(2000);
    check(removed.size() == 2, "both stale entries evicted");
    cache.clear();

    // 9. loader failure propagates and does not insert.
    fake_now = 0;
    mjson::Value v3;
    check(!cache.get("/bad.json", fail_loader, v3, err), "loader failure -> get false");
    check(err == "boom", "loader error preserved");
    check(!cache.contains("/bad.json"), "failed load does not insert entry");

    // 10. default ttl is 600000 ms (clock arg supplied, ttl left at default).
    JsonCache def(fake_clock);
    check(def.ttl_ms() == 600000, "default ttl == 600000");
    def.set_ttl_ms(123);
    check(def.ttl_ms() == 123, "set_ttl_ms takes effect");

    // 11. explicit ttl override on sweep.
    JsonCache c2(fake_clock, 1000);
    fake_now = 0;
    c2.get("/x.json", fake_loader, ignore, err);
    removed = c2.sweep(500, 200); // override ttl 200: age 500 > 200 -> evict
    check(removed.size() == 1, "explicit sweep ttl override evicts");

    if (failures == 0) {
        std::puts("json_cache_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "json_cache_test: %d check(s) failed\n", failures);
    return 1;
}
