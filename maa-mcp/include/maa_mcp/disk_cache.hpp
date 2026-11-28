/**
 * @file disk_cache.hpp
 * @brief Pure serialization of the JIT-5 cross-process node-set snapshot.
 *
 * This header is PURE logic: no Session, no MaaFramework, no filesystem, no
 * clock. It only turns `NodeSet` + `PipelineStamp` into deterministic bytes and
 * back. The disk I/O, path resolution and fail-safe degradation live in
 * `progressive.cpp` (`Progressive::pipeline_nodes`), exactly like JIT-1's
 * `task_index.hpp` / JIT-3's `node_cache.hpp`.
 *
 * Wire format (single line + one trailing newline, fixed field order):
 *   {"schema":1,"dir":<pipeline dir>,"files":<n>,"total_bytes":<n>,
 *    "max_mtime":<n>,"names":[...],"names_sha256":<hex>}
 *
 * `names_sha256` is sha256_hex over a canonical, length-prefixed rendering of
 * the (sorted) names, reusing `task_index.hpp::sha256_hex` — no SHA code is
 * duplicated here. `parse()` recomputes it over the parsed names, so any edit
 * to `names` that leaves an old digest is rejected (fail-safe).
 *
 * The snapshot is an ACCELERATION ONLY: on any parse/validation problem the
 * caller falls through to scan+parse and returns a byte-identical node set.
 */
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "maa_mcp/json.hpp"
#include "maa_mcp/node_cache.hpp"   // PipelineStamp / NodeSet
#include "maa_mcp/task_index.hpp"   // sha256_hex

namespace maa {
namespace disk_cache {

inline constexpr int kSchema = 1;
/// 仓库根 maa-mcp/.cache/pipeline_nodes.json 的末两段；拼装与定位在 progressive.cpp。
/// 绝不放进 pipeline/：MaaFramework 会把 pipeline/*.json 当节点加载。
inline constexpr const char* kCacheDir = ".cache";
inline constexpr const char* kCacheFile = "pipeline_nodes.json";

/// Parsed snapshot: the key (dir + stamp) and the value (the ordered names).
struct CachedNodeSet
{
    std::string dir;
    PipelineStamp stamp;
    NodeSet set;
};

/// Canonical, order-sensitive, delimiter-safe bytes fed to sha256_hex. The
/// `len:name\n` framing makes different name vectors hash differently even if
/// a name contained a separator. Both dump() and parse() use this exact form.
inline std::string names_bytes(const std::vector<std::string>& names)
{
    std::string out;
    for (const std::string& n : names) {
        out += std::to_string(n.size());
        out.push_back(':');
        out += n;
        out.push_back('\n');
    }
    return out;
}

inline std::string names_sha256(const std::vector<std::string>& names)
{
    return task_index::sha256_hex(names_bytes(names));
}

/// Deterministic serialization: names are sorted, fields are written in a fixed
/// order, and there is exactly one trailing newline. `dir` / names are escaped
/// by mjson::Value::dump(); numbers are emitted as integers for our ranges.
inline std::string dump(const PipelineStamp& stamp, const std::string& dir,
                       const std::vector<std::string>& names)
{
    std::vector<std::string> sorted = names;
    std::sort(sorted.begin(), sorted.end());

    mjson::Value root = mjson::Value::object();
    root.set("schema", kSchema);
    root.set("dir", dir);
    root.set("files", static_cast<int64_t>(stamp.files));
    root.set("total_bytes", static_cast<int64_t>(stamp.total_bytes));
    root.set("max_mtime", stamp.max_mtime);
    mjson::Value arr = mjson::Value::array();
    for (const std::string& n : sorted) {
        arr.push_back(n);
    }
    root.set("names", std::move(arr));
    root.set("names_sha256", names_sha256(sorted));

    std::string out = root.dump();
    out.push_back('\n');
    return out;
}

namespace detail {

inline bool as_uint(const mjson::Value* v, uint64_t& out)
{
    if (!v || !v->is_number()) {
        return false;
    }
    const double d = v->as_double();
    if (d < 0 || d > 9.0e18) { // keep well inside uint64 / double-exact range
        return false;
    }
    if (d != static_cast<double>(static_cast<uint64_t>(d))) {
        return false; // fractional number is not an integer field
    }
    out = static_cast<uint64_t>(d);
    return true;
}

inline bool as_i64(const mjson::Value* v, int64_t& out)
{
    if (!v || !v->is_number()) {
        return false;
    }
    const double d = v->as_double();
    if (d < -9.0e18 || d > 9.0e18) {
        return false;
    }
    if (d != static_cast<double>(static_cast<int64_t>(d))) {
        return false;
    }
    out = static_cast<int64_t>(d);
    return true;
}

} // namespace detail

/// Parse + validate a snapshot. Returns false (leaving `out` untouched) for a
/// bad schema, a missing/mistyped field, an unordered names array, or a digest
/// that does not match the recomputed one — the caller then degrades silently.
inline bool parse(const std::string& text, CachedNodeSet& out)
{
    mjson::Value root;
    std::string perr;
    if (!mjson::Value::parse(text, root, perr) || !root.is_object()) {
        return false;
    }

    const mjson::Value* schema = root.find("schema");
    if (!schema || !schema->is_number()
        || schema->as_double() != static_cast<double>(kSchema)) {
        return false;
    }

    const mjson::Value* dir = root.find("dir");
    if (!dir || !dir->is_string()) {
        return false;
    }

    uint64_t files = 0;
    uint64_t total_bytes = 0;
    int64_t max_mtime = 0;
    if (!detail::as_uint(root.find("files"), files)) {
        return false;
    }
    if (!detail::as_uint(root.find("total_bytes"), total_bytes)) {
        return false;
    }
    if (!detail::as_i64(root.find("max_mtime"), max_mtime)) {
        return false;
    }

    const mjson::Value* names_v = root.find("names");
    if (!names_v || !names_v->is_array()) {
        return false;
    }
    std::vector<std::string> names;
    names.reserve(names_v->items().size());
    for (const mjson::Value& item : names_v->items()) {
        if (!item.is_string()) {
            return false; // names must be an array of strings
        }
        names.push_back(item.as_string());
    }
    if (!std::is_sorted(names.begin(), names.end())) {
        return false; // names must be ordered (dump() always sorts)
    }

    const mjson::Value* sha = root.find("names_sha256");
    if (!sha || !sha->is_string() || sha->as_string() != names_sha256(names)) {
        return false;
    }

    // All checks passed: only now write `out` (fail-safe on every earlier return).
    CachedNodeSet tmp;
    tmp.dir = dir->as_string();
    tmp.stamp.files = static_cast<size_t>(files);
    tmp.stamp.total_bytes = total_bytes;
    tmp.stamp.max_mtime = max_mtime;
    tmp.set.names = std::move(names);
    out = std::move(tmp);
    return true;
}

} // namespace disk_cache
} // namespace maa
