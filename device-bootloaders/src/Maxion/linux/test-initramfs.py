#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Offline packaging tests; never execute a guest tool or open any device."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
DEFAULT_ROOT = Path(os.environ.get("MXP_OUT", "/tmp/mx-packet"))


def archive(path):
    data = path.read_bytes()
    pos, entries = 0, {}
    while True:
        if data[pos:pos + 6] != b"070701" or pos + 110 > len(data):
            raise ValueError("invalid newc header")
        words = [int(data[pos + 6 + i * 8:pos + 14 + i * 8], 16) for i in range(13)]
        pos += 110
        size, namesize = words[6], words[11]
        name_bytes = data[pos:pos + namesize]
        if len(name_bytes) != namesize or not name_bytes.endswith(b"\0"):
            raise ValueError("invalid cpio name")
        name = name_bytes[:-1].decode().lstrip("/")
        pos = (pos + namesize + 3) & ~3
        payload = data[pos:pos + size]
        if len(payload) != size:
            raise ValueError("truncated cpio file")
        pos = (pos + size + 3) & ~3
        if name == "TRAILER!!!":
            if any(data[pos:]):
                raise ValueError("nonzero trailing archive bytes")
            return entries
        if name in entries:
            raise ValueError("duplicate cpio entry")
        entries[name] = (words, payload)


def semantic(entries):
    # Original builder intentionally uses current timestamps for directories/
    # nodes. Ignore time and inode, but compare metadata and all payload bytes.
    return {name: (tuple(word for i, word in enumerate(words) if i not in (0, 5)), data)
            for name, (words, data) in entries.items()}


class InitramfsTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.temp = Path(temp.name)
        self.output = self.temp / "initramfs.cpio"

    def build(self, tools=None, env_tools=False, success=True):
        import os
        env = os.environ.copy()
        env.pop("PACKET_TOOLS_DIR", None)
        command = [str(HERE / "build-initramfs.sh"), str(ARGS.busybox),
                   str(self.output), str(ARGS.kernel_build)]
        if tools is not None:
            if env_tools:
                env["PACKET_TOOLS_DIR"] = str(tools)
            else:
                command.append(str(tools))
        result = subprocess.run(command, env=env, capture_output=True, text=True)
        if success:
            self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
            return archive(self.output)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(self.output.read_bytes(), b"previous output remains intact")
        return result

    def baseline(self):
        expected = {"dev", "dev/console", "dev/null", "dev/ttyS0", "dev/hvc0",
                    "bin", "sbin", "proc", "sys", "tmp", "etc", "root",
                    "bin/busybox", "bin/sh", "init"}
        entries = self.build()
        self.assertEqual(set(entries), expected)
        self.assertEqual(entries["init"][1], (HERE / "init").read_bytes())
        self.assertEqual(entries["bin/busybox"][1], ARGS.busybox.read_bytes())
        self.assertEqual(entries["bin/sh"][1].rstrip(b"\0"), b"busybox")
        self.assertFalse(Path(str(self.output) + ".manifest").exists())
        self.assertFalse(Path(str(self.output) + ".tools.sha256").exists())
        for words, _ in entries.values():
            self.assertEqual(words[2:4], [0, 0])  # uid/gid
        self.assertEqual(stat.S_IMODE(entries["init"][0][1]), 0o755)
        self.assertEqual(stat.S_IMODE(entries["dev/console"][0][1]), 0o600)
        self.assertEqual(stat.S_IMODE(entries["tmp"][0][1]), 0o1777)
        return entries

    def test_default_original_recipe(self):
        entries = self.baseline()
        if ARGS.legacy_cpio:
            self.assertEqual(semantic(entries), semantic(archive(ARGS.legacy_cpio)))
        # /dev/net/tun is produced by the configured built-in TUN registration
        # and already-mounted devtmpfs, not a new archive node or startup action.
        self.assertNotIn("dev/net/tun", entries)
        self.assertNotIn("mxpctl", entries["init"][1].decode())
        self.assertNotIn("mxp-tun", entries["init"][1].decode())

    def test_arg_and_env_only_selected_static_rv64_tools(self):
        for env_tools in (False, True):
            with self.subTest(environment=env_tools):
                base = self.baseline()
                entries = self.build(ARGS.packet_tools, env_tools)
                additions = {"usr", "usr/bin", "usr/bin/mxpctl", "usr/bin/mxp-tun"}
                self.assertEqual(set(entries), set(base) | additions)
                for name in base:
                    self.assertEqual(semantic({name: entries[name]}), semantic({name: base[name]}))
                for name in additions:
                    words, _ = entries[name]
                    self.assertEqual(words[2:4], [0, 0])
                    self.assertEqual(stat.S_IMODE(words[1]), 0o755)
                hashes = Path(str(self.output) + ".tools.sha256").read_text().splitlines()
                for i, name in enumerate(("mxpctl", "mxp-tun")):
                    _, data = entries[f"usr/bin/{name}"]
                    self.assertEqual(data, (ARGS.packet_tools / name).read_bytes())
                    self.assertTrue(hashes[i].startswith(hashlib.sha256(data).hexdigest()))
                manifest = Path(str(self.output) + ".manifest").read_text()
                self.assertIn(f"file /usr/bin/mxpctl {ARGS.packet_tools}/mxpctl 0755 0 0", manifest)
                self.assertIn(f"file /usr/bin/mxp-tun {ARGS.packet_tools}/mxp-tun 0755 0 0", manifest)
                # Subsequent baseline runs must not inherit opt-in sidecars.
                Path(str(self.output) + ".manifest").unlink()
                Path(str(self.output) + ".tools.sha256").unlink()

    def fixture(self):
        tools = self.temp / "tools"
        tools.mkdir()
        for name in ("mxpctl", "mxp-tun"):
            shutil.copy2(ARGS.packet_tools / name, tools / name)
        return tools

    def test_ignore_host_and_test_files(self):
        tools = self.fixture()
        (tools / "mock-info.so").write_text("offline shim must never be installed")
        (tools / "host-mxpctl").write_text("host binary must never be installed")
        entries = self.build(tools)
        self.assertEqual({p for p in entries if p.startswith("usr/")},
                         {"usr/bin", "usr/bin/mxpctl", "usr/bin/mxp-tun"})

    def test_reject_wrong_machine_interpreter_dependency_and_malformed(self):
        original = (ARGS.packet_tools / "mxpctl").read_bytes()
        phoff = struct.unpack_from("<Q", original, 32)[0]
        variants = {}
        host = bytearray(original)
        struct.pack_into("<H", host, 18, 62)
        variants["host machine"] = host
        interp = bytearray(original)
        struct.pack_into("<I", interp, phoff, 3)
        variants["dynamic interpreter"] = interp
        needed = bytearray(original)
        struct.pack_into("<IIQQQQQQ", needed, phoff, 2, 0, len(needed), 0, 0, 32, 32, 8)
        needed.extend(struct.pack("<qQqQ", 1, 0, 0, 0))
        variants["dynamic library dependency"] = needed
        variants["truncated"] = original[:40]
        rv32 = bytearray(original)
        rv32[4] = 1
        variants["rv32"] = rv32
        for label, contents in variants.items():
            with self.subTest(label=label):
                tools = self.temp / label.replace(" ", "-")
                tools.mkdir()
                (tools / "mxpctl").write_bytes(contents)
                (tools / "mxpctl").chmod(0o755)
                shutil.copy2(ARGS.packet_tools / "mxp-tun", tools / "mxp-tun")
                self.output.write_bytes(b"previous output remains intact")
                self.build(tools, success=False)

    def test_reject_symlink_missing_and_nonexecutable_binary(self):
        tools = self.fixture()
        (tools / "mxpctl").unlink()
        (tools / "mxpctl").symlink_to(ARGS.packet_tools / "mxpctl")
        self.output.write_bytes(b"previous output remains intact")
        self.build(tools, success=False)
        (tools / "mxpctl").unlink()
        self.build(tools, success=False)
        shutil.copy2(ARGS.packet_tools / "mxpctl", tools / "mxpctl")
        (tools / "mxpctl").chmod(0o644)
        self.build(tools, success=False)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--busybox", type=Path, default=Path("/tmp/mx/dl/bb/usr/bin/busybox"))
    parser.add_argument("--kernel-build", type=Path, default=DEFAULT_ROOT / "guest/linux-build")
    parser.add_argument("--packet-tools", type=Path, default=DEFAULT_ROOT / "tools/riscv64")
    parser.add_argument("--legacy-cpio", type=Path)
    ARGS = parser.parse_args()
    unittest.main(argv=[sys.argv[0]], verbosity=2)
