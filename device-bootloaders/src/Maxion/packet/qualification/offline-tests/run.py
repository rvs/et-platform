#!/usr/bin/env python3
"""Offline native checks only. Never opens any physical packet device."""
import argparse
import json
import pathlib
import subprocess
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--mock', required=True, type=pathlib.Path)
parser.add_argument('--prod', required=True, type=pathlib.Path)
args = parser.parse_args()
mock = args.mock.resolve()
prod = args.prod.resolve()
checks = 0

def run(cmd, expected, stage=None):
    global checks
    p = subprocess.run([str(x) for x in cmd], capture_output=True, text=True, timeout=3)
    assert p.returncode == expected, (cmd, p.returncode, p.stdout, p.stderr)
    r = json.loads(p.stdout)
    assert r['ok'] is (expected == 0), r
    if stage: assert r['stage'] == stage, r
    if expected == 0:
        assert r['gate_mask'] == 31 and r['checked'] == 1 and r['successful_valid_writes'] == 1, r
        assert len(r['snapshots']) == 7, r
        assert r['snapshots']['before']['rx_short'] == r['snapshots']['after']['rx_short'] == 5, r
    checks += 1
    print('OFFLINE PASS', cmd[1:], 'expected_exit', expected)

for role in ('host', 'guest'):
    for case in ('pass', 'tx_eagain'): run([mock, case, role], 0, 'complete')
failures = {
    'baseline_pending':'preflight', 'wrong_role':'preflight', 'zeroidentity':'preflight',
    'wrongflag':'preflight', 'reserved':'preflight', 'wrongversion':'preflight',
    'wrongstates':'preflight', 'unknownready':'preflight', 'terminalpoll':'preflight',
    'exclusive_success':'exclusive', 'zero_accept':'tx-bounds', 'oversize_accept':'tx-bounds',
    'short_consumes':'short-rx', 'short_counter':'short-rx', 'efault_consumes':'efault-rx',
    'reopen_consumes':'close-reopen', 'nodechange':'close-reopen',
    'identitychange':'wait-echo', 'corrupt':'full-rx', 'partialtx':'send-one',
    'extrarx':'wait-echo', 'deadline':'exclusive'
}
for role in ('host', 'guest'):
    for case, stage in failures.items(): run([mock, case, role], 1, stage)
run([prod], 1, 'arguments')
run([prod, '--device', 'relative', '--role', 'host', '--timeout-ms', '10'], 1, 'arguments')
run([prod, '--device', '/TEST_ONLY/not-a-device', '--role', 'bad', '--timeout-ms', '10'], 1, 'arguments')
for timeout in ('0', '-1', '+1', '600001', '10x'):
    run([prod, '--device', '/TEST_ONLY/not-a-device', '--role', 'host', '--timeout-ms', timeout], 1, 'arguments')
assert checks == 56, checks
print(f'OFFLINE PASS: {checks} API model/argument checks')
print('Offline simulation/PROT_NONE pipe checks ONLY; no actual packet API verified.')
