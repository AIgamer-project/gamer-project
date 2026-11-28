#!/usr/bin/env python3
"""离线校验 progressive.cpp 的 watch roi_fn 区域解析顺序。

不连设备、不消耗演习次数：
  1. 读 tools/alas2maa/out/pipeline/*.json 的节点原始定义（顶层 target / roi）；
  2. 模拟 MaaFramework 的规范化结构：
       target -> action.param.target
       roi    -> recognition.param.roi
  3. 分别用「旧逻辑」与「新逻辑」解析，打印各自选中的 area；
  4. 断言 ALAS_EXERCISE_ATTACKER_HP_AREA_New：
       旧逻辑 = [236,10,386,69]（搜索框，宽 386）
       新逻辑 = [266,40,326,9]  （真血条 action.param.target，宽 326）
     并检查每个带 target 的节点，新逻辑不会退化成别的框。

用法：
    python maa-mcp/tests/roi_fn_check.py [pipeline_dir]
默认 pipeline_dir = <repo>/tools/alas2maa/out/pipeline
"""

import glob
import json
import os
import sys

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
DEFAULT_PIPELINE_DIR = os.path.join(REPO_ROOT, "tools", "alas2maa", "out", "pipeline")


def load_nodes(pipeline_dir):
    nodes = {}
    for path in sorted(glob.glob(os.path.join(pipeline_dir, "*.json"))):
        with open(path, "r", encoding="utf-8") as fh:
            data = json.load(fh)
        if not isinstance(data, dict):
            continue
        for name, definition in data.items():
            if isinstance(definition, dict):
                nodes[name] = definition
    return nodes


def normalize(defn):
    """模拟框架：顶层 target/roi 挪进 action.param / recognition.param。"""
    out = json.loads(json.dumps(defn))  # deep copy
    target = out.pop("target", None)
    roi = out.pop("roi", None)
    if target is not None:
        action = out.get("action")
        if not isinstance(action, dict):
            action = {"type": action if isinstance(action, str) else "Click"}
            out["action"] = action
        param = action.get("param")
        if not isinstance(param, dict):
            param = {}
            action["param"] = param
        param["target"] = target
    if roi is not None:
        recognition = out.get("recognition")
        if not isinstance(recognition, dict):
            recognition = {"type": recognition if isinstance(recognition, str) else "TemplateMatch"}
            out["recognition"] = recognition
        param = recognition.get("param")
        if not isinstance(param, dict):
            param = {}
            recognition["param"] = param
        param["roi"] = roi
    return out


def as_area(value):
    if not isinstance(value, list) or len(value) != 4:
        return None
    return [int(v) for v in value]


def old_parse(defn):
    """改动前的 roi_fn：顶层 target -> 顶层 roi -> recognition.param.roi。"""
    area = as_area(defn.get("target"))
    if area is not None:
        return area
    area = as_area(defn.get("roi"))
    if area is not None:
        return area
    reco = defn.get("recognition")
    if isinstance(reco, dict):
        param = reco.get("param")
        if isinstance(param, dict):
            return as_area(param.get("roi"))
    return None


def new_parse(defn):
    """改动后的 roi_fn（无 local 覆盖时）：action.param.target -> 顶层 target
    -> recognition.param.roi -> 顶层 roi；要求 w>0 且 h>0。"""

    def valid(area):
        return area is not None and area[2] > 0 and area[3] > 0

    action = defn.get("action")
    if isinstance(action, dict):
        param = action.get("param")
        if isinstance(param, dict):
            area = as_area(param.get("target"))
            if valid(area):
                return area
    area = as_area(defn.get("target"))
    if valid(area):
        return area
    reco = defn.get("recognition")
    if isinstance(reco, dict):
        param = reco.get("param")
        if isinstance(param, dict):
            area = as_area(param.get("roi"))
            if valid(area):
                return area
    area = as_area(defn.get("roi"))
    if valid(area):
        return area
    return None


def main():
    pipeline_dir = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_PIPELINE_DIR
    if not os.path.isdir(pipeline_dir):
        print("FAIL: pipeline dir not found: %s" % pipeline_dir)
        return 1

    raw_nodes = load_nodes(pipeline_dir)
    failures = 0

    print("pipeline dir: %s" % pipeline_dir)
    print("nodes: %d" % len(raw_nodes))
    print()
    print("== nodes with a top-level target ==")

    with_target = 0
    for name in sorted(raw_nodes):
        raw = raw_nodes[name]
        target = as_area(raw.get("target"))
        if target is None:
            continue
        with_target += 1
        normalized = normalize(raw)
        old_area = old_parse(normalized)
        new_area = new_parse(normalized)
        print("  %-52s old=%-22s new=%s" % (name, old_area, new_area))
        # 没有节点应该退化：带 target 的节点，新逻辑必须仍选中该 target。
        if new_area != target:
            print("    FAIL: new logic picked %s, expected target %s" % (new_area, target))
            failures += 1

    print()
    print("nodes with target: %d" % with_target)

    key = "ALAS_EXERCISE_ATTACKER_HP_AREA_New"
    if key not in raw_nodes:
        print("FAIL: node %s not found" % key)
        return 1
    normalized = normalize(raw_nodes[key])
    old_area = old_parse(normalized)
    new_area = new_parse(normalized)

    print()
    print("== %s ==" % key)
    print("  old logic: %s (width=%s)" % (old_area, old_area[2] if old_area else None))
    print("  new logic: %s (width=%s)" % (new_area, new_area[2] if new_area else None))

    expected_old = [236, 10, 386, 69]
    expected_new = [266, 40, 326, 9]
    if old_area != expected_old:
        print("  FAIL: old logic picked %s, expected %s" % (old_area, expected_old))
        failures += 1
    if new_area != expected_new:
        print("  FAIL: new logic picked %s, expected %s" % (new_area, expected_new))
        failures += 1
    if new_area and new_area[2] != 326:
        print("  FAIL: new width %d != 326" % new_area[2])
        failures += 1

    print()
    if failures == 0:
        print("roi_fn_check: PASS")
        return 0
    print("roi_fn_check: FAIL (%d)" % failures)
    return 1


if __name__ == "__main__":
    sys.exit(main())
