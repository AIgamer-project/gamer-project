/**
 * @file progressive.hpp
 * @brief Page classification, node-level clicking and L0 episode recording.
 *
 * These three capabilities make the AI's actions expressible in a closed
 * vocabulary (`click(node)` rather than `click(x, y)`), which is what allows a
 * trace to be summarised into reusable edges later.
 */

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "maa_mcp/json.hpp"
#include "maa_mcp/maa_api.hpp"
#include "maa_mcp/json_cache.hpp"
#include "maa_mcp/recovery.hpp"
#include "maa_mcp/route_cache.hpp" // NavEdge / NavHop / RouteCache (device-free)
#include "maa_mcp/node_cache.hpp"  // PipelineStamp / NodeSet / NodeCache (device-free, JIT-3)
#include "maa_mcp/jit_stats.hpp"  // Counter / JitStats (device-free, JIT-4)

namespace maa {

/// Outcome of one PAGE_CLASSIFY run.
struct PageHit
{
    std::string page;                // empty when nothing matched
    std::string node;                // PAGE_page_exercise
    double score = 0.0;
    int32_t box[4] = { 0, 0, 0, 0 }; // x, y, w, h
    std::vector<std::string> probes; // every PAGE_* node the task reported
    // 分段计时（毫秒）。cost_ms 语义不变，这两个只是把"截图 / 识别"拆开，
    // 否则无法回答"53 页匹配到底多少毫秒"（本轮两路审计差 35 倍）。
    int capture_ms = 0;              // 本次判定前额外截图的耗时（keep_shot 时才有）
    int classify_ms = 0;             // 识别（页面链 / 给定图识别）耗时
};

/// Appends L0 episodes: meta.json + trace.jsonl + shots/*.png.
class TraceRecorder
{
public:
    bool begin(
        const std::string& root,
        const std::string& intent,
        const std::string& server,
        const std::string& account,
        const std::string& device,
        int32_t width,
        int32_t height,
        mjson::Value& out,
        std::string& err);
    bool end(mjson::Value& out, std::string& err);
    bool append(mjson::Value& step, std::string& err);
    bool save_shot(const std::vector<uint8_t>& png, std::string& rel_path, std::string& err);

    bool active() const { return active_; }
    int steps() const { return steps_; }
    const std::string& id() const { return id_; }
    const std::string& dir() const { return dir_; }

private:
    std::string dir_;
    std::string id_;
    bool active_ = false;
    int steps_ = 0;
    int shots_ = 0;
};

/// NavEdge / NavHop live in route_cache.hpp (device-free), included above.

/// 学到的节点覆盖（maa-alas/local/nodes.json）：
/// 模板/roi/target 变了，但图的端点（节点名）不变。
struct LocalNode
{
    std::vector<std::string> templates;
    int32_t roi[4] = { 0, 0, 0, 0 };
    bool has_roi = false;
    int32_t target[4] = { 0, 0, 0, 0 };
    bool has_target = false;
    double threshold = 0.0;
    bool has_threshold = false;
};

/// One node recognition result, including the learned local override.
struct NodeProbe
{
    std::string name;
    std::string json;
    mjson::Value def;
    bool has_def = false;
    const LocalNode* local = nullptr;
    bool hit = false;
    double score = 0.0;
    int32_t box[4] = { 0, 0, 0, 0 };
};

/**
 * @brief Progressive automation entry points on top of a connected Session.
 *
 * Deliberately stateful: the recorder keeps writing into the same episode until
 * `maa_trace end` is called.
 */
class Progressive
{
public:
    explicit Progressive(Session& session) : session_(session) {}

    void set_episodes_dir(std::string dir) { episodes_dir_ = std::move(dir); }
    void set_classifier(std::string entry) { classify_entry_ = std::move(entry); }
    /// 操作层合并（方案 A）：用**已有的 PNG** 做页面判定，不重新截图。
    ///
    /// 为什么需要它：pipeline 的 classify 走 `MaaTaskerPostTask`，内部控制流必然
    /// 调 `ControllerAgent::screencap()`（ControllerAgent.cpp:342-349），没有
    /// "传入图像"的入口；但 `MaaTaskerPostRecognition` 接受 `MaaImageBuffer`
    /// （MaaTasker.h:61），所以逐页跑单点识别可以完全不截图。
    bool classify_png(const std::vector<uint8_t>& png, PageHit& hit, std::string& err);
    /// 页面链顺序（PAGE_CLASSIFY.next），惰性加载一次。失败返回 false（调用方回退全量 classify）。
    bool classify_chain(std::vector<std::string>& chain, std::string& err);
    /// 当前 task 是否允许复用上一步的判定帧（proposal 级 trust_prev_page，默认 false）。
    void set_trust_prev_page(bool value) { trust_prev_page_ = value; }
    /// ALAS 式快路径：有 node 的步骤不做事前判页、事后不验页，
    /// 判页只留三处：任务入口 / 步骤失败诊断 / 任务收尾。
    void set_fast_sequence(bool value) { fast_sequence_ = value; }


    void set_graph_dir(std::string dir) { graph_dir_ = std::move(dir); }
    /// 配置缓存 TTL（毫秒）；默认 600000（10 分钟）。
    void set_cache_ttl(int64_t ttl_ms) { cache_.set_ttl_ms(ttl_ms); }
    /// 从 config `recovery.dismiss_nodes` 注入可选模态框关闭允许列表。
    /// 传空（或不调用）即关闭该特性，恢复保持纯原语行为。
    void set_dismiss_nodes(std::vector<std::string> nodes) { recovery_policy_.dismiss_nodes = std::move(nodes); }
    /// M30: per-step bound on the pre-guard dismiss loop (config
    /// `recovery.max_dismiss_per_step`). Default 3; only read when the guard
    /// is active (dismiss_nodes non-empty).
    void set_max_dismiss_per_step(int n) { recovery_policy_.max_dismiss_per_step = n; }
    const std::string& episodes_dir() const { return episodes_dir_; }
    /// 只读访问负证据计数（"from/button" -> 落点错误次数）。设备无关的只读
    /// 观测口，供负证据机制（:2666 判定）做离线断言；不暴露写权限。
    const std::map<std::string, int>& negative_counts() const { return negative_counts_; }

    /// maa_cache 工具：返回已加载表的 {path, age_ms} 与 ttl_ms。
    mjson::Value cache_stats_json() const;
    /// maa_cache 工具：卸载全部缓存并释放派生内存，返回卸载数量。
    int64_t cache_clear();

    /// JIT-9：只读校验每个常驻全局 JSON 表（四类判定），不写盘、不连设备。
    /// 供 `maa_guard {op:status}` 与退出前先看报告使用。返回
    /// {ok, checked, entries:[{path,digest,kind,action}], missing, corrupt,
    ///  drifted, restored, write_failed, backup_failed, backups}；restored=0。
    mjson::Value guard_verify();
    /// JIT-9：副作用版校验。`restore=true` 时把 missing/corrupt 两类用
    /// 内存里的原始字节写回（drifted 永不写、ok 无动作）；`restore=false` 时
    /// 只报告不写（等同 status 的副作用版）。任何写失败只记录、绝不抛异常、
    /// 绝不写 stdout/stderr（摘要由 main.cpp 退出钩子统一打 stderr）。
    mjson::Value guard_save(bool restore);

    bool page(const mjson::Value& args, mjson::Value& out, std::string& err);
    bool click_node(const mjson::Value& args, mjson::Value& out, std::string& err);
    bool goto_page(const mjson::Value& args, mjson::Value& out, std::string& err);
    /// 按 tasks/proposals/<id>.json 执行线性节点链；失败即停并交回 AI。
    /// dry_run:true 时转交 task_dry_run（离线校验，不碰设备）。
    bool task(const mjson::Value& args, mjson::Value& out, std::string& err);
    /// 离线校验任务提议与导航链路：只读源数据，不连/不分类/不点击。
    /// 控制器离线也能工作；返回的永远是 dry-run JSON（ok 反映校验，不是设备错误）。
    bool task_dry_run(const mjson::Value& args, mjson::Value& out, std::string& err);
    bool trace(const mjson::Value& args, mjson::Value& out, std::string& err);
    /// 离线诊断：只读 graph，输出规划路径与已屏蔽的边数，不碰设备。
    bool nav_check(const std::string& from, const std::string& to, mjson::Value& out, std::string& err);
    /// JIT-2：只读的规划路径查询，带 (start,target) 路由缓存。离线可用
    /// （require_connected=false）。no_cache=true 绕过缓存直接算，供基准对比；
    /// 返回 {ok, from, to, reachable, steps, route:[{button,to[]}], cached}。
    bool route(const mjson::Value& args, mjson::Value& out, std::string& err);
    /// JIT-7：只读高频用法速查视图。把 maa-alas/usage/frequent-tasks.json 经
    /// cache_ 加载一次后常驻内存（TTL 10 分钟 / maa_cache clear 卸载，与图表同一套），
    /// 一次调用返回「平时最常跑什么、怎么调」。绝对只读：不写文件、不碰设备、
    /// require_connected=false；速查表只做展示，不参与 maa_task/maa_plan 执行决策。
    /// 文件缺失 / 解析失败一律编码成 out.ok=false + hint，绝不写 err（否则会被
    /// mcp_server.cpp::call_tool 判成 RPC isError）。
    bool usage(const mjson::Value& args, mjson::Value& out, std::string& err);

private:
    /// JIT-9：guard_verify / guard_save 共用的实现。`restore=true` 且本函数
    /// 由 guard_save 调用时才真正写回 missing/corrupt；guard_verify 传 false。
    /// 只读校验每类条目、写回、统计都在这里，返回完整报告 JSON。
    mjson::Value guard_report(bool restore);
    /// 图版本变化 / 负证据 / 缓存清空时调用：清空路由缓存并推进加载代数，
    /// 使缓存里旧的 (start,target) 结果失效。
    void invalidate_routes();
    /// JIT-3：maa_cache clear / sweep 卸载图表时清空节点名集合缓存并 ++代数，
    /// 与路由缓存保持一致的失效口径（old-generation 条目一律不命中）。
    void invalidate_nodes();
    /// JIT-1：先读已编译的扁平任务索引（alas_nav_tasks_index.json，走 cache_ 的
    /// JSON 缓存 TTL 10 分钟，加载时校验 schema 与 source_sha256）。命中则把
    /// attach 组装成 proposal 等价文档填入 `doc` 并返回 true。任何缺失/不一致/
    /// 解析问题都返回 false：索引不存在或无该 id 是正常回退（不记日志），索引
    /// 存在却被拒（schema/摘要不符、源文件缺失）把 `log_reject` 置 true 供调用方
    /// 打 fail-safe 日志。返回 false 时调用方一律回退读 tasks/proposals/<id>.json，
    /// 索引只是加速，不改任务语义。
    bool task_from_index(const mjson::Value& args, const std::string& id,
                         mjson::Value& doc, std::string& note, bool& log_reject);

    bool classify(PageHit& hit, std::string& shot, bool keep_shot, std::string& err);
    bool wait_for_page(
        const std::string& expect,
        PageHit& hit,
        std::string& shot,
        int timeout_ms,
        std::string& err);
    bool ensure_graph(std::string& err, bool require_connected = true);
    /// JIT-3：带缓存的 pipeline 节点名集合。先算目录 stamp（*.json 文件数 /
    /// 累计字节 / 最大 last_write_time，全用 std::error_code）；命中则复用
    /// NodeCache 里的集合，未命中才真正 scan+parse。任何 stat 失败 / 读不到目录
    /// 一律返回 fresh 结果且【不写缓存】(fail-safe)，行为与改动前逐字节相同。
    /// local_nodes_ 覆盖名仍由调用方在返回后插入，故不受缓存代际影响。
    std::set<std::string> pipeline_nodes(const std::filesystem::path& pipeline_dir, std::string& note);
    /// 在每次工具入口调用：按 TTL 卸载空闲的 JSON 表；若卸载的是图相关表，
    /// 同时清空派生的 nav_edges_ / page_alias_ / local_nodes_ / negative_counts_。
    void sweep_cache();
    std::vector<NavHop> plan_route(const std::string& start, const std::string& target) const;
    void load_negatives(const std::string& dir);
    bool record_negative(const std::string& from, const std::string& button,
                         const std::string& expected, const std::string& landed, std::string& err);
    bool save_failure_shot(const std::string& node, std::string& path, std::string& err);
    /// Bounded PAGE_UNKNOWN / doze recovery. Consumes at most policy.max_attempts
    /// attempts from `attempts_used` (shared across the whole goto call). When
    /// `policy.dismiss_nodes` is non-empty, each attempt first probes that
    /// explicit allow-list in order and, on a hit, clicks ONLY the listed node
    /// then re-classifies. Otherwise (or on no hit) it optionally presses BACK,
    /// taps a fixed neutral point, waits, and re-classifies into `hit`. With an
    /// empty allow-list this is the original primitive-only behaviour: no
    /// name-based click / mail / task / claim.
    RecoveryInfo recover_unknown_page(
        const RecoveryPolicy& policy, PageHit& hit, int& attempts_used, std::string& err);
    /// True when a claim/confirm/purchase-style node is currently matched on top
    /// of the fixed neutral tap point. Recovery must then skip the tap instead of
    /// risking a destructive click on an unknown screen.
    bool recovery_tap_blocked(
        const RecoveryPolicy& policy, std::string& blocked_by, std::string& err);
    /// M30: bounded, config-gated modal pre-guard for ONE maa_task step.
    /// When `recovery_policy_.dismiss_nodes` is EMPTY this is a no-op: zero
    /// probes, zero screenshots, zero logs (behaviour identical to before).
    /// Otherwise it probes ONLY the allow-list in order and, on a hit, clicks
    /// that exact node and re-classifies (NOT consuming the step). Appends the
    /// dismissed names to `dismissed_nodes` (names only). Stops after at most
    /// `max_dismiss_per_step` dismisses (Exhausted) or when no allow-listed
    /// modal is visible (Proceed), so a persistent modal cannot loop forever:
    /// the step then runs by the original logic and fails as before.
    /// Returns false only on an RPC error (err set).
    bool dismiss_step_modals(std::vector<std::string>& dismissed_nodes, std::string& err);
    /// 识别一个节点（含 local 覆盖与 roi 外扩），只识别不点击。
    bool probe_node(const std::string& name, int roi_margin, NodeProbe& result, std::string& err,
                    int timeout_ms = 1500);
    bool wait_for_node(const std::string& name, int timeout_ms, NodeProbe& result, std::string& err);
    bool wait_for_any_node(
        const std::vector<std::string>& names,
        int timeout_ms,
        NodeProbe& result,
        std::string& err);
    /// 执行一条 proposal step。返回 false 表示 RPC/参数级错误，true 时看 skipped/reason。
    /// recovery_attempts：整个 maa_task 调用共享的恢复预算（最多 policy.max_attempts 次），
    /// 以引用传入，在每一步（含 exit 步）间累加，绝不每步独立无限恢复。
    /// recovered：当本步因恢复而成功置 true，调用方据此在结果行加 recovery:true。
    bool run_proposal_step(
        const mjson::Value& step,
        const std::string& task_id,
        const std::string& default_intent,
        int default_timeout,
        int settle_ms,
        bool& skipped,
        std::string& reason,
        std::string& err,
        int& recovery_attempts,
        bool& recovered,
        bool& business_empty);
    Session& session_;
    TraceRecorder recorder_;
    /// 一次进程内共享的恢复策略；dismiss_nodes 由配置注入（默认空）。
    RecoveryPolicy recovery_policy_;
    std::string episodes_dir_ = "episodes";
    std::string classify_entry_ = "PAGE_CLASSIFY";
    std::string graph_dir_ = "maa-alas/graph";
    std::vector<NavEdge> nav_edges_;
    std::map<std::string, int> negative_counts_; ///< "from/button" -> 落点错误次数
    /// 失败负证据的 from 回退：maa_task 快路径下单步不做事前判页（before.page 为空），
    /// 用任务入口最近一次可靠判定的页面作为「点击前的来源页」，避免写空 from 脏数据。
    PageHit last_known_page_;
    /// 每个 maa_task 调用最多记 3 次失败负证据，避免失败风暴把图打烂。
    int negative_recorded_per_task_ = 0;
    std::map<std::string, std::string> page_alias_; ///< page_munitions -> page_shop
    std::map<std::string, LocalNode> local_nodes_; ///< 学到的节点覆盖
    std::set<std::string> known_pages_;            ///< pages.json 页名（含 alias 目标），供 dry-run 校验
    bool graph_loaded_ = false;
    int consecutive_fails_ = 0;
    JsonCache cache_;                              ///< 设备无关的 JSON 表缓存
    RouteCache route_cache_;                       ///< JIT-2：(canonical start,target) -> 规划路线
    NodeCache node_cache_;                         ///< JIT-3：pipeline 目录 -> 节点名集合（stamp + 代数失效）
    JitStats jit_stats_;                           ///< JIT-4：三个 JIT 缓存的命中/未命中/淘汰计数（reset 只由 maa_cache clear 触发）
    std::string pipeline_dir_;                     ///< JIT-3：当前缓存解析结果对应的目录字符串（NodeCache 键）
    // 操作层合并（方案 A）：上一步成功判定时的帧与页面链。
    bool trust_prev_page_ = false;                 ///< proposal 级开关，默认 false
    bool fast_sequence_ = true;                    ///< ALAS 式快路径：不逐步判页，默认开
    std::vector<uint8_t> last_after_png_;          ///< 上一步 wait_for_page 成功时那张图（仅 trust 开启时填）
    std::vector<std::string> classify_chain_;      ///< PAGE_CLASSIFY.next 的有序页面链（惰性加载一次）
    bool classify_chain_loaded_ = false;
    // 四段计时的 task 级累加（每个 maa_task 调用开始时清零）。
    int agg_capture_ms_ = 0;
    int agg_classify_ms_ = 0;
    int agg_probe_ms_ = 0;
    int agg_click_ms_ = 0;
    /// JIT-5：磁盘快照只读诊断（由 pipeline_nodes 刷新，由 maa_cache stats 暴露）。
    std::string disk_path_;                        ///< 磁盘快照绝对路径（空 = disabled）
    bool disk_hit_last_ = false;                    ///< 最近一次 pipeline_nodes 是否由磁盘快照命中
    std::string disk_status_ = "absent";            ///< loaded / absent / invalid / write_failed / disabled
    uint64_t graph_generation_ = 0;                ///< 每次重新加载图 / 记负证据 / 清缓存时 +1
    std::string graph_edges_path_;                  ///< 缓存里的图表绝对路径，供 sweep 判定
    std::string graph_pages_path_;
    std::string graph_local_path_;
};

} // namespace maa
