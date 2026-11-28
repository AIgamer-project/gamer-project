/**
 * @file step_guard_test.cpp
 * @brief Deterministic, device-free test of the M30 maa_task step pre-guard.
 *
 * Includes only maa_mcp/recovery.hpp (no framework / controller). A fake probe
 * (the set of allow-listed nodes visible each round) and a fake dismiss clock
 * replay the SAME pure helper (`step_guard_decision`) the runtime guard uses.
 * Covers the four required cases: empty allow-list -> zero probes; one hit ->
 * one dismiss then continue; continuous hits -> stop at the bound and return
 * failure; empty visible set -> same outcome as unconfigured. Also checks the
 * safety boundary (only explicitly allow-listed names can be dismissed) and
 * the default per-step bound.
 *
 * Build (from repo root):
 *   g++ -std=c++20 -I maa-mcp/include maa-mcp/tests/step_guard_test.cpp \
 *       -o maa-mcp/build/step_guard_test.exe
 *   maa-mcp/build/step_guard_test.exe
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

struct GuardVerdict
{
    int probes = 0;         // number of probe rounds performed
    int dismisses = 0;      // number of dismiss clicks
    bool exhausted = false; // hit the per-step bound without clearing the modal
    std::vector<std::string> dismissed_nodes; // names only, no screenshots
};

/// Device-free replay of the M30 step pre-guard loop using the SAME pure
/// helper the runtime uses. `screens[i]` is the fake probe result (visible
/// allow-listed nodes) for round i; a missing round means "nothing visible".
/// An EMPTY allow-list means the feature is OFF: the runtime (and this replay)
/// performs ZERO probes — the "completely identical to unconfigured" guarantee.
GuardVerdict replay_guard(
    const std::vector<std::string>& allow,
    const std::vector<std::set<std::string>>& screens,
    int max_dismiss)
{
    GuardVerdict v;
    if (allow.empty()) {
        return v; // feature off: no probe, no screenshot, no log, no dismiss
    }
    // Bound the loop defensively; step_guard_decision also stops it at the
    // budget via Exhausted. max_dismiss+1 rounds = N dismisses + 1 final
    // probe that discovers the budget is spent.
    for (int round = 0; round <= max_dismiss; ++round) {
        const std::set<std::string> visible =
            round < static_cast<int>(screens.size())
                ? screens[round] : std::set<std::string>{};
        ++v.probes;
        const maa::StepGuardChoice choice =
            maa::step_guard_decision(allow, visible, v.dismisses, max_dismiss);
        if (choice.decision == maa::StepGuardDecision::Proceed) {
            break; // no allow-listed modal -> step proceeds normally
        }
        if (choice.decision == maa::StepGuardDecision::Exhausted) {
            v.exhausted = true; // stop and return failure (original logic fails)
            break;
        }
        // Dismiss: click the exact name, re-classify, loop to re-probe.
        ++v.dismisses;
        v.dismissed_nodes.push_back(choice.node);
    }
    return v;
}

} // namespace

int main()
{
    using namespace maa;

    const std::vector<std::string> allow = { "OS_POPUP_CANCEL", "OS_POPUP_CLOSE" };

    // 0. Default bound is 3 and the feature is off unless configured.
    RecoveryPolicy p;
    check(p.max_dismiss_per_step == 3, "max_dismiss_per_step == 3 by default");
    check(p.dismiss_nodes.empty(), "dismiss_nodes empty by default (guard off)");

    // 1. Pure decision: config allow-list only, never a built-in name.
    StepGuardChoice c = step_guard_decision({}, {}, 0, 3);
    check(c.decision == StepGuardDecision::Proceed && c.node.empty(),
          "empty allow-list -> Proceed (no name-based click)");
    c = step_guard_decision(allow, { "OS_POPUP_CANCEL" }, 0, 3);
    check(c.decision == StepGuardDecision::Dismiss && c.node == "OS_POPUP_CANCEL",
          "visible allow-listed node -> Dismiss with that exact name");
    c = step_guard_decision(allow, { "OS_POPUP_CLOSE", "OS_POPUP_CANCEL" }, 0, 3);
    check(c.decision == StepGuardDecision::Dismiss && c.node == "OS_POPUP_CANCEL",
          "order honoured: first allow-listed node (CANCEL) wins");

    // Safety boundary: a visible confirm/purchase/claim node NOT in the list is
    // never dismissed. Only explicit config names count.
    c = step_guard_decision(allow, { "ALAS_HANDLER_POPUP_CONFIRM", "purchase_bundle", "claim_all" }, 0, 3);
    check(c.decision == StepGuardDecision::Proceed && c.node.empty(),
          "non-allow-listed confirm/purchase/claim nodes are never clicked");

    // Budget check: exhausted -> Exhausted, never another dismissal.
    c = step_guard_decision(allow, { "OS_POPUP_CANCEL" }, 3, 3);
    check(c.decision == StepGuardDecision::Exhausted && c.node.empty(),
          "dismissed_so_far >= max -> Exhausted even if a modal is visible");
    c = step_guard_decision(allow, { "OS_POPUP_CANCEL" }, 2, 3);
    check(c.decision == StepGuardDecision::Dismiss && c.node == "OS_POPUP_CANCEL",
          "last allowed dismiss (2 < 3) still dismisses");

    // 2. Empty allow-list -> ZERO probes (feature off), identical to before.
    GuardVerdict off = replay_guard({}, { { "OS_POPUP_CANCEL" }, { "OS_POPUP_CANCEL" } }, 3);
    check(off.probes == 0 && off.dismisses == 0 && !off.exhausted,
          "empty list -> no probe (0 times), no dismiss, no failure");

    // 3. One hit -> 1 dismiss then continue (Proceed on the re-probe).
    GuardVerdict one = replay_guard(allow, { { "OS_POPUP_CANCEL" }, {} }, 3);
    check(one.dismisses == 1 && !one.exhausted,
          "list hits 1 -> 1 dismiss then continue");
    check(one.dismissed_nodes.size() == 1 && one.dismissed_nodes[0] == "OS_POPUP_CANCEL",
          "dismissed name recorded (names only)");

    // 4. Continuous hits -> stop at the bound and return failure (Exhausted).
    GuardVerdict many = replay_guard(allow, {
        { "OS_POPUP_CANCEL" }, { "OS_POPUP_CANCEL" },
        { "OS_POPUP_CANCEL" }, { "OS_POPUP_CANCEL" },
    }, 3);
    check(many.dismisses == 3 && many.exhausted,
          "continuous hits -> stop at bound 3 and return failure");
    check(many.dismissed_nodes.size() == 3,
          "bounded to exactly max_dismiss dismisses");

    // 5. Empty visible set -> same outcome as unconfigured (no dismiss, no
    //    failure, step proceeds). Configured still probes once (feature on),
    //    but the STEP OUTCOME is identical to the off case.
    GuardVerdict cfg = replay_guard(allow, { {}, {}, {} }, 3);
    check(cfg.dismisses == 0 && !cfg.exhausted,
          "configured but empty visible set -> no dismiss, step proceeds");
    check(cfg.dismisses == off.dismisses && cfg.exhausted == off.exhausted,
          "empty visible set -> same step outcome as unconfigured");
    check(cfg.probes >= 1 && off.probes == 0,
          "configured probes (by design); unconfigured does zero probes");

    if (failures == 0) {
        std::puts("step_guard_test: PASS");
        return 0;
    }
    std::fprintf(stderr, "step_guard_test: %d check(s) failed\n", failures);
    return 1;
}
