# -*- coding: utf-8 -*-
"""通过加装 API 操作 ALAS：查状态、启停调度器、改任务。"""
import json
import sys
import urllib.error
import urllib.request

BASE = "http://127.0.0.1:22267"


def get(path):
    with urllib.request.urlopen(BASE + path, timeout=20) as r:
        return json.loads(r.read().decode("utf-8"))


def post(path, body):
    data = json.dumps(body).encode("utf-8")
    req = urllib.request.Request(BASE + path, data=data,
                                 headers={"Content-Type": "application/json"}, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=30) as r:
            return json.loads(r.read().decode("utf-8"))
    except urllib.error.HTTPError as e:
        body_txt = e.read().decode("utf-8", "ignore")
        tail = [ln for ln in body_txt.splitlines() if ln.strip()][-8:]
        return {"http_status": e.code, "server_error_tail": tail}


def show(obj, limit=600):
    t = json.dumps(obj, ensure_ascii=False)
    print(t[:limit])


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "state"
    if cmd == "state":
        st = get("/api/alas/alas/state")
        print("alive=%s" % st.get("alive"))
        for t in st.get("tasks", []):
            if t["task"] in ("Main", "Coalition", "Commission", "Research"):
                print("  %-12s enable=%-5s next=%s" % (t["task"], t["enable"], t["next_run"]))
    elif cmd == "start":
        show(post("/api/alas/alas/scheduler", {"action": "start"}))
    elif cmd == "stop":
        show(post("/api/alas/alas/scheduler", {"action": "stop"}))
    elif cmd == "on":
        show(post("/api/alas/alas/task/Coalition", {"enable": True, "next_run": None}))
    elif cmd == "off":
        show(post("/api/alas/alas/task/Main", {"enable": False}))
    elif cmd == "cfg":
        # cfg '{"A.B":1}'   或   cfg D:\path\items.json
        import sys as _sys, os as _os
        raw = _sys.argv[2] if len(_sys.argv) > 2 else "{}"
        if _os.path.exists(raw):
            with open(raw, encoding="utf-8-sig") as fp:
                items = json.load(fp)
        else:
            try:
                items = json.loads(raw)
            except Exception:
                print("bad json（可改成传文件路径）")
                raise SystemExit(2)
        show(post("/api/alas/alas/config", {"items": items}))
    elif cmd == "log":
        n = sys.argv[2] if len(sys.argv) > 2 else "12"
        r = get("/api/alas/alas/log?lines=" + n)
        print(r.get("log") if r.get("ok") else r.get("error"))
    else:
        print("unknown cmd")
