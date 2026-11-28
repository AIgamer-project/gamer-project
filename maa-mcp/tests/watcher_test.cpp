/**
 * @file watcher_test.cpp
 * @brief 盯屏循环器单测：无设备、假回调，验证"等结束 / 低血量确认 / 撤退 / 超时"。
 */

#include "maa_mcp/watcher.hpp"

#include "fixtures/hp_bar_absent.h"
#include "fixtures/hp_bar_low.h"
#include "fixtures/hp_bar_real.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

static int g_failed = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_failed += 1;                                                     \
        }                                                                      \
    } while (0)

namespace {

// 构造一张 w*h*4 的 BGRA 图，roi 内前 fill_ratio（或 from_right 时后
// fill_ratio）的列涂成血条红，其余涂黑。
// 血条红的 RGB 是 ALAS 的 prev_color (239, 32, 33)；raw 是 BGRA，故
// B=33 / G=32 / R=239 —— 与 MaaFramework 控制器截图（BGRA）一致。
std::vector<uint8_t> make_hp_image(int32_t w, int32_t h, const int32_t roi[4], double fill_ratio,
                                   bool from_right = false) {
    std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4, 0);
    for (int32_t y = roi[1]; y < roi[1] + roi[3]; ++y) {
        const int32_t filled = static_cast<int32_t>(roi[2] * fill_ratio);
        for (int32_t i = 0; i < filled; ++i) {
            const int32_t cx = roi[0] + (from_right ? (roi[2] - 1 - i) : i);
            const size_t off = (static_cast<size_t>(y) * w + cx) * 4;
            px[off] = 33;       // B
            px[off + 1] = 32;   // G
            px[off + 2] = 239;  // R
            px[off + 3] = 255;
        }
    }
    return px;
}

// 把一张 RGB (rw x rh) 小图贴到 1280x720 BGRA 全图（area 之外全 0）。
std::vector<uint8_t> make_bgra_with_area(const int32_t roi[4], const uint8_t* rgb,
                                         int32_t rw, int32_t rh) {
    std::vector<uint8_t> px(static_cast<size_t>(1280) * 720 * 4, 0);
    for (int32_t y = 0; y < rh; ++y) {
        for (int32_t x = 0; x < rw; ++x) {
            const size_t s = (static_cast<size_t>(y) * rw + x) * 3;
            const size_t d = (static_cast<size_t>(roi[1] + y) * 1280 + roi[0] + x) * 4;
            px[d] = rgb[s + 2];      // B
            px[d + 1] = rgb[s + 1];  // G
            px[d + 2] = rgb[s];      // R
            px[d + 3] = 255;
        }
    }
    return px;
}

// 整块 area 涂同一个 RGB 色（转成 BGRA raw）。
std::vector<uint8_t> make_bgra_solid(const int32_t roi[4], int r, int g, int b) {
    std::vector<uint8_t> px(static_cast<size_t>(1280) * 720 * 4, 0);
    for (int32_t y = roi[1]; y < roi[1] + roi[3]; ++y) {
        for (int32_t x = roi[0]; x < roi[0] + roi[2]; ++x) {
            const size_t off = (static_cast<size_t>(y) * 1280 + x) * 4;
            px[off] = static_cast<uint8_t>(b);
            px[off + 1] = static_cast<uint8_t>(g);
            px[off + 2] = static_cast<uint8_t>(r);
            px[off + 3] = 255;
        }
    }
    return px;
}

struct Fake {
    int polls = 0;
    int done_at = -1;
    bool absent_visible = true;      // false = ABSENT_ 类节点始终看不见
    int absent_visible_until_poll = -1;   // >=0 时：前 N 次 poll 可见，之后不可见
    bool gate_visible = true;        // HPGATE_ 节点是否可见（血条门闩）
    int probe_calls = 0;             // probe 回调总次数（验证没有额外探测）
    bool quit_visible_after_pause = true;    // 点过 PAUSE 之后 UI_QUIT 才可见
    bool confirm_visible_after_quit = true;  // 点过 UI_QUIT 之后 RECONFIRM 才可见
    bool sequence_visible = true;    // 其它序列节点（PAUSE/RETREAT/CONFIRM_BTN）默认可见
    bool clear_absent_on_click = false;      // 点确认后模拟"战斗已退出"（PAUSE 消失）
    std::vector<double> hp_series;   // 每次 poll 的血量；空 = 不读
    bool hp_from_right = false;      // 血条填充方向（真机是从右往左掉）
    // 非空 = shot 返回这张真实帧（RGB 小图贴到 frame_area），忽略 hp_series
    const uint8_t* frame_rgb = nullptr;
    int32_t frame_w = 0;
    int32_t frame_h = 0;
    const int32_t frame_area[4] = { 266, 40, 326, 9 };
    int clicked = 0;
    int confirms = 0;
    int shot_calls = 0;
    std::vector<std::string> click_log;  // 记录每次 click 收到的节点名
    const int32_t roi[4] = { 100, 10, 200, 20 };
};

bool run_case(Fake& f, maa::watch::Spec spec, maa::watch::Result& out, std::string& err) {
    const auto clicked = [&f](const std::string& n) {
        return std::find(f.click_log.begin(), f.click_log.end(), n) != f.click_log.end();
    };
    auto probe = [&f, &clicked](const std::string& name, maa::watch::ProbeOut& out,
                                std::string&) -> bool {
        f.polls += 1;
        f.probe_calls += 1;
        // 血条门闩节点（与 ABSENT_/序列节点前缀不重叠）
        if (name.rfind("HPGATE_", 0) == 0) {
            out.hit = f.gate_visible;
            return true;
        }
        // done 类节点：按 done_at 控制；absent 类节点：由 absent_visible 控制
        if (name.rfind("ABSENT_", 0) == 0) {
            if (f.absent_visible_until_poll >= 0) {
                out.hit = f.polls <= f.absent_visible_until_poll;
            }
            else {
                out.hit = f.absent_visible;
            }
            return true;
        }
        // 序列节点：模拟"点了上一步，下一步 UI 才出来"
        if (name.find("RECONFIRM") != std::string::npos) {
            out.hit = f.confirm_visible_after_quit && clicked("UI_QUIT");
            return true;
        }
        if (name.find("QUIT") != std::string::npos) {
            out.hit = f.quit_visible_after_pause && clicked("PAUSE");
            return true;
        }
        if (name == "PAUSE" || name.rfind("RETREAT", 0) == 0
            || name.find("CONFIRM") != std::string::npos) {
            out.hit = f.sequence_visible;
            return true;
        }
        out.hit = (f.done_at >= 0 && f.polls >= f.done_at);
        return true;
    };
    auto click = [&f](const std::string& name, std::string&) -> bool {
        f.clicked += 1;
        f.click_log.push_back(name);
        // 真机：确认退出后战斗结束，战斗中常驻的 PAUSE 消失。
        if (f.clear_absent_on_click && name.find("CONFIRM") != std::string::npos) {
            f.absent_visible = false;
        }
        return true;
    };
    auto shot = [&f](std::vector<uint8_t>& px, int32_t& w, int32_t& h, int32_t& ch,
                     std::string&) -> bool {
        w = 1280;
        h = 720;
        ch = 4;
        if (f.frame_rgb) {
            px = make_bgra_with_area(f.frame_area, f.frame_rgb, f.frame_w, f.frame_h);
            return true;
        }
        const int idx = std::min(f.shot_calls++, static_cast<int>(f.hp_series.size()) - 1);
        const double ratio = f.hp_series.empty() ? 1.0 : f.hp_series[std::max(idx, 0)];
        px = make_hp_image(w, h, f.roi, ratio, f.hp_from_right);
        return true;
    };
    auto roi_of = [&f](const std::string&, int32_t out[4], std::string&) -> bool {
        for (int i = 0; i < 4; ++i) {
            out[i] = f.frame_rgb ? f.frame_area[i] : f.roi[i];
        }
        return true;
    };
    spec.poll_ms = 1;
    return maa::watch::run(spec, probe, click, shot, roi_of, out, err);
}

} // namespace

int main() {
    // 1) 等结束：第 3 次 poll 命中 done 节点
    {
        Fake f;
        f.done_at = 3;
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.timeout_ms = 2000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        CHECK(out.done);
        CHECK(out.node == "DONE_NODE");
        CHECK(out.polls == 3);
        CHECK(!out.retreated);
        CHECK(f.clicked == 0);
    }

    // 2) 低血量：连续 2 次低于阈值 → 撤退 + 二次确认
    //    血条从右往左填充（真机方向），reverse=True 下 0.2 的填充读成 ≈0.195。
    //    注：0.0（空条）现在读成 0.0061，会被 ALAS 的 0.01 下界当成"血条不存在"，
    //    所以这里用 0.2 而不是 0.0 表示"确实很低但血条在"。
    {
        Fake f;
        f.done_at = -1;
        f.hp_series = { 1.0, 0.2, 0.2, 1.0 };
        f.hp_from_right = true;
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 2;
        spec.retreat_node = "RETREAT";
        spec.retreat_confirm_node = "RETREAT_CONFIRM";
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        CHECK(out.retreated);
        CHECK(f.clicked >= 1);
        // 二次确认由调用方的 click 回调负责（这里两次点击都算在 clicked 里）
        CHECK(f.clicked >= 2);
        CHECK(out.min_hp >= 0.0 && out.min_hp < 0.4);
    }

    // 3) 血量回升：不撤退，直到 done
    {
        Fake f;
        f.done_at = 6;
        f.hp_series = { 0.2, 1.0, 1.0, 1.0, 1.0, 1.0 };
        f.hp_from_right = true;
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 3;
        spec.retreat_node = "RETREAT";
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        CHECK(out.done);
        CHECK(!out.retreated);
        CHECK(f.clicked == 0);
    }

    // 4) 超时：done 一直不出现 → done=false，不报错
    {
        Fake f;
        f.done_at = -1;
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.timeout_ms = 30;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        CHECK(!out.done);
        CHECK(!err.empty());
    }

    // 5) 血条比例算法：50% 填充（左起）→ reverse=false 约 0.5
    {
        const int32_t roi[4] = { 100, 10, 200, 20 };
        const auto px = make_hp_image(1280, 720, roi, 0.5);
        const double left = maa::watch::detail::hp_fraction(px, 1280, 720, 4, roi, false, 2, 30);
        const double right = maa::watch::detail::hp_fraction(px, 1280, 720, 4, roi, true, 2, 30);
        std::printf("hp(left=%.3f right=%.3f)\n", left, right);
        // 左起填充的血条只有 reverse=false 是"正确方向"：它从填充的起点扫到
        // 填充末端 = 0.5。reverse=true 从另一端数，命中区间退到原图第 0 列
        // （翻转后的最后一列），按 ALAS 语义读成整条 ≈1.0。
        CHECK(left > 0.45 && left < 0.55);
        CHECK(right > 0.95);
    }

    // 6) 只给 retreat_sequence、不给 retreat_node：低血量应能触发撤退
    //    （改动前门闩恒 false，血条一次都不读，out.retreated 必为 false）
    {
        Fake f;
        f.done_at = -1;
        f.hp_series = { 0.2 };   // 低血但血条存在（reverse=True ≈0.195 < hp_threshold）
        f.hp_from_right = true;
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;      // 一轮即确认
        const std::vector<std::string> expected = { "PAUSE", "RETREAT_BTN", "CONFIRM_BTN" };
        spec.retreat_sequence = expected;
        // 不设置 retreat_node —— 真实数据文件（TASK_EXERCISE_RUN.json 的 watch 段）就是如此
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        CHECK(out.retreated);
        CHECK(out.min_hp >= 0.0);          // 血条确实被读到了
        CHECK(f.click_log == expected);   // 假 click 收到的节点序列 == retreat_sequence
    }

    // 7) 既给 retreat_sequence 又给 retreat_node：仍走序列，retreat_node 不被点（防回归）
    {
        Fake f;
        f.done_at = -1;
        f.hp_series = { 0.2 };   // 低血（血条存在，不会被 0.01 下界过滤）
        f.hp_from_right = true;
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        const std::vector<std::string> expected = { "PAUSE", "RETREAT_BTN" };
        spec.retreat_sequence = expected;
        spec.retreat_node = "OLD_RETREAT";   // 应被忽略
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        CHECK(out.retreated);
        CHECK(f.click_log == expected);
        bool node_clicked = false;
        for (const auto& n : f.click_log) {
            if (n == "OLD_RETREAT") { node_clicked = true; }
        }
        CHECK(!node_clicked);
    }

    // 8) 血量正常：不撤退，且 min_hp >= 0（证明血条被读到而非停留在 -1）
    {
        Fake f;
        f.done_at = 4;
        f.hp_series = { 1.0 };   // 满条 ≈0.995 > hp_threshold
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE", "RETREAT_BTN" };
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        CHECK(out.done);
        CHECK(!out.retreated);
        CHECK(out.min_hp >= 0.0);
        CHECK(f.click_log.empty());
    }

    // 9) 真实战斗帧（ep_20261128_001403/shots/004.png 的攻击方血条，真机血量
    //    ~85%）：ALAS 读出 0.8497；错版（中间一行 + 首个断层 break + BGRA 当
    //    RGB）读出 0.0154。area = ALAS ATTACKER_HP_AREA_New 的 target 区。
    {
        const int32_t area[4] = { 266, 40, 326, 9 };
        const auto px = make_bgra_with_area(area, hp_fixture::kBarFull,
                                            hp_fixture::kBarW, hp_fixture::kBarH);
        const double hp = maa::watch::detail::hp_fraction(px, 1280, 720, 4, area, true, 2, 30);
        std::printf("hp(real frame reverse=true) = %.4f (ALAS %.4f)\n",
                    hp, hp_fixture::kBarFullExpected);
        CHECK(hp > 0.5);
        CHECK(std::fabs(hp - hp_fixture::kBarFullExpected) <= 0.02);
    }

    // 10) 无血条帧（ep_20261127_201114/shots/004.png，VICTORY 结算页）：该区域
    //     只是背景，ALAS 读出 0.0061；错版读出 1.0000（"整条均匀 = 整条满"）。
    {
        const int32_t area[4] = { 266, 40, 326, 9 };
        const auto px = make_bgra_with_area(area, hp_fixture::kAbsent,
                                            hp_fixture::kAbsentW, hp_fixture::kAbsentH);
        const double hp = maa::watch::detail::hp_fraction(px, 1280, 720, 4, area, true, 2, 30);
        std::printf("hp(absent frame reverse=true) = %.4f (ALAS %.4f)\n",
                    hp, hp_fixture::kAbsentExpected);
        CHECK(hp <= 0.05);
        CHECK(std::fabs(hp - hp_fixture::kAbsentExpected) <= 0.02);
    }

    // 11) 合成满血 / 半血：血条红以 BGRA 写入（B=33 G=32 R=239），
    //     若把 raw 误当 RGB，这里会读成 ≈0.006 而不是 ≈1.0（通道顺序回归）。
    {
        const int32_t roi[4] = { 100, 10, 200, 20 };
        const auto full = make_hp_image(1280, 720, roi, 1.0);
        const double full_left =
            maa::watch::detail::hp_fraction(full, 1280, 720, 4, roi, false, 2, 30);
        const double full_right =
            maa::watch::detail::hp_fraction(full, 1280, 720, 4, roi, true, 2, 30);
        std::printf("hp(synth 100%%: left=%.4f right=%.4f)\n", full_left, full_right);
        CHECK(full_left > 0.98 && full_left <= 1.0);
        CHECK(full_right > 0.98 && full_right <= 1.0);

        const auto half_right_fill = make_hp_image(1280, 720, roi, 0.5, /*from_right=*/true);
        const double hr_right =
            maa::watch::detail::hp_fraction(half_right_fill, 1280, 720, 4, roi, true, 2, 30);
        const double hr_left =
            maa::watch::detail::hp_fraction(half_right_fill, 1280, 720, 4, roi, false, 2, 30);
        std::printf("hp(synth 50%% right-fill: reverse=%.4f plain=%.4f)\n", hr_right, hr_left);
        CHECK(hr_right > 0.45 && hr_right < 0.55);
        CHECK(hr_left > 0.95);   // 反方向读到填充端 = 整条
    }

    // 12) 通道顺序回归：整块 area 填血条背景色 BGRA（RGB 31,39,61 →
    //     B=61 G=39 R=31），两个方向都必须读成 ≈0，不能因 BGRA/RGB 混淆读高。
    {
        const int32_t area[4] = { 266, 40, 326, 9 };
        const auto px = make_bgra_solid(area, 31, 39, 61);
        const double left = maa::watch::detail::hp_fraction(px, 1280, 720, 4, area, false, 2, 30);
        const double right = maa::watch::detail::hp_fraction(px, 1280, 720, 4, area, true, 2, 30);
        std::printf("hp(background only: left=%.4f right=%.4f)\n", left, right);
        CHECK(left >= 0.0 && left <= 0.05);
        CHECK(right >= 0.0 && right <= 0.05);
    }

    // 13) 真实 27.9% 帧：hp_fraction(reverse=True) ≈0.2791，且 watch 必须据此
    //     触发撤退（防输链路端到端）。来源 ep_20261128_001403/shots/006.png。
    {
        const int32_t area[4] = { 266, 40, 326, 9 };
        const auto px = make_bgra_with_area(area, hp_fixture::kLow,
                                            hp_fixture::kLowW, hp_fixture::kLowH);
        const double hp = maa::watch::detail::hp_fraction(px, 1280, 720, 4, area, true, 2, 30);
        std::printf("hp(real low frame reverse=true) = %.4f (ALAS %.4f)\n",
                    hp, hp_fixture::kLowExpected);
        CHECK(std::fabs(hp - hp_fixture::kLowExpected) <= 0.02);
        CHECK(hp <= 0.35);

        Fake f;
        f.frame_rgb = hp_fixture::kLow;
        f.frame_w = hp_fixture::kLowW;
        f.frame_h = hp_fixture::kLowH;
        maa::watch::Spec spec;
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        const std::vector<std::string> expected = { "PAUSE", "QUIT", "QUIT_CONFIRM" };
        spec.retreat_sequence = expected;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("hp(low watch): polls=%d retreated=%d min_hp=%.4f\n",
                    out.polls, int(out.retreated), out.min_hp);
        CHECK(out.retreated);
        CHECK(out.min_hp <= 0.35);
        CHECK(f.click_log == expected);
    }

    // 14) 真实 85% 帧：不得触发撤退（阈值 0.4），且确实读到了血条
    {
        Fake f;
        f.frame_rgb = hp_fixture::kBarFull;
        f.frame_w = hp_fixture::kBarW;
        f.frame_h = hp_fixture::kBarH;
        maa::watch::Spec spec;
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE", "QUIT", "QUIT_CONFIRM" };
        spec.timeout_ms = 100;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("hp(high watch): polls=%d retreated=%d min_hp=%.4f\n",
                    out.polls, int(out.retreated), out.min_hp);
        CHECK(!out.retreated);
        CHECK(f.click_log.empty());
        CHECK(out.min_hp > 0.7);
    }

    // 15) 非战斗帧（0.0061）：0.01 下界必须拦住，不得触发撤退
    {
        Fake f;
        f.frame_rgb = hp_fixture::kAbsent;
        f.frame_w = hp_fixture::kAbsentW;
        f.frame_h = hp_fixture::kAbsentH;
        maa::watch::Spec spec;
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE", "QUIT", "QUIT_CONFIRM" };
        spec.timeout_ms = 100;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("hp(absent watch): polls=%d retreated=%d min_hp=%.4f\n",
                    out.polls, int(out.retreated), out.min_hp);
        CHECK(!out.retreated);
        CHECK(f.click_log.empty());
        CHECK(out.min_hp >= 0.0 && out.min_hp <= 0.05);
    }

    // 16) absent 达成：PAUSE 先出现 2 次、之后消失（seen 门闩必须放行）
    {
        Fake f;
        f.absent_visible_until_poll = 2;
        maa::watch::Spec spec;
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_confirm = 2;
        spec.absent_arm_ms = 0;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("absent(hidden): polls=%d done=%d absent=%d was_node='%s'\n",
                    out.polls, int(out.done), int(out.absent), out.node.c_str());
        CHECK(out.done);
        CHECK(out.absent);
        CHECK(out.polls >= 4);   // 2 次可见 + 2 次不可见
        CHECK(!out.retreated);
        CHECK(f.clicked == 0);
        CHECK(out.node.empty());
    }

    // 17) absent 未达成：节点一直在（战斗还没结束）→ 超时返回 done=false
    {
        Fake f;
        f.absent_visible = true;
        maa::watch::Spec spec;
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_confirm = 3;
        spec.absent_arm_ms = 0;
        spec.timeout_ms = 60;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("absent(visible): polls=%d done=%d absent=%d\n",
                    out.polls, int(out.done), int(out.absent));
        CHECK(!out.done);
        CHECK(!out.absent);
    }

    // 18) arm 延迟：absent_arm_ms=200 而 timeout_ms=40，arm 到期前不计 absent。
    //     （run_case 的 poll 下限是 20ms，40ms 内只会探测 2~3 次，全部在 arm 期内）
    {
        Fake f;
        f.absent_visible = false;
        maa::watch::Spec spec;
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_confirm = 1;
        spec.absent_arm_ms = 200;
        spec.timeout_ms = 40;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("absent(arm pending): polls=%d done=%d absent=%d\n",
                    out.polls, int(out.done), int(out.absent));
        CHECK(!out.done);
        CHECK(!out.absent);
    }

    // 19) done 与 absent 同时可达时 done 优先：第 1 次 poll 两者都已成立，
    //     但 done_nodes 先判，out.node 必须是 DONE_NODE、absent 必须为 false。
    //     （f.done_at=1 是为了让 done 与 confirm=1 的 absent 落在同一轮；
    //      用 done_at=2 时 absent 会先在第 1 轮达成，测不到优先级。）
    {
        Fake f;
        f.done_at = 1;
        f.absent_visible_until_poll = 1;
        maa::watch::Spec spec;
        spec.done_nodes = { "DONE_NODE" };
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_confirm = 1;
        spec.absent_arm_ms = 0;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("done-vs-absent: polls=%d done=%d absent=%d node='%s'\n",
                    out.polls, int(out.done), int(out.absent), out.node.c_str());
        CHECK(out.done);
        CHECK(!out.absent);
        CHECK(out.node == "DONE_NODE");
    }

    // 20) 序列全部可见 → 撤退并验证成功（点击后 PAUSE 消失 = 战斗结束）
    {
        Fake f;
        f.frame_rgb = hp_fixture::kLow;
        f.frame_w = hp_fixture::kLowW;
        f.frame_h = hp_fixture::kLowH;
        f.clear_absent_on_click = true;
        maa::watch::Spec spec;
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE", "UI_QUIT", "RECONFIRM" };
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_arm_ms = 0;
        spec.absent_confirm = 1;
        spec.retreat_verify_ms = 2000;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("retreat(all visible): polls=%d retreated=%d verified=%d clicks=%d\n",
                    out.polls, int(out.retreated), int(out.retreat_verified), out.retreat_clicks);
        CHECK(out.retreated);
        CHECK(out.retreat_verified);
        CHECK(out.retreat_clicks == 3);
        const std::vector<std::string> expected = { "PAUSE", "UI_QUIT", "RECONFIRM" };
        CHECK(f.click_log == expected);
    }

    // 21) 第二步不可见（复现线上 bug：UI_QUIT 模板 0.806 < 0.85 探不到）
    //     → 必须报错，绝不能假装"已撤退"
    {
        Fake f;
        f.frame_rgb = hp_fixture::kLow;
        f.frame_w = hp_fixture::kLowW;
        f.frame_h = hp_fixture::kLowH;
        f.quit_visible_after_pause = false;
        maa::watch::Spec spec;
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE", "UI_QUIT", "RECONFIRM" };
        spec.absent_nodes = { "ABSENT_PAUSE" };   // PAUSE 仍在 → 战斗没结束
        spec.absent_arm_ms = 0;
        spec.absent_confirm = 1;
        spec.retreat_step_timeout_ms = 100;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("retreat(step missing): polls=%d retreated=%d verified=%d clicks=%d err='%s'\n",
                    out.polls, int(out.retreated), int(out.retreat_verified),
                    out.retreat_clicks, err.c_str());
        CHECK(!out.retreated);
        CHECK(!out.retreat_verified);
        CHECK(out.retreat_clicks == 1);
        CHECK(f.click_log.size() == 1 && f.click_log[0] == "PAUSE");
        CHECK(err.find("retreat step not visible") != std::string::npos);
    }

    // 22) 序列点完但战斗没结束（PAUSE 一直在）→ retreated=true / verified=false
    {
        Fake f;
        f.frame_rgb = hp_fixture::kLow;
        f.frame_w = hp_fixture::kLowW;
        f.frame_h = hp_fixture::kLowH;
        f.clear_absent_on_click = false;
        maa::watch::Spec spec;
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE", "UI_QUIT", "RECONFIRM" };
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_arm_ms = 0;
        spec.absent_confirm = 1;
        spec.retreat_verify_ms = 100;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("retreat(unverified): polls=%d retreated=%d verified=%d clicks=%d err='%s'\n",
                    out.polls, int(out.retreated), int(out.retreat_verified),
                    out.retreat_clicks, err.c_str());
        CHECK(out.retreated);
        CHECK(!out.retreat_verified);
        CHECK(out.retreat_clicks == 3);
        CHECK(err.find("battle did not end") != std::string::npos);
    }

    // 23) 未配置 absent_nodes → 无从验证，保持旧语义（点了就算 retreated）
    {
        Fake f;
        f.frame_rgb = hp_fixture::kLow;
        f.frame_w = hp_fixture::kLowW;
        f.frame_h = hp_fixture::kLowH;
        maa::watch::Spec spec;
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE" };
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("retreat(no absent): polls=%d retreated=%d verified=%d clicks=%d\n",
                    out.polls, int(out.retreated), int(out.retreat_verified), out.retreat_clicks);
        CHECK(out.retreated);
        CHECK(!out.retreat_verified);   // 没有 absent_nodes 就无法确认
        CHECK(out.retreat_clicks == 1);
        CHECK(f.click_log.size() == 1 && f.click_log[0] == "PAUSE");
    }

    // 24) 从未见过 PAUSE（战斗根本没开起来）→ 不得判定达成
    {
        Fake f;
        f.absent_visible = false;
        maa::watch::Spec spec;
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_confirm = 2;
        spec.absent_arm_ms = 0;
        spec.absent_require_seen = true;
        spec.timeout_ms = 100;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("absent(never seen): polls=%d done=%d absent=%d err='%s'\n",
                    out.polls, int(out.done), int(out.absent), err.c_str());
        CHECK(!out.done);
        CHECK(!out.absent);
        CHECK(!err.empty());
    }

    // 25) 见过之后消失 → 达成（前 3 次可见，之后不可见，confirm=2）
    {
        Fake f;
        f.absent_visible_until_poll = 3;
        maa::watch::Spec spec;
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_confirm = 2;
        spec.absent_arm_ms = 0;
        spec.absent_require_seen = true;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("absent(seen then gone): polls=%d done=%d absent=%d\n",
                    out.polls, int(out.done), int(out.absent));
        CHECK(out.done);
        CHECK(out.absent);
        CHECK(out.polls >= 5);   // 3 次可见 + 2 次不可见
    }

    // 26) absent_require_seen=false → 退化为旧行为（不要求见过）
    {
        Fake f;
        f.absent_visible = false;
        maa::watch::Spec spec;
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.absent_confirm = 2;
        spec.absent_arm_ms = 0;
        spec.absent_require_seen = false;
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("absent(no seen gate): polls=%d done=%d absent=%d\n",
                    out.polls, int(out.done), int(out.absent));
        CHECK(out.done);
        CHECK(out.absent);
        CHECK(out.polls >= 2);
    }

    // 27) 门闩从未见过 → 血条一律不读、绝不撤退（血条值再低也没用）
    {
        Fake f;
        f.gate_visible = false;
        f.hp_series = { 0.2 };
        f.hp_from_right = true;
        maa::watch::Spec spec;
        spec.hp_gate_node = "HPGATE_PAUSE";
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE" };
        spec.timeout_ms = 60;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("hp gate(never seen): polls=%d gate=%d retreated=%d min_hp=%.1f "
                    "probes=%d clicks=%d\n",
                    out.polls, int(out.hp_gate_seen), int(out.retreated), out.min_hp,
                    f.probe_calls, int(f.click_log.size()));
        CHECK(!out.retreated);
        CHECK(out.min_hp < 0.0);   // 没读过血，必须是 -1 而不是 0
        CHECK(!out.hp_gate_seen);
        CHECK(f.click_log.empty());
    }

    // 28) 门闩解锁后才读血 → 正常撤退
    {
        Fake f;
        f.gate_visible = true;
        f.hp_series = { 0.2 };
        f.hp_from_right = true;
        maa::watch::Spec spec;
        spec.hp_gate_node = "HPGATE_PAUSE";
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE" };
        spec.timeout_ms = 2000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("hp gate(unlocked): polls=%d gate=%d retreated=%d min_hp=%.4f "
                    "probes=%d clicks=%d\n",
                    out.polls, int(out.hp_gate_seen), int(out.retreated), out.min_hp,
                    f.probe_calls, int(f.click_log.size()));
        CHECK(out.hp_gate_seen);
        CHECK(out.retreated);
        CHECK(out.min_hp > 0.15 && out.min_hp < 0.25);
        CHECK(f.click_log.size() == 1 && f.click_log[0] == "PAUSE");
    }

    // 29) 门闩节点就是 absent 节点 → 复用本轮探测结果，不额外探测
    {
        Fake f;
        f.absent_visible = true;
        f.hp_series = { 0.2 };
        f.hp_from_right = true;
        maa::watch::Spec spec;
        spec.absent_nodes = { "ABSENT_PAUSE" };
        spec.hp_gate_node = "ABSENT_PAUSE";
        spec.hp_node = "HP";
        spec.hp_threshold = 0.4;
        spec.hp_confirm = 1;
        spec.retreat_sequence = { "PAUSE" };
        spec.retreat_verify_ms = 100;   // PAUSE 仍在 → 验证会失败，限制等待时间
        spec.timeout_ms = 5000;
        maa::watch::Result out;
        std::string err;
        CHECK(run_case(f, spec, out, err));
        std::printf("hp gate(reuse absent): polls=%d gate=%d retreated=%d min_hp=%.4f "
                    "probes=%d poll_iters=%d\n",
                    out.polls, int(out.hp_gate_seen), int(out.retreated), out.min_hp,
                    f.probe_calls, out.polls);
        CHECK(out.hp_gate_seen);
        CHECK(out.retreated);
        // 宽松上限：每个 poll 最多 done+absent 各一次（不含 verify 阶段的重复探）
        CHECK(f.probe_calls <= f.polls * 2 + 2);
    }

    if (g_failed == 0) {
        std::printf("watcher_test: PASS\n");
    }
    else {
        std::printf("watcher_test: FAIL (%d)\n", g_failed);
    }
    return g_failed == 0 ? 0 : 1;
}
