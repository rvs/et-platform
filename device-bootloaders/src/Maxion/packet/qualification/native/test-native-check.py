#!/usr/bin/env python3
"""Offline only. No character device, network, subprocess bypass or hardware."""
import argparse
import errno
import json
import os
from pathlib import Path
import struct
import subprocess

HERE = Path(__file__).resolve().parent
parser = argparse.ArgumentParser(description="Offline native models only; never opens an endpoint")
parser.add_argument("--bin-root", required=True, type=Path)
parser.add_argument("--sanitize", action="store_true")
options = parser.parse_args()
BINS = options.bin_root.resolve()
OUT = BINS / "test-output" / ("sanitize" if options.sanitize else "host")
OUT.mkdir(parents=True, exist_ok=True)
test_count = 0

def invoke(exe, args, scenario="pass"):
    env = os.environ.copy()
    env["MXP_SCENARIO_TEST_ONLY"] = scenario
    env["ASAN_OPTIONS"] = "detect_leaks=1:halt_on_error=1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1"
    p = subprocess.run([str(exe), *args], env=env, text=True, capture_output=True, timeout=10)
    assert p.returncode in (0, 1), (exe, args, scenario, p.returncode, p.stderr)
    assert "Sanitizer" not in p.stderr and "runtime error" not in p.stderr, p.stderr
    receipt = json.loads(p.stdout)
    assert receipt["ok"] == (p.returncode == 0), receipt
    assert receipt["quiesce_calls"] == receipt["reset_calls"] == receipt["network_setup_calls"] == 0
    assert receipt["explicit_core_service_calls"] == 0
    assert sum(r["result"] >= 0 for r in receipt["raw_results"]) == receipt["raw_nonnegative_results"]
    assert receipt["calls"]["read"] == sum(r["operation"] == "read" for r in receipt["raw_results"])
    assert receipt["calls"]["write"] == sum(r["operation"] == "write" for r in receipt["raw_results"])
    return p, receipt

healthy_bad = [
    "version", "size", "role", "local_state", "peer_state", "fault_reason", "faults",
    "ready", "flags", "reserved", "zero_firmware", "zero_nonce", "zero_boot",
    "tx_free", "rx_used", "excess_credit", "excess_used",
]
stable_bad = [
    "firmware", "nonce", "boot", "tx_sequence", "rx_sequence", "tx_packets", "rx_packets",
    "tx_bytes", "rx_bytes", "tx_full", "rx_short", "rx_empty",
]
failures = {
    "lstat_error": errno.ENOENT, "symlink": errno.ELOOP, "regular": errno.ENOTTY,
    "open_error": errno.EACCES, "slow_open": errno.ETIMEDOUT, "fstat_error": errno.EBADF,
    "fstat_regular": errno.ESTALE, "fstat_race": errno.ESTALE, "clock_error": errno.EIO,
    "ioctl_error": errno.ENOTTY, "slow_info": errno.ETIMEDOUT,
    "second_errno": errno.EPERM, "second_success": 0, "second_symlink": errno.ELOOP,
    "second_fstat_error": errno.EBADF,
    "second_node": errno.ESTALE, "reopen_error": errno.EPIPE, "reopen_symlink": errno.ELOOP,
    "reopen_node": errno.ESTALE, "reopen_fstat_race": errno.ESTALE,
    "close_error": errno.EINTR, "final_close_error": errno.EINTR, "poll_error": errno.EINTR,
    "raw_success": 0, "raw_copy": errno.EPROTO,
    "slow_poll": errno.ETIMEDOUT, "slow_raw": errno.ETIMEDOUT,
    "pre_raw_timeout": errno.ETIMEDOUT, "slow_reopen": errno.ETIMEDOUT,
}
failures.update({s: errno.EPROTO for s in
                 ["poll_in", "poll_out", "poll_err", "poll_hup", "poll_nval", "poll_after", "poll_reopen"]})
for prefix in ["initial", "post", "reopen"]:
    failures.update({f"{prefix}_{field}": errno.EPROTO for field in healthy_bad})
for prefix in ["post", "reopen"]:
    failures.update({f"{prefix}_{field}": errno.ESTALE for field in stable_bad})
for i in range(16):
    failures[f"raw_errno_{i}"] = errno.EFAULT if i >= 8 else errno.EINVAL if i < 2 else errno.EMSGSIZE

for model in (["sanitize-model"] if options.sanitize else ["host-model"]):
    with (OUT / f"{model}-receipts.jsonl").open("w") as log:
        for role in ["host", "guest"]:
            args = ["--device", "/TEST_ONLY/no-device", "--role", role]
            for scenario in ["pass", "pass_flat", "pass_pending", "pass_zero_time"]:
                p, r = invoke(BINS / "test-only" / model, args, scenario)
                assert p.returncode == 0, (scenario, r)
                assert r["test_only"] and r["gate_mask"] == 63 and r["cleanup_errno"] == 0
                assert r["calls"] == dict(open=3, close=2, get_info=3, poll=3, read=8, write=8)
                assert len(r["snapshots"]) == 3 and len(r["raw_results"]) == 16
                assert all(t["result"] == -1 and t["errno"] == errno.EBUSY for t in r["raw_results"])
                assert all(t["result"] == t["errno"] == t["revents"] == 0 for t in r["poll_results"])
                assert r["second_open"] == dict(attempted=True, result=-1, errno=errno.EBUSY)
                assert r["raw_nonnegative_results"] == 0
                log.write(json.dumps(dict(scenario=scenario, role=role, receipt=r)) + "\n")
                test_count += 1
                if scenario == "pass":
                    (OUT / f"{model}-{role}-pass.json").write_text(json.dumps(r, indent=2) + "\n")
            cases = dict(failures)
            if role == "host":
                cases.update({f"{prefix}_host_time": errno.EPROTO for prefix in ["initial", "post", "reopen"]})
            for scenario, error in cases.items():
                p, r = invoke(BINS / "test-only" / model, args, scenario)
                assert p.returncode == 1 and not r["ok"] and r["errno"] == error, (scenario, r)
                assert r["test_only"]
                if scenario == "second_fstat_error":
                    assert r["second_open"] == dict(attempted=True, result=124, errno=0), r
                log.write(json.dumps(dict(scenario=scenario, role=role, receipt=r)) + "\n")
                test_count += 1
    print(f"{model}: full positive/fault-injection matrix PASS")

# Verify both architecture products are static ELF64 executable files; this is
# not execution of RV64. No RV emulator is installed locally.
for target, machine in [("host", 62), ("rv64", 243)]:
    paths = [BINS / target / "mxp-native-check", BINS / "test-only" / f"{target}-model"]
    for path in paths:
        data = path.read_bytes()
        assert data[:6] == b"\x7fELF\x02\x01"
        assert struct.unpack_from("<H", data, 18)[0] == machine
        phoff = struct.unpack_from("<Q", data, 32)[0]
        phsize, phnum = struct.unpack_from("<HH", data, 54)
        types = [struct.unpack_from("<I", data, phoff + i * phsize)[0] for i in range(phnum)]
        assert 3 not in types and 2 not in types, (path, types)  # no INTERP or DYNAMIC
        if path.name == "mxp-native-check":
            assert b"MXP_SCENARIO_TEST_ONLY" not in data and b"/TEST_ONLY/no-device" not in data
            symbols = subprocess.check_output(["nm", str(path)], text=True)
            assert "model_" not in symbols
        test_count += 1
    print(f"{target}: static production/model ELF structure and production hook exclusion PASS")

# Actual production smoke tests never present a real character-device path.
production = BINS / "host" / "mxp-native-check"
link = OUT / "final-symlink"
if not link.is_symlink():
    assert not link.exists()
    link.symlink_to(HERE / "mxp-native-check.c")
smokes = [
    ([], errno.EINVAL),
    (["--device", "/TEST_ONLY/no-device"], errno.EINVAL),
    (["--device", "relative", "--role", "host"], errno.EINVAL),
    (["--device", "/TEST_ONLY/no-device", "--role", "unknown"], errno.EINVAL),
    (["--role", "host", "--device", "/TEST_ONLY/no-device"], errno.EINVAL),
    (["--device", "/TEST_ONLY/no-device", "--role", "host", "--test-only"], errno.EINVAL),
    (["--device", "/TEST_ONLY/no-device", "--role", "host", "--timeout-ms", "5000"], errno.EINVAL),
    (["--device", str(link), "--role", "host"], errno.ELOOP),
    (["--device", str(HERE / "mxp-native-check.c"), "--role", "guest"], errno.ENOTTY),
    (["--device", str(OUT / "nonexistent"), "--role", "guest"], errno.ENOENT),
]
with (OUT / "production-smoke-receipts.jsonl").open("w") as log:
    for args, error in smokes:
        p, r = invoke(production, args)
        assert p.returncode == 1 and r["errno"] == error and not r["test_only"], r
        assert all(v == 0 for v in r["calls"].values()), r
        log.write(json.dumps(dict(args=args, receipt=r)) + "\n")
        test_count += 1
print("x86_64 production argument/regular-file/final-symlink/missing-path tests PASS; no device opened")
summary = dict(
    checks=test_count, model_mode="sanitize" if options.sanitize else "host", model="PASS",
    x86_64_asan_ubsan_model="PASS" if options.sanitize else "NOT RUN in this invocation",
    x86_64_production_smoke="PASS", rv64_static_compile_and_elf="PASS",
    rv64_execution="NOT RUN: no local qemu-riscv64 or RISC-V binfmt handler",
    hardware="NOT RUN", models_are_driver_evidence=False,
)
(OUT / "summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary))
