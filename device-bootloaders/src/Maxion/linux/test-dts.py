#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Local-only DT regression checks; needs cpp, dtc and fdtget, not a card."""
from pathlib import Path
import subprocess
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
PLIC = "/soc/interrupt-controller@10000000"


class DeviceTreeTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.dtb = Path(temp.name) / "test.dtb"

    def compile(self, source, *defines):
        text = subprocess.check_output(
            ["cpp", "-nostdinc", "-undef", "-x", "assembler-with-cpp", "-P",
             *defines, str(source)]
        )
        subprocess.run(["dtc", "-I", "dts", "-O", "dtb", "-o", str(self.dtb), "-"],
                       input=text, check=True)

    def cells(self, node, prop):
        text = subprocess.check_output(
            ["fdtget", "-t", "x", str(self.dtb), node, prop], text=True
        )
        return [int(cell, 16) for cell in text.split()]

    def nodes(self):
        return subprocess.check_output(
            ["dtc", "-I", "dtb", "-O", "dts", str(self.dtb)], text=True
        )

    def check_shared_hardware(self):
        expected = []
        for cpu in range(4):
            phandle, = self.cells(f"/cpus/cpu@{cpu}/interrupt-controller", "phandle")
            # Register order, NOT the RTL logical target numbers.
            expected += [phandle, 9, phandle, 11]
        self.assertEqual(self.cells(PLIC, "interrupts-extended"), expected)
        self.assertEqual(self.cells(PLIC, "riscv,ndev"), [41])
        self.assertEqual(self.cells(PLIC, "esperanto,keep-priorities"), [])
        self.assertEqual(self.cells("/soc/serial@12007000", "interrupts"), [15])
        self.assertEqual(self.cells("/soc/serial@12007000", "current-speed"), [0])
        self.assertEqual(self.cells("/cpus", "timebase-frequency"), [3733333])

    def test_hello(self):
        self.compile(HERE.parent / "opensbi/etsoc1-maxion.dts")
        self.check_shared_hardware()
        self.assertEqual(self.cells("/memory@8004200000", "reg"),
                         [0x80, 0x04200000, 0, 0x200000])

    def test_linux(self):
        self.compile(HERE / "etsoc1-maxion-linux.dts",
                     "-DINITRD_START=0x8610000000", "-DINITRD_END=0x861018b000")
        self.check_shared_hardware()
        self.assertEqual(self.cells("/memory@8600000000", "reg"),
                         [0x86, 0, 0, 0x40000000])
        self.assertEqual(self.cells("/chosen", "linux,initrd-start"), [0x86, 0x10000000])
        self.assertEqual(self.cells("/chosen", "linux,initrd-end"), [0x86, 0x1018b000])
        bootargs = subprocess.check_output(
            ["fdtget", "-t", "s", str(self.dtb), "/chosen", "bootargs"], text=True
        ).strip()
        self.assertEqual(bootargs, "earlycon=sbi console=ttyS0,115200n8 no4lvl")
        self.assertNotIn("maxion-packet", self.nodes())
        self.assertNotIn("packet@30001000", self.nodes())

    def test_packet_tree_requires_external_bootstrap(self):
        self.compile(HERE / "etsoc1-maxion-packet.dts",
                     "-DINITRD_START=0x8610000000", "-DINITRD_END=0x861018b000")
        self.check_shared_hardware()
        self.assertEqual(self.cells("/memory@8600000000", "reg"),
                         [0x86, 0, 0, 0x40000000])
        self.assertEqual(self.cells("/packet@30001000", "reg"),
                         [0, 0x30001000, 0, 0x1000])
        bootargs = subprocess.check_output(
            ["fdtget", "-t", "s", str(self.dtb), "/chosen", "bootargs"], text=True
        ).strip()
        self.assertEqual(bootargs,
                         "earlycon=sbi console=ttyS0,115200n8 no4lvl maxcpus=1")
        # A static opt-in DT is NOT readiness evidence and must not bypass the
        # driver's pre-MMIO bootstrap rejection.
        self.assertNotIn("esperanto,mxpacket-page-initialized", self.nodes())
        self.assertNotIn("esperanto,mxpacket-fw-id", self.nodes())


if __name__ == "__main__":
    unittest.main()
