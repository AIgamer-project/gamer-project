/**
 * @file json_cache.hpp
 * @brief Device-independent, lazy-loading, TTL-evicting cache for parsed JSON tables.
 *
 * Keys are absolute file paths (graph pages.json / edges.json / local nodes.json,
 * and anything else the server wants to keep resident but reclaim when idle).
 * Values are parsed `mjson::Value` payloads; nothing here touches a controller,
 * an emulator or the screen, so the whole thing is unit-testable with a fake clock.
 *
 * Eviction is pull-based: `sweep(now, ttl)` is called at the start of each tool
 * entry (no background thread). Entries whose `last_used` is older than `ttl`
 * (default 600000 ms = 10 min) are dropped and reported.
 */

#pragma once

#include <chrono>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "maa_mcp/json.hpp"

namespace maa {

/// Epoch milliseconds from the system clock; the cache default clock.
inline int64_t system_clock_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

/// Default wall-clock loader: read `path` from disk and parse as JSON.
/// Returns false (and fills `err`) when the file is missing or unparseable.
bool load_json_file(const std::string& path, mjson::Value& out, std::string& err);

/// Like load_json_file, but a missing file yields an empty object instead of an
/// error. Used for optional graph tables (pages.json / local nodes.json) whose
/// absence simply means "no extra data" rather than a hard failure.
bool load_json_file_optional(const std::string& path, mjson::Value& out, std::string& err);

class JsonCache
{
public:
    using Clock = std::function<int64_t()>;            // returns epoch milliseconds
    using Loader = std::function<bool(const std::string&, mjson::Value&, std::string&)>;

    static constexpr int64_t kDefaultTtlMs = 600000;  // 10 minutes

    explicit JsonCache(Clock clock = system_clock_ms, int64_t ttl_ms = kDefaultTtlMs)
        : clock_(std::move(clock)), ttl_ms_(ttl_ms)
    {
    }

    /// Load `path` through `loader` on first use; afterwards return the cached
    /// value. `last_used` is bumped on every hit. Returns false only when the
    /// loader fails (never on a subsequent hit).
    /// On the FIRST load only (a miss), the file is read once more to capture
    /// its original bytes into `entry.raw` — the in-memory authoritative copy
    /// used by the JIT-9 exit guard. Cache hits never touch the disk. For keys
    /// that are not real files (e.g. JIT-1's composite index cache key) or
    /// optional tables missing at load time, the extra read simply fails and
    /// `raw` stays empty; such entries are not guardable and are skipped.
    bool get(const std::string& path, const Loader& loader, mjson::Value& out, std::string& err)
    {
        auto it = entries_.find(path);
        if (it != entries_.end()) {
            it->second.last_used = clock_();
            out = it->second.value;
            return true;
        }
        if (!loader(path, out, err)) {
            return false;
        }
        Entry& entry = entries_[path];
        entry.value = out;
        entry.loaded_at = clock_();
        entry.last_used = entry.loaded_at;
        entry.raw = read_file_bytes(path);
        return true;
    }

    /// Refresh `last_used` for `path` (no-op when absent).
    void touch(const std::string& path)
    {
        auto it = entries_.find(path);
        if (it != entries_.end()) {
            it->second.last_used = clock_();
        }
    }

    /// Evict entries whose (now - last_used) exceeds `ttl_ms` (or the configured
    /// default when ttl_ms < 0). Returns the evicted absolute paths.
    std::vector<std::string> sweep(int64_t now, int64_t ttl_ms = -1)
    {
        const int64_t limit = ttl_ms < 0 ? ttl_ms_ : ttl_ms;
        std::vector<std::string> removed;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (now - it->second.last_used > limit) {
                removed.push_back(it->first);
                it = entries_.erase(it);
            }
            else {
                ++it;
            }
        }
        return removed;
    }

    /// Drop a single entry by key (no-op when absent). Returns true when it
    /// existed. Used by `maa_usage {refresh:true}` to force one file to reload
    /// without evicting the other resident tables (clear() is all-or-nothing).
    bool invalidate(const std::string& path)
    {
        return entries_.erase(path) != 0;
    }

    /// Drop every entry; returns the number removed.
    int64_t clear()
    {
        const int64_t n = static_cast<int64_t>(entries_.size());
        entries_.clear();
        return n;
    }

    struct Stat
    {
        std::string path;
        int64_t age_ms = 0; // now - loaded_at
    };

    std::vector<Stat> stats(int64_t now) const
    {
        std::vector<Stat> out;
        out.reserve(entries_.size());
        for (const auto& kv : entries_) {
            Stat s;
            s.path = kv.first;
            s.age_ms = now - kv.second.loaded_at;
            out.push_back(std::move(s));
        }
        return out;
    }

    int64_t now() const { return clock_(); }
    int64_t ttl_ms() const { return ttl_ms_; }
    void set_ttl_ms(int64_t ttl_ms) { ttl_ms_ = ttl_ms; }
    size_t size() const { return entries_.size(); }
    bool contains(const std::string& path) const { return entries_.count(path) != 0; }

    /// All resident cache keys (snapshot). Used by the JIT-9 guard to iterate
    /// the tables it must verify on exit. Non-file composite keys are included
    /// but have empty `raw` and are skipped by the guard.
    std::vector<std::string> paths() const
    {
        std::vector<std::string> out;
        out.reserve(entries_.size());
        for (const auto& kv : entries_) {
            out.push_back(kv.first);
        }
        return out;
    }

    /// Pointer to a resident entry's authoritative raw bytes, or nullptr when
    /// the key is absent (or never loaded from a real file). Valid until the
    /// entry is evicted (invalidate / clear / sweep).
    const std::string* raw_of(const std::string& path) const
    {
        auto it = entries_.find(path);
        return it == entries_.end() ? nullptr : &it->second.raw;
    }

private:
    /// Read a whole file as raw bytes; returns empty on any failure. Never
    /// throws. Used only on a cache miss to capture the authoritative bytes.
    static std::string read_file_bytes(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file) {
            return {};
        }
        return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    }

    struct Entry
    {
        mjson::Value value;
        std::string raw;           // JIT-9: original bytes captured on first load
        int64_t loaded_at = 0;
        int64_t last_used = 0;
    };

    Clock clock_;
    int64_t ttl_ms_;
    std::map<std::string, Entry> entries_;
};

inline bool load_json_file(const std::string& path, mjson::Value& out, std::string& err)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        err = "cannot read " + path;
        return false;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (!mjson::Value::parse(text, out, err)) {
        err = path + ": " + err;
        return false;
    }
    return true;
}

inline bool load_json_file_optional(const std::string& path, mjson::Value& out, std::string& err)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        out = mjson::Value::object(); // 缺失 = 无额外数据，不算错误
        return true;
    }
    const std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (!mjson::Value::parse(text, out, err)) {
        err = path + ": " + err;
        return false;
    }
    return true;
}

} // namespace maa
