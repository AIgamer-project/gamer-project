/**
 * @file node_cache.hpp
 * @brief Pure, device-free cache for the pipeline node-name set (JIT-3).
 *
 * Only depends on the standard library. No Session, no MaaFramework, no
 * filesystem, no clock: `Progressive::pipeline_nodes` computes a cheap
 * `PipelineStamp` over the pipeline JSON files (with std::error_code) and layers
 * `NodeCache` on top of the real `load_pipeline_nodes` scan+parse. A hit
 * reuses the cached `NodeSet`, a miss recomputes it. Caching only skips
 * recomputing an identical result; it never changes which nodes are returned.
 *
 * Invalidation is two-fold and deliberately caller-driven (no TTL here):
 *   - stamp mismatch (files / total_bytes / max_mtime) -> miss;
 *   - generation mismatch -> miss. `bump_generation()` makes every entry
 *     written under an older generation stale without erasing them eagerly
 *     (same 失效口径 as RouteCache / graph_generation_); `clear()` drops all
 *     entries immediately. The caller (Progressive) decides when to bump /
 *     clear (maa_cache clear / sweep unload) and when to re-stat.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace maa {

/// Cheap fingerprint of a pipeline directory, computed by the caller with
/// std::error_code stat. Any stat failure is reported to the caller, which
/// then returns a fresh result and does NOT write to the cache (fail-safe).
struct PipelineStamp
{
    size_t files = 0;         ///< number of pipeline/*.json files
    uint64_t total_bytes = 0; ///< cumulative file sizes
    int64_t max_mtime = 0;    ///< max last_write_time, milliseconds since epoch
};

inline bool operator==(const PipelineStamp& a, const PipelineStamp& b)
{
    return a.files == b.files
        && a.total_bytes == b.total_bytes
        && a.max_mtime == b.max_mtime;
}

/// The cached value: an ORDERED node-name set (sorted for deterministic compare).
struct NodeSet
{
    std::vector<std::string> names;
};

/// Memoisation of the pipeline node-name set, keyed by directory string.
/// Pure logic: no filesystem, no clock, no TTL. See the file header for the
/// two invalidation mechanisms (stamp + generation).
class NodeCache
{
public:
    struct EntryInfo
    {
        std::string dir;
        PipelineStamp stamp;
        size_t names = 0;
    };

    /// Return the cached set for `dir` when BOTH generation and stamp match.
    /// Returns false (miss) otherwise; `out` is left untouched on a miss.
    bool get(const std::string& dir, const PipelineStamp& stamp, NodeSet& out)
    {
        auto it = entries_.find(dir);
        if (it == entries_.end()) {
            return false;
        }
        if (it->second.generation != generation_) {
            entries_.erase(it); // stale generation: drop just this entry
            return false;
        }
        if (!(it->second.stamp == stamp)) {
            return false; // directory fingerprint changed
        }
        out = it->second.set;
        return true;
    }

    /// Store a freshly computed set under the current generation.
    void put(const std::string& dir, const PipelineStamp& stamp, NodeSet set)
    {
        entries_[dir] = Entry{ stamp, std::move(set), generation_ };
    }

    /// Drop every entry now (used by the explicit invalidation points).
    void clear() { entries_.clear(); }

    uint64_t generation() const { return generation_; }

    /// ++generation: invalidate every old entry even when its stamp is
    /// unchanged (same invalidation style as RouteCache / graph_generation_).
    /// Entries are not erased eagerly; `get` drops them lazily.
    void bump_generation() { ++generation_; }

    size_t size() const { return entries_.size(); }

    /// Snapshot of live (current-generation) entries, for maa_cache stats.
    std::vector<EntryInfo> snapshot() const
    {
        std::vector<EntryInfo> out;
        out.reserve(entries_.size());
        for (const auto& kv : entries_) {
            if (kv.second.generation != generation_) {
                continue;
            }
            EntryInfo info;
            info.dir = kv.first;
            info.stamp = kv.second.stamp;
            info.names = kv.second.set.names.size();
            out.push_back(std::move(info));
        }
        return out;
    }

private:
    struct Entry
    {
        PipelineStamp stamp;
        NodeSet set;
        uint64_t generation = 0;
    };

    uint64_t generation_ = 0;
    std::map<std::string, Entry> entries_;
};

} // namespace maa
