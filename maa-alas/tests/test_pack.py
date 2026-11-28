#!/usr/bin/env python3
"""pack.py（schema 2 等值指纹）单测，纯 stdlib，直接 python3 运行。

覆盖四个场景，全部走 CLI 子进程以验证退出码：
  a. build -> validate 通过（0）
  b. --resolution 1920x1080 -> 拒绝（2），理由含「分辨率」
  c. 篡改包内 classifier_sha -> 拒绝（2），理由含 classifier
  d. 删掉 artifacts 一项 -> 拒绝（2），理由含「artifact 缺失」
"""

import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

MAA_ALAS = Path(__file__).resolve().parents[1]
PACK = MAA_ALAS / "pack.py"
MASTER = MAA_ALAS / "task_queue" / "master.json"


def _run(*args):
    env = dict(os.environ, PYTHONIOENCODING="utf-8")
    return subprocess.run(
        [sys.executable] + [str(a) for a in args],
        cwd=str(MAA_ALAS), capture_output=True, text=True,
        encoding="utf-8", errors="replace", env=env)


class PackTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.dir = Path(self.tmp.name)
        self.pack_path = self.dir / "pack.json"
        built = _run(PACK, "build", "--master", MASTER, "--out", self.pack_path)
        self.assertEqual(built.returncode, 0, built.stdout + built.stderr)
        self.assertTrue(self.pack_path.is_file(), built.stdout + built.stderr)

    def _read(self):
        return json.loads(self.pack_path.read_text(encoding="utf-8"))

    def _write(self, data):
        self.pack_path.write_text(
            json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    # a. build -> validate 通过 -------------------------------------------
    def test_build_then_validate_ok(self):
        data = self._read()
        self.assertEqual(data["schema"], 2)
        self.assertEqual(data["fingerprint"]["resolution"], [1280, 720])
        self.assertEqual(len(data["units"]), 3)
        proc = _run(PACK, "validate", self.pack_path)
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 0, out)

    # b. 分辨率不符 -------------------------------------------------------
    def test_wrong_resolution_rejected(self):
        proc = _run(PACK, "validate", self.pack_path, "--resolution", "1920x1080")
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 2, out)
        self.assertIn("分辨率", out)

    # c. 篡改 classifier_sha ---------------------------------------------
    def test_tampered_classifier_sha_rejected(self):
        data = self._read()
        data["fingerprint"]["classifier_sha"] = "0" * 64
        self._write(data)
        proc = _run(PACK, "validate", self.pack_path)
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 2, out)
        self.assertIn("classifier", out)

    # d. artifacts 少一项 -------------------------------------------------
    def test_missing_artifact_rejected(self):
        data = self._read()
        del data["artifacts"]["maa-alas/graph/edges.json"]
        self._write(data)
        proc = _run(PACK, "validate", self.pack_path)
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 2, out)
        self.assertIn("artifact 缺失", out)

    # h. check-units：能抓出指向未编译任务的单元（§7.6 事故的回归门禁）----
    def test_check_units_flags_broken_refs(self):
        proc = _run(PACK, "check-units")
        out = proc.stdout + proc.stderr
        # master.json 里 EXERCISE/MISSION 指向的 ref 至今未编译 -> 必须 exit 2
        self.assertEqual(proc.returncode, 2, out)
        self.assertIn("未编译", out)

    # e. export-pack：整包目录可校验 ---------------------------------------
    def test_export_pack_dir_ok(self):
        out_dir = self.dir / "pkg"
        proc = _run(PACK, "export-pack", "--master", MASTER, "--out-dir", out_dir)
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 0, out)
        self.assertTrue((out_dir / "pack.json").is_file(), out)
        files = [p for p in out_dir.rglob("*") if p.is_file()]
        self.assertGreaterEqual(len(files), 50, "包内文件数过少：%d" % len(files))
        self.assertTrue((out_dir / "tools" / "alas2maa" / "out" / "pipeline").is_dir(), "缺 pipeline/")
        self.assertTrue(any((out_dir / "tools" / "alas2maa" / "out" / "pipeline").glob("*.json")), "pipeline 为空")
        proc = _run(PACK, "validate", out_dir / "pack.json")
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 0, out)

    # f. 目录包里改一个产物字节 -> 拒绝 ------------------------------------
    def test_export_pack_tampered_file_rejected(self):
        out_dir = self.dir / "pkg"
        self.assertEqual(
            _run(PACK, "export-pack", "--master", MASTER, "--out-dir", out_dir).returncode, 0)
        target = out_dir / "maa-alas" / "graph" / "edges.json"
        target.write_bytes(target.read_bytes() + b" ")
        proc = _run(PACK, "validate", out_dir / "pack.json")
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 2, out)
        self.assertIn("被改动", out)

    # g. 目录包里删一个产物 -> 拒绝 ----------------------------------------
    def test_export_pack_missing_file_rejected(self):
        out_dir = self.dir / "pkg"
        self.assertEqual(
            _run(PACK, "export-pack", "--master", MASTER, "--out-dir", out_dir).returncode, 0)
        (out_dir / "maa-alas" / "config" / "safety.json").unlink()
        proc = _run(PACK, "validate", out_dir / "pack.json")
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 2, out)
        self.assertIn("缺文件", out)


if __name__ == "__main__":
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(PackTest)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if result.wasSuccessful():
        print("PASSED %d" % result.testsRun)
        sys.exit(0)
    sys.exit(1)
