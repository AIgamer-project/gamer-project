/**
 * @file mcp_tools.cpp
 * @brief Tool registry exposed to the AI client.
 */

#include "maa_mcp/mcp_server.hpp"
#include "maa_mcp/maa_api.hpp"
#include "maa_mcp/emulator.hpp"
#include "maa_mcp/asset_pipeline.hpp"
#include "maa_mcp/asset_registry.hpp"
#include "maa_mcp/progressive.hpp"
#include "maa_mcp/plan_runner.hpp"
#include "maa_mcp/watch.hpp"
#include "maa_mcp/util.hpp"

#include <chrono>

#include <fstream>
#include <iterator>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {

using mjson::Value;

std::string arg_string(const Value& args, const char* key, const std::string& def = {})
{
    const Value* value = args.find(key);
    if (!value || value->is_null()) {
        return def;
    }
    if (value->is_string()) {
        return value->as_string();
    }
    if (value->is_number() || value->is_bool()) {
        return value->dump();
    }
    return def;
}

bool arg_bool(const Value& args, const char* key, bool def)
{
    const Value* value = args.find(key);
    if (!value || value->is_null()) {
        return def;
    }
    if (value->is_bool()) {
        return value->as_bool();
    }
    if (value->is_number()) {
        return value->as_int() != 0;
    }
    if (value->is_string()) {
        return value->as_string() == "true" || value->as_string() == "1";
    }
    return def;
}

int arg_int(const Value& args, const char* key, int def)
{
    const Value* value = args.find(key);
    if (!value || !value->is_number()) {
        return def;
    }
    return value->as_int();
}

// ---------------------------------------------------------------------------
// 手动操作原语（P1）：参数一律显式校验，不再"缺键就填默认"。
//
// 静默默认是本层之前最大的坑：调用方漏传 duration，程序替它滑了 500ms；
// 漏传 keycode，程序按了键码 0。这类错误必须冒泡成 isError，否则调用方
// 会以为自己传对了。
// ---------------------------------------------------------------------------

bool require_int(const Value& args, const char* key, int32_t min, int32_t max, int32_t& out,
                 std::string& err)
{
    const Value* value = args.find(key);
    if (!value || value->is_null()) {
        err = std::string("missing required integer: ") + key;
        return false;
    }
    if (!value->is_number()) {
        err = std::string(key) + " must be an integer";
        return false;
    }
    const int64_t raw = static_cast<int64_t>(value->as_int());
    if (raw < min || raw > max) {
        err = std::string(key) + " out of range [" + std::to_string(min) + ", "
            + std::to_string(max) + "], got " + std::to_string(raw);
        return false;
    }
    out = static_cast<int32_t>(raw);
    return true;
}

bool require_text(const Value& args, const char* key, std::string& out, std::string& err)
{
    const Value* value = args.find(key);
    if (!value || value->is_null() || !value->is_string() || value->as_string().empty()) {
        err = std::string("missing required non-empty string: ") + key;
        return false;
    }
    out = value->as_string();
    return true;
}

/// 单调毫秒计时，用于把"这一下到底花了多久"回报给调用方。
int64_t now_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

uint64_t arg_screencap(const Value& args, const char* key)
{
    const std::string name = arg_string(args, key);
    if (name.empty() || name == "default") {
        return 0;
    }
    if (name == "emulator_extras") {
        return MaaAdbScreencapMethod_EmulatorExtras;
    }
    if (name == "raw_with_gzip") {
        return MaaAdbScreencapMethod_RawWithGzip;
    }
    if (name == "raw_by_netcat") {
        return MaaAdbScreencapMethod_RawByNetcat;
    }
    if (name == "minicap_direct") {
        return MaaAdbScreencapMethod_MinicapDirect;
    }
    if (name == "minicap_stream") {
        return MaaAdbScreencapMethod_MinicapStream;
    }
    if (name == "encode") {
        return MaaAdbScreencapMethod_Encode;
    }
    if (name == "encode_to_file") {
        return MaaAdbScreencapMethod_EncodeToFileAndPull;
    }
    if (name == "all") {
        return MaaAdbScreencapMethod_All;
    }
    return 0;
}

Value prop(const char* type, const std::string& description)
{
    Value schema = Value::object();
    schema.set("type", type);
    schema.set("description", description);
    return schema;
}

Value object_schema(const std::vector<std::pair<std::string, Value>>& properties)
{
    Value schema = Value::object();
    schema.set("type", "object");
    Value props = Value::object();
    for (const auto& item : properties) {
        props.set(item.first, item.second);
    }
    schema.set("properties", props);
    return schema;
}

double arg_double(const Value& args, const char* key, double def)
{
    const Value* value = args.find(key);
    return value && value->is_number() ? value->as_double(def) : def;
}

bool read_rect_key(const Value& args, const char* key, int32_t rect[4])
{
    const Value* value = args.find(key);
    if (!value) {
        return false;
    }
    if (value->is_array() && value->items().size() == 4) {
        for (size_t i = 0; i < 4; i++) {
            rect[i] = value->items()[i].as_int();
        }
        return true;
    }
    if (value->is_object()) {
        const Value* x = value->find("x");
        const Value* y = value->find("y");
        const Value* w = value->find("w");
        const Value* h = value->find("h");
        if (x && y && w && h) {
            rect[0] = x->as_int();
            rect[1] = y->as_int();
            rect[2] = w->as_int();
            rect[3] = h->as_int();
            return true;
        }
    }
    return false;
}

bool ensure_asset_root(
    maa::Session& session,
    maa_mcp::AssetPipeline& assets,
    std::string& err)
{
    if (!assets.root().empty()) {
        return true;
    }
    std::string root = session.resource_path();
    if (root.empty()) {
        err = "call maa_connect with resource_path first";
        return false;
    }
    return assets.set_root(root, err);
}

bool read_roi(const Value& args, int32_t roi[4])
{
    const Value* value = args.find("roi");
    if (!value) {
        return false;
    }
    if (value->is_array() && value->items().size() == 4) {
        for (size_t i = 0; i < 4; i++) {
            roi[i] = value->items()[i].as_int();
        }
        return true;
    }
    if (value->is_object()) {
        const Value* x = value->find("x");
        const Value* y = value->find("y");
        const Value* w = value->find("w");
        const Value* h = value->find("h");
        if (x && y && w && h) {
            roi[0] = x->as_int();
            roi[1] = y->as_int();
            roi[2] = w->as_int();
            roi[3] = h->as_int();
            return true;
        }
    }
    return false;
}

} // namespace

std::shared_ptr<maa::Progressive> register_maa_tools(
    mcp::Server& server,
    maa::Session& session,
    maa_mcp::EmulatorManager& emulators,
    maa_mcp::AssetPipeline& assets,
    int64_t cache_ttl_ms,
    const std::vector<std::string>& dismiss_nodes,
    int max_dismiss_per_step)
{
    // Kept alive by the tool lambdas; holds the episode recorder between calls.
    auto progressive = std::make_shared<maa::Progressive>(session);
    progressive->set_cache_ttl(cache_ttl_ms);
    progressive->set_dismiss_nodes(dismiss_nodes);
    progressive->set_max_dismiss_per_step(max_dismiss_per_step);
    auto watch = std::make_shared<maa::watch::Manager>(progressive);

    server.add_tool(
        "maa_trace",
        "录制 AI 执行轨迹。action=begin 开始一个 episode，end 收尾并统计，note 追加一条人工备注。"
        "轨迹写入 dir/ep_<时间戳>/ 下的 meta.json、trace.jsonl 与 shots/。",
        object_schema({
            { "action", prop("string", "begin | end | note，默认 begin") },
            { "intent", prop("string", "begin 时记录本次任务目标") },
            { "server", prop("string", "服务器，默认 cn") },
            { "account", prop("string", "账号标识，默认 default") },
            { "device", prop("string", "设备标识，会拼进 episode 目录名") },
            { "dir", prop("string", "episode 根目录，默认 episodes") },
            { "text", prop("string", "note 时的备注文本") },
        }),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!progressive->trace(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_page",
        "识别当前页面。运行 PAGE_CLASSIFY 分类器，返回 page 名、命中节点与得分；"
        "未命中时 page 为 null 且 need_ai=true，此时应改用 maa_screenshot 自行判断。",
        object_schema({}),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!progressive->page(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_click_node",
        "按 pipeline 节点名点击：先识别该节点模板，命中后点击实际命中框中心，再轮询到 expect_page 出现。"
        "不接受坐标参数——坐标点击请用 maa_click，但那类操作不会被计入导航统计。",
        object_schema({
            { "node", prop("string", "pipeline 节点名，如 ALAS_UI_MAIN_GOTO_CAMPAIGN") },
            { "expect_page", prop("string", "点击后应出现的页面，如 page_campaign_menu") },
            { "intent", prop("string", "本步意图，写入 trace") },
            { "timeout_ms", prop("integer", "等待 expect_page 的超时，默认 15000") },
            { "settle_ms", prop("integer", "点击后的固定等待，默认 350") },
            { "roi_margin", prop("integer", "识别时 roi 向外扩展的像素，默认 30") },
        }),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!progressive->click_node(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_goto",
        "按 C1 图机械导航到目标页：读 graph/edges.json，status=declared 与 status=mechanized 的边都可机械执行，"
        "逐段点击并核对落页。单义边校验落点，歧义边点完再重判落点属于 to 集合即可。"
        "任何一段失败即停，连续失败 2 次返回 degraded=true，此时应改用 maa_page/maa_click_node 接手。",
        object_schema({
            { "target", prop("string", "目标页名，如 page_exercise_prepare") },
            { "intent", prop("string", "本次导航意图，写入 trace") },
            { "max_steps", prop("integer", "最多走几段，默认 8") },
            { "timeout_ms", prop("integer", "每段等待落页的超时，默认 15000") },
            { "graph", prop("string", "C1 图目录，默认 maa-alas/graph") },
        }),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!progressive->goto_page(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_route",
        "离线规划两页之间的机械导航路径（只读 graph，不连设备 / 不点击）：BFS 找最短路，"
        "结果按 (canonical start,target) 缓存，命中直接返回。图重新加载 / 记负证据 / maa_cache clear 时缓存自动失效。"
        "no_cache=true 绕过缓存直接算，供基准对比；cached 与 no_cache 返回的 route / steps 完全相同。"
        "返回 {ok, from, to, reachable, steps, route:[{button,to[]}], cached}。",
        object_schema({
            { "from", prop("string", "起点页名，如 page_main_white") },
            { "to", prop("string", "目标页名，如 page_exercise_prepare") },
            { "no_cache", prop("boolean", "为 true 时绕过路由缓存直接算 BFS，供基准对比") },
        }),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!progressive->route(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_task",
        "按任务提议执行线性节点链：读 maa-alas/tasks/proposals/<id>.json，逐步 click_node 并核对 expect / "
        "expect_node / expect_any。任务必须在 entry 页启动；失败即停、必要时退出回可恢复页面，"
        "返回 ok=false + failed_step + degraded=true + hint，交回 AI 从当前页续跑。"
        "邮件为空时返回 ok=true + reason='already empty'。"
        "dry_run:true 时只做离线校验：解析 proposal、校验节点/页面名、按导航图判断链路可达，"
        "不连/不分类/不点击，控制器离线也能用；返回 {ok, dry_run, task, entry, steps, issues, route_ok}。",
        object_schema({
            { "id", prop("string", "任务 id，如 TASK_EXERCISE_PREPARE") },
            { "intent", prop("string", "本次执行意图，写入 trace") },
            { "dir", prop("string", "proposal 目录，默认 maa-alas/tasks/proposals") },
            { "timeout_ms", prop("integer", "每步等待默认 12000") },
            { "dry_run", prop("boolean", "为 true 时离线校验提议与链路，不碰设备；控制器离线也能工作") },
            { "resource_path", prop("string", "dry_run 专用：资源包根目录（含 pipeline/），省略时从仓库根自动定位 tools/alas2maa/out/pipeline") },
        }),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!progressive->task(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_plan",
        "在服务端执行 plans/*.json（v1/v2 语义）：支持单计划文件与 "
        "{\"plans\": [...]} / {\"plans\": {id: plan}} 多计划容器。逐步调用 maa_goto / maa_task，"
        "on_fail=stop/skip/home；once_per_day 用 plans/ledger/.plan-ledger.json 台账去重。"
        "返回 ok / plan / steps / passed / required_total / ledger_skipped。",
        object_schema({
            { "plan", prop("string", "计划文件路径（单计划或多计划容器）；省略时按 plan_id 在 plans/*.json 中查找") },
            { "plan_id", prop("string", "计划 id，如 PLAN_DAILY_NAV；只给 plan_id 时扫描 plans 目录") },
            { "session_note", prop("string", "写入 trace 的备注/意图") },
            { "once_per_day", prop("boolean", "为 true 时本次所有步骤按天去重（叠加 step 自身标记）") },
        }),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!maa::plan_runner::run(*progressive, args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_watch",
        "后台看守：按 interval 重试计划/任务，命中 stop_on 或到达 deadline 即停。"
        "op=start 启动（同一时刻只允许一个 watch，第二个返回 busy）、status 查看、stop 立即停止并 join、"
        "list 列出全部 watch。plan 走 plan_runner（含台账），task 走 maa_task；"
        "禁词 purchase/buy/mail 与 TASK_MAIL_CLAIM_ALL 在启动前拒绝。",
        object_schema({
            { "op", prop("string", "start | status | stop | list，默认 status") },
            { "plan", prop("string", "计划文件路径（与 task 二选一）") },
            { "task", prop("string", "任务 id，如 TASK_COMMISSION_CLAIM（与 plan 二选一）") },
            { "interval_ms", prop("integer", "重试间隔毫秒，默认 300000（5 分钟）") },
            { "deadline_ms", prop("integer", "最长等待毫秒，默认 21600000（6 小时）") },
            { "stop_on", prop("string", "claimed | reached | empty | any_success，默认 any_success") },
            { "dry_run", prop("boolean", "为 true 时只验证启动链路并立即停止，不碰设备") },
            { "id", prop("string", "status/stop 指定 watch id，默认当前 watch") },
        }),
        [watch](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!watch->handle(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_cache",
        "JSON 表缓存诊断：op=stats 返回已加载表的 {path, age_ms} 与 ttl_ms；"
        "op=clear 卸载全部缓存并释放派生的导航内存（nav_edges / 别名 / local 覆盖 / 负证据）。",
        object_schema({
            { "op", prop("string", "stats | clear，默认 stats") },
        }),
        [progressive](const Value& args, std::string&) -> Value {
            const std::string op = arg_string(args, "op", "stats");
            Value out = Value::object();
            if (op == "clear") {
                out.set("cleared", static_cast<int>(progressive->cache_clear()));
            }
            else {
                out = progressive->cache_stats_json();
            }
            return out;
        });

    server.add_tool(
        "maa_guard",
        "全局 JSON 常驻表的「内存权威副本 + 退出校验/修复」防护（JIT-9，只读或修复，"
        "不连设备、require_connected=false）。对每个已加载进 JsonCache 的表做四类判定："
        "ok（语义相同）/ missing（文件丢失）/ corrupt（JSON 损坏）/ drifted（合法但不同）。"
        "安全边界：只修复 missing 与 corrupt（restore=true 时写回首次加载的原始字节），"
        "drifted 绝不覆盖（compile.py / usage.py 会话期间的合法改写），ok 无动作。"
        "op=status 只读校验返回报告；op=save 为副作用版，restore=false 只报告不写，"
        "restore=true 修复 missing/corrupt 并把损坏文件备份为 <name>.corrupt.<epochms>。"
        "返回 {ok, checked, entries:[{path,digest,kind,action}], missing, corrupt, "
        "drifted, restored, write_failed, backup_failed, backups}。",
        object_schema({
            { "op", prop("string", "status | save，默认 status") },
            { "restore", prop("boolean", "op=save 时是否写回 missing/corrupt，默认 false（drifted 永不写）") },
        }),
        [progressive](const Value& args, std::string&) -> Value {
            const std::string op = arg_string(args, "op", "status");
            if (op == "save") {
                return progressive->guard_save(arg_bool(args, "restore", false));
            }
            return progressive->guard_verify();
        });

    server.add_tool(
        "maa_usage",
        "只读高频用法速查表：运行时把 maa-alas/usage/frequent-tasks.json 加载进 JSON 表缓存"
        "（TTL 10 分钟，maa_cache clear 可卸载），一次调用拿到「平时最常跑什么、怎么调」。"
        "绝对只读：不连设备、不写文件、不触发任何设备动作；速查表只做展示，不参与 "
        "maa_task/maa_plan 的执行决策。blocked 条目的 call 一律替换为「（禁止调用，仅统计）」。"
        "返回 {ok, path, age_ms, schema, source, safety, how_to_call, counting_rule, "
        "entries, plans, truncated, blocked_hidden}；文件缺失/解析失败返回 ok:false + hint。",
        object_schema({
            { "top", prop("integer", "返回多少条高频任务，默认 10，范围 1..100") },
            { "filter", prop("string", "task | plan | all，默认 all；task 只给 entries、plan 只给 plans") },
            { "include_blocked", prop("boolean", "是否包含 blocked 条目，默认 true；true 时 blocked 的 call 仍被替换") },
            { "refresh", prop("boolean", "为 true 时先清该文件的缓存条目再读盘，默认 false") },
        }),
        [progressive](const Value& args, std::string& err) -> Value {
            Value out = Value::object();
            if (!progressive->usage(args, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_assets",
        "资产身份表。ID 由 (源文件, 变量名) 派生，与命名约定无关：改名不撞、跨模块不撞、"
        "同一份源码在任何机器上算出同一个 ID。action=build 读转换器清单建表写盘，"
        "verify 读已有表校验模板文件与指纹，lookup 按 id 或 file+name 反查。",
        object_schema({
            { "action", prop("string", "build | verify | lookup，默认 build") },
            { "manifest", prop("string", "转换器产出的清单（含 assets 数组）") },
            { "out", prop("string", "表文件路径，默认 <resource_path>/assets.json") },
            { "resource_path", prop("string", "资源包根目录，校验模板时用") },
            { "id", prop("string", "lookup 用资产 ID") },
            { "file", prop("string", "lookup 用源文件（相对仓库根）") },
            { "name", prop("string", "lookup 用变量名") },
        }),
        [&assets](const Value& args, std::string& err) -> Value {
            const std::string action = arg_string(args, "action", "build");
            const std::string bundle = assets.root();
            const std::string image_root = arg_string(args, "resource_path", bundle.empty() ? std::string() : bundle + "/image");
            const std::string table = arg_string(args, "out", bundle.empty() ? "assets.json" : bundle + "/assets.json");

            if (action == "lookup") {
                maa_mcp::AssetRegistry registry;
                if (!registry.load(table, err)) {
                    return Value::object();
                }
                const std::string id = arg_string(args, "id");
                const maa_mcp::AssetEntry* entry = nullptr;
                if (!id.empty()) {
                    entry = registry.find(id);
                }
                else {
                    entry = registry.find_by_source(arg_string(args, "file"), arg_string(args, "name"));
                }
                if (!entry) {
                    err = "asset not found";
                    return Value::object();
                }
                return entry->to_json();
            }

            // verify 必须读已有表：重建表会写入新基线，就比不出模板图被改动
            if (action == "verify") {
                maa_mcp::AssetRegistry registry;
                if (!registry.load(table, err)) {
                    return Value::object();
                }
                Value issues;
                std::string detail;
                const bool clean = registry.verify(image_root, issues, detail);
                Value out = Value::object();
                out.set("ok", clean);
                out.set("count", static_cast<int>(registry.size()));
                out.set("issues", issues);
                out.set("detail", detail);
                return out;
            }

            const std::string manifest_path = arg_string(args, "manifest");
            if (manifest_path.empty()) {
                err = "manifest is required";
                return Value::object();
            }
            std::ifstream file(manifest_path, std::ios::binary);
            if (!file) {
                err = "cannot read " + manifest_path;
                return Value::object();
            }
            const std::string text { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };

            Value manifest;
            if (!Value::parse(text, manifest, err)) {
                err = manifest_path + ": " + err;
                return Value::object();
            }

            maa_mcp::AssetRegistry registry;
            std::string report;
            const bool ok = registry.build(manifest, report, image_root);

            Value out = Value::object();
            out.set("ok", ok);
            out.set("report", report);
            out.set("count", static_cast<int>(registry.size()));

            if (action == "build") {
                if (!registry.save(table, err)) {
                    return Value::object();
                }
                out.set("written", table);
            }
            else {
                err = "unknown action: " + action;
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_connect",
        "连接设备并加载 MAA 资源包。device 可留空，由 emulator 或 auto_start 自动拉起模拟器并填入 adb 地址。",
        object_schema({
            { "controller", prop("string", "控制器类型: adb | win32 | dbg") },
            { "device", prop("string", "adb 地址 / win32 窗口句柄 / dbg 截图目录") },
            { "resource_path", prop("string", "资源包目录") },
            { "adb_path", prop("string", "adb 可执行文件路径") },
            { "config", prop("string", "控制器额外配置 (json 字符串)") },
            { "image_dir", prop("string", "截图保存目录") },
            { "screencap", prop("string", "截图方式: default | emulator_extras | raw_with_gzip | encode | encode_to_file | all") },
            { "mumu_path", prop("string", "MuMu 安装根目录；留空则从配置的 MuMuManager 路径推导") },
            { "mumu_index", prop("integer", "MuMu 实例 index，默认取配置的 default_index") },
            { "mumu_path", prop("string", "MuMu 安装根目录；留空时从模拟器配置自动推导，用于启用高速截图") },
            { "mumu_index", prop("integer", "MuMu 实例序号，默认取模拟器配置的 default_index") },
            { "emulator", prop("string", "模拟器实例 id，如 mumu:0；指定后自动启动并连接") },
            { "auto_start", prop("boolean", "设备未在线时自动启动默认模拟器实例") },
            { "start_timeout_ms", prop("integer", "自启动等待超时毫秒，默认 120000") },
        }),
        [&session, &emulators](const Value& args, std::string& err) -> Value {
            maa::ConnectArgs connect_args;
            connect_args.controller = arg_string(args, "controller", "adb");
            connect_args.device = arg_string(args, "device");
            connect_args.resource_path = arg_string(args, "resource_path");
            connect_args.adb_path = arg_string(args, "adb_path");
            connect_args.config = arg_string(args, "config");
            connect_args.image_dir = arg_string(args, "image_dir");
            connect_args.screencap = arg_screencap(args, "screencap");
            connect_args.mumu_path = arg_string(args, "mumu_path");
            if (connect_args.mumu_path.empty()) {
                connect_args.mumu_path = maa_mcp::mumu_root_from_manager(emulators.config().mumu_manager);
            }
            connect_args.mumu_index = arg_int(args, "mumu_index", emulators.config().default_index);

            std::string emulator_id = arg_string(args, "emulator");
            bool auto_start = arg_bool(args, "auto_start", false) || !emulator_id.empty();
            if (auto_start && connect_args.controller == "adb") {
                maa_mcp::EmulatorInfo emulator;
                if (!emulators.ensure_online(
                        emulator_id, arg_int(args, "start_timeout_ms", 120000), emulator, err)) {
                    return Value::object();
                }
                if (connect_args.device.empty()) {
                    connect_args.device = emulator.adb_address;
                }
                if (connect_args.adb_path.empty()) {
                    connect_args.adb_path = emulator.adb_path;
                }
            }

            Value out;
            if (!session.connect(connect_args, out, err)) {
                return Value::object();
            }
            if (auto_start) {
                out.set("auto_started", true);
            }
            return out;
        });

    server.add_tool(
        "maa_status",
        "查询当前连接状态、分辨率、uuid、已加载的 pipeline 节点列表。",
        object_schema({}),
        [&session](const Value&, std::string& err) -> Value {
            Value out;
            if (!session.status(out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_screenshot",
        "截取当前设备画面，返回 PNG 图片与像素尺寸。坐标与返回图片一致，可直接用于计算点击位置。",
        object_schema({
            { "save", prop("boolean", "是否保存到 image_dir，默认 true") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            Value out;
            if (!session.screenshot(arg_bool(args, "save", true), out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_recognize",
        "在当前画面上执行一次识别并返回结构化结果。type 可为 OCR / TemplateMatch / NeuralNetworkDetect / "
        "NeuralNetworkClassify / ColorMatch / FeatureMatch 等；param 为识别参数对象。",
        object_schema({
            { "type", prop("string", "识别算法名称") },
            { "param", prop("object", "识别参数") },
            { "roi", prop("array", "识别区域 [x, y, w, h]") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            std::string type = arg_string(args, "type");
            if (type.empty()) {
                err = "type is required";
                return Value::object();
            }

            std::string param;
            if (const Value* value = args.find("param")) {
                if (!value->is_null()) {
                    param = value->dump();
                }
            }

            int32_t roi[4] = { 0, 0, 0, 0 };
            const int32_t* roi_ptr = read_roi(args, roi) ? roi : nullptr;

            Value out;
            if (!session.recognize(type, param, roi_ptr, out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_run_task",
        "运行资源包中的 pipeline 任务。entry 为 pipeline 中的任务名；pipeline_override 可在运行时覆盖节点参数。",
        object_schema({
            { "entry", prop("string", "pipeline 任务名 (entry)") },
            { "pipeline_override", prop("object", "运行时 pipeline 覆盖参数") },
            { "timeout_ms", prop("integer", "超时毫秒，默认 0 表示不超时") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            std::string entry = arg_string(args, "entry");
            if (entry.empty()) {
                err = "entry is required";
                return Value::object();
            }

            std::string override_json;
            if (const Value* value = args.find("pipeline_override")) {
                if (!value->is_null()) {
                    override_json = value->dump();
                }
            }

            Value out;
            if (!session.run_task(entry, override_json, arg_int(args, "timeout_ms", 0), out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_click",
        "点击指定坐标（坐标空间 = maa_screenshot 返回的图片尺寸；框架自行换算回设备像素）。"
        "x / y 必填，缺参或越界直接报错，不再按 0 处理。",
        object_schema({
            { "x", prop("integer", "点击 x 坐标（必填）") },
            { "y", prop("integer", "点击 y 坐标（必填）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            int32_t x = 0;
            int32_t y = 0;
            if (!require_int(args, "x", 0, 100000, x, err)
                || !require_int(args, "y", 0, 100000, y, err)) {
                return Value::object();
            }
            const int64_t started = now_ms();
            if (!session.click(x, y, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("clicked", true);
            out.set("x", x);
            out.set("y", y);
            out.set("elapsed_ms", static_cast<int>(now_ms() - started));
            return out;
        });

    server.add_tool(
        "maa_long_press",
        "在指定坐标长按。走 touch down → 等待 → touch up（不是 swipe，避免被识别成原地划动）。"
        "long_press_ms 必填，范围 [1, 10000]。",
        object_schema({
            { "x", prop("integer", "长按点 x（必填）") },
            { "y", prop("integer", "长按点 y（必填）") },
            { "long_press_ms", prop("integer", "按住时长毫秒（必填，1..10000）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            int32_t x = 0;
            int32_t y = 0;
            int32_t ms = 0;
            if (!require_int(args, "x", 0, 100000, x, err)
                || !require_int(args, "y", 0, 100000, y, err)
                || !require_int(args, "long_press_ms", 1, 10000, ms, err)) {
                return Value::object();
            }
            const int64_t started = now_ms();
            if (!session.long_press(x, y, ms, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("pressed", true);
            out.set("x", x);
            out.set("y", y);
            out.set("long_press_ms", ms);
            out.set("elapsed_ms", static_cast<int>(now_ms() - started));
            return out;
        });

    server.add_tool(
        "maa_scroll",
        "滚轮滚动（PostScroll）。dx / dy 必填，可为负；方向由 control unit 决定。",
        object_schema({
            { "dx", prop("integer", "水平滚动量（必填）") },
            { "dy", prop("integer", "垂直滚动量（必填）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            int32_t dx = 0;
            int32_t dy = 0;
            if (!require_int(args, "dx", -100000, 100000, dx, err)
                || !require_int(args, "dy", -100000, 100000, dy, err)) {
                return Value::object();
            }
            const int64_t started = now_ms();
            if (!session.scroll(dx, dy, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("scrolled", true);
            out.set("dx", dx);
            out.set("dy", dy);
            out.set("elapsed_ms", static_cast<int>(now_ms() - started));
            return out;
        });

    server.add_tool(
        "maa_drag",
        "按住拖动：touch down → 分 steps 次 move 插值 → touch up。"
        "swipe 表达不了「按住之后再移动」。steps 必填，范围 [1, 500]；ms 为整段耗时 [0, 10000]。",
        object_schema({
            { "x1", prop("integer", "起点 x（必填）") },
            { "y1", prop("integer", "起点 y（必填）") },
            { "x2", prop("integer", "终点 x（必填）") },
            { "y2", prop("integer", "终点 y（必填）") },
            { "steps", prop("integer", "插值步数（必填，1..500）") },
            { "ms", prop("integer", "整段耗时毫秒（必填，0..10000）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            int32_t x1 = 0;
            int32_t y1 = 0;
            int32_t x2 = 0;
            int32_t y2 = 0;
            int32_t steps = 0;
            int32_t ms = 0;
            if (!require_int(args, "x1", 0, 100000, x1, err)
                || !require_int(args, "y1", 0, 100000, y1, err)
                || !require_int(args, "x2", 0, 100000, x2, err)
                || !require_int(args, "y2", 0, 100000, y2, err)
                || !require_int(args, "steps", 1, 500, steps, err)
                || !require_int(args, "ms", 0, 10000, ms, err)) {
                return Value::object();
            }
            const int64_t started = now_ms();
            if (!session.drag(x1, y1, x2, y2, steps, ms, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("dragged", true);
            out.set("from_x", x1);
            out.set("from_y", y1);
            out.set("to_x", x2);
            out.set("to_y", y2);
            out.set("steps", steps);
            out.set("ms", ms);
            out.set("elapsed_ms", static_cast<int>(now_ms() - started));
            return out;
        });

    server.add_tool(
        "maa_swipe",
        "在设备上滑动。五个参数全部必填：缺 duration 不再默认 500ms。",
        object_schema({
            { "x1", prop("integer", "起点 x（必填）") },
            { "y1", prop("integer", "起点 y（必填）") },
            { "x2", prop("integer", "终点 x（必填）") },
            { "y2", prop("integer", "终点 y（必填）") },
            { "duration", prop("integer", "滑动时长毫秒（必填，1..60000）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            int32_t x1 = 0;
            int32_t y1 = 0;
            int32_t x2 = 0;
            int32_t y2 = 0;
            int32_t duration = 0;
            if (!require_int(args, "x1", 0, 100000, x1, err)
                || !require_int(args, "y1", 0, 100000, y1, err)
                || !require_int(args, "x2", 0, 100000, x2, err)
                || !require_int(args, "y2", 0, 100000, y2, err)
                || !require_int(args, "duration", 1, 60000, duration, err)) {
                return Value::object();
            }
            const int64_t started = now_ms();
            if (!session.swipe(x1, y1, x2, y2, duration, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("swiped", true);
            out.set("from_x", x1);
            out.set("from_y", y1);
            out.set("to_x", x2);
            out.set("to_y", y2);
            out.set("duration_ms", duration);
            out.set("elapsed_ms", static_cast<int>(now_ms() - started));
            return out;
        });

    server.add_tool(
        "maa_input_text",
        "向设备输入一段文本。text 必填且不能为空串。",
        object_schema({
            { "text", prop("string", "要输入的文本（必填）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            std::string text;
            if (!require_text(args, "text", text, err)) {
                return Value::object();
            }
            const int64_t started = now_ms();
            if (!session.input_text(text, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("input", true);
            out.set("length", static_cast<int>(text.size()));
            out.set("elapsed_ms", static_cast<int>(now_ms() - started));
            return out;
        });

    server.add_tool(
        "maa_key",
        "发送一个按键（Android keycode，例如 4 = 返回键）。keycode 必填且必须为正数，"
        "缺参不再按 0 处理。",
        object_schema({
            { "keycode", prop("integer", "按键码（必填，>=1）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            int32_t keycode = 0;
            if (!require_int(args, "keycode", 1, 100000, keycode, err)) {
                return Value::object();
            }
            const int64_t started = now_ms();
            if (!session.click_key(keycode, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("pressed", true);
            out.set("keycode", keycode);
            out.set("elapsed_ms", static_cast<int>(now_ms() - started));
            return out;
        });

    server.add_tool(
        "maa_stop_task",
        "停止当前正在运行的 pipeline 任务。",
        object_schema({}),
        [&session](const Value&, std::string& err) -> Value {
            if (!session.stop_task(err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("stopped", true);
            return out;
        });

    server.add_tool(
        "maa_list_adb_devices",
        "列出当前可用的 ADB 设备。",
        object_schema({}),
        [&session](const Value&, std::string& err) -> Value {
            Value out;
            if (!session.list_adb_devices(out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_list_windows",
        "列出当前桌面上的窗口，用于 win32 控制器连接。",
        object_schema({}),
        [&session](const Value&, std::string& err) -> Value {
            Value out;
            if (!session.list_desktop_windows(out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_list_emulators",
        "查询本机模拟器实例：进程/Android 状态、adb 地址与在线状态、窗口句柄及管理工具路径。",
        object_schema({}),
        [&emulators](const Value&, std::string& err) -> Value {
            std::vector<maa_mcp::EmulatorInfo> items;
            if (!emulators.list(items, err)) {
                return Value::object();
            }
            Value list = Value::array();
            for (const auto& item : items) {
                list.push_back(item.to_json());
            }
            Value out = Value::object();
            out.set("provider", "mumu");
            out.set("manager", emulators.config().mumu_manager);
            out.set("adb", emulators.config().mumu_adb);
            out.set("count", static_cast<int>(items.size()));
            out.set("emulators", list);
            return out;
        });

    server.add_tool(
        "maa_start_emulator",
        "启动指定模拟器实例，等待 Android 就绪并自动连接 adb。",
        object_schema({
            { "id", prop("string", "模拟器实例 id，如 mumu:0；留空用默认实例") },
            { "timeout_ms", prop("integer", "等待就绪超时毫秒，默认 120000") },
        }),
        [&emulators](const Value& args, std::string& err) -> Value {
            maa_mcp::EmulatorInfo info;
            if (!emulators.start(
                    arg_string(args, "id"), arg_int(args, "timeout_ms", 120000), info, err)) {
                return Value::object();
            }
            Value out = info.to_json();
            out.set("started", true);
            return out;
        });

    server.add_tool(
        "maa_stop_emulator",
        "关闭指定模拟器实例以省电。",
        object_schema({
            { "id", prop("string", "模拟器实例 id，如 mumu:0；留空用默认实例") },
        }),
        [&emulators](const Value& args, std::string& err) -> Value {
            std::string id = arg_string(args, "id");
            if (!emulators.stop(id, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("stopped", true);
            out.set("id", id.empty() ? "default" : id);
            return out;
        });

    server.add_tool(
        "maa_crop",
        "从当前截图裁剪指定区域并返回 PNG 图片。rect 为 [x,y,w,h] 或 {x,y,w,h}，padding 可向四周扩边。",
        object_schema({
            { "rect", prop("array", "裁剪区域 [x, y, w, h]") },
            { "padding", prop("integer", "向四周扩展的像素，默认 0") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            int32_t raw_rect[4] = { 0, 0, 0, 0 };
            if (!read_rect_key(args, "rect", raw_rect)) {
                err = "rect is required: [x, y, w, h]";
                return Value::object();
            }

            std::vector<uint8_t> raw;
            int32_t width = 0;
            int32_t height = 0;
            int32_t channels = 0;
            if (!session.capture_raw(raw, width, height, channels, err)) {
                return Value::object();
            }

            maa_mcp::CropRect rect { raw_rect[0], raw_rect[1], raw_rect[2], raw_rect[3] };
            maa_mcp::CropRect applied;
            std::vector<uint8_t> png;
            if (!maa_mcp::AssetPipeline::crop_png(
                    raw, width, height, channels, rect, arg_int(args, "padding", 0), png, applied, err)) {
                return Value::object();
            }

            Value out = Value::object();
            out.set("width", applied.w);
            out.set("height", applied.h);
            Value box = Value::array();
            box.push_back(applied.x);
            box.push_back(applied.y);
            box.push_back(applied.w);
            box.push_back(applied.h);
            out.set("rect", box);
            out.set("source_width", width);
            out.set("source_height", height);
            out.set("image_base64", util::base64_encode(png.data(), png.size()));
            return out;
        });

    server.add_tool(
        "maa_create_template",
        "制作管线：从当前截图裁剪区域 → 存入识别库 image/ → 生成 TemplateMatch 节点 → 重载资源 → 自检能否命中。",
        object_schema({
            { "name", prop("string", "模板名，仅字母数字下划线连字符") },
            { "rect", prop("array", "裁剪区域 [x, y, w, h]") },
            { "padding", prop("integer", "裁剪区域向四周扩展的像素，默认 0") },
            { "threshold", prop("number", "匹配阈值，默认 0.7") },
            { "roi", prop("array", "可选：限定识别搜索区域 [x, y, w, h]") },
            { "verify", prop("boolean", "入库后自检是否能命中，默认 true") },
        }),
        [&session, &assets](const Value& args, std::string& err) -> Value {
            std::string name = arg_string(args, "name");
            if (name.empty()) {
                err = "name is required";
                return Value::object();
            }
            int32_t raw_rect[4] = { 0, 0, 0, 0 };
            if (!read_rect_key(args, "rect", raw_rect)) {
                err = "rect is required: [x, y, w, h]";
                return Value::object();
            }
            if (!ensure_asset_root(session, assets, err)) {
                return Value::object();
            }

            std::vector<uint8_t> raw;
            int32_t width = 0;
            int32_t height = 0;
            int32_t channels = 0;
            if (!session.capture_raw(raw, width, height, channels, err)) {
                return Value::object();
            }

            maa_mcp::CropRect rect { raw_rect[0], raw_rect[1], raw_rect[2], raw_rect[3] };
            maa_mcp::CropRect applied;
            std::vector<uint8_t> png;
            if (!maa_mcp::AssetPipeline::crop_png(
                    raw, width, height, channels, rect, arg_int(args, "padding", 0), png, applied, err)) {
                return Value::object();
            }

            maa_mcp::CropRect roi_rect;
            const maa_mcp::CropRect* roi_ptr = nullptr;
            int32_t raw_roi[4] = { 0, 0, 0, 0 };
            if (read_rect_key(args, "roi", raw_roi)) {
                roi_rect = { raw_roi[0], raw_roi[1], raw_roi[2], raw_roi[3] };
                roi_ptr = &roi_rect;
            }

            double threshold = arg_double(args, "threshold", 0.7);
            maa_mcp::AssetInfo info;
            if (!assets.add(name, png, applied, threshold, roi_ptr, info, err)) {
                return Value::object();
            }

            Value out = info.to_json();
            out.set("image_base64", util::base64_encode(png.data(), png.size()));

            std::string reload_err;
            bool reloaded = session.reload_resource(reload_err);
            out.set("resource_reloaded", reloaded);
            if (!reloaded) {
                out.set("reload_error", reload_err);
            }

            if (reloaded && arg_bool(args, "verify", true)) {
                Value task_out;
                std::string task_err;
                Value verification = Value::object();
                bool ran = session.run_task(info.node, "{}", 15000, task_out, task_err);
                verification.set("ran", ran);
                if (!ran) {
                    verification.set("error", task_err);
                }
                else {
                    if (const Value* status = task_out.find("status")) {
                        verification.set("status", *status);
                    }
                    if (const Value* nodes = task_out.find("nodes")) {
                        if (nodes->is_array() && !nodes->items().empty()) {
                            if (const Value* reco = nodes->items().front().find("recognition")) {
                                if (const Value* hit = reco->find("hit")) {
                                    verification.set("hit", *hit);
                                }
                                if (const Value* box = reco->find("box")) {
                                    verification.set("box", *box);
                                }
                            }
                        }
                    }
                }
                out.set("verification", verification);
            }
            return out;
        });

    server.add_tool(
        "maa_list_templates",
        "列出识别库中的模板图片与已注册的识别节点。",
        object_schema({}),
        [&session, &assets](const Value&, std::string& err) -> Value {
            if (!ensure_asset_root(session, assets, err)) {
                return Value::object();
            }
            Value out;
            if (!assets.list(out, err)) {
                return Value::object();
            }
            return out;
        });

    server.add_tool(
        "maa_delete_template",
        "从识别库删除模板图片与对应识别节点。",
        object_schema({
            { "name", prop("string", "模板名") },
        }),
        [&session, &assets](const Value& args, std::string& err) -> Value {
            if (!ensure_asset_root(session, assets, err)) {
                return Value::object();
            }
            std::string name = arg_string(args, "name");
            if (!assets.remove(name, err)) {
                return Value::object();
            }
            Value out = Value::object();
            out.set("deleted", true);
            out.set("name", name);
            return out;
        });

    // ---- 热插拔：框架级别的挂载/卸载（DLL load/unload）----
    // 设计：服务器进程常驻，框架按需挂上；未挂载时依赖它的工具不出现在 tools/list。
    server.add_tool(
        "maa_attach_framework",
        "热插拔：在**当前进程内**加载 MaaFramework.dll（不必重启服务器）。"
        "已挂载时先卸载再重挂；成功后 maa_* 工具会出现在 tools/list。",
        object_schema({
            { "framework_dir", prop("string", "DLL 所在目录（含 MaaFramework.dll / MaaToolkit.dll）") },
        }),
        [&session](const Value& args, std::string& err) -> Value {
            std::string dir = arg_string(args, "framework_dir");
            if (dir.empty()) {
                err = "framework_dir is required, e.g. runtime/bin";
                return Value::object();
            }
            session.unload(err);
            std::string load_err;
            if (!session.load(dir, load_err)) {
                err = "attach failed: " + load_err;
                return Value::object();
            }
            Value out = Value::object();
            out.set("attached", true);
            out.set("framework_dir", dir);
            return out;
        });

    server.add_tool(
        "maa_detach_framework",
        "热插拔：卸载框架（销毁 controller/resource/tasker 后 FreeLibrary）。"
        "卸载后 maa_* 工具从 tools/list 消失，服务器进程继续存活。",
        object_schema({}),
        [&session](const Value& args, std::string& err) -> Value {
            (void)args;
            session.unload(err);
            Value out = Value::object();
            out.set("attached", false);
            return out;
        });

    // Hand the resident-state owner back to main.cpp so the exit hook can run
    // guard_save() on the SAME Progressive instance the tools populated.
    return progressive;
}
