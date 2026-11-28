/**
 * @file watch.hpp
 * @brief `maa_watch`：后台线程按间隔重试计划/任务，命中条件或到截止时间即停。
 */

#pragma once

#include <memory>
#include <string>

#include "maa_mcp/json.hpp"

namespace maa {

class Progressive;

namespace watch {

/**
 * @brief 单设备锁的 watch 管理器：同一时刻只允许一个 watch 运行。
 *
 * 线程生命周期：start 启动后台线程，stop/析构时 join，不悬挂。
 */
class Manager
{
public:
    explicit Manager(std::shared_ptr<Progressive> progressive);
    ~Manager();

    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;

    /// 处理 maa_watch 的 args；参数错误返回 false 并写 err。
    bool handle(const mjson::Value& args, mjson::Value& out, std::string& err);

private:
    struct State;
    std::unique_ptr<State> state_;
};

} // namespace watch
} // namespace maa
