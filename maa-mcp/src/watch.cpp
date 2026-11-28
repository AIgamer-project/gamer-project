/**
 * @file watch.cpp
 * @brief `maa_watch` 的后台执行器：单设备锁、按间隔重试、命中/截止即停。
 *
 * 与外部 Python 守护进程的关系：内部 watch 优先；外部脚本只作兜底。
 * 设备调用复用 plan_runner / Progressive::task，不 shell 到 Python。
 */

#include "maa_mcp/watch.hpp"

#include "maa_mcp/plan_runner.hpp"
#include "maa_mcp/plan_schema.hpp"
#include "maa_mcp/progressive.hpp"
#include "maa_mcp/watch_policy.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace maa {
namespace watch {
namespace {

std::string read_string(const mjson::Value& args, const char* key, const std::string& def = {})
{
    const mjson::Value* value = args.find(key);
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

int64_t read_int(const mjson::Value& args, const char* key, int64_t def)
{
    const mjson::Value* value = args.find(key);
    return value && value->is_number() ? static_cast<int64_t>(value->as_double(def)) : def;
}

bool read_bool(const mjson::Value& args, const char* key, bool def)
{
    const mjson::Value* value = args.find(key);
    return value && value->is_bool() ? value->as_bool() : def;
}

std::string string_field(const mjson::Value& value, const char* key)
{
    const mjson::Value* field = value.find(key);
    return field && field->is_string() ? field->as_string() : std::string();
}

bool bool_field(const mjson::Value& value, const char* key)
{
    const mjson::Value* field = value.find(key);
    return field && field->is_bool() && field->as_bool();
}

int64_t steady_ms()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

std::string local_stamp(const char* pattern)
{
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    std::tm local {};
#ifdef _WIN32
    localtime_s(&local, &seconds);
#else
    localtime_r(&seconds, &local);
#endif
    char text[64] = {};
    std::strftime(text, sizeof(text), pattern, &local);
    return text;
}

/// 一次尝试的结果；outcomes 保留每个 step 的 outcome，便于按任一命中判定。
struct AttemptResult
{
    std::vector<std::string> outcomes;
    std::string last_outcome;
    std::string page;
    std::string error;
    bool all_skipped = false;
    bool ok = false;
};

} // namespace

struct Manager::State
{
    struct Record
    {
        std::string id;
        std::string plan;
        std::string task;
        std::string started_at;
        bool dry_run = false;
        std::string last_outcome;
        std::string last_page;
        std::string last_error;
        std::unique_ptr<Planner> planner;
        bool finished = false;
    };

    explicit State(std::shared_ptr<Progressive> instance) : progressive(std::move(instance)) {}

    std::shared_ptr<Progressive> progressive;
    std::mutex mutex;
    std::condition_variable cv;
    std::thread worker;
    std::atomic<bool> stop_flag { false };
    std::vector<std::shared_ptr<Record>> records;
    std::shared_ptr<Record> active;

    std::string next_id();

    AttemptResult attempt(const Record& record);
    void run(const std::shared_ptr<Record>& record);

    mjson::Value record_json(const Record& record) const;
    bool start(const mjson::Value& args, mjson::Value& out, std::string& err);
    bool status(const mjson::Value& args, mjson::Value& out, std::string& err);
    bool stop(const mjson::Value& args, mjson::Value& out, std::string& err);
    mjson::Value list();
    std::shared_ptr<Record> find(const std::string& id) const;
    void join_worker();
};

std::string Manager::State::next_id()
{
    static std::atomic<int> counter { 0 };
    const int index = counter.fetch_add(1) + 1;
    return "w_" + local_stamp("%Y%m%d_%H%M%S") + "_" + std::to_string(index);
}

AttemptResult Manager::State::attempt(const Record& record)
{
    AttemptResult result;

    // dry_run 只验证参数与启动链路，不碰设备。
    if (record.dry_run) {
        result.outcomes = { "dry_run" };
        result.last_outcome = "dry_run";
        result.ok = true;
        return result;
    }

    if (!record.task.empty()) {
        mjson::Value args = mjson::Value::object();
        args.set("id", record.task);
        args.set("intent", "watch " + record.id + " task " + record.task);
        mjson::Value out;
        std::string err;
        if (!progressive->task(args, out, err)) {
            result.error = err;
            result.last_outcome = "error";
            return result;
        }
        std::string outcome = string_field(out, "outcome");
        if (outcome.empty()) {
            const mjson::Value* ok = out.find("ok");
            outcome = (ok && ok->as_bool()) ? "reached" : "unknown";
        }
        result.ok = bool_field(out, "ok");
        result.last_outcome = outcome;
        result.page = string_field(out, "page");
        result.outcomes.push_back(outcome);
        return result;
    }

    mjson::Value args = mjson::Value::object();
    args.set("plan", record.plan);
    args.set("session_note", "watch " + record.id);
    mjson::Value out;
    std::string err;
    if (!plan_runner::run(*progressive, args, out, err)) {
        result.error = err;
        result.last_outcome = "error";
        return result;
    }

    result.ok = bool_field(out, "ok");
    result.all_skipped = bool_field(out, "all_skipped");
    if (const mjson::Value* steps = out.find("steps")) {
        if (steps->is_array()) {
            for (const mjson::Value& row : steps->items()) {
                const std::string outcome = string_field(row, "outcome");
                if (!outcome.empty()) {
                    result.outcomes.push_back(outcome);
                    result.last_outcome = outcome;
                }
                const std::string page = string_field(row, "page");
                if (!page.empty()) {
                    result.page = page;
                }
            }
        }
    }
    if (result.last_outcome.empty()) {
        result.last_outcome = result.all_skipped ? "skipped" : "unknown";
    }
    return result;
}

void Manager::State::run(const std::shared_ptr<Record>& record)
{
    while (true) {
        std::unique_lock<std::mutex> lock(mutex);
        if (stop_flag.load()) {
            record->planner->stop("stopped");
            break;
        }
        const int64_t now = steady_ms();
        if (record->planner->deadline_reached(now)) {
            record->planner->stop("deadline reached");
            break;
        }
        const int64_t wait = record->planner->next_run_ms(now);
        if (wait > 0) {
            // 分片等待，保证 stop() 能及时唤醒；不改设备状态。
            cv.wait_for(lock, std::chrono::milliseconds(std::min<int64_t>(wait, 500)),
                        [this] { return stop_flag.load(); });
            continue;
        }

        // 设备调用开始前先记一次“进行中”，status 立刻能看到 attempts 递增。
        record->planner->begin_attempt(now);
        record->last_outcome = "running";
        record->last_error.clear();
        lock.unlock();
        const int attempt_no = record->planner->attempts() + 1;
        const AttemptResult result = attempt(*record);
        // 每次尝试写一行轨迹备注；没有活动 episode 时 trace 会报错，忽略即可。
        if (!record->dry_run) {
            mjson::Value note = mjson::Value::object();
            note.set("action", "note");
            note.set("text", "watch " + record->id + " attempt " + std::to_string(attempt_no)
                    + " outcome " + result.last_outcome);
            mjson::Value ignored;
            std::string note_err;
            progressive->trace(note, ignored, note_err);
        }
        lock.lock();

        const int64_t finished = steady_ms();
        record->last_outcome = result.last_outcome;
        record->last_page = result.page;
        record->last_error = result.error;

        if (!result.error.empty()) {
            record->planner->observe("error", finished);
            record->planner->stop("error: " + result.error);
            break;
        }
        if (record->dry_run) {
            record->planner->observe("dry_run", finished);
            record->planner->stop("dry_run");
            break;
        }
        if (result.all_skipped) {
            // 台账显示今天已完成：不再等待，直接停。
            record->planner->observe("skipped", finished);
            record->planner->stop("ledger_skipped");
            break;
        }

        // 计划可能有多步：任一 step 命中 stop_on 即停。
        std::string chosen = result.last_outcome;
        for (const std::string& outcome : result.outcomes) {
            if (stop_matches(record->planner->policy().stop_on, outcome)) {
                chosen = outcome;
                record->last_outcome = outcome;
                break;
            }
        }
        record->planner->observe(chosen, finished);
        if (record->planner->stopped()) {
            break;
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex);
        record->finished = true;
        if (record->last_outcome.empty()) {
            record->last_outcome = "unknown";
        }
    }
    cv.notify_all();
}

mjson::Value Manager::State::record_json(const Record& record) const
{
    mjson::Value out = mjson::Value::object();
    const bool running = record.planner && record.planner->in_flight();
    const int attempts = record.planner ? record.planner->attempts() : 0;
    out.set("id", record.id);
    out.set("plan", record.plan);
    out.set("task", record.task);
    out.set("started_at", record.started_at);
    // 进行中的那次也算一次已开始的尝试，避免 status 在长步骤期间一直显示 0。
    out.set("attempts", attempts + (running ? 1 : 0));
    out.set("running", running);
    out.set("last_outcome", record.last_outcome);
    out.set("last_page", record.last_page);
    out.set("stopped", record.planner ? record.planner->stopped() : true);
    out.set("stop_reason", record.planner ? record.planner->stop_reason() : std::string());
    out.set("next_run_ms",
            record.planner ? record.planner->next_run_ms(steady_ms()) : static_cast<int64_t>(-1));
    if (!record.last_error.empty()) {
        out.set("last_error", record.last_error);
    }
    return out;
}

std::shared_ptr<Manager::State::Record> Manager::State::find(const std::string& id) const
{
    for (const auto& record : records) {
        if (record->id == id) {
            return record;
        }
    }
    return nullptr;
}

void Manager::State::join_worker()
{
    std::thread stale;
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (worker.joinable()) {
            stale = std::move(worker);
        }
    }
    if (stale.joinable()) {
        stale.join();
    }
}

bool Manager::State::start(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    const std::string plan_path = read_string(args, "plan");
    const std::string task_id = read_string(args, "task");
    if (plan_path.empty() == task_id.empty()) {
        err = "start requires exactly one of plan or task";
        return false;
    }
    // 启动前先挡禁词；真正的 plan 校验仍在每次 plan_runner 调用内执行。
    if (plan::has_forbidden_token(plan_path) || plan::has_forbidden_token(task_id)
        || plan::is_forbidden_task(task_id)) {
        err = "watch target contains forbidden token (purchase/buy/mail)";
        return false;
    }
    if (!task_id.empty() && task_id.rfind("TASK_", 0) != 0) {
        err = "task must start with TASK_";
        return false;
    }

    const std::string stop_on = read_string(args, "stop_on", "any_success");
    if (!valid_stop_on(stop_on)) {
        err = "stop_on must be claimed/reached/empty/any_success";
        return false;
    }

    Planner::Policy policy;
    policy.stop_on = stop_on;
    policy.interval_ms = read_int(args, "interval_ms", 300000);
    policy.deadline_ms = read_int(args, "deadline_ms", 6 * 3600 * 1000);
    // 至少允许跑一次：deadline 不早于 interval。
    policy.interval_ms = std::max<int64_t>(policy.interval_ms, 100);
    policy.deadline_ms = std::max<int64_t>(policy.deadline_ms, policy.interval_ms);

    std::shared_ptr<Record> record = std::make_shared<Record>();
    record->id = next_id();
    record->plan = plan_path;
    record->task = task_id;
    record->started_at = local_stamp("%Y-%m-%dT%H:%M:%S");
    record->dry_run = read_bool(args, "dry_run", false);
    record->planner = std::make_unique<Planner>(policy, steady_ms());

    {
        std::lock_guard<std::mutex> lock(mutex);
        if (active && active->planner && !active->planner->stopped()) {
            out = mjson::Value::object();
            out.set("ok", false);
            out.set("busy", true);
            out.set("active", active->id);
            return true;
        }
    }
    join_worker(); // 上一个 watch 已结束，先把线程收回

    {
        std::lock_guard<std::mutex> lock(mutex);
        stop_flag.store(false);
        records.push_back(record);
        active = record;
        worker = std::thread([this, record] { run(record); });
    }

    out = mjson::Value::object();
    out.set("ok", true);
    out.set("watch", record_json(*record));
    return true;
}

bool Manager::State::status(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    const std::string id = read_string(args, "id");
    std::lock_guard<std::mutex> lock(mutex);
    const std::shared_ptr<Record> record = id.empty() ? active : find(id);
    if (!record) {
        err = id.empty() ? "no watch has been started" : "watch not found: " + id;
        return false;
    }
    out = record_json(*record);
    return true;
}

bool Manager::State::stop(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    const std::string id = read_string(args, "id");
    std::shared_ptr<Record> record;
    std::thread to_join;
    {
        std::lock_guard<std::mutex> lock(mutex);
        record = id.empty() ? active : find(id);
        if (!record) {
            err = id.empty() ? "no watch has been started" : "watch not found: " + id;
            return false;
        }
        stop_flag.store(true);
        if (record->planner) {
            record->planner->stop("stopped");
        }
        cv.notify_all();
        if (worker.joinable()) {
            to_join = std::move(worker);
        }
    }
    // join 放在锁外：worker 退出前还要拿同一把锁。
    if (to_join.joinable()) {
        to_join.join();
    }
    {
        std::lock_guard<std::mutex> lock(mutex);
        out = record_json(*record);
    }
    out.set("ok", true);
    return true;
}

mjson::Value Manager::State::list()
{
    std::lock_guard<std::mutex> lock(mutex);
    mjson::Value watches = mjson::Value::array();
    for (const auto& record : records) {
        watches.push_back(record_json(*record));
    }
    mjson::Value out = mjson::Value::object();
    out.set("count", static_cast<int>(records.size()));
    out.set("watches", std::move(watches));
    return out;
}

Manager::Manager(std::shared_ptr<Progressive> progressive)
    : state_(std::make_unique<State>(std::move(progressive)))
{
}

Manager::~Manager()
{
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stop_flag.store(true);
        if (state_->active && state_->active->planner) {
            state_->active->planner->stop("server shutdown");
        }
    }
    state_->cv.notify_all();
    state_->join_worker();
}

bool Manager::handle(const mjson::Value& args, mjson::Value& out, std::string& err)
{
    const std::string op = read_string(args, "op", "status");
    if (op == "start") {
        return state_->start(args, out, err);
    }
    if (op == "status") {
        return state_->status(args, out, err);
    }
    if (op == "stop") {
        return state_->stop(args, out, err);
    }
    if (op == "list") {
        out = state_->list();
        return true;
    }
    err = "unknown op: " + op + " (expected start/status/stop/list)";
    return false;
}

} // namespace watch
} // namespace maa
