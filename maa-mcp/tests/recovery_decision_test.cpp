/**
 * @file recovery_decision_test.cpp
 * @brief Deterministic, device-free test of the PAGE_UNKNOWN recovery decision.
 *
 * Includes only maa_mcp/recovery.hpp (no framework / controller), so it can be
 * built and run anywhere. It checks the per-attempt decision and a full replay
 * of an observed classify sequence, proving the recovery is bounded (<=3
 * attempts), stops on the first classified page, and gives up otherwise. It
 * also covers the OPTIONAL, config-gated modal dismissal decision
 * (dismiss / retry / giveup) with a fake probe (visible node set) and fake
 * clock (attempt counter), with no device involved.
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/recovery_decision_test.cpp \
 *       -o maa-mcp/build/recovery_decision_test.exe
 *   maa-mcp/build/recovery_decision_test.exe
 */
#include "maa_mcp/recovery.hpp"

#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace {

int failures = 0;

void check(bool cond, const char* what)
{
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", what);
        ++failures;
    }
}

struct Verdict
{
    bool recovered = false;
    int attempts = 0;
};

/// Replay a recorded sequence of post-tap classify results through the SAME
/// decision helper used by Progressive::recover_unknown_page. Pure/deterministic:
/// no device, no clock, no randomness.
Verdict replay(const std::vector<std::string>& observed, int max_attempts)
{
    for (int i = 0; i < static_cast<int>(observed.size()) && i < max_attempts; ++i) {
        const maa::RecoveryStep step = maa::recovery_step(observed[i], i + 1, max_attempts);
        if (step == maa::RecoveryStep::Recovered) {
            return { true, i + 1 };
        }
        if (step == maa::RecoveryStep::GiveUp) {
            return { false, i + 1 };
        }
    }
    return { false, static_cast<int>(observed.size()) < max_attempts
                        ? static_cast<int>(observed.size())
                        : max_attempts };
}

/// One fake screen during a dismissal-aware recovery: which allow-listed nodes
/// are visible BEFORE the action (fake probe), and what classify() reports
/// AFTER it (empty == still unknown).
struct Screen
{
    std::set<std::string> visible;
    std::string after;
};

struct DismissVerdict
{
    int attempts = 0;
    int dismisses = 0;
    bool recovered = false;
};

/// Device-free replay of the bounded recovery loop using the SAME two pure
/// helpers the runtime uses: recovery_decision picks the action (fake probe +
/// fake clock), recovery_step gives the post-classify verdict. No device, no
/// wall-clock, no randomness.
DismissVerdict replay_dismiss(
    const std::vector<std::string>& allow,
    const std::vector<Screen>& screens,
    int max_attempts)
{
    DismissVerdict v;
    for (int i = 0; i < max_attempts; ++i) {
        const std::set<std::string> visible = i < static_cast<int>(screens.size())
            ? screens[i].visible : std::set<std::string>{};
        const maa::RecoveryChoice choice =
            maa::recovery_decision(allow, visible, v.attempts, max_attempts);
        if (choice.decision == maa::RecoveryDecision::GiveUp) {
            break; // fake clock: shared budget exhausted
        }
        if (choice.decision == maa::RecoveryDecision::Dismiss) {
            ++v.dismisses;
        }
        ++v.attempts;
        const std::string page = i < static_cast<int>(screens.size())
            ? screens[i].after : std::string();
        const maa::RecoveryStep step = maa::recovery_step(page, v.attempts, max_attempts);
        if (step == maa::RecoveryStep::Recovered) {
            v.recovered = true;
            return v;
        }
        if (step == maa::RecoveryStep::GiveUp) {
            break;
        }
    }
    return v;
}

} // namespace

int main()
{
    using namespace maa;

    // 1. The policy is hard-bounded and primitive-only.
    RecoveryPolicy p;
    check(p.max_attempts == 3, "max_attempts == 3");
    check(p.back_keycode == 4, "back keycode == Android BACK (4)");
    check(p.back_from_attempt == 2, "BACK pressed only from the 2nd attempt");
    check(p.tap_x == 640 && p.tap_y == 360, "neutral tap is (640,360)");
    check(p.settle_ms == 500, "settle == 500 ms");

    // 2. Per-attempt decision.
    check(recovery_step("page_main_white", 1, 3) == RecoveryStep::Recovered,
          "classified page -> Recovered");
    check(recovery_step("", 1, 3) == RecoveryStep::Retry, "empty@1 -> Retry");
    check(recovery_step("", 2, 3) == RecoveryStep::Retry, "empty@2 -> Retry");
    check(recovery_step("", 3, 3) == RecoveryStep::GiveUp, "empty@3 -> GiveUp");
    check(recovery_step("", 2, 2) == RecoveryStep::GiveUp, "empty@2 of 2 -> GiveUp");
    check(recovery_step("page_shop", 3, 3) == RecoveryStep::Recovered,
          "a page on the last allowed attempt still recovers");

    // 3. Bounded replay of observed classify sequences.
    Verdict v;
    v = replay({ "", "", "" }, 3);
    check(!v.recovered && v.attempts == 3, "all-unknown -> give up after exactly 3");

    v = replay({ "", "", "", "", "" }, 3);
    check(!v.recovered && v.attempts == 3, "still bounded to 3 even with 5 observations");

    v = replay({ "page_main_white", "", "" }, 3);
    check(v.recovered && v.attempts == 1, "recover on 1st attempt");

    v = replay({ "", "page_main_white", "" }, 3);
    check(v.recovered && v.attempts == 2, "recover on 2nd attempt");

    v = replay({ "", "", "page_main_white" }, 3);
    check(v.recovered && v.attempts == 3, "recover on 3rd (last) attempt");

    v = replay({ "", "", "", "page_main_white" }, 3);
    check(!v.recovered && v.attempts == 3, "a 4th-attempt page is never reached (bounded)");

    // 4. Deny-list geometry: the fixed tap must only be skipped when it really
    // lands on a matched dangerous control. Half-open box: right/bottom edges
    // are outside, which keeps adjacent boxes from double-counting.
    check(tap_hits_box(640, 360, 600, 320, 80, 80), "tap at box centre -> blocked");
    check(tap_hits_box(640, 360, 640, 360, 1, 1), "tap on top-left corner -> blocked");
    check(!tap_hits_box(640, 360, 641, 360, 80, 80), "tap left of box -> allowed");
    check(!tap_hits_box(640, 360, 560, 360, 80, 80), "tap on right edge (half-open) -> allowed");
    check(!tap_hits_box(640, 360, 600, 280, 80, 80), "tap on bottom edge (half-open) -> allowed");
    check(!tap_hits_box(640, 360, 0, 0, 0, 0), "zero-size box never blocks");
    check(!tap_hits_box(640, 360, 0, 0, 1280, 0), "zero-height box never blocks");
    check(tap_hits_box(0, 0, 0, 0, 1280, 720), "full-screen box blocks");

    // 5. Optional, config-gated modal dismissal: pure decision with a fake
    //    probe (visible node set) and a fake clock (attempts_used / max).
    const std::vector<std::string> allow = { "OS_POPUP_CANCEL", "OS_POPUP_CLOSE" };

    // Default is OFF: an empty allow-list never dismisses anything, even when
    // dangerous or arbitrary nodes are visible. This is what guarantees the
    // feature does not change the original behaviour unless configured.
    check(p.dismiss_nodes.empty(), "dismiss_nodes empty by default (feature off)");
    RecoveryChoice c = recovery_decision({}, {}, 0, 3);
    check(c.decision == RecoveryDecision::Retry && c.node.empty(),
          "empty allow-list -> Retry (no name-based click)");
    c = recovery_decision({}, { "OS_POPUP_CANCEL", "claim_all" }, 0, 3);
    check(c.decision == RecoveryDecision::Retry && c.node.empty(),
          "empty allow-list -> Retry even when nodes are visible");

    // A visible allow-listed node is dismissed by that EXACT name, in config
    // order (first allow-listed hit wins).
    c = recovery_decision(allow, { "OS_POPUP_CANCEL" }, 0, 3);
    check(c.decision == RecoveryDecision::Dismiss && c.node == "OS_POPUP_CANCEL",
          "visible allow-listed node -> Dismiss with that exact name");
    c = recovery_decision(allow, { "OS_POPUP_CLOSE", "OS_POPUP_CANCEL" }, 0, 3);
    check(c.decision == RecoveryDecision::Dismiss && c.node == "OS_POPUP_CANCEL",
          "order honoured: first allow-listed node (CANCEL) wins");

    // Safety boundary: a visible node NOT in the allow-list is NEVER dismissed,
    // even a confirm/purchase/claim-style one. Only explicit config names count.
    c = recovery_decision(allow, { "ALAS_HANDLER_POPUP_CONFIRM", "purchase_bundle", "claim_all" }, 0, 3);
    check(c.decision == RecoveryDecision::Retry && c.node.empty(),
          "non-allow-listed confirm/purchase/claim nodes are never clicked");
    c = recovery_decision(allow, { "OS_POPUP_CANCEL", "ALAS_HANDLER_POPUP_CONFIRM" }, 0, 3);
    check(c.decision == RecoveryDecision::Dismiss && c.node == "OS_POPUP_CANCEL",
          "mixed visible set: only the allow-listed name is chosen");

    // Fake clock: budget exhausted -> GiveUp, never a dismissal.
    c = recovery_decision(allow, { "OS_POPUP_CANCEL" }, 3, 3);
    check(c.decision == RecoveryDecision::GiveUp && c.node.empty(),
          "attempts_used >= max -> GiveUp even if a modal is visible");
    c = recovery_decision(allow, {}, 4, 3);
    check(c.decision == RecoveryDecision::GiveUp, "over budget -> GiveUp");
    c = recovery_decision(allow, { "OS_POPUP_CANCEL" }, 2, 3);
    check(c.decision == RecoveryDecision::Dismiss && c.node == "OS_POPUP_CANCEL",
          "last allowed attempt (attempts_used < max) may still dismiss");

    // 6. Bounded replay with a fake probe/clock: dismissal stays within the
    //    shared budget and never changes the default-off outcome.
    DismissVerdict dv;
    dv = replay_dismiss({}, { Screen{ {}, "" }, Screen{ {}, "" }, Screen{ {}, "page_main_white" } }, 3);
    check(dv.recovered && dv.attempts == 3 && dv.dismisses == 0,
          "dismiss off: identical to plain bounded recovery, zero name clicks");

    dv = replay_dismiss(allow, { Screen{ { "OS_POPUP_CANCEL" }, "page_main_white" } }, 3);
    check(dv.recovered && dv.attempts == 1 && dv.dismisses == 1,
          "modal dismissed then page recovers on 1st attempt");

    dv = replay_dismiss(allow, { Screen{ { "ALAS_HANDLER_POPUP_CONFIRM" }, "page_main_white" } }, 3);
    check(dv.recovered && dv.attempts == 1 && dv.dismisses == 0,
          "non-allow-listed confirm node is ignored (recovers without dismiss)");

    dv = replay_dismiss(allow, {
        Screen{ { "OS_POPUP_CANCEL" }, "" },
        Screen{ { "OS_POPUP_CANCEL" }, "" },
        Screen{ { "OS_POPUP_CANCEL" }, "" },
    }, 3);
    check(!dv.recovered && dv.attempts == 3 && dv.dismisses == 3,
          "repeated modal stays bounded to 3 dismiss attempts then gives up");

    if (failures == 0) {
        std::puts("recovery_decision_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "recovery_decision_test: %d check(s) failed\n", failures);
    return 1;
}
