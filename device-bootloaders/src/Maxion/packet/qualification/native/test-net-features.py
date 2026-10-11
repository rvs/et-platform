#!/usr/bin/env python3
"""Offline only: all operational syscalls compiled through TEST_ONLY models."""
import argparse
import errno
import shlex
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
checks = 0

def run(tool, flavor, scenario, args):
    exe = BINS / "test-only" / f"{flavor}-net-{tool}-model"
    env = dict(os.environ, MXP_SCENARIO_TEST_ONLY=scenario,
               ASAN_OPTIONS="detect_leaks=1:halt_on_error=1", UBSAN_OPTIONS="halt_on_error=1")
    p = subprocess.run([str(exe), *args], env=env, capture_output=True, text=True, timeout=10)
    assert p.returncode in (0, 1), (tool, scenario, p.returncode, p.stderr)
    assert "Sanitizer" not in p.stderr and "runtime error" not in p.stderr, p.stderr
    r = json.loads(p.stdout)
    assert r["test_only"] and r["ok"] == (p.returncode == 0), (scenario, r)
    return p, r

features_bad = {
    "socket_error": errno.EACCES, "no_interface": errno.ENODEV, "zero_index": errno.EPROTO,
    "hw_error": errno.EIO, "ethernet": errno.EPROTOTYPE, "flags_error": errno.EIO,
    "mtu_error": errno.EIO, "small_mtu": errno.EPROTO, "large_mtu": errno.EPROTO,
    "features_unavailable": errno.EOPNOTSUPP, "features_error": errno.EPERM,
    "too_many_blocks": errno.EOVERFLOW, "zero_blocks": errno.EPROTO, "wrong_cmd": errno.EPROTO,
    "close_error": errno.EINTR,
}
names_unavailable = {
    "sset_unavailable": errno.EOPNOTSUPP, "sset_error": errno.EIO, "sset_missing": errno.EOPNOTSUPP,
    "sset_cmd": errno.EPROTO, "sset_reserved": errno.EPROTO, "sset_mask": errno.EPROTO,
    "too_many_names": errno.EOVERFLOW, "names_over_blocks": errno.EOVERFLOW, "zero_names": errno.EOVERFLOW,
    "strings_unavailable": errno.EOPNOTSUPP, "strings_error": errno.EIO,
    "strings_cmd": errno.EPROTO, "strings_set": errno.EPROTO, "strings_len": errno.EPROTO,
}
args_features = ["--interface", "mxp0"]
bad_args_features = [
    [], ["--interface"], ["--interface", "mxp1"], ["--interface", "etmx0"],
    ["--interface", ""], ["--device", "/TEST_ONLY/no-device"],
    args_features + ["--write"], args_features + ["--set", "gro", "off"],
]
for flavor in (["sanitize"] if options.sanitize else ["host"]):
    with (OUT / f"net-features-{flavor}-receipts.jsonl").open("w") as log:
        for scenario in ["pass", "up", "min_mtu", "few_names", "nonterminated_name"]:
            p, r = run("features", flavor, scenario, args_features)
            assert p.returncode == 0 and r["features_valid"] and r["names_valid"] and not r["names_errno"], r
            assert r["identity_ioctl_calls"] == 4 and r["feature_ioctl_calls"] == 3
            assert r["block_count"] == 2 and len(r["blocks"]) == 2 and len(r["features"]) == 64
            assert r["features"][0]["active"] and r["features"][0]["available"] and not r["features"][0]["immutable"]
            assert r["features"][1]["active"] and not r["features"][1]["available"] and r["features"][1]["immutable"]
            assert r["features"][63]["active"] and r["features"][63]["available"]
            if scenario == "few_names":
                assert r["name_count"] == 2 and r["features"][63]["name"] is None
            if scenario == "nonterminated_name":
                assert r["features"][0]["name"] == "a" * 32
            log.write(json.dumps(dict(scenario=scenario, receipt=r)) + "\n"); checks += 1
            if scenario == "pass":
                (OUT / f"net-features-{flavor}-pass.json").write_text(json.dumps(r, indent=2) + "\n")
        for scenario, error in features_bad.items():
            p, r = run("features", flavor, scenario, args_features)
            assert p.returncode == 1 and r["errno"] == error, (scenario, r)
            log.write(json.dumps(dict(scenario=scenario, receipt=r)) + "\n"); checks += 1
        for scenario, error in names_unavailable.items():
            p, r = run("features", flavor, scenario, args_features)
            assert p.returncode == 0 and r["features_valid"] and not r["names_valid"] and r["names_errno"] == error, (scenario, r)
            assert len(r["features"]) == 64 and all(v["name"] is None for v in r["features"])
            assert r["feature_write_calls"] == r["network_setup_calls"] == 0
            log.write(json.dumps(dict(scenario=scenario, receipt=r)) + "\n"); checks += 1
        for args in bad_args_features:
            p, r = run("features", flavor, "pass", args)
            assert p.returncode == 1 and r["errno"] == errno.EINVAL
            assert r["identity_ioctl_calls"] == r["feature_ioctl_calls"] == 0
            log.write(json.dumps(dict(args=args, receipt=r)) + "\n"); checks += 1
    print(f"features {flavor}: read-only masks/names/MTU/bounds/argument matrix PASS")

artifacts = [
    (BINS / "rv64" / "mxp-net-features", 243),
    (BINS / "host" / "mxp-net-features", 62),
    (BINS / "test-only" / "rv64-net-features-model", 243),
    (BINS / "test-only" / "host-net-features-model", 62),
]
for path, machine in artifacts:
    data = path.read_bytes()
    assert data[:6] == b"\x7fELF\x02\x01" and struct.unpack_from("<H", data, 18)[0] == machine
    phoff = struct.unpack_from("<Q", data, 32)[0]
    phsize, phnum = struct.unpack_from("<HH", data, 54)
    types = [struct.unpack_from("<I", data, phoff + i * phsize)[0] for i in range(phnum)]
    assert 2 not in types and 3 not in types
    if path.name == "mxp-net-features":
        assert b"MXP_SCENARIO_TEST_ONLY" not in data
        assert "model_" not in subprocess.check_output(["nm", str(path)], text=True)
    checks += 1
p = subprocess.run([*shlex.split(os.environ.get("HOST_CC", "cc")), "-std=c11",
                    "-fsyntax-only", str(HERE / "mxp-net-features.c")],
                   capture_output=True, text=True)
assert p.returncode == 0, p.stderr
checks += 1
with (OUT / "net-features-production-smoke.jsonl").open("w") as log:
    for args_bad in bad_args_features:
        env = dict(os.environ, MXP_SCENARIO_TEST_ONLY="pass")
        p = subprocess.run([str(BINS / "host" / "mxp-net-features"), *args_bad], env=env,
                           capture_output=True, text=True, timeout=10)
        r = json.loads(p.stdout)
        assert p.returncode == 1 and not r["test_only"] and r["errno"] == errno.EINVAL
        assert r["identity_ioctl_calls"] == r["feature_ioctl_calls"] == 0
        assert not r["features_valid"] and r["feature_write_calls"] == r["network_setup_calls"] == 0
        log.write(json.dumps(dict(args=args_bad, receipt=r)) + "\n"); checks += 1
print("x86_64/RV64 static ELF, production hook exclusion, host argument-only smoke PASS")
summary = dict(checks=checks, model_mode="sanitize" if options.sanitize else "host",
               features_model="PASS", asan_ubsan="PASS" if options.sanitize else "NOT RUN in this invocation",
               x86_64_production_compile_elf_smoke="PASS", rv64_static_compile_elf="PASS",
               rv64_execution="NOT RUN: no local emulator/binfmt",
               hardware_or_network_access="NONE: operational model syscalls never forwarded",
               actual_interface_or_ethtool_queries="NOT RUN")
(OUT / "features-summary.json").write_text(json.dumps(summary, indent=2) + "\n")
print(json.dumps(summary))

