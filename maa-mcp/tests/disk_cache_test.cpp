/**
 * @file disk_cache_test.cpp
 * @brief Device-free unit test of JIT-5 disk snapshot serialization.
 *
 * Pure logic only: no Session, no MaaFramework, no filesystem, no clock. It
 * exercises the exact dump()/parse() helpers that Progressive::pipeline_nodes
 * uses to persist the node-name set across processes.
 *
 * Covers:
 *   - dump -> parse roundtrip returns the same dir / stamp / names
 *   - tampering with names while keeping the old names_sha256 is rejected
 *   - schema != 1 / missing field / max_mtime as string / unordered names
 *     all make parse() return false (fail-safe, `out` untouched)
 *   - deterministic bytes: identical input -> identical dump; dump sorts names
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/disk_cache_test.cpp \
 *       -o maa-mcp/build/disk_cache_test.exe
 *   maa-mcp/build/disk_cache_test.exe
 */

#include "maa_mcp/disk_cache.hpp"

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

maa::PipelineStamp make_stamp(size_t files, uint64_t bytes, int64_t mtime)
{
    maa::PipelineStamp s;
    s.files = files;
    s.total_bytes = bytes;
    s.max_mtime = mtime;
    return s;
}

mjson::Value parse_root(const std::string& text)
{
    mjson::Value root;
    std::string err;
    mjson::Value::parse(text, root, err);
    return root;
}

/// Re-dump a parsed object after replacing one field (order preserved).
std::string with_field(const std::string& text, const std::string& key, mjson::Value v)
{
    mjson::Value root = parse_root(text);
    root.set(key, std::move(v));
    return root.dump();
}

/// Re-dump a parsed object after dropping one field (mjson has no erase).
std::string without_field(const std::string& text, const std::string& key)
{
    mjson::Value root = parse_root(text);
    mjson::Value out = mjson::Value::object();
    for (const auto& m : root.members()) {
        if (m.first != key) {
            out.set(m.first, m.second);
        }
    }
    return out.dump();
}

const std::vector<std::string> kNames = { "AAA", "BBB", "CCC", "PAGE_MAIN", "ZZZ" };

std::string valid_text()
{
    return maa::disk_cache::dump(make_stamp(48, 886300, 13300000000000LL),
                                 "tools/alas2maa/out/pipeline", kNames);
}

} // namespace

int main()
{
    // ---- 1. dump -> parse roundtrip: same dir, same stamp, same names ----
    {
        const auto st = make_stamp(48, 886300, 13300000000000LL); // large mtime
        const std::string dir = "tools/alas2maa/out/pipeline";
        const std::string text = maa::disk_cache::dump(st, dir, kNames);
        maa::disk_cache::CachedNodeSet out;
        check(maa::disk_cache::parse(text, out), "valid dump parses");
        check(out.dir == dir, "roundtrip keeps dir");
        check(out.stamp == st, "roundtrip keeps stamp");
        check(out.set.names == kNames, "roundtrip keeps the same names");
    }

    // ---- 1b. escaping: backslashes / quotes in dir roundtrip verbatim ----
    {
        const auto st = make_stamp(1, 2, 3);
        const std::string dir = "F:\\Project\\out\\pipeline \"q\"";
        const std::string text = maa::disk_cache::dump(st, dir, { "N" });
        maa::disk_cache::CachedNodeSet out;
        check(maa::disk_cache::parse(text, out) && out.dir == dir,
              "dir with backslashes/quotes roundtrips");
    }

    // ---- 1c. fail-safe: a rejected parse leaves `out` untouched ----
    {
        maa::disk_cache::CachedNodeSet out;
        out.set.names = { "sentinel" };
        check(!maa::disk_cache::parse("this is not json", out), "garbage -> false");
        check(out.set.names == std::vector<std::string>{ "sentinel" },
              "parse failure leaves out untouched");
    }

    // ---- 2. tamper names but keep the old names_sha256 -> parse false ----
    {
        mjson::Value root = parse_root(valid_text());
        mjson::Value arr = mjson::Value::array();
        arr.push_back(std::string("AAB")); // was "AAA"; still sorted -> isolates sha
        arr.push_back(std::string("BBB"));
        arr.push_back(std::string("CCC"));
        arr.push_back(std::string("PAGE_MAIN"));
        arr.push_back(std::string("ZZZ"));
        root.set("names", std::move(arr)); // names_sha256 deliberately left stale
        maa::disk_cache::CachedNodeSet out;
        check(!maa::disk_cache::parse(root.dump(), out),
              "tampered names with old names_sha256 -> false");
    }

    // ---- 3. invalid documents all return false ----
    {
        const std::string base = valid_text();
        maa::disk_cache::CachedNodeSet out;

        check(!maa::disk_cache::parse(with_field(base, "schema", mjson::Value(2)), out),
              "schema != 1 -> false");
        check(!maa::disk_cache::parse(with_field(base, "schema", mjson::Value("1")), out),
              "schema as string -> false");
        check(!maa::disk_cache::parse(with_field(base, "max_mtime", mjson::Value("123")), out),
              "max_mtime as string -> false");
        check(!maa::disk_cache::parse(with_field(base, "max_mtime", mjson::Value(1.5)), out),
              "max_mtime fractional -> false");

        // missing any one required field is rejected
        for (const char* key : { "schema", "dir", "files", "total_bytes",
                                 "max_mtime", "names", "names_sha256" }) {
            check(!maa::disk_cache::parse(without_field(base, key), out),
                  "missing field -> false");
        }

        // names out of order, but with a *correct* sha for that order: the
        // ordered-ness rule alone must reject it.
        mjson::Value root = parse_root(base);
        const std::vector<std::string> unordered = { "B_NODE", "A_NODE" };
        mjson::Value arr = mjson::Value::array();
        for (const std::string& n : unordered) {
            arr.push_back(n);
        }
        root.set("names", std::move(arr));
        root.set("names_sha256", maa::disk_cache::names_sha256(unordered));
        check(!maa::disk_cache::parse(root.dump(), out),
              "unordered names (valid sha) -> false");

        // a non-string element in names is rejected
        mjson::Value root2 = parse_root(base);
        mjson::Value arr2 = mjson::Value::array();
        arr2.push_back(mjson::Value(42));
        root2.set("names", std::move(arr2));
        check(!maa::disk_cache::parse(root2.dump(), out),
              "names containing a number -> false");
    }

    // ---- 4. determinism ----
    {
        const auto st = make_stamp(48, 886300, 7);
        const std::string d1 = maa::disk_cache::dump(st, "d", kNames);
        const std::string d2 = maa::disk_cache::dump(st, "d", kNames);
        check(d1 == d2, "same input dumped twice -> byte-identical");

        const std::vector<std::string> shuffled = { "ZZZ", "AAA", "PAGE_MAIN", "CCC", "BBB" };
        check(maa::disk_cache::dump(st, "d", shuffled) == d1,
              "dump sorts names -> order-independent bytes");

        check(!d1.empty() && d1.back() == '\n'
              && (d1.size() < 2 || d1[d1.size() - 2] != '\n'),
              "exactly one trailing newline");
    }

    if (failures == 0) {
        std::printf("disk_cache_test: PASS\n");
        return 0;
    }
    std::printf("disk_cache_test: %d FAILURE(S)\n", failures);
    return 1;
}
