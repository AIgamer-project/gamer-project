"""用真 MaaFramework.dll 在给定 PNG 上跑 TemplateMatch，量单页匹配成本。

不需要设备、不需要 controller：
  MaaResourceCreate → PostBundle → Wait → MaaTaskerCreate → BindResource
  → MaaImageBufferSetEncoded(png) → MaaTaskerPostRecognition("TemplateMatch", param, img)
  → Wait → 读 detail

用途：裁决 "53 页匹配 = 20.35 ms（cv2 微基准）还是 705 ms（回归斜率）"。
"""

import ctypes
import json
import os
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from path_discovery import find_framework_dir, find_resource_dir, find_latest_shot

ROOT = Path(__file__).resolve().parents[2]
DLL = os.path.join(find_framework_dir(), "MaaFramework.dll")
RES = find_resource_dir(ROOT)
IMG_ROOT = os.path.join(RES, "image")
SHOT = find_latest_shot(ROOT)

if not os.path.exists(DLL):
    print("missing dll")
    sys.exit(2)

lib = ctypes.CDLL(DLL)
V = ctypes.c_void_p
lib.MaaResourceCreate.restype = V
lib.MaaResourcePostBundle.restype = ctypes.c_uint64
lib.MaaResourcePostBundle.argtypes = [V, ctypes.c_char_p]
lib.MaaResourceWait.restype = ctypes.c_int
lib.MaaResourceWait.argtypes = [V, ctypes.c_uint64]
lib.MaaResourceLoaded.restype = ctypes.c_bool
lib.MaaResourceLoaded.argtypes = [V]
lib.MaaTaskerCreate.restype = V
lib.MaaTaskerBindResource.argtypes = [V, V]
lib.MaaTaskerInited.restype = ctypes.c_bool
lib.MaaTaskerInited.argtypes = [V]
lib.MaaImageBufferCreate.restype = V
lib.MaaImageBufferSetEncoded.argtypes = [V, ctypes.c_void_p, ctypes.c_uint64]
lib.MaaImageBufferSetEncoded.restype = ctypes.c_bool
lib.MaaTaskerPostRecognition.restype = ctypes.c_uint64
lib.MaaTaskerPostRecognition.argtypes = [V, ctypes.c_char_p, ctypes.c_char_p, V]
lib.MaaTaskerStatus.restype = ctypes.c_int
lib.MaaTaskerStatus.argtypes = [V, ctypes.c_uint64]
lib.MaaTaskerGetTaskDetail.argtypes = [V, ctypes.c_uint64, V, V, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(ctypes.c_int)]
lib.MaaTaskerGetRecognitionDetail.argtypes = [V, ctypes.c_uint64, V, V, ctypes.POINTER(ctypes.c_bool), V, V, V, V]
lib.MaaStringBufferCreate.restype = V
lib.MaaStringBufferGet.restype = ctypes.c_char_p
lib.MaaStringBufferGet.argtypes = [V]

res = lib.MaaResourceCreate()
rid = lib.MaaResourcePostBundle(res, RES.encode())
st = lib.MaaResourceWait(res, rid)
print("resource load status:", st, "loaded:", lib.MaaResourceLoaded(res))

tasker = lib.MaaTaskerCreate()
lib.MaaTaskerBindResource(tasker, res)
print("tasker inited (resource only):", lib.MaaTaskerInited(tasker))
if not lib.MaaTaskerInited(tasker):
    print("RESULT: 无法在无 controller 下初始化 tasker —— 这条路被 API 挡住")
    sys.exit(1)

png = open(SHOT, "rb").read()
buf = lib.MaaImageBufferCreate()
print("set encoded:", lib.MaaImageBufferSetEncoded(buf, png, len(png)))

cls = json.load(open(os.path.join(RES, "pipeline", "alas_nav_classify.json"), encoding="utf-8"))
nodes = [(k, v) for k, v in cls.items()
         if k.startswith("PAGE_") and k not in ("PAGE_CLASSIFY", "PAGE_UNKNOWN")]

def run_one(node, spec):
    tmpl = (spec.get("template") or [None])[0]
    if not tmpl:
        return None
    param = json.dumps({
        "template": [tmpl],
        "roi": spec.get("roi"),
        "threshold": spec.get("threshold", 0.85),
    })
    t0 = time.perf_counter()
    tid = lib.MaaTaskerPostRecognition(tasker, b"TemplateMatch", param.encode(), buf)
    while True:
        s = lib.MaaTaskerStatus(tasker, tid)
        if s not in (0, 1):
            break
        time.sleep(0.0002)
    return (time.perf_counter() - t0) * 1000.0

# 预热
for node, spec in nodes[:5]:
    run_one(node, spec)

times = []
for node, spec in nodes:
    dt = run_one(node, spec)
    if dt is not None:
        times.append(dt)

times.sort()
n = len(times)
print("templates tested:", n)
print("per-recognition ms: p50=%.2f p90=%.2f mean=%.2f total(one full sweep)=%.1f"
      % (times[n // 2], times[int(n * 0.9)], sum(times) / n, sum(times)))
print("RESULT: 全量 53 页单次扫描 = %.1f ms；单页均值 = %.2f ms" % (sum(times), sum(times) / n))
