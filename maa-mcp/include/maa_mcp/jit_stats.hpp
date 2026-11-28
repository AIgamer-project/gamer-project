/**
 * @file jit_stats.hpp
 * @brief JIT-4：三个 JIT 缓存统一的「命中 / 未命中 / 淘汰」计数（可观测性）。
 *
 * 纯逻辑、头文件实现、设备无关：只依赖标准库（<cstdint>/<map>/<string>），
 * 不碰 Session / MaaFramework / 文件系统 / 时钟，也不加锁——与 Progressive
 * 里其它状态（JsonCache / RouteCache / NodeCache）一致，工具调用串行处理，
 * 无需额外同步，便于纯逻辑单测。
 *
 * 键是固定的常量字符串（task_index / route / node_set / json_cache），调用方
 * 只传这些常量，绝不做 "prefix_" + name 之类的动态字符串拼接。计数只会递增；
 * 唯一的重置入口是 reset()，只由 `maa_cache clear` 触发。
 */

#pragma once

#include <cstdint>
#include <map>
#include <string>

namespace maa {

struct Counter
{
    uint64_t hits = 0;
    uint64_t misses = 0;
    uint64_t evictions = 0;
};

class JitStats
{
public:
    /// 固定的计数键（闭合词表）。json_cache 沿用现有 JsonCache 的统计口径
    /// （`maa_cache stats.loaded` / `ttl_ms`），故不从 JitStats 侧累加。
    static constexpr const char* kTaskIndex = "task_index";
    static constexpr const char* kRoute      = "route";
    static constexpr const char* kNodeSet    = "node_set";
    static constexpr const char* kJsonCache  = "json_cache";

    /// 构造时把四个键预置为全 0，使 snapshot() 始终是形状固定的完整表。
    JitStats()
    {
        counters_[kTaskIndex];
        counters_[kRoute];
        counters_[kNodeSet];
        counters_[kJsonCache];
    }

    void bump_hit(const char* key)      { ++counters_[key].hits; }
    void bump_miss(const char* key)     { ++counters_[key].misses; }
    void bump_eviction(const char* key) { ++counters_[key].evictions; }

    /// 返回副本：修改返回的 map 不影响内部计数。
    std::map<std::string, Counter> snapshot() const { return counters_; }

    /// 全部计数归零，但保留键（形状不变）。仅由 `maa_cache clear` 触发。
    void reset()
    {
        for (auto& kv : counters_) {
            kv.second = Counter{};
        }
    }

private:
    std::map<std::string, Counter> counters_;
};

} // namespace maa
