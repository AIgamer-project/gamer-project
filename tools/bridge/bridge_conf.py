# -*- coding: utf-8 -*-
"""桥的路径与设备参数集中在这里，别再散落硬编码。

优先级：显式参数 > 环境变量 > 仓库内 alas/ > 旧版 cangku 路径。
ALAS 把配置硬编码在 python 模块里，桥不改它一行，只把 device 层换掉：
这也是"运行时路线"存在的原因——数据化不了的部分，就跑它本体。
"""
import json
import os

BRIDGE_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.abspath(os.path.join(BRIDGE_DIR, "..", ".."))

_LEGACY_ALAS = r"D:\cangku\AlasApp_0.4.8_fullcn\AzurLaneAutoScript"


def alas_root(explicit=None):
    candidates = [explicit,
                  os.environ.get("ALAS_ROOT"),
                  os.path.join(REPO_ROOT, "alas"),
                  _LEGACY_ALAS]
    for c in candidates:
        if c and os.path.isfile(os.path.join(c, "alas.py")):
            return os.path.abspath(c)
    return _LEGACY_ALAS  # 交给调用方报错


def defaults():
    return {
        "alas_root": alas_root(),
        # 默认取仓库 runtime/adb（有则用），否则常见 MuMu 安装路径
        "adb": os.environ.get("ALAS_ADB") or r"D:\MuMu Player 12\nx_main\adb.exe",
        "serial": os.environ.get("ALAS_SERIAL") or "127.0.0.1:16384",
        "package": os.environ.get("ALAS_PACKAGE") or "com.bilibili.azurlane",
        "activity": os.environ.get("ALAS_ACTIVITY") or "com.manjuu.azurlane.MainActivity",
        "config": os.environ.get("ALAS_CONFIG") or "bridge",
        "resolution": (1280, 720),
    }


def ensure_bridge_config(conf, template="template.json"):
    """生成/刷新 ALAS 侧配置 config/bridge.json。

    ALAS 的任务参数全从这份配置读，所以桥不用逐项 setattr（那样会回退默认值）。
    ScreenshotMethod 固定 ADB：nemu_ipc 在 MuMu 12 上常失效；控制方式保持 MaaTouch。
    """
    cfg_dir = os.path.join(conf["alas_root"], "config")
    tpl = os.path.join(cfg_dir, template)
    dst = os.path.join(cfg_dir, conf["config"] + ".json")
    if not os.path.isfile(tpl):
        return None, "缺少模板 %s" % tpl
    with open(tpl, encoding="utf-8") as fp:
        data = json.load(fp)
    emu = data.setdefault("Alas", {}).setdefault("Emulator", {})
    emu["Serial"] = conf["serial"]
    emu["PackageName"] = conf["package"]
    emu["ScreenshotMethod"] = "ADB"
    emu.setdefault("ControlMethod", "MaaTouch")
    with open(dst, "w", encoding="utf-8") as fp:
        json.dump(data, fp, ensure_ascii=False, indent=2)
    return dst, None
