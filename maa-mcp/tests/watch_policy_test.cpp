/**
 * @file watch_policy_test.cpp
 * @brief Deterministic, device-free test of watch_policy.hpp with a fake clock.
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/watch_policy_test.cpp \
 *       -o maa-mcp/build/watch_policy_test.exe
 *   maa-mcp/build/watch_policy_test.exe
 */
#include "maa_mcp/watch_policy.hpp"

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

} // namespace

int main()
{
    using namespace maa::watch;

    // 1. 默认值与 busy 拒绝。
    {
        Planner::Policy policy;
        check(policy.interval_ms == 300000, "default interval 5 min");
        check(policy.deadline_ms == 6 * 3600 * 1000, "default deadline 6 h");
        check(policy.stop_on == "any_success", "default stop_on any_success");
        check(start_decision(false) == StartDecision::Allowed, "no active -> Allowed");
        check(start_decision(true) == StartDecision::Busy, "active -> Busy");
        check(valid_stop_on("claimed") && valid_stop_on("reached") && valid_stop_on("empty")
                  && valid_stop_on("any_success"),
              "valid stop_on values");
        check(!valid_stop_on("done"), "invalid stop_on rejected");
    }

    // 2. interval：启动立即执行，之后按间隔触发。
    {
        Planner::Policy policy;
        policy.interval_ms = 500;
        policy.deadline_ms = 5000;
        policy.stop_on = "claimed";
        Planner planner(policy, 1000);

        check(planner.next_run_ms(1000) == 0, "first attempt due at start");
        check(planner.due(1000), "due at start");
        check(planner.observe("unknown", 1000) == false, "unknown does not stop");
        check(planner.attempts() == 1, "attempts incremented");
        check(planner.next_run_ms(1200) == 300, "next run waits out interval");
        check(!planner.due(1499), "not due before interval");
        check(planner.due(1500), "due after interval");
        check(planner.next_run_ms(1500) == 0, "next_run_ms 0 when due");
    }

    // 2b. 进行中：begin_attempt 让 status 立刻可读，observe 收尾。
    {
        Planner::Policy policy;
        policy.interval_ms = 500;
        policy.deadline_ms = 60000;
        policy.stop_on = "claimed";
        Planner planner(policy, 1000);
        planner.begin_attempt(1000);
        check(planner.in_flight(), "begin_attempt marks running");
        check(planner.attempts() == 0, "completed attempts still 0 while running");
        check(planner.next_run_ms(1200) == 300,
              "next_run_ms counts from attempt start while running");
        check(!planner.observe("unknown", 1500), "observe completes a running attempt");
        check(!planner.in_flight() && planner.attempts() == 1,
              "observe clears running and increments attempts");
    }

    // 3. stop_on 命中即停（claimed / reached / empty / any_success）。
    {
        check(stop_matches("claimed", "claimed"), "claimed matches claimed");
        check(!stop_matches("claimed", "reached"), "claimed does not match reached");
        check(stop_matches("reached", "reached"), "reached matches reached");
        check(stop_matches("empty", "empty"), "empty matches empty");
        check(stop_matches("any_success", "claimed") && stop_matches("any_success", "reached")
                  && stop_matches("any_success", "empty"),
              "any_success matches all three");
        check(!stop_matches("any_success", "unknown"), "any_success ignores unknown");

        Planner::Policy policy;
        policy.interval_ms = 1000;
        policy.deadline_ms = 60000;
        policy.stop_on = "claimed";
        Planner planner(policy, 0);
        check(planner.observe("reached", 0) == false, "reached does not stop claimed watch");
        check(planner.observe("claimed", 1000) == true, "claimed stops the watch");
        check(planner.stopped(), "planner stopped after match");
        check(planner.stop_reason() == "stop_on=claimed", "stop reason records condition");
        check(planner.next_run_ms(2000) == -1, "stopped -> next_run_ms -1");
        check(!planner.due(2000), "stopped is never due");
    }

    // 4. deadline：到点停止，不再产生尝试。
    {
        Planner::Policy policy;
        policy.interval_ms = 1000;
        policy.deadline_ms = 2500;
        policy.stop_on = "claimed";
        Planner planner(policy, 0);

        check(!planner.deadline_reached(2499), "before deadline");
        check(planner.deadline_reached(2500), "deadline reached exactly at start+deadline");
        check(planner.next_run_ms(2500) == -1, "deadline -> next_run_ms -1");
        check(!planner.due(2500), "never due at/after deadline");
        check(planner.observe("unknown", 2500) == false, "last attempt does not match condition");
        check(planner.stopped(), "deadline stops the planner");
        check(planner.stop_reason() == "deadline reached", "deadline stop reason");
    }

    // 5. 手动 stop 优先且可被后续重复调用。
    {
        Planner::Policy policy;
        policy.deadline_ms = 60000;
        Planner planner(policy, 0);
        planner.stop("stopped");
        check(planner.stopped(), "manual stop");
        check(planner.stop_reason() == "stopped", "manual stop reason");
        planner.stop("server shutdown");
        check(planner.stop_reason() == "stopped", "first stop reason wins");
    }

    if (failures == 0) {
        std::puts("watch_policy_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "watch_policy_test: %d check(s) failed\n", failures);
    return 1;
}
