#!/usr/bin/env python3
"""运行时路径发现（纯 Python / 标准库）。

与 maa-mcp/include/maa_mcp/discovery.hpp 的候选序列等价，供 tests 下脚本使用：
换机 / 换目录时不依赖任何硬编码绝对路径。逐条尝试固定候选，命中即停；
全部落空抛 RuntimeError 并附上可读的「尝试列表」（fail-closed），不静默返回空串。

只使用标准库：os / pathlib / string。
"""

import os
import string
from pathlib import Path

# 本文件位于 <repo>/maa-mcp/tests/，parents[2] 即仓库根（与三个测试脚本同深度）。
REPO_ROOT = Path(__file__).resolve().parents[2]


# ---- 小工具 ---------------------------------------------------------------

def _env(name):
    """读环境变量，缺失返回空串。MAA_* 显式值原样保留（不改写）。"""
    return os.environ.get(name, "")


def _fwd(path):
    """统一成正斜杠，便于拼接与阅读；Windows 文件系统同样接受 '/'。"""
    return str(path).replace("\\", "/")


def _exists(path):
    if not path:
        return False
    try:
        return os.path.exists(path)
    except (OSError, ValueError):
        return False


def _isdir(path):
    if not path:
        return False
    try:
        return os.path.isdir(path)
    except (OSError, ValueError):
        return False


def _join(a, b):
    """用 '/' 拼接两段，已带分隔符则不重复。"""
    a, b = _fwd(a), _fwd(b)
    if not a:
        return b
    if not b:
        return a
    return (a + b) if a[-1] == "/" else (a + "/" + b)


def _fail(kind, tried):
    raise RuntimeError("%s NOT FOUND; tried: %s" % (kind, ", ".join(tried) or "<none>"))


# ---- framework_dir：目录内确实有 MaaFramework.dll 才算命中，命中即停 ----

def find_framework_dir():
    fw = []
    e = _env("MAA_FRAMEWORK_DIR")
    if e:
        fw.append(e)                                   # env 原样
    fw.append(_join(REPO_ROOT, "runtime/bin"))
    fw.append(_join(REPO_ROOT, "maa-mcp/build"))
    fw.append(_join(REPO_ROOT, "tools/maa-runtime/bin"))
    t = _env("TEMP")
    if t:
        fw.append(_join(t, "maa-runtime/bin"))
    t = _env("TMP")
    if t:
        fw.append(_join(t, "maa-runtime/bin"))
    l = _env("LOCALAPPDATA")
    if l:
        fw.append(_join(l, "maa-framework/bin"))

    for path in fw:
        if _exists(_join(path, "MaaFramework.dll")):
            return path                                # 命中即停
    _fail("framework", fw)


# ---- mumu adb.exe / MuMuManager.exe：env -> 存在盘符下的固定 nx_main 目录 ----

_NX_MAIN_SUFFIXES = (
    "MuMu Player 12/nx_main",
    "MuMu Player/nx_main",
    "app/game/mumu/MuMuPlayer/nx_main",
    "Program Files/Netease/MuMuPlayer-12.0/nx_main",
    "Program Files/MuMuPlayer-12.0/nx_main",
)


def find_mumu_exe(name):
    if name not in ("adb.exe", "MuMuManager.exe"):
        raise RuntimeError("mumu exe NOT FOUND; unsupported name %r "
                           "(expected 'adb.exe' or 'MuMuManager.exe')" % name)
    env_name = "MAA_MUMU_ADB" if name == "adb.exe" else "MAA_MUMU_MANAGER"
    tried = []
    e = _env(env_name)
    if e:
        tried.append(e)
        if _exists(e):
            return e                                   # env 原样
    for drive in string.ascii_uppercase:
        root = drive + ":/"
        if not _exists(root):                          # 只处理确实存在的盘符
            continue
        for suffix in _NX_MAIN_SUFFIXES:               # 固定候选，禁止递归遍历整盘
            cand = _join(_join(root, suffix), name)
            tried.append(cand)
            if _exists(cand):
                return cand                            # 命中即停
    _fail("mumu %s" % name, tried)


# ---- resource -------------------------------------------------------------

def find_resource_dir(repo_root):
    tried = []
    e = _env("MAA_RESOURCE_DIR")
    if e:
        tried.append(e)
        if _isdir(e):
            return e                                   # env 原样
    cand = _join(Path(repo_root).resolve(), "tools/alas2maa/out")
    tried.append(cand)
    if _isdir(cand):
        return cand
    _fail("resource", tried)


# ---- 最新 episode 的第一张 shots/*.png ------------------------------------

def find_latest_shot(repo_root):
    ep_dir = Path(repo_root).resolve() / "episodes"
    tried = []
    latest = None
    for ep in sorted(ep_dir.glob("ep_*")):             # 名为 ep_YYYYMMDD_HHMMSS，字典序即时间序
        if not ep.is_dir():
            continue
        tried.append(_fwd(ep))
        shots = sorted(ep.glob("shots/*.png"))
        if shots:
            latest = _fwd(shots[0].resolve())          # 覆盖到最后一个「真有 shots」的 episode
    if latest is None:
        _fail("latest shot", tried or [_fwd(ep_dir)])
    return latest


# ---- image：允许目录不存在（调用方创建），第一个非空候选即采用 --------------

def find_image_dir():
    tried = []
    e = _env("MAA_IMAGE_DIR")
    if e:
        tried.append(e)
        return e                                       # env 原样
    t = _env("TEMP") or _env("TMP")
    if t:
        cand = _join(t, "maa-shots")
        tried.append(cand)
        return cand
    _fail("image", tried or ["MAA_IMAGE_DIR / <TEMP>/maa-shots (all unset)"])
