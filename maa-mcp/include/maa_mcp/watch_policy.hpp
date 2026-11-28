/**
 * @file watch_policy.hpp
 * @brief `maa_watch` 的纯判定逻辑：间隔、截止、停止条件与 busy 拒绝。
 *
 * 只依赖标准库，不包含设备/线程代码，便于 tests/watch_policy_test.cpp 用假时钟单测。
 */

#pragma once

#include <algorithm>
#include <cstdint>
#include <string>

namespace maa {
namespace watch {

/// 同一时刻只允许一个 watch 持有设备锁。
enum class StartDecision
{
    Allowed,
    Busy,
};

inline StartDecision start_decision(bool has_active)
{
    return has_active ? StartDecision::Busy : StartDecision::Allowed;
}

inline bool valid_stop_on(const std::string& value)
{
    return value == "claimed" || value == "reached" || value == "empty"
        || value == "any_success";
}

/// 本次 outcome 是否满足停止条件。
inline bool stop_matches(const std::string& stop_on, const std::string& outcome)
{
    if (stop_on == "claimed") {
        return outcome == "claimed";
    }
    if (stop_on == "reached") {
        return outcome == "reached";
    }
    if (stop_on == "empty") {
        return outcome == "empty";
    }
    // any_success：三种业务成功都算；未知配置按 any_success 处理。
    return outcome == "claimed" || outcome == "reached" || outcome == "empty";
}

/// 纯逻辑状态机：从 start_ms 起算，按 interval 触发，到 deadline 截止。
class Planner
{
public:
    struct Policy
    {
        int64_t interval_ms = 300000;      ///< 默认 5 分钟
        int64_t deadline_ms = 6 * 3600 * 1000; ///< 默认 6 小时
        std::string stop_on = "any_success";
    };

    Planner() = default;
    Planner(Policy policy, int64_t start_ms)
        : policy_(std::move(policy)), start_ms_(start_ms)
    {
    }

    /// 距离下一次尝试的毫秒数：0 = 立即执行，-1 = 已停止/已过截止。
    int64_t next_run_ms(int64_t now_ms) const
    {
        if (stopped_ || deadline_reached(now_ms)) {
            return -1;
        }
        // 首次尚未开始，或正在执行：都以最后一次开始时间计算下一次。
        if (attempts_ == 0 && !in_flight_) {
            return 0;
        }
        return std::max<int64_t>(0, last_run_ms_ + policy_.interval_ms - now_ms);
    }

    bool due(int64_t now_ms) const
    {
        return !stopped_ && !deadline_reached(now_ms) && next_run_ms(now_ms) == 0;
    }

    bool deadline_reached(int64_t now_ms) const
    {
        return now_ms >= start_ms_ + policy_.deadline_ms;
    }

    /// 设备调用开始前调用：status 立刻能看到 attempts 递增与 running=true。
    void begin_attempt(int64_t now_ms)
    {
        in_flight_ = true;
        last_run_ms_ = now_ms;
    }

    bool in_flight() const { return in_flight_; }

    /// 记录一次尝试；命中 stop_on 或到达截止时置为停止。返回是否命中停止条件。
    bool observe(const std::string& outcome, int64_t now_ms)
    {
        attempts_ += 1;
        last_run_ms_ = now_ms;
        in_flight_ = false;
        if (stop_matches(policy_.stop_on, outcome)) {
            stopped_ = true;
            stop_reason_ = "stop_on=" + outcome;
            return true;
        }
        if (deadline_reached(now_ms)) {
            stopped_ = true;
            stop_reason_ = "deadline reached";
        }
        return false;
    }

    void stop(const std::string& reason)
    {
        if (!stopped_) {
            stopped_ = true;
            stop_reason_ = reason;
        }
    }

    bool stopped() const { return stopped_; }
    const std::string& stop_reason() const { return stop_reason_; }
    int attempts() const { return attempts_; }
    int64_t start_ms() const { return start_ms_; }
    const Policy& policy() const { return policy_; }

private:
    Policy policy_;
    int64_t start_ms_ = 0;
    int64_t last_run_ms_ = 0;
    int attempts_ = 0;
    bool in_flight_ = false;
    bool stopped_ = false;
    std::string stop_reason_;
};

} // namespace watch
} // namespace maa
