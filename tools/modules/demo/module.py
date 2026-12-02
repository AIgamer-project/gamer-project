# -*- coding: utf-8 -*-
"""最小模块示例（不是 ALAS）：证明宿主/协议对任何执行者一视同仁。

行为：取一帧 -> 点一下 -> 发 BACK -> 汇报。
额外：如果清单没声明 key 能力，宿主会拒绝，本模块把拒绝原样回报（用于自测）。
"""
import json
import os
import sys

sys.path.insert(0, os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..")))
import protocol as P  # noqa: E402

OUT = sys.stdout
sys.stdout = sys.stderr


STEP = [0]


def main():
    step = 0
    for raw in sys.stdin:
        msg = P.decode(raw.strip())
        if not msg or msg.get("t") != "req":
            continue
        rid = msg.get("id")
        op = msg.get("op")

        def call(op_name, **params):
            STEP[0] += 1
            step = STEP[0]
            OUT.write(P.encode({"t": "req", "id": "p%d" % step, "op": op_name,
                                "params": params}).decode())
            OUT.flush()
            for line in sys.stdin:
                m = P.decode(line.strip())
                if m and m.get("t") == "res" and m.get("id") == "p%d" % step:
                    return m
            return {"ok": False, "error": "eof"}

        if op != "run":
            OUT.write(P.encode(P.res(rid, False, None, "unknown op %s" % op)).decode())
            OUT.flush()
            continue

        shot = call("device.screenshot")
        click = call("device.click", xy=[640, 360])
        key = call("device.key", name="back")
        notes = {
            "shot": bool(shot.get("ok")),
            "click": bool(click.get("ok")),
            "key": bool(key.get("ok")),
            "key_error": key.get("error"),
        }
        ok = notes["shot"] and notes["click"]
        OUT.write(P.encode(P.res(rid, ok, {"steps": 2, "notes": notes})).decode())
        OUT.flush()


if __name__ == "__main__":
    main()
