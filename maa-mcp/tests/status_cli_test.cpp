/**
 * @file status_cli_test.cpp
 * @brief Device-free unit tests for the pure logic of PORT-C status CLI.
 *
 * Includes status_cli.cpp with MAA_STATUS_NO_MAIN so the same translation unit
 * is tested without spawning a process. No device, no real directory writes.
 *
 * Build (from repo root):
 *   F:/c++/mingw64/bin/g++.exe -std=c++20 -O2 -I maa-mcp/include \
 *       maa-mcp/tests/status_cli_test.cpp -o maa-mcp/build/status_cli_test.exe
 *   maa-mcp/build/status_cli_test.exe
 */
#define MAA_STATUS_NO_MAIN
#include "../src/status_cli.cpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace maa::status;

namespace {

int failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

bool parse(const char* text, mjson::Value& out)
{
    std::string err;
    return mjson::Value::parse(text, out, err);
}

const LocalNode* find_node(const std::vector<LocalNode>& nodes, const std::string& name)
{
    for (const LocalNode& node : nodes) {
        if (node.name == name) {
            return &node;
        }
    }
    return nullptr;
}

} // namespace

int main()
{
    // ---- 1. SHA256 已知向量（复用 task_index_test 的向量） ------------------
    check(maa::task_index::sha256_hex("")
              == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
          "sha256(empty)");
    check(maa::task_index::sha256_hex("abc")
              == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad",
          "sha256(abc)");
    check(maa::task_index::sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")
              == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1",
          "sha256(56-byte two-block vector)");

    // ---- 2. local nodes 解析：正常 / 缺字段 / 非法 roi ----------------------
    const char* kNodes = R"({
      "NODE_OK": {"template":["local/a.png"],"roi":[1,2,3,4],
                  "target":[5,6,7,8],"threshold":0.85},
      "NODE_SPARSE": {"roi":[0,0,10,10]},
      "NODE_EMPTY": {},
      "NODE_BAD_ROI": {"template":["local/b.png"],"roi":[1,2,3]}
    })";
    mjson::Value root;
    check(parse(kNodes, root), "fake nodes.json parses");
    std::vector<std::string> issues;
    const std::vector<LocalNode> nodes = parse_local_nodes(root, issues);
    check(nodes.size() == 3, "invalid-roi node rejected, other 3 kept");
    check(issues.size() == 1 && issues[0].find("roi") != std::string::npos,
          "invalid roi yields one issue mentioning roi");
    check(find_node(nodes, "NODE_BAD_ROI") == nullptr, "invalid roi node is absent");

    const LocalNode* ok = find_node(nodes, "NODE_OK");
    check(ok != nullptr, "normal node present");
    if (ok) {
        check(ok->templates.size() == 1 && ok->templates[0] == "local/a.png",
              "normal node keeps template");
        check(ok->roi[0] == 1 && ok->roi[3] == 4 && ok->has_roi,
              "normal node keeps 4-int roi");
        check(ok->target[0] == 5 && ok->target[3] == 8 && ok->has_target,
              "normal node keeps 4-int target");
        check(ok->has_threshold && std::fabs(ok->threshold - 0.85) < 1e-9,
              "normal node keeps threshold");
    }
    const LocalNode* sparse = find_node(nodes, "NODE_SPARSE");
    check(sparse != nullptr, "missing-field node present");
    if (sparse) {
        check(sparse->has_roi && sparse->roi[2] == 10,
              "sparse node keeps the field it has");
        check(!sparse->has_target && !sparse->has_threshold && sparse->templates.empty(),
              "sparse node leaves absent fields unset");
    }
    const LocalNode* empty = find_node(nodes, "NODE_EMPTY");
    check(empty != nullptr && !empty->has_roi && !empty->has_target
              && !empty->has_threshold && empty->templates.empty(),
          "empty node parses with all optional fields absent");

    // ---- 3. 「仅内容不同才写」判定（假 path + 假 mtime/size） ----------------
    FileStamp src;
    src.exists = true;
    src.size = 100;
    src.mtime = 1;
    src.sha256 = "aaa";
    FileStamp dst;
    check(need_copy(src, dst), "missing dst -> copy");
    dst.exists = true;
    dst.size = 100;
    dst.mtime = 1;
    dst.sha256 = "aaa";
    check(!need_copy(src, dst), "identical size+mtime+sha -> skip");
    dst.sha256 = "bbb";
    check(need_copy(src, dst), "same size+mtime but different sha -> copy");
    dst.sha256 = "aaa";
    dst.mtime = 2;
    check(!need_copy(src, dst), "mtime differs but content identical -> skip");
    dst.size = 101;
    check(need_copy(src, dst), "size differs -> copy");
    dst.size = 100;
    dst.sha256.clear();
    check(need_copy(src, dst), "unknown sha + differing mtime -> conservative copy");
    dst.mtime = 1;
    check(!need_copy(src, dst), "unknown sha + identical mtime/size -> skip");
    FileStamp no_src;
    check(!need_copy(no_src, dst), "missing src -> no write");

    // ---- 4. 状态字段聚合（假 proposals 目录 / 假 alas_nav_tasks.json） ------
    const char* kNav = R"({"TASK_A":{"recognition":"DirectHit"},"TASK_B":{"action":"DoNothing"}})";
    const std::vector<std::string> proposal_files {
        "TASK_A.json", "TASK_B.json", "notes.txt"
    };
    const std::vector<std::string> label_lines {
        R"({"image":"shots/20261113_101010_a.png"})",
        "",
        R"({"image":"shots/20261114_090000_b.png"})",
        R"({"image":"no stamp here.png"})",
        "not json at all",
        R"({"image":"shots/20261112_080000_c.png"})"
    };
    PanelFields fields;
    std::string err;
    check(aggregate_status(proposal_files, kNav, label_lines, fields, err),
          "fake status aggregation succeeds");
    check(fields.proposals == 2, "only *.json names counted as proposals");
    check(fields.compiled == 2, "compiled == nav root key count");
    check(fields.labels == 5, "labels == non-empty line count (invalid JSON still counted)");
    check(fields.sha256 == maa::task_index::sha256_hex(kNav),
          "sha256 == sha256(alas_nav_tasks.json bytes)");
    check(fields.latest_episode == "20261114_090000",
          "latest_episode == max stamp across label images");
    check(err.empty(), "no error on good input");

    // JSON 字段与 Python 一致；空 episode 序列化为 null
    mjson::Value doc = panel_json(fields);
    check(doc.find("proposals") && doc.find("proposals")->as_int() == 2,
          "panel JSON has proposals");
    check(doc.find("compiled") && doc.find("compiled")->as_int() == 2,
          "panel JSON has compiled");
    check(doc.find("labels") && doc.find("labels")->as_int() == 5,
          "panel JSON has labels");
    check(doc.find("sha256") && doc.find("sha256")->as_string() == fields.sha256,
          "panel JSON has sha256");
    check(doc.find("latest_episode") && doc.find("latest_episode")->as_string() == "20261114_090000",
          "panel JSON has latest_episode");
    PanelFields empty_fields;
    mjson::Value empty_doc = panel_json(empty_fields);
    check(empty_doc.find("latest_episode") && empty_doc.find("latest_episode")->is_null(),
          "empty episode -> JSON null (Python None)");

    // ---- 5. pretty_dump 与 json.dumps(indent=2) 对齐 ------------------------
    const char* kOne = R"({"NODE":{"template":["local/a.png"],"roi":[1,2,3,4]}})";
    mjson::Value one;
    check(parse(kOne, one), "pretty input parses");
    std::string pretty;
    pretty_dump(one, 0, pretty);
    const std::string expected =
        "{\n"
        "  \"NODE\": {\n"
        "    \"template\": [\n"
        "      \"local/a.png\"\n"
        "    ],\n"
        "    \"roi\": [\n"
        "      1,\n"
        "      2,\n"
        "      3,\n"
        "      4\n"
        "    ]\n"
        "  }\n"
        "}";
    check(pretty == expected, "pretty_dump matches json.dumps(indent=2)");

    // ---- 6. sync-local 不向 pipeline/ 新增任何文件（关键不变量） ------------
    // 用假目录构造：pipeline/ 只有 alas_nav_tasks.json，跑 sync 后文件集合必须不变。
    {
        const fs::path tmp = fs::temp_directory_path() / "maa_status_sync_local_test";
        std::error_code ec;
        fs::remove_all(tmp, ec);
        fs::create_directories(tmp / "maa-alas" / "local" / "image", ec);
        fs::create_directories(tmp / "tools" / "alas2maa" / "out" / "pipeline", ec);

        // 无 template 的覆盖项：产生节点计数，又不触发 missing template
        {
            std::ofstream f(tmp / "maa-alas" / "local" / "nodes.json", std::ios::binary);
            f << R"({"NODE_A":{"roi":[0,0,1,1]}})";
        }
        // 假图片：确保 sync 真的走图片复制分支
        {
            std::ofstream f(tmp / "maa-alas" / "local" / "image" / "a.png", std::ios::binary);
            f << "fake-png-bytes";
        }
        // pipeline 目录预置唯一文件（模拟真实资源包）
        {
            std::ofstream f(
                tmp / "tools" / "alas2maa" / "out" / "pipeline" / "alas_nav_tasks.json",
                std::ios::binary);
            f << R"({"NODE_A":{"action":"DoNothing"}})";
        }

        const fs::path pipeline_dir = tmp / "tools" / "alas2maa" / "out" / "pipeline";
        auto snapshot = [&]() {
            ec.clear();
            std::vector<std::string> names;
            for (fs::directory_iterator it(pipeline_dir, ec), end; it != end && !ec; it.increment(ec)) {
                if (it->is_regular_file(ec) && !ec) {
                    names.push_back(it->path().filename().string());
                }
            }
            std::sort(names.begin(), names.end());
            return names;
        };

        const std::vector<std::string> before = snapshot();
        SyncResult result;
        std::string sync_err;
        bool input_missing = false;
        check(sync_local(tmp, result, sync_err, input_missing), "sync_local succeeds on fake dirs");
        check(!input_missing && sync_err.empty(), "sync_local reports no missing input / no error");
        check(result.nodes == 1, "sync_local counts nodes.json overrides");
        check(result.images == 1 && result.missing.empty(),
              "sync_local copies image, no missing template");
        const std::vector<std::string> after = snapshot();
        check(before == after, "sync-local adds no file to pipeline/");
        check(after.size() == 1 && after[0] == "alas_nav_tasks.json",
              "pipeline/ still contains only alas_nav_tasks.json");

        fs::remove_all(tmp, ec);
    }

    if (failures) {
        std::fprintf(stderr, "status_cli_test: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("status_cli_test: all passed\n");
    return 0;
}
