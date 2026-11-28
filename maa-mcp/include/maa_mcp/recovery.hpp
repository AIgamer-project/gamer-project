/**
 * @file recovery.hpp
 * @brief Bounded, device-independent recovery policy for PAGE_UNKNOWN / doze screens.
 *
 * Pure header (no framework / device dependencies) so the decision can be unit
 * tested deterministically without a connected controller. The recovery itself
 * is deliberately primitive-only: a BACK key and a fixed neutral tap, followed
 * by a re-classify. By DEFAULT it never resolves a button/node by name, never
 * opens mail, never runs a task/claim, and never purchases or sorties. An
 * OPTIONAL, config-gated path (`RecoveryPolicy::dismiss_nodes`) may close a
 * known-safe modal by clicking ONLY names from an explicit allow-list; that
 * list is empty (feature off) unless the operator fills it in. Recovery taps
 * are neutral wake taps, not navigation evidence, so they are never written to
 * a trace and never become a C1 edge.
 *
 * M30 adds a SECOND, independent decision (`step_guard_decision`) for the
 * config-gated step pre-guard in maa_task: it dismisses a known-safe modal on
 * a KNOWN page (where M27's PAGE_UNKNOWN recovery never fires). Same explicit
 * `dismiss_nodes` allow-list, but a separate per-step bound
 * (`max_dismiss_per_step`) and a pure Proceed / Dismiss / Exhausted decision.
 */
#pragma once

#include <set>
#include <string>
#include <vector>

namespace maa {

/// Hard limits of the PAGE_UNKNOWN recovery used by maa_goto.
/// These are constants, not tunable knobs, so the recovery stays bounded.
struct RecoveryPolicy
{
    int max_attempts = 3;       // shared across the whole maa_goto call
    int back_keycode = 4;       // Android KEYCODE_BACK
    int back_from_attempt = 2;  // press BACK only from the 2nd attempt of a call
    int tap_x = 640;            // neutral point on a 1280x720 doze/clock overlay
    int tap_y = 360;
    int settle_ms = 500;
    /// Optional, EXPLICITLY configured allow-list of modal-close node names
    /// (read from config `recovery.dismiss_nodes`). Empty by default: with an
    /// empty list the recovery is byte-for-byte the original primitive-only
    /// behaviour and never clicks a node by name. Names are never hardcoded in
    /// code — the only dismissable node is one the operator listed here.
    std::vector<std::string> dismiss_nodes;
    /// M30: per-step bound on the config-gated modal pre-guard (config
    /// `recovery.max_dismiss_per_step`). Default 3; bounds dismiss clicks per
    /// maa_task step so a persistent modal can never spin forever. Only read
    /// when the guard is active (dismiss_nodes non-empty).
    int max_dismiss_per_step = 3;
};

enum class RecoveryStep { Recovered, Retry, GiveUp };

/// Pure decision after one recovery classify: given the classified `page`
/// (empty == still unknown), the number of attempts used so far (global to the
/// goto call), and the hard bound, decide whether we recovered, should retry,
/// or must give up.
inline RecoveryStep recovery_step(const std::string& page, int attempts_used, int max_attempts)
{
    if (!page.empty()) {
        return RecoveryStep::Recovered;
    }
    if (attempts_used >= max_attempts) {
        return RecoveryStep::GiveUp;
    }
    return RecoveryStep::Retry;
}

/// What one bounded recovery ATTEMPT should do on a PAGE_UNKNOWN screen.
/// Device-free: `visible` is a (fake, in tests) probe result naming the nodes
/// currently matched, `attempts_used` / `max_attempts` are a fake clock.
enum class RecoveryDecision { Dismiss, Retry, GiveUp };

struct RecoveryChoice
{
    RecoveryDecision decision = RecoveryDecision::Retry;
    std::string node; // dismiss target; non-empty iff decision == Dismiss
};

/// Pure, name-allow-list decision used by Progressive::recover_unknown_page.
///
/// `dismiss_nodes` is the ordered, EXPLICITLY configured allow-list of modal
/// close nodes (config `recovery.dismiss_nodes`). It is passed in, never
/// hardcoded: the only node name that can ever be returned as a dismissal
/// target is one the operator listed. A `visible` entry that is NOT in this
/// list is ignored, so a stray confirm/purchase/claim node on screen can never
/// be clicked by recovery. Order is honoured: the first allow-listed node that
/// is visible wins.
///
///   attempts_used >= max_attempts                 -> GiveUp (budget exhausted)
///   first dismiss_nodes entry present in visible -> Dismiss (that exact name)
///   otherwise                                    -> Retry (BACK + neutral tap)
inline RecoveryChoice recovery_decision(
    const std::vector<std::string>& dismiss_nodes,
    const std::set<std::string>& visible,
    int attempts_used,
    int max_attempts)
{
    if (attempts_used >= max_attempts) {
        return { RecoveryDecision::GiveUp, {} };
    }
    for (const std::string& name : dismiss_nodes) {
        if (visible.find(name) != visible.end()) {
            return { RecoveryDecision::Dismiss, name };
        }
    }
    return { RecoveryDecision::Retry, {} };
}

/// M30: pure, device-free decision for the config-gated step PRE-GUARD that
/// runs before each maa_task step (and before any retry of that step). Unlike
/// recover_unknown_page (M27, used only when the page is UNKNOWN), this guard
/// handles a KNOWN page that is covered by a modal: PAGE_page_main_white still
/// classifies (score >= 0.94), so maa_goto never enters PAGE_UNKNOWN recovery.
///
/// `dismiss_nodes` is the ordered, EXPLICITLY configured allow-list of modal
/// close nodes (config `recovery.dismiss_nodes`). `visible` is a (fake, in
/// tests) probe result naming the allow-listed nodes currently matched.
/// `dismissed_so_far` counts dismiss clicks already done for THIS step,
/// `max_dismiss` is the per-step bound (config `recovery.max_dismiss_per_step`,
/// default 3). The ONLY name ever returned is one from `dismiss_nodes`: a
/// stray confirm/purchase/claim node on screen can never be chosen.
///
///   dismissed_so_far >= max_dismiss       -> Exhausted (budget spent, stop)
///   first dismiss_nodes entry in visible  -> Dismiss  (that exact name)
///   otherwise                             -> Proceed  (no allow-listed modal)
enum class StepGuardDecision { Proceed, Dismiss, Exhausted };

struct StepGuardChoice
{
    StepGuardDecision decision = StepGuardDecision::Proceed;
    std::string node; // dismiss target; non-empty iff decision == Dismiss
};

inline StepGuardChoice step_guard_decision(
    const std::vector<std::string>& dismiss_nodes,
    const std::set<std::string>& visible,
    int dismissed_so_far,
    int max_dismiss)
{
    if (dismissed_so_far >= max_dismiss) {
        return { StepGuardDecision::Exhausted, {} };
    }
    for (const std::string& name : dismiss_nodes) {
        if (visible.find(name) != visible.end()) {
            return { StepGuardDecision::Dismiss, name };
        }
    }
    return { StepGuardDecision::Proceed, {} };
}

/// True when (x, y) lies inside the half-open box [bx, bx+bw) x [by, by+bh).
/// Pure geometry, so the deny-list guard in recover_unknown_page can be unit
/// tested without a framework or controller.
inline bool tap_hits_box(int x, int y, int bx, int by, int bw, int bh)
{
    return bw > 0 && bh > 0 && x >= bx && x < bx + bw && y >= by && y < by + bh;
}

/// Result of one bounded recovery call.
struct RecoveryInfo
{
    bool rpc_error = false;   // framework/RPC failure; caller should abort goto
    bool recovered = false;   // a classified page was recovered
    std::string page;         // recovered page (non-empty iff recovered)
    int attempts = 0;         // attempts consumed by THIS call
    std::string shot;         // absolute failure screenshot path (set iff exhausted)
    std::string shot_error;   // why the failure shot is missing (if it is)
    std::string blocked_by;   // dangerous node overlapping the neutral tap (tap skipped)
};

} // namespace maa
