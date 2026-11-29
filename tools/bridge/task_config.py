# -*- coding: utf-8 -*-
"""从 ALAS 自己的参数定义生成"可自动配置"的 schema，并可把用户 JSON 应用回 ALAS 配置。

用法（ALAS toolkit python）：
    python task_config.py --task Daily            # 打印该任务的可配置项（JSON）
    python task_config.py --list                  # 列出所有任务组
    python task_config.py --apply user.json       # 把用户 JSON 合进配置并校验
    python task_config.py --task Daily --template bridge   # 用 bridge.json 作底稿输出完整配置

设计要点：
  - schema 不手写，全部从 module/config/argument/{args,argument,default}.yaml|json 派生
  - 用户只提供"改动的键"，我们负责补全默认值 + 类型校验 + 写回 ALAS 的 config/<name>.json
  - 这样"给别人白嫖配置"就是发一个几十行的 JSON，不用发整个仓库
"""
import argparse
import json
import os
import sys

ALAS = os.environ.get("ALAS_ROOT") or r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
sys.path.insert(0, ALAS)
os.chdir(ALAS)

ARGS_JSON = os.path.join(ALAS, "module", "config", "argument", "args.json")
# args.json 里这些键是调度器自己的，不属于任务参数
MONTH_META = {"Scheduler", "Storage"}


def load_args():
    with open(ARGS_JSON, encoding="utf-8") as fp:
        return json.load(fp)


def task_groups():
    return [k for k in load_args().keys()]


def task_schema(task):
    """返回 {group: {option: {type, default, options?}}}，去掉调度器/存储组。"""
    data = load_args()
    if task not in data:
        raise KeyError("no such task group: %s" % task)
    schema = {}
    for group, options in data[task].items():
        if group in MONTH_META:
            continue
        if not isinstance(options, dict):
            continue
        items = {}
        for name, spec in options.items():
            if not isinstance(spec, dict):
                continue
            entry = {"type": spec.get("type", "input"),
                     "default": spec.get("value")}
            if "option" in spec:
                entry["options"] = spec["option"]
            if "validate" in spec:
                entry["validate"] = spec["validate"]
            if spec.get("display") == "disabled":
                continue
            items[name] = entry
        schema[group] = items
    return schema


def flatten(schema):
    """{Group_Option: entry}，和 ALAS 配置的键名一致。"""
    flat = {}
    for group, items in schema.items():
        for name, entry in items.items():
            flat["%s_%s" % (group, name)] = entry
    return flat


def apply_config(config_name, user_json):
    """把用户 JSON（{Group_Option: value} 或 {group:{option:value}}）写进 config/<name>.json。"""
    from module.config.config import AzurLaneConfig

    cfg = AzurLaneConfig(config_name, task=None)
    flat = {}
    for k, v in (user_json or {}).items():
        if isinstance(v, dict):
            for sub, val in v.items():
                flat["%s_%s" % (k, sub)] = val
        else:
            flat[k] = v

    applied, rejected = {}, {}
    for key, value in flat.items():
        try:
            setattr(cfg, key, value)          # AzurLaneConfig.__setattr__ 内部会校验并落盘到内存
            back = getattr(cfg, key, None)
            if str(back) != str(value):
                rejected[key] = "回读不一致: %r != %r" % (back, value)
            else:
                applied[key] = value
        except Exception as exc:
            rejected[key] = "%s: %s" % (type(exc).__name__, exc)
    cfg.save()
    return {"config": config_name, "applied": applied, "rejected": rejected}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--task")
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--apply")
    ap.add_argument("--config", default="bridge")
    ap.add_argument("--flat", action="store_true", help="输出扁平键名（Group_Option）")
    args = ap.parse_args()

    if args.list:
        print("RESULT " + json.dumps({"tasks": task_groups()}, ensure_ascii=False))
        return 0

    if args.apply:
        with open(args.apply, encoding="utf-8-sig") as fp:   # 容忍记事本/PowerShell 写的 BOM
            user = json.load(fp)
        print("RESULT " + json.dumps(apply_config(args.config, user), ensure_ascii=False))
        return 0

    if not args.task:
        print("RESULT " + json.dumps({"error": "need --task or --list"}, ensure_ascii=False))
        return 1

    schema = task_schema(args.task)
    payload = flatten(schema) if args.flat else schema
    print("RESULT " + json.dumps({
        "task": args.task,
        "groups": len(schema),
        "options": sum(len(v) for v in schema.values()),
        "schema": payload,
    }, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
