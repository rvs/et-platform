#!/usr/bin/env python3
# SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
"""Build/run TEST_ONLY bridge syscall model; no hardware, TUN or deployment.

From this directory:
  python3 -B test-bridge.py --out /unique/OUT
  python3 -B test-bridge.py --out /unique/OUT --sanitize

Linker wrappers intercept only the actual bridge/packet_io call sites, not
sanitizer runtime internals. Each case is a new process. The clock is virtual:
results assert exact calls/order/counters, never host throughput or latency.
Also included in make test/test-sanitize; never a production build input.
"""
import argparse
import json
import os
from pathlib import Path
import shlex
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--sanitize', action='store_true')
parser.add_argument('--cc', default=os.environ.get('HOST_CC', 'cc'))
parser.add_argument('--source', type=Path, help='alternate bridge source for regression controls')
parser.add_argument('--case', action='append', help='run only named cases')
args = parser.parse_args()
directory = Path(__file__).resolve().parent
root = directory.parents[3]
out = args.out.resolve() / 'bridge' / ('sanitize' if args.sanitize else 'normal')
out.mkdir(parents=True, exist_ok=True)
binary = out / 'test-bridge'
flags = ['-std=c11', '-g', '-Wall', '-Wextra', '-Werror', '-Wformat=2', '-Wshadow', '-Wconversion']
if args.sanitize:
    flags += ['-O1', '-fsanitize=address,undefined', '-fno-omit-frame-pointer', '-fno-pie', '-no-pie']
else:
    flags += ['-O2']
if args.source:
    flags += [f'-DMXP_BRIDGE_SOURCE="{args.source.resolve()}"']
command = [*shlex.split(args.cc), *flags, '-I' + str(root / 'et-common-libs/include'),
           '-I' + str(directory), str(directory / 'test-bridge.c'), str(directory / 'packet_io.c'),
           *['-Wl,--wrap=' + name for name in ('clock_gettime', 'poll', 'nanosleep', 'recv', 'send',
                                              '__recv_chk', '__poll_chk')],
           '-o', str(binary)]
(out / 'build-command.txt').write_text(shlex.join(command) + '\n')
subprocess.run(command, check=True)

cases = ['rx-packet', 'rx-tun', 'rx-duplex', 'mixed-in-out', 'readiness-race',
         'out-eagain', 'out-enotconn', 'full-duplex', 'full-unsolicited-in',
         'pressure-packet', 'pressure-tun', 'idle-deadline', 'poll-eintr',
         'poll-eio', 'stop-signal', 'sleep-eintr']
for side in ('packet', 'tun'):
    cases += [f'poll-{fault}-{side}' for fault in ('err', 'nval', 'hup', 'err-in', 'nval-in')]
    cases += [f'hup-data-{side}']
    cases += [f'read-{fault}-{side}' for fault in ('eio', 'enodev', 'emsgsize', 'zero', 'mtu', 'trunc')]
    cases += [f'write-{fault}-{side}' for fault in ('eio', 'enodev', 'emsgsize', 'zero', 'partial')]
env = os.environ.copy()
env['ASAN_OPTIONS'] = 'detect_leaks=1:halt_on_error=1'
env['UBSAN_OPTIONS'] = 'halt_on_error=1:print_stacktrace=1'
for case in args.case or cases:
    assert case in cases, case
    result = subprocess.run([str(binary), case], capture_output=True, env=env, timeout=10)
    (out / f'{case}.stdout').write_bytes(result.stdout)
    (out / f'{case}.stderr').write_bytes(result.stderr)
    assert result.returncode == 0, (case, result.returncode, result.stdout, result.stderr)
    assert b'Sanitizer' not in result.stderr and b'runtime error:' not in result.stderr, result.stderr
    summary = json.loads(result.stdout)
    assert summary['command'] == 'tun-bridge'
    assert 0 <= summary['to_packet_high'] <= 8 and 0 <= summary['to_tun_high'] <= 8
    assert 0 <= summary['to_packet_pending'] <= 8 and 0 <= summary['to_tun_pending'] <= 8
    print(result.stderr.decode().splitlines()[-1], flush=True)
print(f'{len(args.case or cases)} deterministic bridge cases PASS; no hardware/SSH/UART', flush=True)
