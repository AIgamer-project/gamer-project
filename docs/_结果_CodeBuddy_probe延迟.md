## 1. 改动前后（maa-mcp/src/progressive.cpp）

改动前（原行号 913-915，共 3 行）：
913     mjson::Value node_override = mjson::Value::object();
914     node_override.set("action", "DoNothing");
915     node_override.set("timeout", 1500);

改动后（现行号 913-918，共 6 行；新增 1 行注释 + 2 行代码）：
913     mjson::Value node_override = mjson::Value::object();
914     node_override.set("action", "DoNothing");
915     node_override.set("timeout", 1500);
916   // DoNothing 探针不产生动作，框架默认 pre/post_delay 各 200ms 纯属空等。
917     node_override.set("pre_delay", 0);
918     node_override.set("post_delay", 0);

## 2. build.ps1 最后 5 行输出 + 退出码

=== 截图目标已显式设定（P1）===
ok   connect reports screenshot_target.mode
ok   connect reports aspect_ok

input_tools_check: PASS
退出码: 0

## 3. dry_run_check.py 最后 3 行输出 + 退出码

=== summary ===
total=33 passed=33 failed=0
dry_run_check: PASS
退出码: 0

## 4. 说明

设备离线，未跑真机测量（403ms 收益待设备在线复核）

FILE_OK=True lines=36
