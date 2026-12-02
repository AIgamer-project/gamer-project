# -*- coding: utf-8 -*-
"""模块清单（manifest）v2：声明能力、运行时、任务、限制。

设计原则：
  - 宿主不认识"某个具体模块"，只认识清单声明的**能力**与**限制**；
  - 模块不认识宿主实现，只按清单声明的能力发 RPC；
  - 能力没声明 -> 宿主拒绝（fail-closed），不是靠自觉。
"""
import json
import os

API_VERSIONS = ("module-v1", "sidecar-v2", "sidecar-v1", "plugin-v1")   # 老清单继续可用

# 能力 -> 允许的 RPC op。宿主按这张表校验与放行。
CAPABILITY_OPS = {
    "screenshot": {"device.screenshot"},
    "click": {"device.click"},
    "swipe": {"device.swipe"},
    "key": {"device.key"},
    "app": {"device.app"},
    "text": {"device.text"},
    "long_press": {"device.long_press"},
}

# 永远允许（不需要能力声明）：日志、心跳
ALWAYS_OPS = {"log", "ping", "info"}

KNOWN_OPS = set().union(*CAPABILITY_OPS.values()) | ALWAYS_OPS


ALIASES = {"app_lifecycle": "app", "tap": "click"}


def normalize(manifest):
    """v1 清单（exec/capabilities 平铺）自动升到 v2 形状，老模块不用改。"""
    if "exec" in manifest and not manifest.get("runtime"):
        manifest["runtime"] = {"exec": manifest["exec"], "cwd": manifest.get("cwd", ".")}
    caps = [ALIASES.get(c, c) for c in manifest.get("capabilities") or []]
    if caps:
        manifest["capabilities"] = sorted(set(caps))
    return manifest


def load(path):
    with open(path, encoding="utf-8") as fp:
        manifest = json.load(fp)
    return normalize(manifest)


def validate(manifest):
    """返回 (ok, errors[])。错误全部是人话，便于 `--describe` 直接给人看。"""
    errors = []
    if manifest.get("api") not in API_VERSIONS:
        errors.append("api 必须是 %s 之一，实际 %r" % (API_VERSIONS, manifest.get("api")))
    if not manifest.get("name"):
        errors.append("缺 name")

    runtime = manifest.get("runtime") or {}
    if not runtime.get("exec"):
        errors.append("runtime.exec 缺失（例如 [\"python\", \"module.py\"]）")

    caps = manifest.get("capabilities") or []
    if not isinstance(caps, list) or not caps:
        errors.append("capabilities 必须是非空数组")
        caps = []
    for cap in caps:
        if cap not in CAPABILITY_OPS:
            errors.append("未知能力 %r（可用：%s）" % (cap, ", ".join(sorted(CAPABILITY_OPS))))

    tasks = manifest.get("tasks")
    if tasks is not None and not isinstance(tasks, list):
        errors.append("tasks 必须是数组（任务名或 {id, ...} 对象）")

    limits = manifest.get("limits") or {}
    for key, kind in (("max_actions", int), ("max_seconds", int), ("max_key_events", int)):
        if key in limits and not isinstance(limits[key], kind):
            errors.append("limits.%s 必须是整数" % key)

    device = manifest.get("device") or {}
    res = device.get("resolution")
    if res is not None and (not isinstance(res, list) or len(res) != 2):
        errors.append("device.resolution 必须是 [w, h]")
    return (not errors), errors


def ops_for(manifest):
    """按声明的能力推导出允许的 op 集合。"""
    allowed = set(ALWAYS_OPS)
    for cap in manifest.get("capabilities") or []:
        allowed |= CAPABILITY_OPS.get(cap, set())
    return allowed


def task_ids(manifest):
    out = []
    for t in manifest.get("tasks") or []:
        out.append(t.get("id") if isinstance(t, dict) else t)
    return [t for t in out if t]


def describe(manifest):
    return {
        "name": manifest.get("name"),
        "api": manifest.get("api"),
        "capabilities": manifest.get("capabilities") or [],
        "allowed_ops": sorted(ops_for(manifest)),
        "tasks": len(task_ids(manifest)),
        "task_ids": task_ids(manifest),
        "limits": manifest.get("limits") or {},
        "device": manifest.get("device") or {},
        "valid": validate(manifest)[0],
        "errors": validate(manifest)[1],
    }
