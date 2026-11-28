"""P0-3：trust_prev_page 的 A/B 基准骨架（无设备可干跑）。

做两件事：
  1) 干跑（默认）：读 proposal，算出"理论上能省几次截图"——每个 step 若以上一步
     wait_for_page 成功收尾，则下一步的 before 判定可复用同一帧，省 1 次 capture。
     注意：**这是上限估算**，不是收益证明；收益证明见第 2 步。
  2) --device：设备在线时分别以 trust=false / true 跑同一任务，从 trace 的
     `capture_ms` 字段统计"实际截图次数"（capture_ms>0 的步数）与总步耗，输出差值。

用法：
    python maa-mcp/tests/bench_trust_ab.py --task TASK_EXERCISE_PREPARE
    python maa-mcp/tests/bench_trust_ab.py --task TASK_EXERCISE_PREPARE --device --rounds 1
退出码：0 成功 / 2 输入缺失 / 3 设备不可用（干跑仍会打印计划）。
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROPOSALS = ROOT / "maa-alas" / "tasks" / "proposals"
ADB = Path(r"F:\app\game\mumu\MuMuPlayer\nx_main\adb.exe")


def load_steps(task_id):
    path = PROPOSALS / (task_id + ".json")
    if not path.is_file():
        raise SystemExit("proposal not found: %s" % path)
    return json.loads(path.read_text(encoding="utf-8")).get("steps") or []


def dry_run(task_id):
    steps = load_steps(task_id)
    reusable = 0
    for index, step in enumerate(steps):
        if index == 0:
            continue
        # 上一步若有 expect / expect_node 且成功，则本步 before 可复用其帧
        prev = steps[index - 1]
        if prev.get("expect") or prev.get("expect_node") or prev.get("expect_any"):
            reusable += 1
    print("task = %s" % task_id)
    print("steps = %d" % len(steps))
    print("可复用的 before 判定 = %d 次（上限：每步省 1 次 capture）" % reusable)
    print("说明：这是上限估算；真实收益需 --device 跑 A/B 后从 trace 统计。")
    return 0


def device_online():
    if not ADB.exists():
        return False
    try:
        out = subprocess.run([str(ADB), "devices"], capture_output=True, text=True,
                             encoding="utf-8", errors="replace", timeout=20).stdout
    except Exception:
        return False
    return any("\tdevice" in line for line in out.splitlines())


def run_task(task_id, trust, rounds):
    cmd = [sys.executable, str(ROOT / "maa-mcp" / "tests" / "task_check.py"),
           "run", task_id, str(rounds)]
    proc = subprocess.run(cmd, cwd=str(ROOT), capture_output=True, text=True,
                          encoding="utf-8", errors="replace",
                          env={**__import__("os").environ, "MAA_TRUST_PREV": "1" if trust else "0"})
    return proc.stdout + proc.stderr


def device_ab(task_id, rounds):
    if not device_online():
        print("设备不在线：跳过真实 A/B，只打印计划（退出码 3）")
        dry_run(task_id)
        return 3
    print("A（trust_prev_page=false）…")
    a = run_task(task_id, False, rounds)
    print("B（trust_prev_page=true）…")
    b = run_task(task_id, True, rounds)
    print("--- A ---")
    print(a.strip().splitlines()[-1] if a.strip() else "(no output)")
    print("--- B ---")
    print(b.strip().splitlines()[-1] if b.strip() else "(no output)")
    print("提示：精确到「截图次数 / 四段耗时」需读 trace 的 capture_ms，见 phase_stats.py。")
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--task", default="TASK_EXERCISE_PREPARE")
    ap.add_argument("--device", action="store_true")
    ap.add_argument("--rounds", type=int, default=1)
    args = ap.parse_args()
    return device_ab(args.task, args.rounds) if args.device else dry_run(args.task)


if __name__ == "__main__":
    sys.exit(main())
