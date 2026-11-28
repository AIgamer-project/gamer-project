/**
 * @file guard.hpp
 * @brief JIT-9: pure, device-free decision logic for the "in-memory
 *        authoritative copy" guard of resident global JSON tables.
 *
 * The server keeps parsed JSON tables resident in `JsonCache` together with the
 * original bytes (`raw`) captured on first load. On shutdown (and on
 * `maa_guard {op:status}`) it compares each resident table with what is now on
 * disk and classifies it into one of four states (see `DriftKind`).
 *
 * SAFETY BOUNDARY (do not weaken): only **missing** and **corrupt** files are
 * ever written back. A **drifted** file — one that still parses but whose
 * semantics differ from the in-memory copy — is NEVER overwritten. During a
 * session, `compile.py` rewrites `alas_nav_tasks.json` / the task index and
 * `usage.py` rewrites the quick-reference table. Those are LEGITIMATE rewrites;
 * blindly writing the in-memory copy back at exit would roll freshly compiled
 * content back to a stale version = data destruction. So `restore_on_exit`
 * only ever affects missing/corrupt, never drifted.
 *
 * This header is pure logic: no file I/O, no clock, no device, no Session.
 * The disk reads / writes / clock live in `progressive.cpp::guard_report()`,
 * which feeds the booleans into `classify()` and uses `report_json()` /
 * `backup_name()` / `make_entry()` / `evaluate()` here. Keeping it pure makes
 * the whole decision reproducible in CI with fake data (guard_test.cpp).
 */
#pragma once

#include <cstdint>
#include <string>
#include <utility>

#include "maa_mcp/json.hpp"
#include "maa_mcp/task_index.hpp" // sha256_hex — reuse, do not reimplement SHA

namespace maa {
namespace guard {

/// Four outcomes of comparing one resident table with the disk file.
enum class DriftKind
{
    Ok,       // exists, parses, semantically identical (bytes may differ)
    Missing,  // file no longer exists
    Corrupt,  // exists but does not parse as JSON
    Drifted,  // exists, parses, but semantics differ (legitimate rewrite)
};

/// One resident entry: the path (cache key), the authoritative raw bytes and
/// their sha256 (reused from `task_index::sha256_hex`).
struct GuardEntry
{
    std::string path;
    std::string raw;
    std::string digest;
};

/// Build a GuardEntry, computing `digest = sha256(raw)`. Pure.
inline GuardEntry make_entry(std::string path, std::string raw)
{
    GuardEntry e;
    e.path = std::move(path);
    e.raw = std::move(raw);
    e.digest = task_index::sha256_hex(e.raw);
    return e;
}

/// The four-way decision, as a pure function of three booleans. This is the
/// single source of truth for the classification table.
inline DriftKind classify(bool exists, bool parse_ok, bool same_semantics)
{
    if (!exists) {
        return DriftKind::Missing;
    }
    if (!parse_ok) {
        return DriftKind::Corrupt;
    }
    if (!same_semantics) {
        return DriftKind::Drifted;
    }
    return DriftKind::Ok;
}

inline const char* kind_name(DriftKind kind)
{
    switch (kind) {
    case DriftKind::Ok: return "ok";
    case DriftKind::Missing: return "missing";
    case DriftKind::Corrupt: return "corrupt";
    case DriftKind::Drifted: return "drifted";
    }
    return "unknown";
}

/// The prescribed action for a kind. `restore` (missing/corrupt) means
/// "write the raw bytes back when restore is enabled" (待修复); `report`
/// (drifted) means "report only, NEVER overwrite"; `none` (ok) means no-op.
inline const char* action_for(DriftKind kind)
{
    switch (kind) {
    case DriftKind::Ok: return "none";
    case DriftKind::Missing: return "restore";
    case DriftKind::Corrupt: return "restore"; // backup + write raw bytes
    case DriftKind::Drifted: return "report";  // HARD RULE: never overwrite
    }
    return "report";
}

/// One per-entry report row: {path, digest, kind, action}. Pure.
inline mjson::Value report_json(const GuardEntry& e, DriftKind kind)
{
    mjson::Value out = mjson::Value::object();
    out.set("path", e.path);
    out.set("digest", e.digest);
    out.set("kind", kind_name(kind));
    out.set("action", action_for(kind));
    return out;
}

/// Backup filename for a corrupt file: `<name>.corrupt.<epochms>`. The epoch
/// is supplied by the caller (progressive.cpp has the clock); this stays pure.
inline std::string backup_name(const std::string& path, int64_t epoch_ms)
{
    return path + ".corrupt." + std::to_string(epoch_ms);
}

/// Full verdict for one entry, computed purely from bytes (no I/O, no clock).
/// `raw` = authoritative in-memory bytes; `disk_bytes` = current file bytes.
struct Verdict
{
    bool parse_ok = false;
    bool same_semantics = false;
    DriftKind kind = DriftKind::Missing;
};

inline Verdict evaluate(bool exists, const std::string& raw, const std::string& disk_bytes)
{
    Verdict v;
    if (!exists) {
        v.kind = classify(false, false, false);
        return v;
    }

    mjson::Value disk_val;
    std::string err;
    v.parse_ok = mjson::Value::parse(disk_bytes, disk_val, err);
    if (!v.parse_ok) {
        v.kind = classify(true, false, false);
        return v;
    }

    // Semantic comparison, NOT byte comparison: whitespace / formatting
    // differences must be `ok`, while a changed value must be `drifted`.
    // Both sides go through the same deterministic parser -> dump().
    mjson::Value mem_val;
    std::string mem_err;
    mjson::Value::parse(raw, mem_val, mem_err); // raw parsed OK at load time
    v.same_semantics = (disk_val.dump() == mem_val.dump());
    v.kind = classify(true, true, v.same_semantics);
    return v;
}

} // namespace guard
} // namespace maa
