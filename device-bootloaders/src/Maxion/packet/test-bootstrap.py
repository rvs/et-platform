#!/usr/bin/env python3
# SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
"""TEST_ONLY: bootstrap executable on /dev/null with forged ioctl snapshots.

No physical endpoint or deterministic seed fixture. Temporary secret artifacts
are never printed, logged, or retained. Production has no test-input option.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import stat
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--bin-dir', type=Path, required=True)
parser.add_argument('--mock-info', type=Path, required=True)
parser.add_argument('--asan-runtime', default='')
args = parser.parse_args()
ctl = args.bin_dir / 'mxpctl'
preload = ':'.join(x for x in (args.asan_runtime, str(args.mock_info)) if x)
base_env = {**os.environ, 'LD_PRELOAD': preload, 'MOCK_BOOTSTRAP_TEST_ONLY': '1'}
linux = Path(__file__).resolve().parent.parent / 'linux'
passed = 0


def success(label):
    global passed
    passed += 1
    print(f'PASS TEST_ONLY {label}', flush=True)


def run(options, expected, env=None):
    p = subprocess.run([str(ctl), 'bootstrap', *map(str, options)],
                       env={**base_env, **(env or {})}, capture_output=True, timeout=5)
    # Diagnostics never include the secret artifact, even on failure.
    assert p.returncode == expected, 'bootstrap exit differs from expected (secret output withheld)'
    assert b'rng-seed =' not in p.stdout + p.stderr, 'seed was logged'
    assert b'Sanitizer' not in p.stderr and b'runtime error:' not in p.stderr, 'sanitizer failure'
    return p


def seed_from_private(path):
    text = path.read_text()
    m = re.search(r'rng-seed\s*=\s*\[([^]]+)\]', text)
    assert m, 'private artifact lacks seed'
    seed = bytes.fromhex(m.group(1))
    assert len(seed) == 32, 'wrong seed size'
    return text, seed


# Restrict accepted inputs before any endpoint access. No stale JSON, inherited
# fd/socket backend, stdout, TUN/packet/timer options or deterministic seed input.
for options in ([], ['--device', '/dev/null'], ['--device', '/dev/null', '--output', '-'],
                ['--fd', '0', '--output', 'not-created.dts'],
                ['--unix', '/TEST_ONLY-nonexistent', '--output', 'not-created.dts'],
                ['--device', '/dev/null', '--output', 'not-created.dts', '--input', 'stale.json'],
                ['--device', '/dev/null', '--output', 'not-created.dts', '--timer'],
                ['--device', '/dev/null', '--output', 'not-created.dts', '--length', '1']):
    run(options, 2)
success('reject stdin/stdout/fd/socket/stale JSON/diagnostic options')

with tempfile.TemporaryDirectory(prefix='TEST_ONLY-bootstrap-') as directory:
    private = Path(directory)
    assert stat.S_IMODE(private.stat().st_mode) == 0o700
    one = private / 'TEST_ONLY-one.dts'
    two = private / 'TEST_ONLY-two.dts'
    # Host getrandom called with real CSPRNG bytes, including interrupt/partial
    # injection; no fixed seed exists anywhere in this test source.
    p = run(['--device', '/dev/null', '--output', one], 0)
    receipt = json.loads(p.stdout)
    assert receipt['ok'] and receipt['snapshots'] == 3 and receipt['seed_bytes'] == 32
    assert receipt['firmware_id'] == [0x12345678, 0x9abcdef0, 0, 1]
    assert receipt['host_nonce'] == [2, 0, 0, 0]
    assert (receipt['role'], receipt['local_state'], receipt['peer_state']) == (0, 1, 0)
    assert stat.S_IMODE(one.stat().st_mode) == 0o600
    text1, seed1 = seed_from_private(one)
    assert '#include "etsoc1-maxion-packet.dts"' in text1
    assert 'esperanto,mxpacket-page-initialized;' in text1
    assert 'esperanto,mxpacket-abi = <1>;' in text1
    assert 'esperanto,mxpacket-fw-id = <0x12345678 0x9abcdef0 0x00000000 0x00000001>;' in text1
    assert 'random.trust_bootloader=on' in text1 and 'maxcpus=1' in text1
    assert 'page-base' not in text1 and 'page-size' not in text1
    run(['--device', '/dev/null', '--output', two], 0, {'MOCK_RANDOM_TEST_ONLY': 'interrupt-partial'})
    text2, seed2 = seed_from_private(two)
    assert seed1 != seed2, 'seeds reused'
    success('private0600 wrappers, canonical properties, fresh32-byte host getrandom')

    # Existing paths and symlinks are never replaced, followed or removed.
    run(['--device', '/dev/null', '--output', one], 1)
    assert one.read_text() == text1, 'existing output overwritten'
    alias = private / 'TEST_ONLY-alias.dts'
    alias.symlink_to(one)
    run(['--device', '/dev/null', '--output', alias], 1)
    assert alias.is_symlink() and one.read_text() == text1
    missing = private / 'missing-parent' / 'TEST_ONLY-out.dts'
    run(['--device', '/dev/null', '--output', missing], 1)
    success('exclusive output refuses existing file/symlink/missing parent')

    mutations = [
        {'MOCK_VERSION': '2'}, {'MOCK_SIZE': '191'}, {'MOCK_ROLE': '1'},
        {'MOCK_LOCAL_STATE': '0'}, {'MOCK_LOCAL_STATE': '3'}, {'MOCK_LOCAL_STATE': '4'}, {'MOCK_LOCAL_STATE': '5'},
        {'MOCK_PEER_STATE': '2'}, {'MOCK_PEER_STATE': '3'}, {'MOCK_PEER_STATE': '5'},
        {'MOCK_FAULT_REASON': '10'}, {'MOCK_FLAGS': '1'}, {'MOCK_FLAGS': '4'}, {'MOCK_RAW_TIME': '1'},
        {'MOCK_READY': '4'}, {'MOCK_READY': '8'}, {'MOCK_READY': '16'}, {'MOCK_RESERVED': '1'},
        {'MOCK_ZERO_FW_ID': '1'}, {'MOCK_ZERO_HOST_NONCE': '1'},
        {'MOCK_TX_SEQUENCE': '1'}, {'MOCK_RX_SEQUENCE': '1'}, {'MOCK_RX_USED': '4'},
        {'MOCK_TX_FREE': '1792'}, {'MOCK_TX_FREE': '3'},
        *({'MOCK_GUEST_CLAIM': '1', 'MOCK_GUEST_WORD': str(k)} for k in range(4)),
        *({field: '1'} for field in ('MOCK_TX_PACKETS', 'MOCK_RX_PACKETS', 'MOCK_TX_BYTES', 'MOCK_RX_BYTES',
                                    'MOCK_TX_FULL', 'MOCK_RX_EMPTY', 'MOCK_RX_SHORT', 'MOCK_FAULTS')),
    ]
    fail_output = private / 'TEST_ONLY-failure.dts'
    for mutation in mutations:
        run(['--device', '/dev/null', '--output', fail_output], 1, mutation)
        assert not fail_output.exists(), 'malformed snapshot produced artifact'
    success(f'all{len(mutations)} malformed/state/identity/claimed/traffic cases rejected')

    # Catch resets/claims on either the double sample or final post-write sample;
    # late failure removes only the producer's private inode, without dumping it.
    for at in ('2', '3'):
        for change in ('firmware', 'nonce', 'state', 'guest', 'fault', 'sequence', 'free'):
            run(['--device', '/dev/null', '--output', fail_output], 1,
                {'MOCK_CHANGE_AT': at, 'MOCK_CHANGE': change})
            assert not fail_output.exists(), 'changed snapshot left boot artifact'
    success('double/final snapshots reject changes; partial outputs discarded')

    run(['--device', '/dev/null', '--output', fail_output], 1, {'MOCK_RANDOM_TEST_ONLY': 'unavailable'})
    before = time.monotonic()
    p = run(['--device', '/dev/null', '--output', fail_output, '--timeout-ms', '50'], 1,
            {'MOCK_RANDOM_TEST_ONLY': 'not-ready'})
    assert time.monotonic() - before < 2 and b'deadline' in p.stderr
    assert not fail_output.exists(), 'uninitialized entropy produced boot artifact'
    # Actual ioctl absence, no shim: /dev/null is not a real endpoint. Fail closed.
    p = subprocess.run([str(ctl), 'bootstrap', '--device', '/dev/null', '--output', str(fail_output)],
                       capture_output=True, timeout=5)
    assert p.returncode == 1 and not fail_output.exists()
    # A normal temp regular file is not accepted as a production device.
    ordinary = private / 'TEST_ONLY-regular-file'
    ordinary.touch()
    run(['--device', ordinary, '--output', fail_output], 1)
    success('no getrandom/ioctl/device fallback; uninitialized entropy deadline')

    # Secret-bearing CPP/DTB artifacts stay in the private temp directory and
    # are never included in assertions/diagnostic output or retained logs.
    dtc = shutil.which('dtc')
    cpp = shutil.which('cpp')
    fdtget = shutil.which('fdtget')
    if dtc and cpp and fdtget:
        def compile_wrapper(path, override=False):
            dts = path.with_suffix('.pp.dts')
            dtb = path.with_suffix('.dtb')
            command = [cpp, '-nostdinc', '-undef', '-x', 'assembler-with-cpp', '-I', str(linux)]
            if override:
                command += ['-DBOOTARGS="earlycon=sbi maxcpus=1 random.trust_bootloader=on"']
            command += [str(path), '-o', str(dts)]
            assert subprocess.run(command, capture_output=True).returncode == 0, 'CPP wrapper failure (details withheld)'
            assert subprocess.run([dtc, '-I', 'dts', '-O', 'dtb', '-o', str(dtb), str(dts)],
                                  capture_output=True).returncode == 0, 'DTC wrapper failure (details withheld)'
            for artifact in (dts, dtb):
                os.chmod(artifact, 0o600)
            def prop(node, name, kind):
                p = subprocess.run([fdtget, '-t', kind, str(dtb), node, name], capture_output=True)
                assert p.returncode == 0, 'missing compiled DT property (details withheld)'
                return p.stdout
            assert prop('/chosen', 'esperanto,mxpacket-abi', 'i').strip() == b'1'
            assert prop('/chosen', 'esperanto,mxpacket-fw-id', 'x').split() == [b'12345678', b'9abcdef0', b'0', b'1']
            assert prop('/chosen', 'esperanto,mxpacket-page-initialized', 'x').strip() == b''
            # fdtget default x values are32-bit cells, so request byte size 'bx'.
            compiled_seed = bytes(int(x, 16) for x in prop('/chosen', 'rng-seed', 'bx').split())
            assert compiled_seed == seed_from_private(path)[1], 'CPP/DTC seed mismatch (values withheld)'
            assert b'random.trust_bootloader=on' in prop('/chosen', 'bootargs', 's')
            assert b'maxcpus=1' in prop('/chosen', 'bootargs', 's')
            assert prop('/packet@30001000', 'reg', 'x').split() == [b'0', b'30001000', b'0', b'1000']
            assert prop('/packet@30001000', 'compatible', 's').strip() == b'esperanto,maxion-packet-v1'
        compile_wrapper(one)
        compile_wrapper(two, override=True)
        success('CPP+DTC canonical packet tree, fixed bounds, chosen metadata+32-byte seed')
    else:
        print('SKIP TEST_ONLY DTC validation (requires cpp/dtc/fdtget)', flush=True)

print(f'{passed} TEST_ONLY bootstrap groups passed; no real endpoint or seed artifact retained')
