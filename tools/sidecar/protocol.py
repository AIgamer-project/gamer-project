# -*- coding: utf-8 -*-
"""侧车协议 v1 的消息封装（纯 stdlib，host 与 plugin 共用）。

每行一个 JSON 对象：
  {"t":"req","id":"h1","op":"device.click","xy":[..]}
  {"t":"res","id":"h1","ok":true,"result":{..}}
  {"t":"evt","op":"log","msg":".."}
id 由发起方分配：host 用 h 前缀，plugin 用 p 前缀；回复必须带原 id。
"""
import itertools
import json
import sys


class Ids(object):
    def __init__(self, prefix):
        self._p = prefix
        self._n = itertools.count(1)

    def next(self):
        return "%s%d" % (self._p, next(self._n))


def req(ids, op, **params):
    msg = {"t": "req", "id": ids.next(), "op": op}
    msg["params"] = params or {}
    return msg


def res(rid, ok, result=None, error=None):
    msg = {"t": "res", "id": rid, "ok": bool(ok)}
    if result is not None:
        msg["result"] = result
    if error:
        msg["error"] = str(error)
    return msg


def evt(op, **params):
    msg = {"t": "evt", "op": op}
    msg["params"] = params or {}
    return msg


def encode(msg):
    return (json.dumps(msg, ensure_ascii=False, separators=(",", ":")) + "\n").encode("utf-8")


def decode(line):
    try:
        msg = json.loads(line)
    except ValueError:
        return None
    return msg if isinstance(msg, dict) and "t" in msg else None


class Channel(object):
    """一行对象的双向通道；未知 op 一律 ok:false，不崩。"""

    def __init__(self, reader, writer, prefix):
        self._reader = reader
        self._writer = writer
        self.ids = Ids(prefix)

    def send(self, msg):
        self._writer.write(encode(msg))
        self._writer.flush()

    def recv(self, timeout=None):
        raise NotImplementedError("由 host/plugin 各自的读线程提供")
