# -*- coding: utf-8 -*-
"""从 ALAS 自己的 alas.py 解析出"任务 -> (模块, 类)"，避免手写注册表漂移。

alas.py 里每个任务方法都长这样：
    def commission(self):
        from module.commission.commission import RewardCommission
        RewardCommission(config=self.config, device=self.device).run()

所以直接正则抽取，81 个方法里凡符合这个形状的都是可桥接任务。
"""
import os
import re

_CACHE = None

PATTERN = re.compile(
    r"def\s+([a-z_0-9]+)\s*\(\s*self\s*\)\s*:\s*\n"
    r"\s*from\s+([\w.]+)\s+import\s+(\w+)\s*\n"
    r"\s*\3\s*\(\s*config\s*=\s*self\.config\s*,\s*device\s*=\s*self\.device\s*\)\s*\.run\s*\(",
    re.M,
)


def load(alas_root=None):
    """返回 {"commission": ("module.commission.commission", "RewardCommission"), ...}"""
    global _CACHE
    if _CACHE is not None and alas_root is None:
        return _CACHE

    root = alas_root or os.environ.get("ALAS_ROOT") or \
        r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"
    path = os.path.join(root, "alas.py")
    with open(path, encoding="utf-8", errors="ignore") as fp:
        src = fp.read()

    table = {}
    for task, module, cls in PATTERN.findall(src):
        table[task] = (module, cls)
    if alas_root is None:
        _CACHE = table
    return table


def config_task(task):
    """ALAS 的配置任务名一般就是首字母大写（commission -> Commission）。"""
    return task[:1].upper() + task[1:]


if __name__ == "__main__":
    import json
    import sys
    root = sys.argv[1] if len(sys.argv) > 1 else None
    t = load(root)
    print("RESULT " + json.dumps({"count": len(t), "tasks": t}, ensure_ascii=False))
