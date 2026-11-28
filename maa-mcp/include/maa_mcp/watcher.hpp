/**
 * @file watcher.hpp
 * @brief 盯屏循环器（watch）：数据文件用 "watch" 块描述"盯着某个画面直到满足条件"。
 *
 * 典型用途 = 演习防失败：
 *   - 等 done 节点出现（战斗结束）
 *   - 同轮里读血条填充比例，低于阈值连续 N 次 → 点撤退并二次确认
 *
 * 本模块不做截图/点击本身，只吃三个回调（probe / click / shot），
 * 因此可以在无设备环境下用假回调单测。
 */

#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <thread>
#include <vector>

namespace maa::watch {

struct ProbeOut {
    bool hit = false;
    bool has_box = false;
    int32_t box[4] = { 0, 0, 0, 0 };
};

struct Spec {
    std::vector<std::string> done_nodes;  ///< 任一出现即视为"盯到了"
    /// 「反转判定」：这些节点**全部不出现**才算达成。
    /// 演习用 [PAUSE_New]：战斗中 PAUSE 必在，消失即战斗结束（S/D/撤退都算结束）。
    std::vector<std::string> absent_nodes;
    int absent_confirm = 5;      ///< 连续多少次探测都看不见才算达成
    int absent_arm_ms = 4000;    ///< 启动后多少毫秒才开始判 absent（避免出击瞬间战斗 UI 还没出来）
    /// true = 必须先「看见过」absent_nodes 中任意一个，才开始计 absent_streak。
    /// 防止「战斗根本没开起来」被误判为「战斗已结束」。
    bool absent_require_seen = true;
    std::string hp_node;                  ///< 血条节点名（取其 target，无 target 则退回 roi）
    /// 血条门闩：必须先「看见过」这个节点一次，才允许读血条。
    /// 演习用 ALAS_COMBAT_UI_PAUSE_New（战斗中必在）。空 = 不设门（旧行为）。
    /// 见 docs/_经验教训_演习全自动.md §12：出击前的编队页 / 结束后的结算页
    /// 不该读血，否则背景色可能被误判成低血 → 白烧一次次数。
    std::string hp_gate_node;
    double hp_threshold = 0.4;            ///< 低于该比例视为危险
    int hp_confirm = 2;                   ///< 连续命中次数
    int hp_confirm_window_ms = 3000;      ///< 首次危险后多久内完成确认，超时重新计数
    std::string retreat_node;             ///< 撤退键（可空 = 只观察不动作）
    std::string retreat_confirm_node;     ///< 撤退二次确认（可空）
    /// 撤退点击序列（优先于 retreat_node/confirm）：
    /// 战斗中通常是 暂停 → 撤退 → 二次确认。
    std::vector<std::string> retreat_sequence;
    int retreat_step_timeout_ms = 3000;  ///< 序列里每一步最多等多久变成可见
    int retreat_verify_ms = 10000;       ///< 序列点完后，最多等多久确认"战斗已结束"
    int poll_ms = 300;
    int timeout_ms = 180000;
};

struct Result {
    bool done = false;           ///< 盯到了 done_nodes
    bool retreated = false;      ///< 触发了撤退
    bool absent = false;         ///< 是通过 absent_nodes 判定达成的
    bool retreat_verified = false;  ///< 撤退后确认战斗已结束（absent_nodes 全部消失）
    int retreat_clicks = 0;      ///< 撤退实际点击次数（不含尽力而为的 confirm_node）
    bool hp_gate_seen = false;   ///< 血条门闩是否解锁（曾看见过 hp_gate_node）
    std::string node;            ///< done 时命中的节点名
    int polls = 0;
    int low_hp_hits = 0;
    double min_hp = -1.0;        ///< 观察到的最低血量比例
    double last_hp = -1.0;       ///< 最后一次读数
};

using ProbeFn = std::function<bool(const std::string& name, ProbeOut& out, std::string& err)>;
using ClickFn = std::function<bool(const std::string& name, std::string& err)>;
using ShotFn = std::function<bool(std::vector<uint8_t>& pixels, int32_t& width,
                                  int32_t& height, int32_t& channels, std::string& err)>;
using RoiFn = std::function<bool(const std::string& name, int32_t roi[4], std::string& err)>;

namespace detail {

/// 血条填充比例：严格移植 ALAS module/base/utils.py:color_bar_percentage。
///
/// 语义（area 按 [x, y, w, h] 解释）：
///   - reverse=true 时把 area 水平翻转（列方向），用于从右往左填充的血条；
///   - 整列扫描：一列里「任意一行」像素与 prev 相似即算命中，取命中的最后一列；
///   - 相似判据等价 color_similar_1d：
///       d_c = img_c - prev_c
///       metric = max(0, max(d_R,d_G,d_B)) + max(0, -min(d_R,d_G,d_B))
///       metric <= threshold 即相似
///   - prev 初始为 ALAS 的默认血条色 (239, 32, 33)（RGB），随后用
///     [prev_index-5, prev_index] 窗口内所有相似像素的 RGB 均值滚动更新；
///   - 命中列为空 → 返回 prev_index / w（不是 0，ALAS 如此）。
///
/// 像素通道按 BGR 读（MaaFramework 控制器截图 raw 是 BGRA，落盘前才转 RGB），
/// 因此 RGB 分量取 px[off+2] / px[off+1] / px[off+0]。
inline double hp_fraction(const std::vector<uint8_t>& px, int32_t w, int32_t h, int32_t ch,
                          const int32_t roi[4], bool reverse, int starter, int threshold) {
    const int32_t rx = roi[0];
    const int32_t ry = roi[1];
    const int32_t rw = roi[2];
    const int32_t rh = roi[3];
    if (rx < 0 || ry < 0 || rw <= 0 || rh <= 0 || rx + rw > w || ry + rh > h || ch < 3) {
        return -1.0;
    }
    const size_t stride = static_cast<size_t>(w) * static_cast<size_t>(ch);
    // 血条列号 x → 原图像素偏移（reverse 时水平翻转）。
    const auto offset_of = [&](int32_t x, int32_t y) -> size_t {
        const int32_t sx = reverse ? (rw - 1 - x) : x;
        return static_cast<size_t>(ry + y) * stride
            + static_cast<size_t>(rx + sx) * static_cast<size_t>(ch);
    };
    // RGB 分量：raw 是 BGRA/BGR，B 在前。
    const auto red_of = [&](size_t off) { return int(px[off + 2]); };
    const auto green_of = [&](size_t off) { return int(px[off + 1]); };
    const auto blue_of = [&](size_t off) { return int(px[off]); };
    const auto similar = [&](size_t off, double pr, double pg, double pb) -> bool {
        const double dr = red_of(off) - pr;
        const double dg = green_of(off) - pg;
        const double db = blue_of(off) - pb;
        const double high = std::max({ 0.0, dr, dg, db });
        const double low = std::min({ dr, dg, db });
        return high + std::max(0.0, -low) <= static_cast<double>(threshold);
    };

    double prev_r = 239.0;  // ALAS prev_color = (239, 32, 33)
    double prev_g = 32.0;
    double prev_b = 33.0;
    int32_t prev_index = starter < 0 ? 0 : (starter < rw ? starter : rw - 1);

    for (int iter = 0; iter < 1280; ++iter) {
        // 命中列 = 该列任意一行与 prev 相似；取最后一列。
        int32_t index = -1;
        for (int32_t x = 0; x < rw; ++x) {
            for (int32_t y = 0; y < rh; ++y) {
                if (similar(offset_of(x, y), prev_r, prev_g, prev_b)) {
                    index = x;
                    break;
                }
            }
        }
        if (index < 0) {
            return static_cast<double>(prev_index) / static_cast<double>(rw);
        }
        if (index <= prev_index) {
            return static_cast<double>(index) / static_cast<double>(rw);
        }
        prev_index = index;
        const int32_t left = std::max(prev_index - 5, 0);
        double sum_r = 0.0;
        double sum_g = 0.0;
        double sum_b = 0.0;
        int count = 0;
        for (int32_t x = left; x <= prev_index; ++x) {
            for (int32_t y = 0; y < rh; ++y) {
                const size_t off = offset_of(x, y);
                if (!similar(off, prev_r, prev_g, prev_b)) {
                    continue;
                }
                sum_r += red_of(off);
                sum_g += green_of(off);
                sum_b += blue_of(off);
                count += 1;
            }
        }
        if (count == 0) {
            return static_cast<double>(prev_index) / static_cast<double>(rw);
        }
        prev_r = sum_r / count;
        prev_g = sum_g / count;
        prev_b = sum_b / count;
    }
    return 0.0;
}

} // namespace detail

/// 主循环。返回 false 仅表示回调出错（RPC/IO），"没盯到"用 Result.done=false 表达。
inline bool run(const Spec& spec, const ProbeFn& probe, const ClickFn& click,
                const ShotFn& shot, const RoiFn& roi_of, Result& out, std::string& err) {
    const auto started = std::chrono::steady_clock::now();
    const auto deadline = started + std::chrono::milliseconds(std::max(spec.timeout_ms, 0));
    int32_t roi[4] = { 0, 0, 0, 0 };
    bool roi_ok = false;
    if (!spec.hp_node.empty()) {
        roi_ok = roi_of(spec.hp_node, roi, err);
        err.clear();
    }
    std::chrono::steady_clock::time_point first_low;
    bool low_active = false;
    int absent_streak = 0;
    bool absent_seen = false;
    bool hp_gate_seen = false;   // hp_gate_node 是否见过（latch，一旦为 true 不再探测）

    // 统一收尾：所有出口都要把门闩状态写进 Result，供 trace 判读。
    const auto finish = [&](bool ok) -> bool {
        out.hp_gate_seen = hp_gate_seen;
        return ok;
    };

    while (true) {
        out.polls += 1;

        // 1) 先看 done_nodes：任意命中即结束（先判结束，避免"刚打完又读血条"）
        for (const std::string& name : spec.done_nodes) {
            ProbeOut probe_out;
            std::string probe_err;
            if (!probe(name, probe_out, probe_err)) {
                err = "probe " + name + ": " + probe_err;
                return finish(false);
            }
            if (probe_out.hit) {
                out.done = true;
                out.node = name;
                return finish(true);
            }
        }

        // 2) 反转判定：absent_nodes 全部看不见、连续 absent_confirm 次 → 达成。
        //    仅当启动已过 absent_arm_ms 才开始计（出击瞬间战斗 UI 可能还没出来，
        //    此时 PAUSE 本来就不在，不设 arm 会立刻误判"战斗已结束"）。
        if (!spec.absent_nodes.empty()) {
            const auto elapsed = std::chrono::steady_clock::now() - started;
            // 先在 arm 期内（以及任何时刻）探测一次可见性，用于置 absent_seen。
            // 注意：这里必须无条件探测（不能在 arm 内跳过），否则永远看不见。
            bool any_visible_now = false;
            for (const std::string& name : spec.absent_nodes) {
                ProbeOut pv;
                std::string pv_err;
                if (!probe(name, pv, pv_err)) {
                    err = "probe " + name + ": " + pv_err;
                    return finish(false);
                }
                if (pv.hit) {
                    any_visible_now = true;
                }
            }
            if (any_visible_now) {
                absent_seen = true;
            }
            const bool armed = elapsed >= std::chrono::milliseconds(std::max(spec.absent_arm_ms, 0))
                && (!spec.absent_require_seen || absent_seen);
            if (armed) {
                if (any_visible_now) {
                    absent_streak = 0;
                }
                else {
                    absent_streak += 1;
                    if (absent_streak >= std::max(spec.absent_confirm, 1)) {
                        out.done = true;
                        out.absent = true;
                        out.node.clear();
                        return finish(true);
                    }
                }
            }
        }

        // 血条门闩：没见过战斗 UI 之前不读血。
        // 若门闩节点恰好就是 absent_nodes 里的节点，直接复用本轮的探测结果，
        // 不额外发探测（每 poll 已达 ≈3s，不能再加一条）。
        if (!spec.hp_gate_node.empty() && !hp_gate_seen) {
            bool gate_visible = false;
            bool reused = false;
            if (!spec.absent_nodes.empty()) {
                for (const std::string& name : spec.absent_nodes) {
                    if (name == spec.hp_gate_node) {
                        reused = true;
                        break;
                    }
                }
            }
            if (reused) {
                // absent 段在门闩未解锁时一律会执行探一遍（arm 之前也探），
                // 所以这里读 absent_seen 即可。
                gate_visible = absent_seen;
            }
            else {
                ProbeOut gp;
                std::string gp_err;
                if (!probe(spec.hp_gate_node, gp, gp_err)) {
                    err = "probe " + spec.hp_gate_node + ": " + gp_err;
                    return finish(false);
                }
                gate_visible = gp.hit;
            }
            if (gate_visible) {
                hp_gate_seen = true;
            }
        }

        // 3) 读血条：低于阈值 → 连续确认 → 撤退
        const bool hp_gate_ok = spec.hp_gate_node.empty() || hp_gate_seen;
        if (hp_gate_ok && roi_ok
            && (!spec.retreat_node.empty() || !spec.retreat_sequence.empty())) {
            std::vector<uint8_t> px;
            int32_t w = 0;
            int32_t h = 0;
            int32_t ch = 0;
            std::string shot_err;
            if (shot(px, w, h, ch, shot_err)) {
                // ALAS hp_daemon._at_low_hp 对 ATTACKER_HP_AREA_New 用 reverse=True；
                // 反向那一路在真实帧上恒读出 0.9969（把填充端读到条尾），
                // 取 max 会把真实血量完全吃掉，所以只取单方向。
                const double hp = detail::hp_fraction(px, w, h, ch, roi, true, 2, 30);
                if (hp >= 0.0) {
                    if (out.min_hp < 0.0 || hp < out.min_hp) {
                        out.min_hp = hp;
                    }
                    out.last_hp = hp;
                    // ALAS: 0.01 < attacker_hp <= threshold。
                    // hp ≈ 0.006 表示「血条不存在/画面不对」，不是「血空了」——
                    // 出击瞬间战斗 UI 还没出来时就会读到 0.0061，没有下界会立刻误撤退。
                    const bool low = hp > 0.01 && hp <= spec.hp_threshold;
                    if (low) {
                        if (!low_active) {
                            low_active = true;
                            first_low = std::chrono::steady_clock::now();
                            out.low_hp_hits = 1;
                        }
                        else {
                            out.low_hp_hits += 1;
                            const auto elapsed = std::chrono::steady_clock::now() - first_low;
                            if (elapsed > std::chrono::milliseconds(spec.hp_confirm_window_ms)) {
                                low_active = false; // 窗口过期，重新计数
                            }
                        }
                        if (out.low_hp_hits >= std::max(spec.hp_confirm, 1)) {
                            std::string click_err;
                            int clicks = 0;

                            if (!spec.retreat_sequence.empty()) {
                                // 逐步等待可见再点：绝不把"看不见"当成"已经退出"。
                                for (const std::string& step_name : spec.retreat_sequence) {
                                    const auto step_deadline = std::chrono::steady_clock::now()
                                        + std::chrono::milliseconds(
                                            std::max(spec.retreat_step_timeout_ms, 0));
                                    bool clicked_this = false;
                                    while (std::chrono::steady_clock::now() < step_deadline) {
                                        ProbeOut sp;
                                        std::string sp_err;
                                        if (!probe(step_name, sp, sp_err)) {
                                            err = "probe " + step_name + ": " + sp_err;
                                            return finish(false);
                                        }
                                        if (sp.hit) {
                                            if (!click(step_name, click_err)) {
                                                err = "retreat click " + step_name + ": " + click_err;
                                                return finish(false);
                                            }
                                            clicked_this = true;
                                            clicks += 1;
                                            break;
                                        }
                                        std::this_thread::sleep_for(std::chrono::milliseconds(
                                            std::max(spec.poll_ms, 20)));
                                    }
                                    if (!clicked_this) {
                                        // 该步在超时窗口内一直不可见。先区分两种情况：
                                        //   a) 战斗已结束（absent_nodes 全消失）→ 界面跳走了，算成功；
                                        //   b) 战斗仍在 → 撤退链路断了，如实报错，
                                        //      绝不把"看不见"当成"已经退出"（真机 bug：UI_QUIT 0.806<0.85）。
                                        bool battle_ended = !spec.absent_nodes.empty();
                                        if (battle_ended) {
                                            for (const std::string& name : spec.absent_nodes) {
                                                ProbeOut vp;
                                                std::string vp_err;
                                                if (!probe(name, vp, vp_err)) {
                                                    err = "probe " + name + ": " + vp_err;
                                                    return finish(false);
                                                }
                                                if (vp.hit) {
                                                    battle_ended = false;
                                                    break;
                                                }
                                            }
                                        }
                                        if (battle_ended) {
                                            out.retreated = true;
                                            out.retreat_verified = true;
                                            out.retreat_clicks = clicks;
                                            return finish(true);
                                        }
                                        // 第一步就没出现 = 撤退链路根本不成立，按回调错误返回。
                                        if (clicks == 0) {
                                            err = "retreat step not visible: " + step_name;
                                            return finish(false);
                                        }
                                        // 后续步骤没出现且战斗未结束 = 撤退没做成，如实失败。
                                        err = "retreat step not visible: " + step_name;
                                        out.retreat_clicks = clicks;
                                        return finish(true);   // retreated=false，由调用方按 err 处理
                                    }
                                }
                            }
                            else if (!spec.retreat_node.empty()) {
                                if (!click(spec.retreat_node, click_err)) {
                                    err = "retreat click: " + click_err;
                                    return finish(false);
                                }
                                clicks += 1;
                            }

                            if (!spec.retreat_confirm_node.empty()) {
                                std::string confirm_err;
                                click(spec.retreat_confirm_node, confirm_err); // 尽力而为
                            }

                            // 验证：战斗必须真的结束。判据 = absent_nodes 全部消失
                            //（与"战斗结束"同一信号）；没有配置 absent_nodes 时无从验证。
                            if (!spec.absent_nodes.empty() && clicks > 0) {
                                const auto verify_deadline = std::chrono::steady_clock::now()
                                    + std::chrono::milliseconds(
                                        std::max(spec.retreat_verify_ms, 0));
                                while (std::chrono::steady_clock::now() < verify_deadline) {
                                    bool any_visible = false;
                                    for (const std::string& name : spec.absent_nodes) {
                                        ProbeOut vp;
                                        std::string vp_err;
                                        if (!probe(name, vp, vp_err)) {
                                            err = "probe " + name + ": " + vp_err;
                                            return finish(false);
                                        }
                                        if (vp.hit) {
                                            any_visible = true;
                                        }
                                    }
                                    if (!any_visible) {
                                        out.retreated = true;
                                        out.retreat_verified = true;
                                        out.retreat_clicks = clicks;
                                        return finish(true);
                                    }
                                    std::this_thread::sleep_for(std::chrono::milliseconds(
                                        std::max(spec.poll_ms, 20)));
                                }
                                // 点了但战斗没结束：如实报告失败。
                                err = "retreat clicked but battle did not end within "
                                    + std::to_string(spec.retreat_verify_ms) + " ms";
                                out.retreated = true;
                                out.retreat_verified = false;
                                out.retreat_clicks = clicks;
                                return finish(true);   // done=false 由调用方按 verify_reason 处理
                            }

                            out.retreated = true;
                            // 没有 absent_nodes 就无从确认战斗结束 → 不能算 verified。
                            out.retreat_verified = false;
                            out.retreat_clicks = clicks;
                            return finish(true);
                        }
                    }
                    else {
                        low_active = false;
                        out.low_hp_hits = 0;
                    }
                }
            }
        }

        if (std::chrono::steady_clock::now() >= deadline) {
            err = "watch timeout: none of done_nodes appeared within "
                + std::to_string(spec.timeout_ms) + " ms";
            return finish(true); // 正常返回，done=false
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(std::max(spec.poll_ms, 20)));
    }
}

} // namespace maa::watch
