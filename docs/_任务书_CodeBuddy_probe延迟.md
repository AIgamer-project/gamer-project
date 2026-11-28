# 任务书：去掉 probe_node 的框架默认延迟（CodeBuddy · hy4flash）

## 背景（已实测，不要重测）

`Progressive::probe_node` 用 `run_task` 跑一个 `DoNothing` 单节点探针，override 里只设了
`action` / `timeout` / `template` / `threshold` / `roi`，**没有设 `pre_delay` / `post_delay`**，
于是吃 MaaFramework 的默认值（各 200ms）。

实测（`maa-mcp/tests/probe_delay_split.py`，设备在线时跑的）：

```
A 默认（DoNothing/timeout1500）        p50=428
B pre/post=0                          p50=25
D pre=0 only                          p50=227
E post=0 only                         p50=232
```

即单次 probe 有约 **403ms** 是纯等待。probe 是 `DoNothing`，这两个延迟没有任何作用。

## 要你改的唯一一件事

文件：`maa-mcp/src/progressive.cpp`
位置：`Progressive::probe_node` 里构造 `node_override` 的地方（当前约在 913-915 行）：

```cpp
mjson::Value node_override = mjson::Value::object();
node_override.set("action", "DoNothing");
node_override.set("timeout", 1500);
```

改成（在其后补两行）：

```cpp
mjson::Value node_override = mjson::Value::object();
node_override.set("action", "DoNothing");
node_override.set("timeout", 1500);
// DoNothing 探针不产生动作，框架默认 pre/post_delay 各 200ms 纯属空等。
node_override.set("pre_delay", 0);
node_override.set("post_delay", 0);
```

注释用中文，风格与文件里其它注释一致（两空格缩进、`//` 开头）。

## 边界（越界即失败）

- **只允许改 `maa-mcp/src/progressive.cpp` 这一个源文件**。
- 不许改 `tools/alas2maa/out/` 下任何 pipeline json。
- 不许改 `maa-alas/compile.py` 或任何 Python。
- 不许改 `maa-mcp/tests/` 下的测试。
- 不许执行任何 git 命令（该项目不是 git 仓库，也不要 `git init`）。
- 不许跑需要设备的脚本（当前 `adb devices` 为空）：**不要**跑 `probe_cost_split.py`、
  `ab_trust_rounds.py`、`goto_check.py`、`task_check.py`。

## 验收命令（必须实际执行，贴真实输出）

```powershell
powershell -ExecutionPolicy Bypass -File maa-mcp\scripts\build.ps1
python maa-mcp\tests\dry_run_check.py
```

期望：build 退出码 0（末尾应出现 `input_tools_check: PASS`），dry_run_check 末行 `PASS`。
若失败，**原样贴错误，不要改别的地方去绕过**。

## 产出（唯一交付文件）

新建 `docs/_结果_CodeBuddy_probe延迟.md`，内容只包含这四段：

1. 改动前的 3 行与改动后的 5 行（带行号）
2. `build.ps1` 最后 5 行输出 + 退出码
3. `dry_run_check.py` 最后 3 行输出 + 退出码
4. 一句说明：`设备离线，未跑真机测量（403ms 收益待设备在线复核）`

结尾必须单独一行：`FILE_OK=<True/False> lines=<文件行数>`

## 禁止

- 不要编造任何数字；没跑过的命令不许写「已通过」。
- 不要顺手「优化」其它函数。
