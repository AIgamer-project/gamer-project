/**
 * @file route_cache_test.cpp
 * @brief Device-free unit test of JIT-2 routing cache (BFS + memoisation).
 *
 * Builds a fake adjacency list (no Session, no MaaFramework, no filesystem) and
 * exercises the exact same plan_route_bfs / resolve_route / RouteCache helpers
 * that Progressive uses. Verifies hit/miss, invalidation (clear + generation
 * bump), distinct keys not colliding, and that no_cache / cached / pure BFS all
 * return byte-identical routes.
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/route_cache_test.cpp \
 *       -o maa-mcp/build/route_cache_test.exe
 *   maa-mcp/build/route_cache_test.exe
 */

#include "maa_mcp/route_cache.hpp"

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

// Fake L1 adjacency list. Ambiguous = false everywhere; the BFS only needs
// from / button / to. Component 1: A,B,C,D,E. Component 2: X,Y.
std::vector<maa::NavEdge> fake_edges()
{
    return {
        { "A", "A_TO_B", { "B" }, false },
        { "B", "B_TO_C", { "C" }, false },
        { "C", "C_TO_D", { "D" }, false },
        { "A", "A_TO_E", { "E" }, false },
        { "E", "E_TO_D", { "D" }, false },
        { "X", "X_TO_Y", { "Y" }, false },
    };
}

// Human-readable route signature (buttons joined) for diagnostics.
std::string sig(const std::vector<maa::NavHop>& route)
{
    std::string out;
    for (const maa::NavHop& hop : route) {
        if (!out.empty()) {
            out += "|";
        }
        out += hop.button;
    }
    return out;
}

// Full equality including the per-hop `to` lists, not just buttons.
bool same_route(const std::vector<maa::NavHop>& a, const std::vector<maa::NavHop>& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].button != b[i].button || a[i].to != b[i].to) {
            return false;
        }
    }
    return true;
}

} // namespace

int main()
{
    using namespace maa;

    const std::vector<NavEdge> edges = fake_edges();

    // ---- 0. BFS sanity on the fake graph ------------------------------------
    const std::vector<NavHop> ad = plan_route_bfs(edges, "A", "D");
    check(sig(ad) == "A_TO_E|E_TO_D", "BFS A->D picks A_TO_E|E_TO_D");
    check(sig(plan_route_bfs(edges, "A", "C")) == "A_TO_B|B_TO_C", "BFS A->C");
    check(sig(plan_route_bfs(edges, "B", "D")) == "B_TO_C|C_TO_D", "BFS B->D");
    check(sig(plan_route_bfs(edges, "X", "Y")) == "X_TO_Y", "BFS X->Y");
    check(plan_route_bfs(edges, "A", "A").empty(), "start==target -> empty route");
    check(plan_route_bfs(edges, "", "D").empty(), "empty start -> empty route");
    check(plan_route_bfs(edges, "A", "NO_SUCH_PAGE").empty(), "unreachable -> empty route");

    // ---- 1. hit / miss ------------------------------------------------------
    RouteCache cache;
    const uint64_t gen0 = 0;
    const RouteResult first = resolve_route(edges, cache, gen0, "A", "D", false);
    check(!first.cached, "first call is a miss");
    check(same_route(first.route, ad), "miss route equals pure BFS");
    check(cache.size() == 1, "one entry stored after first call");

    const RouteResult second = resolve_route(edges, cache, gen0, "A", "D", false);
    check(second.cached, "second identical call is a hit");
    check(same_route(second.route, ad), "hit route equals pure BFS");
    check(same_route(first.route, second.route), "hit == computed route");

    // ---- 2. different keys never collide ------------------------------------
    const RouteResult ac = resolve_route(edges, cache, gen0, "A", "C", false);
    const RouteResult bd = resolve_route(edges, cache, gen0, "B", "D", false);
    const RouteResult xy = resolve_route(edges, cache, gen0, "X", "Y", false);
    check(!ac.cached && !bd.cached && !xy.cached, "new keys are misses");
    check(sig(ac.route) == "A_TO_B|B_TO_C", "A->C not clobbered");
    check(sig(bd.route) == "B_TO_C|C_TO_D", "B->D not clobbered");
    check(sig(xy.route) == "X_TO_Y", "X->Y not clobbered");
    check(cache.size() == 4, "four distinct (start,target) entries");

    const RouteResult ad_again = resolve_route(edges, cache, gen0, "A", "D", false);
    check(ad_again.cached, "A->D still a hit after inserting other keys");
    check(sig(ad_again.route) == "A_TO_E|E_TO_D", "A->D value not clobbered by other keys");

    // ---- 3. no_cache bypasses read AND write --------------------------------
    const size_t before = cache.size();
    const RouteResult nc = resolve_route(edges, cache, gen0, "A", "D", true);
    check(!nc.cached, "no_cache never reports cached");
    check(cache.size() == before, "no_cache does not write cache");
    check(same_route(nc.route, ad_again.route), "no_cache route == cached route");

    const RouteResult nc_new = resolve_route(edges, cache, gen0, "B", "C", true);
    check(!nc_new.cached, "no_cache on an uncached key still not cached");
    check(sig(nc_new.route) == "B_TO_C", "no_cache computes a correct route");
    check(cache.size() == before, "no_cache on a new key does not populate");
    const RouteResult bc_normal = resolve_route(edges, cache, gen0, "B", "C", false);
    check(!bc_normal.cached, "B->C is still a miss after a no_cache computation");

    // ---- 4. invalidation via clear() ----------------------------------------
    cache.clear();
    check(cache.size() == 0, "clear() drops every entry");
    const RouteResult after_clear = resolve_route(edges, cache, gen0, "A", "D", false);
    check(!after_clear.cached, "clear() invalidates the route (miss)");
    check(same_route(after_clear.route, ad), "recomputed route after clear is unchanged");

    // ---- 5. invalidation via generation bump (graph version change) ---------
    // 上一节 after_clear 已把 A->D 存回缓存，这里两次都是命中（缓存已预热）。
    const RouteResult warm = resolve_route(edges, cache, gen0, "A", "D", false);
    const RouteResult warm_hit = resolve_route(edges, cache, gen0, "A", "D", false);
    check(warm.cached && warm_hit.cached, "warm hits before generation change");
    check(same_route(warm.route, warm_hit.route), "warm routes identical");

    const uint64_t gen1 = gen0 + 1; // simulate ensure_graph reload / negative / cache clear
    const RouteResult stale = resolve_route(edges, cache, gen1, "A", "D", false);
    check(!stale.cached, "generation bump invalidates the cached route");
    check(cache.size() == 1, "stale entries dropped, one fresh entry stored");
    const RouteResult new_hit = resolve_route(edges, cache, gen1, "A", "D", false);
    check(new_hit.cached, "hit again under the new generation");
    check(same_route(new_hit.route, warm_hit.route), "route identical across generations");

    // ---- 6. no_cache == cached == pure BFS for every key --------------------
    const std::vector<std::pair<std::string, std::string>> keys = {
        { "A", "D" }, { "A", "C" }, { "A", "E" }, { "B", "D" },
        { "X", "Y" }, { "A", "A" }, { "A", "NO_SUCH_PAGE" },
    };
    for (const auto& key : keys) {
        RouteCache fresh;
        const std::vector<NavHop> ref = plan_route_bfs(edges, key.first, key.second);
        const RouteResult a = resolve_route(edges, fresh, 7, key.first, key.second, true);
        const RouteResult b = resolve_route(edges, fresh, 7, key.first, key.second, false);
        const RouteResult c = resolve_route(edges, fresh, 7, key.first, key.second, false);
        check(!a.cached && !b.cached && c.cached, "no_cache/miss/hit flags per key");
        check(same_route(a.route, ref) && same_route(b.route, ref) && same_route(c.route, ref),
              "no_cache == cached == pure BFS (incl. empty/unreachable routes)");
    }

    if (failures == 0) {
        std::puts("route_cache_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "route_cache_test: %d check(s) failed\n", failures);
    return 1;
}
