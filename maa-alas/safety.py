#!/usr/bin/env python3
"""M31：全局安全清单（『哪些不能动』）的唯一真相 + 加载器 + 编辑 CLI。

设计要点：
  - 硬编码的 FORBIDDEN_TOKENS / FORBIDDEN_PAGES / FORBIDDEN_TASKS 全部收敛到
    ``config/safety.json``。plan / task_lint / compile / usage 都从这里读，行为与
    重构前逐字节一致（初始条目等价于旧硬编码）。
  - fail-closed：文件缺失 / schema≠1 / JSON 解析失败 / 条目缺 value 一律抛
    SafetyError，绝不静默退化为「没有限制」。这是安全边界，方向必须偏向拦。
  - JSON 不支持 // 注释，所以用字段级注释（_README / _semantics / _how_to_change /
    每条的 why / source / since）表达「为什么禁」，便于日后人工改动。
  - 只依赖标准库；路径基于 ``Path(__file__).resolve().parent``，不依赖 cwd，
    从仓库根或 maa-alas/ 目录启动都可。

CLI：
  python maa-alas/safety.py list [--json]
  python maa-alas/safety.py disable --token X | --page X | --task X --why '...'
  python maa-alas/safety.py enable  --token X | --page X | --task X --why '...'
"""

import argparse
import datetime
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
DEFAULT_PATH = ROOT / "config" / "safety.json"

# 顶层键顺序固定：写盘时按此顺序输出（既有的额外键追加在末尾，不丢数据）。
TOP_KEYS = ("schema", "_README", "_semantics", "_how_to_change",
            "tokens", "pages", "tasks")
KINDS = ("tokens", "pages", "tasks")
FLAG_KIND = {"token": "tokens", "page": "pages", "task": "tasks"}


class SafetyError(Exception):
    """安全清单不可信（fail-closed，绝不当成「无限制」）。"""


def _read_data(path):
    """读盘 + 校验，返回原始 dict；任何不可信都抛 SafetyError（带文件路径）。"""
    p = Path(path)
    try:
        raw = p.read_text(encoding="utf-8")
    except OSError as exc:
        raise SafetyError("安全清单不可读: %s（%s）" % (p, exc))
    try:
        data = json.loads(raw)
    except (ValueError, TypeError) as exc:
        raise SafetyError("安全清单 JSON 解析失败: %s（%s）" % (p, exc))
    if not isinstance(data, dict):
        raise SafetyError("安全清单顶层必须是对象: %s" % p)
    if data.get("schema") != 1:
        raise SafetyError("安全清单 schema 必须为 1（实际 %r）: %s"
                          % (data.get("schema"), p))
    for kind in KINDS:
        items = data.get(kind)
        if not isinstance(items, list):
            raise SafetyError("安全清单 %s 必须是数组: %s" % (kind, p))
        for item in items:
            if not isinstance(item, dict) or not isinstance(item.get("value"), str) \
                    or not item["value"]:
                raise SafetyError("安全清单 %s 条目缺 value: %s -> %r"
                                  % (kind, p, item))
    return data


def _serialise(data):
    """确定性写盘文本：ensure_ascii=False / indent=2 / 固定顶层键顺序 / 末尾换行。"""
    ordered = {}
    for key in TOP_KEYS:
        if key in data:
            ordered[key] = data[key]
    for key, value in data.items():          # 既有额外键（如手工加的注释）保留在末尾
        if key not in ordered:
            ordered[key] = value
    return json.dumps(ordered, ensure_ascii=False, indent=2) + "\n"


def _write_data(path, data):
    p = Path(path)
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(_serialise(data), encoding="utf-8")


class Safety:
    """已校验的安全清单视图。

    tokens / pages / tasks：只含 disabled=true 的 value 集合（供既有判定直接复用）。
    reason_of / all_entries / hit / first_hit：带 why 的查询，供错误信息与 CLI 使用。
    """

    def __init__(self, data):
        self._data = data
        self._disabled = {kind: [item for item in data[kind]
                                 if item.get("disabled") is True]
                          for kind in KINDS}
        self.tokens = frozenset(item["value"] for item in self._disabled["tokens"])
        self.pages = frozenset(item["value"] for item in self._disabled["pages"])
        self.tasks = frozenset(item["value"] for item in self._disabled["tasks"])
        self._reasons = {(kind, item["value"]): item.get("why") or ""
                         for kind in KINDS for item in self._disabled[kind]}

    def reason_of(self, kind, value):
        """返回 disabled 条目 (kind, value) 的 why；不存在返回 None。"""
        return self._reasons.get((kind, value))

    def all_entries(self):
        """返回全部条目（含 disabled=false），每条附 'kind'，顺序按文件顺序。"""
        out = []
        for kind in KINDS:
            for item in self._data[kind]:
                entry = dict(item)
                entry["kind"] = kind
                out.append(entry)
        return out

    def hit(self, text, kinds=KINDS):
        """text 命中首个 disabled 条目则返回 (kind, value, why)，否则 None。

        tokens：大小写不敏感的子串（对齐旧 FORBIDDEN_TOKENS）；
        pages / tasks：大小写敏感的精确值（对齐旧 FORBIDDEN_PAGES / FORBIDDEN_TASKS）。
        kinds 的传入顺序即检查优先级，便于各调用点保持原来的报错口径。
        """
        if not isinstance(text, str) or not text:
            return None
        lowered = text.lower()
        for kind in kinds:
            for item in self._disabled[kind]:
                value = item["value"]
                matched = value.lower() in lowered if kind == "tokens" else text == value
                if matched:
                    return (kind, value, item.get("why") or "")
        return None

    def first_hit(self, texts, kinds=KINDS):
        """按 texts 顺序取首个命中，返回 (kind, value, why)，全不命中返回 None。"""
        for text in texts:
            found = self.hit(text, kinds=kinds)
            if found:
                return found
        return None


def load(path=None):
    """加载并校验安全清单；不可信即抛 SafetyError（fail-closed）。"""
    return Safety(_read_data(path if path is not None else DEFAULT_PATH))


def set_entry(path, kind, value, disabled, why):
    """写入 / 更新一条：已存在则更新 disabled + why（保留 source/since/_note 等字段），
    不存在则追加。同 value 绝不产生重复项。"""
    if kind not in KINDS:
        raise ValueError("未知的安全清单类别: %r" % (kind,))
    data = _read_data(path)
    items = data[kind]
    found = next((item for item in items if item.get("value") == value), None)
    if found is None:
        items.append({
            "value": value,
            "disabled": bool(disabled),
            "why": why,
            "source": "user",
            "since": datetime.date.today().isoformat(),
        })
    else:
        found["disabled"] = bool(disabled)
        found["why"] = why
    _write_data(path, data)
    return data


def cmd_list(args):
    safety = load(args.path)
    if args.json:
        print(json.dumps(safety.all_entries(), ensure_ascii=False, indent=2))
        return 0
    for entry in safety.all_entries():
        print("%-7s %-24s disabled=%-5s why=%s | source=%s since=%s"
              % (entry["kind"], entry["value"], str(entry.get("disabled")).lower(),
                 entry.get("why", ""), entry.get("source", ""), entry.get("since", "")))
    return 0


def cmd_set(args, disabled):
    kind = next(k for flag, k in FLAG_KIND.items() if getattr(args, flag) is not None)
    value = getattr(args, next(f for f in FLAG_KIND if getattr(args, f) is not None))
    set_entry(args.path, kind, value, disabled, args.why)
    print("%s %s %s -> disabled=%s（原因：%s）"
          % ("disable" if disabled else "enable", kind, value,
             str(disabled).lower(), args.why))
    return 0


def _add_path(parser):
    parser.add_argument("--path", default=str(DEFAULT_PATH),
                        help="安全清单路径（默认 maa-alas/config/safety.json）")


def main(argv=None):
    parser = argparse.ArgumentParser(description="全局安全清单（M31）查看 / 编辑")
    sub = parser.add_subparsers(dest="command")

    p_list = sub.add_parser("list", help="列出全部条目")
    p_list.add_argument("--json", action="store_true", help="以 JSON 输出")
    _add_path(p_list)

    for cmd in ("disable", "enable"):
        p = sub.add_parser(cmd, help="禁用 / 启用一条（记录 why，不删条目）")
        group = p.add_mutually_exclusive_group(required=True)
        group.add_argument("--token")
        group.add_argument("--page")
        group.add_argument("--task")
        p.add_argument("--why", required=True, help="为什么禁用 / 启用（必填，非空）")
        _add_path(p)

    args = parser.parse_args(argv)
    if args.command == "list":
        return cmd_list(args)
    if args.command in ("disable", "enable"):
        if not args.why.strip():
            parser.error("--why 不能为空")
        return cmd_set(args, disabled=(args.command == "disable"))
    parser.print_help()
    return 2


if __name__ == "__main__":
    sys.exit(main())
