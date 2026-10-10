#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Offline actual-installer regression using fresh synthetic source/output trees."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
SHARED = HERE.parents[3] / "et-common-libs/include/transports/mxpacket"
HEADERS = ("abi.h", "api.h", "core.h", "uapi.h", "discovery.h", "netdev.h")


class OverlayTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.source = self.root / "linux"
        self.output = self.root / "build"
        (self.source / "drivers/misc").mkdir(parents=True)
        (self.source / "Makefile").write_text("VERSION = 6\nPATCHLEVEL = 12\nSUBLEVEL = 112\n")
        for name in ("Kconfig", "Makefile"):
            (self.source / "drivers/misc" / name).write_text("# original\n")

    def install(self, source=None, output=None, success=True):
        result = subprocess.run(
            [sys.executable, str(HERE / "install-packet-overlay.py"),
             str(source or self.source), str(output or self.output)],
            capture_output=True, text=True)
        if success:
            self.assertEqual(result.returncode, 0, result.stderr + result.stdout)
        else:
            self.assertNotEqual(result.returncode, 0)
        return result

    def test_shared_export_verbatim_manifest_and_idempotence(self):
        self.install()
        destination = self.source / "drivers/misc/et_mx_packet"
        inputs = {p.name: p for p in (HERE / "packet-driver").iterdir() if p.is_file()}
        inputs.update({name: SHARED / name for name in HEADERS})
        self.assertEqual({p.name for p in destination.iterdir()}, set(inputs))
        for name, source in inputs.items():
            self.assertEqual((destination / name).read_bytes(), source.read_bytes(), name)
        manifest = (self.output / "packet-overlay.sha256").read_text()
        self.assertEqual(manifest, "".join(
            f"{hashlib.sha256(source.read_bytes()).hexdigest()}  {source}\n"
            for _, source in sorted(inputs.items())))
        self.install()
        self.assertEqual(manifest, (self.output / "packet-overlay.sha256").read_text())
        for name, line in (
            ("Kconfig", 'source "drivers/misc/et_mx_packet/Kconfig"'),
            ("Makefile", "obj-$(CONFIG_ET_MX_PACKET) += et_mx_packet/"),
        ):
            text = (self.source / "drivers/misc" / name).read_text()
            self.assertTrue(text.startswith("# original\n"))
            self.assertEqual(text.splitlines().count(line), 1)
        self.assertNotIn("netdev-shim.h", {p.name for p in destination.iterdir()})

    def test_reject_saved_baseline_output_overlap_and_unpinned_version(self):
        # Actual installer refuses these before reading or writing baseline files.
        self.install(source=Path("/tmp/mx/repro/linux"), success=False)
        self.install(output=Path("/tmp/mx/repro/never-create-native-test"), success=False)
        self.install(output=self.source, success=False)
        self.install(output=self.source / "nested-output", success=False)
        (self.source / "Makefile").write_text("VERSION = 6\nPATCHLEVEL = 12\nSUBLEVEL = 111\n")
        self.install(success=False)
        self.assertFalse((self.source / "drivers/misc/et_mx_packet").exists())
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)
