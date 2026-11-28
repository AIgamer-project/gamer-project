/**
 * @file route_cache.hpp
 * @brief Pure, device-free BFS routing and its (start,target) memoisation cache.
 *
 * Only depends on the standard library. No Session, no MaaFramework, no
 * filesystem: `plan_route_bfs` is the exact BFS that used to live inline in
 * Progressive::plan_route, lifted out verbatim so it can be unit-tested with a
 * fake adjacency list. `Progressive` feeds it the already-loaded `nav_edges_`
 * and layers `RouteCache` on top via `resolve_route`; nothing here changes what
 * route the BFS picks, caching only skips recomputing an identical result.
 *
 * Cache key is (start, target) AFTER the caller has canonicalised both through
 * page_alias_. Validity is tied to a caller-owned `generation` counter: any
 * graph reload / negative evidence / cache clear bumps it, and the cache drops
 * every entry stored under a different generation.
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace maa {

/// One row of C1 edges.json, reduced to what navigation needs.
struct NavEdge
{
    std::string from;
    std::string button;
    std::vector<std::string> to;
    bool ambiguous = false;
};

/// One hop of a planned route: click `button`, expect any page in `to`.
struct NavHop
{
    std::string button;
    std::vector<std::string> to;
};

/// Breadth-first shortest route over `edges` from `start` to `target`.
///
/// This is a verbatim extraction of the former Progressive::plan_route body
/// (`nav_edges_` replaced by the `edges` parameter). `start` / `target` are
/// already canonical page names. Self-loop edges are skipped. An empty vector
/// means "no route" (start==target, empty start, or target unreachable).
inline std::vector<NavHop> plan_route_bfs(
    const std::vector<NavEdge>& edges,
    const std::string& start,
    const std::string& target)
{
    std::vector<NavHop> route;
    if (start.empty() || start == target) {
        return route;
    }

    std::map<std::string, std::vector<size_t>> outgoing;
    for (size_t index = 0; index < edges.size(); ++index) {
        const NavEdge& edge = edges[index];
        // 自环边是页内动作（换对手之类），不是路径段
        if (edge.to.size() == 1 && edge.to.front() == edge.from) {
            continue;
        }
        outgoing[edge.from].push_back(index);
    }

    std::map<std::string, std::pair<std::string, size_t>> parent;
    std::map<std::string, bool> seen;
    std::deque<std::string> queue;
    seen[start] = true;
    queue.push_back(start);

    while (!queue.empty()) {
        const std::string node = queue.front();
        queue.pop_front();
        const auto it = outgoing.find(node);
        if (it == outgoing.end()) {
            continue;
        }
        for (size_t index : it->second) {
            for (const std::string& next : edges[index].to) {
                if (seen[next]) {
                    continue;
                }
                seen[next] = true;
                parent[next] = std::make_pair(node, index);
                if (next == target) {
                    queue.clear();
                    break;
                }
                queue.push_back(next);
            }
        }
    }

    if (!seen[target]) {
        return route;
    }

    std::string cursor = target;
    while (cursor != start) {
        const auto it = parent.find(cursor);
        if (it == parent.end()) {
            return std::vector<NavHop>{};
        }
        const NavEdge& edge = edges[it->second.second];
        NavHop hop;
        hop.button = edge.button;
        hop.to = edge.to;
        route.push_back(hop);
        cursor = it->second.first;
    }
    std::reverse(route.begin(), route.end());
    return route;
}

/// Memoisation of plan_route_bfs results, keyed by (start, target).
///
/// `generation` is an opaque version stamp supplied by the caller (Progressive
/// bumps it on every graph reload / negative evidence / cache clear). Entries
/// stored under a different generation are treated as stale: `get` reports a
/// miss and drops them, `put` resets the generation before inserting. `clear`
/// drops all entries immediately (its own generation stays unchanged).
class RouteCache
{
public:
    using Key = std::pair<std::string, std::string>;

    /// Return the cached route for (start,target) under `generation`.
    /// Returns false (miss) when the generation changed or the key is absent.
    bool get(uint64_t generation, const std::string& start,
             const std::string& target, std::vector<NavHop>& out)
    {
        if (generation != generation_) {
            entries_.clear();
            generation_ = generation;
            return false;
        }
        const auto it = entries_.find(Key{ start, target });
        if (it == entries_.end()) {
            return false;
        }
        out = it->second;
        return true;
    }

    /// Store a freshly computed route under `generation`.
    void put(uint64_t generation, const std::string& start,
             const std::string& target, std::vector<NavHop> route)
    {
        if (generation != generation_) {
            entries_.clear();
            generation_ = generation;
        }
        entries_[Key{ start, target }] = std::move(route);
    }

    /// Drop every entry now (used by the explicit invalidation points).
    void clear() { entries_.clear(); }

    size_t size() const { return entries_.size(); }
    uint64_t generation() const { return generation_; }

private:
    uint64_t generation_ = 0;
    std::map<Key, std::vector<NavHop>> entries_;
};

struct RouteResult
{
    std::vector<NavHop> route;
    bool cached = false; ///< true when served from RouteCache (not recomputed)
};

/// Compute a route with optional memoisation. `start` / `target` are already
/// canonical. `no_cache=true` bypasses the cache entirely (no read, no write)
/// so it can serve as a deterministic baseline; its result is identical to a
/// cache hit because both come from the same plan_route_bfs.
inline RouteResult resolve_route(
    const std::vector<NavEdge>& edges,
    RouteCache& cache,
    uint64_t generation,
    const std::string& start,
    const std::string& target,
    bool no_cache)
{
    if (no_cache) {
        return RouteResult{ plan_route_bfs(edges, start, target), false };
    }
    std::vector<NavHop> cached;
    if (cache.get(generation, start, target, cached)) {
        return RouteResult{ std::move(cached), true };
    }
    std::vector<NavHop> route = plan_route_bfs(edges, start, target);
    cache.put(generation, start, target, route);
    return RouteResult{ route, false };
}

} // namespace maa
