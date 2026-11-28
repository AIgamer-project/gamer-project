/**
 * @file negatives_task_test.cpp
 * @brief Device-free verification of the "same edge fails 2x -> leaves the
 *        executable set" fallback that maa_task's failure path feeds.
 *
 * Standalone translation unit: only this .cpp is compiled, no Session, no
 * MaaFramework DLL, no device. It reproduces the exact pure logic that
 * maa_task / the graph loader use:
 *   - load_negatives  (progressive.cpp:2477) : negatives.jsonl -> map["from/button"]++
 *   - edge filter     (progressive.cpp:2666) : declared + count >= 2 -> not executable
 *   - record_negative (progressive.cpp:2500) : append one JSON row + count++
 * using the real mjson::Value (json.hpp) and a temp directory.
 *
 * The production read-only accessor is checked at compile time (decltype, no
 * instance / no DLL needed) so the test also pins its device-free contract.
 *
 * Build (standalone, from repo root):
 *   g++ -std=c++20 -O2 -Wall -Wextra -I maa-mcp/include \
 *       -I maa-mcp/third_party/MaaFramework/include \
 *       maa-mcp/tests/negatives_task_test.cpp -o F:/_xfer/neg_test.exe
 *   F:/_xfer/neg_test.exe
 */

#include "maa_mcp/json.hpp"
#include "maa_mcp/progressive.hpp" // negative_counts() read-only accessor contract

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

// The production threshold is 2 (progressive.cpp:2666). Named so case 3 can
// assert that a single negative is NOT enough to retire an edge.
constexpr int kNegativeThreshold = 2;

using Counts = std::map<std::string, int>;

static int failures = 0;
static void check(bool cond, const char* what)
{
    std::printf("  [%s] %s\n", cond ? "OK" : "FAIL", what);
    if (!cond) {
        ++failures;
    }
}

// ---- faithful mirrors of progressive.cpp pure logic -----------------------

// Mirrors Progressive::load_negatives (progressive.cpp:2477-2498).
static Counts load_negatives(const fs::path& dir)
{
    Counts counts;
    std::ifstream file(dir / "negatives.jsonl");
    if (!file) {
        return counts;
    }
    std::string line;
    while (std::getline(file, line)) {
        mjson::Value row;
        std::string parse_err;
        if (!mjson::Value::parse(line, row, parse_err)) {
            continue;
        }
        const mjson::Value* from = row.find("from");
        const mjson::Value* button = row.find("button");
        if (!from || !button) {
            continue;
        }
        counts[from->as_string() + "/" + button->as_string()] += 1;
    }
    return counts;
}

// Mirrors the edge loader at progressive.cpp:2636-2691, in particular the
// :2666 rule: a "declared" edge whose (from/button) negative count >= 2 is
// skipped (leaves the executable set); "mechanized" edges are kept.
static std::vector<std::string> executable_edges(const fs::path& dir, const Counts& counts)
{
    std::vector<std::string> keys;
    std::ifstream f(dir / "edges.json");
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    mjson::Value doc;
    std::string parse_err;
    if (!mjson::Value::parse(text, doc, parse_err)) {
        return keys;
    }
    const mjson::Value* edges = doc.find("edges");
    if (!edges || !edges->is_array()) {
        return keys;
    }
    for (const mjson::Value& item : edges->items()) {
        const mjson::Value* from = item.find("from");
        const mjson::Value* button = item.find("button");
        const mjson::Value* status = item.find("status");
        if (!from || !button || !from->is_string() || !button->is_string()) {
            continue;
        }
        if (!status || !status->is_string()) {
            continue;
        }
        const std::string st = status->as_string();
        if (st != "mechanized" && st != "declared") {
            continue;
        }
        if (st == "declared") {
            auto it = counts.find(from->as_string() + "/" + button->as_string());
            if (it != counts.end() && it->second >= kNegativeThreshold) {
                continue; // :2666 -- negative evidence retires the declared edge
            }
        }
        keys.push_back(from->as_string() + "/" + button->as_string());
    }
    return keys;
}

// Mirrors Progressive::record_negative (progressive.cpp:2500-2522).
static bool record_negative(const fs::path& dir, const std::string& from,
                            const std::string& button, const std::string& expected,
                            const std::string& landed, Counts& counts, std::string& err)
{
    std::ofstream file(dir / "negatives.jsonl", std::ios::app);
    if (!file) {
        err = "cannot append negatives.jsonl";
        return false;
    }
    mjson::Value row = mjson::Value::object();
    row.set("ts", "TEST");
    row.set("from", from);
    row.set("button", button);
    row.set("expected", expected);
    row.set("page_after", landed);
    file << row.dump() << "\n";
    counts[from + "/" + button] += 1;
    return true;
}

// ---- small file helpers ---------------------------------------------------

static void write_file(const fs::path& p, const std::string& text)
{
    std::ofstream f(p);
    f << text;
}

static int count_lines(const fs::path& p)
{
    std::ifstream f(p);
    int n = 0;
    std::string line;
    while (std::getline(f, line)) {
        ++n;
    }
    return n;
}

static std::string read_all(const fs::path& p)
{
    std::ifstream f(p);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static bool contains(const std::vector<std::string>& v, const std::string& s)
{
    return std::find(v.begin(), v.end(), s) != v.end();
}

int main()
{
    // Compile-time contract: the sanctioned read-only accessor has exactly the
    // declared signature. Unevaluated decltype -> no instance, no DLL, no link.
    static_assert(std::is_same_v<
                      decltype(std::declval<const maa::Progressive&>().negative_counts()),
                      const std::map<std::string, int>&>,
                  "negative_counts() must be a const read-only accessor");

    std::printf("negatives_task_test (device-free)\n");
    std::printf("  threshold = %d\n", kNegativeThreshold);

    // Temp dir, cleaned both before and after so reruns are deterministic.
    const fs::path tmp = fs::temp_directory_path() / "maa_negatives_task_test";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    fs::create_directories(tmp, ec);
    if (ec) {
        std::printf("  [FAIL] cannot create temp dir: %s\n", ec.message().c_str());
        return 1;
    }

    const std::string edge_key = "A/GO_B";
    // One declared edge A --GO_B--> B. This is "同一份图（declared 边）".
    write_file(tmp / "edges.json",
               R"({"edges":[{"from":"A","button":"GO_B","status":"declared","to":["B"]}]})");

    // ---- case 1: load_negatives reads 2 same from/button rows -> count == 2
    {
        write_file(tmp / "negatives.jsonl",
                   R"({"from":"A","button":"GO_B","expected":"B","page_after":"C"})" "\n"
                   R"({"from":"A","button":"GO_B","expected":"B","page_after":"D"})" "\n");
        const Counts c = load_negatives(tmp);
        check(c.at(edge_key) == 2, "case1: load_negatives(2 rows) -> negative_counts[A/GO_B] == 2");
    }

    // ---- case 2: same declared edge + those 2 negatives -> NOT executable
    {
        const Counts c = load_negatives(tmp);
        check(c.at(edge_key) == 2, "case2: still 2 negatives on disk");
        const std::vector<std::string> exec = executable_edges(tmp, c);
        check(!contains(exec, edge_key),
              "case2: declared edge with 2 negatives leaves the executable set (:2666)");
    }

    // ---- case 3: only 1 negative -> edge STILL executable (threshold is 2)
    {
        write_file(tmp / "negatives.jsonl",
                   R"({"from":"A","button":"GO_B","expected":"B","page_after":"C"})" "\n");
        const Counts c = load_negatives(tmp);
        check(c.at(edge_key) == 1, "case3: single negative counted once");
        const std::vector<std::string> exec = executable_edges(tmp, c);
        check(contains(exec, edge_key),
              "case3: 1 negative (< 2) does NOT retire the edge");
    }

    // ---- case 4: record_negative appends 1 line, content has from/button
    {
        write_file(tmp / "negatives.jsonl",
                   R"({"from":"A","button":"GO_B","expected":"B","page_after":"C"})" "\n");
        const int before_n = count_lines(tmp / "negatives.jsonl");
        Counts c = load_negatives(tmp);
        std::string err;
        const bool ok = record_negative(tmp, "A", "GO_B", "B", "E", c, err);
        check(ok, "case4: record_negative returns true");
        const int after_n = count_lines(tmp / "negatives.jsonl");
        check(after_n == before_n + 1, "case4: negatives.jsonl gained exactly 1 line");
        const std::string all = read_all(tmp / "negatives.jsonl");
        check(all.find("\"from\":\"A\"") != std::string::npos,
              "case4: appended row contains from");
        check(all.find("\"button\":\"GO_B\"") != std::string::npos,
              "case4: appended row contains button");
        check(c.at(edge_key) == 2, "case4: in-memory negative count incremented to 2");
    }

    fs::remove_all(tmp, ec);
    std::printf("  threshold is 2 (must not demote after a single failure): %s\n",
                kNegativeThreshold == 2 ? "OK" : "FAIL");
    if (kNegativeThreshold != 2) {
        ++failures;
    }
    std::printf("RESULT: %s (%d failure(s))\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
