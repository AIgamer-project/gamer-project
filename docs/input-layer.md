# 输入层（键鼠封装）现状图

> 对应决策：选 A = 补「原语绑定 + 语义封装」两级。

## 一、坐标是怎么从「截图」走到「设备」的

```text
                    ┌──────────────────────────────────────┐
                    │  调用方：agent / cli.py / plans/*.json │
                    └──────────────────┬───────────────────┘
                                       │ MCP tools/call
┌──────────────────────────────────────▼───────────────────────────────────────┐
│  maa-mcp/src/mcp_tools.cpp   （31 个工具）                                    │
│                                                                              │
│   ① 语义层   maa_click_node  (progressive.cpp:879)                            │
│              识别 ─► 选框 ─► 点击 ─► settle ─► 等 expect_page ─► 写 trace     │
│                                                                              │
│   ② 原语层   maa_click   maa_swipe   maa_key   maa_input_text                 │
│              （maa_api.cpp:947 / 972 / 987 / 1002，全是 Post+Wait 裸转发）     │
│                                                                              │
│              ✗ 缺 long_press、缺 scroll                                       │
│              ✗ 静默默认：duration 缺→500ms (mcp_tools.cpp:717)                │
│                          keycode  缺→0      (mcp_tools.cpp:757)               │
└──────────────────────────────────────┬───────────────────────────────────────┘
                                       │ Session::click(x, y)   ← 传的是「截图坐标」
┌──────────────────────────────────────▼───────────────────────────────────────┐
│  MaaFramework   ControllerAgent.cpp                                          │
│                                                                              │
│    preproc_touch_point()  :1194                                              │
│        x_raw = round(x × raw_width  / target_width )                          │
│        y_raw = round(y × raw_height / target_height)   ← 框架替你换算          │
│                                                                              │
│    默认 target_short_side = 720   (ControllerAgent.h:331, long_side=0)        │
│        16:9 原始 1920×1080  ⇒  截图 1280×720  ⇒  正好等于 ALAS 模板标定         │
│                                                                              │
│    ⚠ 缺口③：这个默认值我们从未显式设置                                          │
│             MaaControllerSetOption 在 maa-mcp 全仓 0 处绑定                    │
│             （MaaDef.h:225/230/236 有枚举，MaaController.h:219 有声明）         │
└──────────────────────────────────────┬───────────────────────────────────────┘
                                       │ raw 像素
┌──────────────────────────────────────▼───────────────────────────────────────┐
│  adb / MuMu        raw 1920×1080     ⇄     截图 1280×720                       │
└──────────────────────────────────────────────────────────────────────────────┘
```

**一句话**：缩放不是没人做，是框架在做；我们真正缺的是「**把它显式钉住并断言**」——
否则换设备或框架改默认值，1280×720 这个前提会静默失效，且没有任何检查能发现。

## 二、改动落点（图上的编号）

```text
   ③ 绑定 SetOption ───────────► 连接后显式设 short_side=720
                                 再 GetResolution 断言 1280×720，不符则告警

   ② 接死符号 PostScroll ──────► maa_api.cpp:70/328 已导出但无人调用
                                 ⇒ Session::scroll(dx,dy) ⇒ maa_scroll

   ② 新增 long_press ──────────► maa_long_press(ms)
                                 默认 1000ms（ALAS 默认 1~1.2s 的中值取整）
                                 拒绝 ≤0，不做随机（随机属调用方策略）

   ② 去掉静默默认 ─────────────► 缺参 / 越界一律 isError，不再悄悄改成 500 / 0

   ⑦ 旧副本 ───────────────────► MaaFramework/tools/MaaMcpServer/
                                 12 工具（停更 2026-11-11）⊂ 现版 31 工具
                                 ⇒ 加 DEPRECATED.md，删旧 maa_mcp_server.exe
```

## 三、为什么 duration 用毫秒而不是秒

```text
   ALAS（参考实现）              MCP（本层）               设备（touch）
   long_click(duration=(1,1.2))  maa_long_press(ms=1000)   down→wait(ms)→up
              │                          │                       ▲
              └── int(d*1000) ───────────┴───────────────────────┘
                  maatouch.py:346-350

   同一层出现两种单位 = 必然写错一处；
   随机区间交给调用方，MCP 保持确定性（trace 可复现）。
```
