/**
 * @file plan_runner.hpp
 * @brief `maa_plan` 的服务端实现：在校验通过的 plan 上顺序调用 maa_goto / maa_task。
 */

#pragma once

#include <string>

#include "maa_mcp/json.hpp"

namespace maa {

class Progressive;

namespace plan_runner {

/// 执行 args 指定的计划；参数/校验/台账错误返回 false 并写 err。
/// out 为 {ok, plan, steps:[{ref,outcome,page}], passed, required_total, ledger_skipped}。
bool run(Progressive& progressive, const mjson::Value& args, mjson::Value& out, std::string& err);

} // namespace plan_runner
} // namespace maa
