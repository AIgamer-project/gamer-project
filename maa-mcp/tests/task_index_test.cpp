/**
 * @file task_index_test.cpp
 * @brief Deterministic, device-free test of task_index.hpp (JIT-1).
 *
 * Exercises the same pure helpers used by `maa_task` index loading with
 * in-memory fixtures (no Session, no filesystem, no device):
 *   - SHA-256 known-answer vectors (must match Python hashlib.sha256);
 *   - validate(): matching / mismatched digest, wrong schema, missing digest;
 *   - lookup(): attach fields preserved + `id` injected, missing id -> false.
 *
 * Build (from repo root), run by scripts/build.ps1 automatically:
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/task_index_test.cpp \
 *       -o maa-mcp/build/task_index_test.exe
 *   maa-mcp/build/task_index_test.exe
 */
#include "maa_mcp/task_index.hpp"

#include <cstdio>
#include <string>
#include <utility>

namespace {

using mjson::Value;
using namespace maa::task_index;

int failures = 0;

void check(bool cond, const std::string& what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

Value attach()
{
    Value steps = Value::array();
    Value s = Value::object();
    s.set("node", "ALAS_UI_GOTO_MAIN");
    s.set("expect", "page_main_white");
    steps.push_back(std::move(s));
    Value a = Value::object();
    a.set("entry", "page_campaign_menu");
    a.set("success_outcome", "reached");
    a.set("steps", std::move(steps));
    a.set("exit", Value::array());
    return a;
}

Value make_index(int schema, const std::string& sha)
{
    Value tasks = Value::object();
    tasks.set("TASK_REACH_MAIN", attach());
    Value idx = Value::object();
    idx.set("schema", schema);
    idx.set("source_sha256", sha);
    idx.set("tasks", std::move(tasks));
    return idx;
}

} // namespace

int main()
{
    // ---- SHA-256 known-answer vectors (FIPS 180-4 / Python hashlib) --------
    check(sha256_hex("") ==
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256(empty)");
    check(sha256_hex("abc") ==
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "sha256(abc)");
    // 56-byte input crosses into a second 512-bit block after padding.
    check(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "sha256(56-byte two-block vector)");

    // ---- validate() ---------------------------------------------------------
    const std::string good_sha =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    {
        std::string note;
        check(validate(make_index(1, good_sha), good_sha, note),
              "validate: schema=1 and matching digest -> true");
        check(note.empty(), "validate: no note on success");
    }
    {
        std::string note;
        check(!validate(make_index(1, good_sha), "deadbeef", note),
              "validate: digest mismatch -> false (fail-safe)");
        check(note.find("stale") != std::string::npos,
              "validate: mismatch note mentions stale");
    }
    {
        std::string note;
        check(!validate(make_index(2, good_sha), good_sha, note),
              "validate: unsupported schema -> false");
        check(note.find("schema") != std::string::npos,
              "validate: schema note mentions schema");
    }
    {
        std::string note;
        Value no_sha = Value::object();
        no_sha.set("schema", 1);
        no_sha.set("tasks", Value::object());
        check(!validate(no_sha, good_sha, note),
              "validate: missing source_sha256 -> false");
        check(note.find("source_sha256") != std::string::npos,
              "validate: missing-digest note mentions source_sha256");
    }
    {
        std::string note;
        check(!validate(Value(), good_sha, note),
              "validate: non-object -> false");
    }

    // ---- lookup() -----------------------------------------------------------
    {
        Value out;
        std::string note;
        const Value idx = make_index(1, good_sha);
        check(lookup(idx, "TASK_REACH_MAIN", out, note),
              "lookup: compiled id found");
        check(out.find("id") && out.find("id")->as_string() == "TASK_REACH_MAIN",
              "lookup: injects proposal.id (needed by validate())");
        check(out.find("entry") && out.find("entry")->as_string() == "page_campaign_menu",
              "lookup: preserves attach.entry");
        check(out.find("steps") && out.find("steps")->is_array(),
              "lookup: preserves attach.steps");
        check(out.find("exit") && out.find("exit")->is_array(),
              "lookup: preserves attach.exit");
        check(out.find("success_outcome")
                  && out.find("success_outcome")->as_string() == "reached",
              "lookup: preserves attach.success_outcome");
    }
    {
        Value out;
        std::string note;
        const Value idx = make_index(1, good_sha);
        check(!lookup(idx, "TASK_NOT_COMPILED", out, note),
              "lookup: unknown id -> false (fall back to proposal)");
        check(note.find("no entry") != std::string::npos,
              "lookup: miss note mentions no entry");
    }

    if (failures == 0) {
        std::puts("task_index_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "task_index_test: %d check(s) failed\n", failures);
    return 1;
}
