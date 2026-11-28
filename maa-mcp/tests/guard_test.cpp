/**
 * @file guard_test.cpp
 * @brief Deterministic, device-free unit test of guard.hpp (JIT-9).
 *
 * Pure logic only: no Session, no filesystem, no clock, no device. Exercises
 *   - classify(): all four combinations, including the critical
 *     exists + parse_ok + !same_semantics -> Drifted;
 *   - backup_name(): `<name>.corrupt.<epochms>` shape;
 *   - report_json(): complete {path,digest,kind,action} + action<->kind map;
 *   - make_entry(): digest == sha256(raw), verified against known-answer
 *     vectors already used by task_index (reuse, not a second SHA impl);
 *   - evaluate(): ok/corrupt/drifted/missing from raw disk bytes.
 *
 * Build (from repo root), run by scripts/build.ps1 automatically:
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/guard_test.cpp \
 *       -o maa-mcp/build/guard_test.exe
 *   maa-mcp/build/guard_test.exe
 */
#include "maa_mcp/guard.hpp"

#include <cstdio>
#include <string>

namespace {

using maa::guard::DriftKind;
using namespace maa::guard;

int failures = 0;

void check(bool cond, const std::string& what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what.c_str());
        ++failures;
    }
}

std::string kind_of(mjson::Value& report)
{
    const mjson::Value* v = report.find("kind");
    return v && v->is_string() ? v->as_string() : std::string();
}

std::string action_of(mjson::Value& report)
{
    const mjson::Value* v = report.find("action");
    return v && v->is_string() ? v->as_string() : std::string();
}

} // namespace

int main()
{
    // ---- classify(): the four-way decision table ---------------------------
    check(classify(false, false, false) == DriftKind::Missing,
          "classify: !exists -> Missing");
    check(classify(false, true, true) == DriftKind::Missing,
          "classify: !exists dominates parse_ok/same -> Missing");
    check(classify(true, false, false) == DriftKind::Corrupt,
          "classify: exists + !parse_ok -> Corrupt");
    check(classify(true, false, true) == DriftKind::Corrupt,
          "classify: exists + !parse_ok dominates same -> Corrupt");
    check(classify(true, true, false) == DriftKind::Drifted,
          "classify: exists + parse_ok + !same -> Drifted (CRITICAL)");
    check(classify(true, true, true) == DriftKind::Ok,
          "classify: exists + parse_ok + same -> Ok");

    // ---- kind_name / action_for mapping -----------------------------------
    check(std::string(kind_name(DriftKind::Ok)) == "ok", "kind_name Ok");
    check(std::string(kind_name(DriftKind::Missing)) == "missing", "kind_name Missing");
    check(std::string(kind_name(DriftKind::Corrupt)) == "corrupt", "kind_name Corrupt");
    check(std::string(kind_name(DriftKind::Drifted)) == "drifted", "kind_name Drifted");
    check(std::string(action_for(DriftKind::Ok)) == "none", "action Ok = none");
    check(std::string(action_for(DriftKind::Missing)) == "restore", "action Missing = restore");
    check(std::string(action_for(DriftKind::Corrupt)) == "restore", "action Corrupt = restore");
    check(std::string(action_for(DriftKind::Drifted)) == "report",
          "action Drifted = report (never overwrite)");

    // ---- backup_name(): shape `x.json.corrupt.<epochms>` -------------------
    check(backup_name("x.json", 1730000000000LL) == "x.json.corrupt.1730000000000",
          "backup_name: x.json.corrupt.1730000000000");
    check(backup_name("maa-alas/local/nodes.json", 42) ==
              "maa-alas/local/nodes.json.corrupt.42",
          "backup_name: full path + epoch");

    // ---- make_entry(): digest reuses task_index sha256 (known vectors) -----
    {
        GuardEntry e = make_entry("p.json", "abc");
        check(e.path == "p.json", "make_entry: path preserved");
        check(e.raw == "abc", "make_entry: raw preserved");
        check(e.digest == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
              "make_entry: digest == sha256(\"abc\") (FIPS vector, reused sha256_hex)");
    }
    {
        GuardEntry e = make_entry("empty.json", "");
        check(e.digest ==
                  "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
              "make_entry: digest == sha256(empty)");
    }

    // ---- report_json(): complete fields + action corresponds to kind ------
    {
        struct Row { DriftKind kind; const char* kind_s; const char* action_s; };
        const Row rows[] = {
            { DriftKind::Ok, "ok", "none" },
            { DriftKind::Missing, "missing", "restore" },
            { DriftKind::Corrupt, "corrupt", "restore" },
            { DriftKind::Drifted, "drifted", "report" },
        };
        for (const Row& row : rows) {
            GuardEntry e = make_entry("table.json", "{\"a\":1}");
            mjson::Value report = report_json(e, row.kind);
            const mjson::Value* path = report.find("path");
            const mjson::Value* digest = report.find("digest");
            check(path && path->is_string() && path->as_string() == "table.json",
                  "report_json: has path");
            check(digest && digest->is_string() && digest->as_string() == e.digest,
                  "report_json: has digest (sha256 of raw)");
            check(kind_of(report) == row.kind_s,
                  std::string("report_json: kind = ") + row.kind_s);
            check(action_of(report) == row.action_s,
                  std::string("report_json: action = ") + row.action_s);
            check(report.find("kind") && report.find("action") && report.find("path")
                      && report.find("digest"),
                  "report_json: all four fields present");
        }
    }

    // ---- evaluate(): pure four-way verdict from raw bytes ------------------
    const std::string raw = "{\"a\":1,\"b\":2}";
    {
        Verdict v = evaluate(false, raw, "");
        check(v.kind == DriftKind::Missing && !v.parse_ok && !v.same_semantics,
              "evaluate: !exists -> Missing");
    }
    {
        Verdict v = evaluate(true, raw, "{not json");
        check(v.kind == DriftKind::Corrupt && !v.parse_ok,
              "evaluate: unparseable disk -> Corrupt");
    }
    {
        // whitespace / formatting difference: same semantics -> Ok
        Verdict v = evaluate(true, raw, "{ \"a\": 1, \"b\": 2 }\n");
        check(v.kind == DriftKind::Ok && v.parse_ok && v.same_semantics,
              "evaluate: byte-different but semantic-same -> Ok");
    }
    {
        // changed content: legal JSON but different meaning -> Drifted
        Verdict v = evaluate(true, raw, "{\"a\":1,\"b\":3}");
        check(v.kind == DriftKind::Drifted && v.parse_ok && !v.same_semantics,
              "evaluate: legal but different semantics -> Drifted");
    }

    if (failures == 0) {
        std::puts("guard_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "guard_test: %d check(s) failed\n", failures);
    return 1;
}
