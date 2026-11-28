/**
 * @file task_validation.hpp
 * @brief Pure, device-free validation of a task proposal and its nav-graph route.
 *
 * Only depends on json.hpp and the standard library: no Session, no MaaFramework,
 * no filesystem access. `maa_task` with `dry_run:true` does the disk I/O and then
 * calls the helpers here; `tests/task_dry_run_test.cpp` calls the *same* helpers
 * with in-memory fixtures. Keeping the validation logic here (and not inline in
 * progressive.cpp) is what makes the check reproducible in CI with the emulator
 * offline.
 *
 * Semantics (aligned with maa-alas/task_lint.py, plus a nav-graph route check):
 *   - a step.node must exist in {resource-bundle pipeline nodes} U {local nodes};
 *   - step.expect must be a known page name (pages.json, incl. alias targets);
 *   - step.expect_node / step.expect_any must be known node or page names;
 *   - reachability is a *single click* from the previous page (a task step never
 *     calls maa_goto): an edge with button == node must start at the previous
 *     page and list the step's expect page among its `to` set;
 *   - step 1 starts at `entry`; step N>1 starts at step N-1's expect page.
 */
#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "maa_mcp/json.hpp"

namespace maa {
namespace task_validation {

/// One nav edge, already filtered to mechanisable edges and with `to` canonicalised.
struct NavEdge
{
    std::string from;
    std::string button;
    std::vector<std::string> to;
};

/// Everything the pure validator needs, gathered from source files by the caller.
/// None of these fields require a connected controller.
struct Context
{
    /// Pipeline (resource bundle) node names UNION local/nodes.json node names.
    std::set<std::string> nodes;
    /// pages.json page names, including alias_of targets.
    std::set<std::string> pages;
    /// Mechanisable nav edges (edges.json, status declared/mechanized).
    std::vector<NavEdge> edges;
    /// page -> representative page (pages.json alias_of).
    std::map<std::string, std::string> alias;
};

/// One row of the per-step report.
struct StepResult
{
    int index = 0;                          // 1-based, matches proposal steps[]
    std::string node;
    std::string expect;                     // "" when the step has no expect page
    bool reachable_from_previous = false;
};

/// Result returned by validate().
struct Result
{
    bool ok = true;                         // false only if validation fails
    std::string task;
    std::string entry;
    std::vector<StepResult> steps;
    std::vector<std::string> issues;
    bool route_ok = true;                   // entry reachable AND every step reachable
    bool entry_reachable = true;            // entry is a known page
};

inline std::string canonical(
    const std::map<std::string, std::string>& alias,
    const std::string& page)
{
    const auto it = alias.find(page);
    return it == alias.end() ? page : it->second;
}

inline std::string get_string(const mjson::Value& obj, const char* key)
{
    const mjson::Value* value = obj.find(key);
    return value && value->is_string() ? value->as_string() : std::string();
}

/// Accepts a string or an array of strings (expect_node / expect_any forms).
inline std::vector<std::string> string_list(const mjson::Value* value)
{
    std::vector<std::string> out;
    if (!value) {
        return out;
    }
    if (value->is_string()) {
        out.push_back(value->as_string());
        return out;
    }
    if (value->is_array()) {
        for (const mjson::Value& item : value->items()) {
            if (item.is_string()) {
                out.push_back(item.as_string());
            }
        }
    }
    return out;
}

/// Validate a parsed proposal and compute route feasibility. Pure: no I/O, no device.
inline Result validate(const mjson::Value& proposal, const Context& ctx)
{
    Result r;

    // ---- parse the proposal fields -------------------------------------------------
    // id / dir / entry / success_outcome / steps / exit are the fields a task
    // proposal carries. `dir` is a caller argument (not a proposal field), and
    // success_outcome/exit are read here so a dry-run sees the whole document.
    r.task = get_string(proposal, "id");
    r.entry = get_string(proposal, "entry");
    const std::string success_outcome = get_string(proposal, "success_outcome"); // parsed, not a gate
    (void)success_outcome;
    const mjson::Value* steps = proposal.find("steps");
    const mjson::Value* exit_steps = proposal.find("exit");

    // ---- entry ---------------------------------------------------------------------
    if (r.task.empty()) {
        r.issues.push_back("proposal.id is missing");
    }
    if (r.entry.empty()) {
        r.issues.push_back("proposal.entry is missing");
        r.entry_reachable = false;
    }
    else if (ctx.pages.find(r.entry) == ctx.pages.end()) {
        r.issues.push_back("entry is not a known page: " + r.entry);
        r.entry_reachable = false;
    }

    if (!steps || !steps->is_array() || steps->items().empty()) {
        r.issues.push_back("proposal.steps must be a non-empty array");
    }

    // ---- shared name validation for a step (main chain and exit chain) -------------
    auto validate_step_names = [&](const mjson::Value& step, const std::string& label) {
        const std::string node = get_string(step, "node");
        const std::string mode = get_string(step, "mode");
        const bool key_step = (mode == "key") && node.empty();
        if (node.empty() && !key_step) {
            r.issues.push_back(label + ": node is required");
        }
        else if (!node.empty() && ctx.nodes.find(node) == ctx.nodes.end()) {
            r.issues.push_back(label + ": unknown node '" + node
                               + "' (not in resource bundle metadata or local nodes)");
        }

        const std::string expect = get_string(step, "expect");
        if (!expect.empty() && ctx.pages.find(expect) == ctx.pages.end()) {
            r.issues.push_back(label + ": unknown expect page '" + expect + "'");
        }

        for (const char* key : { "expect_node", "expect_any" }) {
            for (const std::string& name : string_list(step.find(key))) {
                if (ctx.nodes.find(name) == ctx.nodes.end()
                    && ctx.pages.find(name) == ctx.pages.end()) {
                    r.issues.push_back(label + ": unknown " + key + " '" + name + "'");
                }
            }
        }
    };

    // exit steps are parsed and name-validated, but produce no reachability rows.
    if (exit_steps && exit_steps->is_array()) {
        for (size_t i = 0; i < exit_steps->items().size(); ++i) {
            validate_step_names(exit_steps->items()[i],
                                "exit[" + std::to_string(i + 1) + "]");
        }
    }

    // ---- per-step chain feasibility over the main steps ---------------------------
    // Reachability means "the nav graph does NOT contradict reaching this step from
    // the previous page". Like task_lint.py, a step whose route cannot be inferred
    // (no expect page, key-mode step, or button absent from edges.json) is treated
    // as not-contradicted instead of a hard failure, so dry-run does not reject
    // claim tasks that verify by expect_node/expect_any.
    std::string prev_page = r.entry;
    if (steps && steps->is_array()) {
        const auto& items = steps->items();
        for (size_t i = 0; i < items.size(); ++i) {
            const mjson::Value& step = items[i];
            const std::string label = "steps[" + std::to_string(i + 1) + "]";
            validate_step_names(step, label);

            StepResult row;
            row.index = static_cast<int>(i + 1);
            row.node = get_string(step, "node");
            row.expect = get_string(step, "expect");
            const std::string mode = get_string(step, "mode");
            const bool key_step = (mode == "key") && row.node.empty();

            std::vector<const NavEdge*> button_edges;
            for (const NavEdge& edge : ctx.edges) {
                if (edge.button == row.node) {
                    button_edges.push_back(&edge);
                }
            }

            const std::string prev_can = canonical(ctx.alias, prev_page);
            const std::string expect_can = canonical(ctx.alias, row.expect);

            bool reachable = r.entry_reachable;
            std::string detail;
            if (key_step) {
                // A keypress does not consume a nav edge and stays on prev_page.
                reachable = r.entry_reachable;
            }
            else if (row.expect.empty()) {
                // No declared landing page: the graph cannot verify the hop.
                reachable = r.entry_reachable;
            }
            else if (button_edges.empty()) {
                // Button is not in the (mechanisable) graph: cannot contradict.
                // Keep prev_page advancing so later steps still chain.
                reachable = r.entry_reachable;
                prev_page = row.expect;
            }
            else {
                bool from_ok = false;
                bool landing_ok = false;
                const bool page_ok = ctx.pages.find(row.expect) != ctx.pages.end();
                for (const NavEdge* edge : button_edges) {
                    if (canonical(ctx.alias, edge->from) != prev_can) {
                        continue;
                    }
                    from_ok = true;
                    for (const std::string& page : edge->to) {
                        if (canonical(ctx.alias, page) == expect_can) {
                            landing_ok = true;
                            break;
                        }
                    }
                    if (landing_ok) {
                        break;
                    }
                }
                reachable = r.entry_reachable && page_ok && from_ok && landing_ok;
                if (!reachable) {
                    if (!page_ok) {
                        detail = "expect page '" + row.expect + "' is not a known page";
                    }
                    else if (!from_ok) {
                        detail = "button '" + row.node + "' has no edge from '" + prev_page + "'";
                    }
                    else {
                        detail = "expect page '" + row.expect + "' is not a landing page of '"
                                 + row.node + "' from '" + prev_page + "'";
                    }
                }
                prev_page = row.expect;
            }

            row.reachable_from_previous = reachable;
            if (!reachable) {
                if (detail.empty()) {
                    detail = "entry is not reachable";
                }
                r.issues.push_back(label + ": not reachable from previous (" + detail + ")");
            }
            r.steps.push_back(std::move(row));
        }
    }

    // ---- summaries ----------------------------------------------------------------
    r.route_ok = r.entry_reachable && !r.steps.empty();
    for (const StepResult& step : r.steps) {
        if (!step.reachable_from_previous) {
            r.route_ok = false;
        }
    }
    r.ok = r.issues.empty();
    return r;
}

/// Convert to the exact JSON shape returned by `maa_task` with dry_run:true.
inline mjson::Value to_json(const Result& r)
{
    mjson::Value out = mjson::Value::object();
    out.set("ok", r.ok);
    out.set("dry_run", true);
    out.set("task", r.task);
    out.set("entry", r.entry);

    mjson::Value steps = mjson::Value::array();
    for (const StepResult& step : r.steps) {
        mjson::Value row = mjson::Value::object();
        row.set("index", step.index);
        row.set("node", step.node);
        row.set("expect", step.expect);
        row.set("reachable_from_previous", step.reachable_from_previous);
        steps.push_back(std::move(row));
    }
    out.set("steps", std::move(steps));

    mjson::Value issues = mjson::Value::array();
    for (const std::string& issue : r.issues) {
        issues.push_back(issue);
    }
    out.set("issues", std::move(issues));
    out.set("route_ok", r.route_ok);
    out.set("entry_reachable", r.entry_reachable);
    return out;
}

/// Source-level failure (missing/parse-error proposal, graph tables unavailable):
/// still returns the dry-run JSON shape with ok:false, never a device error.
inline mjson::Value error_json(const std::string& task, const std::string& issue)
{
    Result r;
    r.task = task;
    r.ok = false;
    r.route_ok = false;
    r.entry_reachable = false;
    r.issues.push_back(issue);
    return to_json(r);
}

} // namespace task_validation
} // namespace maa
