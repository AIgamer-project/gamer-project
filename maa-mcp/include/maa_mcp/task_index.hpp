/**
 * @file task_index.hpp
 * @brief Pure helpers for the JIT-1 compiled-task flat index.
 *
 * `compile.py` emits `out/alas_nav_tasks_index.json` — the resource-bundle `out`
 * ROOT, NOT `out/pipeline/`:
 *   { "schema": 1, "source_sha256": <sha256 of alas_nav_tasks.json bytes>,
 *     "tasks": { "<id>": <the TASK_* node's attach object> } }
 *
 * Why it must NOT live inside the pipeline directory: MaaFramework loads every
 * json there as a node file. This `{schema, tasks}` index is not a node file, so
 * leaving it in the pipeline directory makes the WHOLE resource bundle fail to
 * load ("failed to load resource bundle") and every `maa_connect`-dependent tool
 * dies with it. The index is a plain derived artifact parked at the `out` root.
 *
 * This module is pure and device-free (no Session, no filesystem): it hashes raw
 * bytes, validates an index against that hash, and looks up a task. The disk I/O,
 * TTL caching and fail-safe fallback live in `progressive.cpp`. Keeping the logic
 * here is what makes it reproducible in CI with the emulator offline — same idea
 * as `task_validation.hpp` / `tests/task_dry_run_test.cpp`.
 *
 * The index is ONLY an acceleration: on any miss/mismatch/parse problem the
 * caller must fall back to reading `tasks/proposals/<id>.json` (fail-safe). The
 * index never changes what a task means.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "maa_mcp/json.hpp"

namespace maa {
namespace task_index {

inline constexpr int kSchema = 1;
// 索引位于资源包 out 根目录，绝不放 pipeline/：MaaFramework 会把 pipeline/*.json
// 当节点加载，非节点文件会让整个资源包加载失败（见文件头注释）。
inline constexpr const char* kIndexFile = "alas_nav_tasks_index.json";
inline constexpr const char* kSourceFile = "alas_nav_tasks.json";

inline uint32_t rotr(uint32_t x, unsigned n)
{
    return (x >> n) | (x << (32 - n));
}

/// SHA-256 (FIPS 180-4) over raw bytes -> lowercase hex. Matches Python
/// `hashlib.sha256(data).hexdigest()`, so a digest written by `compile.py`
/// compares equal to one computed at runtime over the same file bytes.
inline std::string sha256_hex(const std::string& data)
{
    static const uint32_t K[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
        0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
        0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
        0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
        0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
        0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
        0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
        0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
        0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
        0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
        0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
    };
    uint32_t h[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };

    std::vector<unsigned char> msg(data.begin(), data.end());
    const uint64_t bit_len = static_cast<uint64_t>(data.size()) * 8;
    msg.push_back(0x80);
    while (msg.size() % 64 != 56) {
        msg.push_back(0);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<unsigned char>((bit_len >> (i * 8)) & 0xff));
    }

    for (size_t off = 0; off < msg.size(); off += 64) {
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(msg[off + 4 * i]) << 24)
                 | (static_cast<uint32_t>(msg[off + 4 * i + 1]) << 16)
                 | (static_cast<uint32_t>(msg[off + 4 * i + 2]) << 8)
                 | static_cast<uint32_t>(msg[off + 4 * i + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
        uint32_t e = h[4], f = h[5], g = h[6], hh = h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ (~e & g);
            const uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            const uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t t2 = S0 + maj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
        h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
    }

    static const char* hex = "0123456789abcdef";
    std::string out;
    out.reserve(64);
    for (uint32_t v : h) {
        for (int s = 28; s >= 0; s -= 4) {
            out.push_back(hex[(v >> s) & 0xf]);
        }
    }
    return out;
}

/// Validate a parsed index against the sha256 of the current
/// `alas_nav_tasks.json`. Pure. Returns false (and sets `note`) for a bad
/// schema, a missing digest, or a digest mismatch — the caller then falls back
/// to proposals (fail-safe).
inline bool validate(const mjson::Value& index, const std::string& source_sha256, std::string& note)
{
    if (!index.is_object()) {
        note = "task index is not a JSON object";
        return false;
    }
    const mjson::Value* schema = index.find("schema");
    if (!schema || !schema->is_number() || schema->as_int() != kSchema) {
        note = "task index: unsupported schema (expected 1)";
        return false;
    }
    const mjson::Value* sha = index.find("source_sha256");
    if (!sha || !sha->is_string()) {
        note = "task index: missing source_sha256";
        return false;
    }
    if (sha->as_string() != source_sha256) {
        note = "task index stale: source_sha256 != sha256(alas_nav_tasks.json)";
        return false;
    }
    return true;
}

/// Look up `id` in a validated index and fill `out` with a proposal-equivalent
/// document (the attach object, plus `id` which the pure validator expects).
/// Pure. Returns false when the index has no entry for `id` (e.g. a proposal not
/// yet compiled, or a fixture) — the caller then reads that proposal directly.
inline bool lookup(const mjson::Value& index, const std::string& id, mjson::Value& out, std::string& note)
{
    const mjson::Value* tasks = index.find("tasks");
    if (!tasks || !tasks->is_object()) {
        note = "task index: missing tasks table";
        return false;
    }
    const mjson::Value* task = tasks->find(id);
    if (!task || !task->is_object()) {
        note = "task index has no entry for " + id;
        return false;
    }
    out = *task;
    out.set("id", id);
    return true;
}

} // namespace task_index
} // namespace maa
