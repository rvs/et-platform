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
parser.add_argument('--legacy-source', type=Path, help='compiled original source: compare all default traces/JSON')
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
           *['-Wl,--wrap=' + name for name in ('clock_gettime', 'poll', 'ppoll', 'nanosleep', 'recv', 'send',
                                              '__recv_chk', '__poll_chk', '__ppoll_chk')],
           '-o', str(binary)]
(out / 'build-command.txt').write_text(shlex.join(command) + '\n')
subprocess.run(command, check=True)

production = out / 'mxp-tun-args'
prod_command = [*shlex.split(args.cc), *[flag for flag in flags if not flag.startswith('-DMXP_BRIDGE_SOURCE=')],
                '-I' + str(root / 'et-common-libs/include'), '-I' + str(directory),
                str(args.source.resolve() if args.source else directory / 'mxp-tun.c'),
                str(directory / 'packet_io.c'), '-o', str(production)]
subprocess.run(prod_command, check=True)

cases = ['rx-packet', 'rx-tun', 'rx-duplex', 'mixed-in-out', 'readiness-race',
         'out-eagain', 'out-enotconn', 'full-duplex', 'full-unsolicited-in',
         'pressure-packet', 'pressure-tun', 'idle-deadline', 'poll-eintr',
         'poll-eio', 'stop-signal', 'sleep-eintr']
for side in ('packet', 'tun'):
    cases += [f'poll-{fault}-{side}' for fault in ('err', 'nval', 'hup', 'err-in', 'nval-in')]
    cases += [f'hup-data-{side}']
    cases += [f'read-{fault}-{side}' for fault in ('eio', 'enodev', 'emsgsize', 'zero', 'mtu', 'trunc')]
    cases += [f'write-{fault}-{side}' for fault in ('eio', 'enodev', 'emsgsize', 'zero', 'partial')]
base_cases = cases.copy()
cases += ['default-' + case for case in base_cases]
cases += ['zero-rx-packet', 'zero-rx-tun', 'zero-out-eagain', 'sleep-retry', 'sleep-fault',
          'sleep-deadline', 'window-idle', 'window-out', 'window-race', 'window-enotconn',
          'window-eintr', 'window-ppoll-eintr', 'poll-enosys', 'sleep-enosys',
          'sleep-interrupted-deadline', 'renew-packet', 'renew-tun', 'renew-idle-packet', 'renew-flush']
for prefix in ('n50-', 'n100-', 'n250-', 'n10000-'):
    cases += [prefix + case for case in ('rx-packet', 'out-eagain', 'idle-deadline',
                                        'window-idle', 'window-out')]
env = os.environ.copy()
env['ASAN_OPTIONS'] = 'detect_leaks=1:halt_on_error=1'
env['UBSAN_OPTIONS'] = 'halt_on_error=1:print_stacktrace=1'
if not args.source:
    invalid = ['1', '49', '10001', '-1', '18446744073709551616', '', 'abc', '50x', '50.0']
    for value in invalid + [None]:
        cli = ['--active-poll-us'] + ([] if value is None else [value])
        result = subprocess.run([str(production), *cli], capture_output=True, env=env, timeout=10)
        assert result.returncode == 2, (cli, result)
        assert b'Sanitizer' not in result.stderr and b'runtime error:' not in result.stderr
        (out / f'args-invalid-{invalid.index(value) if value is not None else "missing"}.stderr').write_bytes(result.stderr)
    result = subprocess.run([str(production), '--help'], capture_output=True, env=env, timeout=10)
    assert result.returncode == 0 and b'--active-poll-us' in result.stdout
    print('10 invalid active-poll-us arguments and explicit help PASS', flush=True)

control = None
if args.legacy_source:
    assert not args.source, 'cannot combine --source and --legacy-source'
    control = out / 'test-bridge-original'
    control_command = [part for part in command if part != str(binary)]
    control_command += [str(control), f'-DMXP_BRIDGE_SOURCE="{args.legacy_source.resolve()}"']
    (out / 'original-build-command.txt').write_text(shlex.join(control_command) + '\n')
    subprocess.run(control_command, check=True)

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
    if control and case.startswith(('default-', 'zero-')):
        original_case = case.replace('zero-', 'default-', 1) if case.startswith('zero-') else case
        original = subprocess.run([str(control), original_case], capture_output=True, env=env, timeout=10)
        (out / f'original-{case}.stdout').write_bytes(original.stdout)
        (out / f'original-{case}.stderr').write_bytes(original.stderr)
        assert original.returncode == 0, (case, original)
        # Exact virtual timing, syscall trace, packet order, stats and exit.
        assert original.stdout == result.stdout and original.stderr == result.stderr, case
    print(result.stderr.decode().splitlines()[-1], flush=True)
if control:
    print('compiled original/default syscall traces and JSON identical for all selected default cases', flush=True)
print(f'{len(args.case or cases)} deterministic bridge cases PASS; no hardware/SSH/UART', flush=True)
