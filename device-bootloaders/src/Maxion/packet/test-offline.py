#!/usr/bin/env python3
# SPDX-License-Identifier: (GPL-2.0-only OR BSD-2-Clause)
"""Exercises built tools with inherited local fds only; no hardware or TUN access."""
import argparse
import errno
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--bin-dir', type=Path, required=True)
parser.add_argument('--mock-info', type=Path, required=True)
parser.add_argument('--asan-runtime', default='')
args = parser.parse_args()
CTL, TUN = args.bin_dir / 'mxpctl', args.bin_dir / 'mxp-tun'
preload = ':'.join(x for x in (args.asan_runtime, str(args.mock_info)) if x)
passed = 0


def success(label):
    global passed
    passed += 1
    print(f'PASS {label}', flush=True)


def start(tool, opts, sockets=(), env=None):
    e = os.environ.copy()
    if env:
        e.update(env)
    return subprocess.Popen([str(tool), *map(str, opts)], pass_fds=tuple(s.fileno() for s in sockets),
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=e)


def finish(p, expected=0, timeout=35):
    try:
        out, err = p.communicate(timeout=timeout)
    except BaseException:
        p.kill()
        p.communicate()
        raise
    assert p.returncode == expected, (p.args, p.returncode, out, err)
    assert b'Sanitizer' not in err and b'runtime error:' not in err, err
    return out, err


def pair():
    a, b = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    a.settimeout(5)
    b.settimeout(5)
    return a, b


def pattern(length, seq):
    mask = (1 << 64) - 1
    x = seq ^ (length << 32) ^ 0xd1b54a32d192ed03
    out = bytearray()
    for _ in range(length):
        x ^= x >> 12
        x ^= (x << 25) & mask
        x ^= x >> 27
        out.append(((x * 2685821657736338717) & mask) >> 56)
    if length >= 8:
        out[:8] = seq.to_bytes(8, 'little')
    for i in range(8, min(length, 264)):
        out[i] = i - 8
    return bytes(out)


for tool in (CTL, TUN):
    out, _ = finish(start(tool, ['--help']))
    assert b'No ' in out
success('help without endpoint/TUN access')
for opts in (['sweep'], ['bogus'], ['sweep', '--fd', '0', '--length', '1501'],
             ['recv', '--fd', '0'], ['burst', '--fd', '0', '--stall-ms', '10', '--timeout-ms', '10']):
    p = start(CTL, opts)
    out, err = p.communicate(timeout=3)
    assert p.returncode in (1, 2), (opts, out, err)
success('invalid arguments do not open a default endpoint')

# Actual CLI sweep checked against an independent Python byte-pattern implementation.
a, b = pair()
p = start(CTL, ['sweep', '--fd', a.fileno(), '--timeout-ms', '30000'], [a])
a.close()
for seq in range(1500):
    packet = b.recv(2000)
    assert packet == pattern(seq + 1, seq), (seq, len(packet))
    b.send(packet)
out, _ = finish(p)
b.close()
summary = json.loads(out)
assert summary['checked'] == 1500 and summary['tx_bytes'] == 1125750
success('all binary lengths1..1500 independently verified')

# Both real executable peers, not a Python echo substitute.
a, b = pair()
echo = start(CTL, ['echo', '--fd', b.fileno(), '--count', '1500', '--timeout-ms', '30000'], [b])
client = start(CTL, ['sweep', '--fd', a.fileno(), '--timeout-ms', '30000'], [a])
a.close(); b.close()
finish(client); finish(echo)
success('actual echo server + sweep client')

# Force bounded AF_UNIX socket pressure; initial RX stall is intentional.
a, b = pair()
a.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 2048)
b.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 2048)
echo = start(CTL, ['echo', '--fd', b.fileno(), '--count', '256', '--timeout-ms', '20000'], [b])
client = start(CTL, ['burst', '--fd', a.fileno(), '--count', '256', '--window', '64',
                     '--stall-ms', '100', '--require-backpressure', '--timeout-ms', '20000'], [a])
a.close(); b.close()
out, _ = finish(client); finish(echo)
summary = json.loads(out)
assert summary['checked'] == 256 and summary['eagain'] > 0
success('bidirectional burst under real seqpacket backpressure')

# Reject corrupt and overlength packets without silently accepting/truncating.
for label, payload in [('corruption', b'\xff'), ('oversize', bytes(1501))]:
    a, b = pair()
    p = start(CTL, ['sweep', '--fd', a.fileno(), '--timeout-ms', '1000'], [a]); a.close()
    original = b.recv(2000)
    bad = bytes([original[0] ^ 1]) if label == 'corruption' else payload
    b.send(bad)
    _, err = finish(p, 1); b.close()
    assert (b'integrity mismatch' if label == 'corruption' else b'whole-packet') in err
success('corruption and oversize/truncation rejected')

# Monotonic time bound with a connected, nonresponsive peer.
a, b = pair(); before = time.monotonic()
p = start(CTL, ['sweep', '--fd', a.fileno(), '--timeout-ms', '120'], [a]); a.close()
_, err = finish(p, 1, 3); b.close()
assert time.monotonic() - before < 2 and b'deadline' in err
success('host monotonic no-progress deadline')

# Fault/removal yields a failing exit, not endless automatic reopening.
a, b = pair()
p = start(CTL, ['echo', '--fd', a.fileno(), '--timeout-ms', '1000'], [a]); a.close(); b.close()
finish(p, 1)
success('EOF/hangup is terminal')

# Mock the shared ioctl (not a second ABI), including >53-bit counters.
for role in (0, 1):
    a, b = pair()
    p = start(CTL, ['status', '--fd', a.fileno()], [a], {'LD_PRELOAD': preload, 'MOCK_ROLE': str(role)})
    out, _ = finish(p); a.close(); b.close()
    info = json.loads(out)
    assert info['version'] == 1 and info['size'] == 192 and info['role'] == role
    assert info['tx_packets'] == 1152921504606847099 and len(info['firmware_id']) == 4
    assert info['raw_time_valid'] == (role == 1)
for mutation in ({'MOCK_VERSION': '2'}, {'MOCK_RESERVED': '1'}, {'MOCK_FLAGS': '4'}, {'MOCK_ROLE': '0', 'MOCK_FLAGS': '1'}):
    a, b = pair()
    finish(start(CTL, ['status', '--fd', a.fileno()], [a], {'LD_PRELOAD': preload, **mutation}), 1)
    a.close(); b.close()
a, b = pair()
finish(start(CTL, ['raw-time', '--fd', a.fileno()], [a], {'LD_PRELOAD': preload, 'MOCK_ROLE': '0'}), 1)
a.close(); b.close()
success('shared GET_INFO JSON, raw valid flag, malformed UAPI rejection')

# Explicit QUIESCE then GET_INFO on exactly the same fd. Test audit contains
# only public ioctl op/fd numbers, never bootstrap seed or private data.
with tempfile.TemporaryDirectory(prefix='TEST_ONLY-quiesce-') as tmp:
    audit = Path(tmp) / 'ioctl-audit.txt'
    def events():
        lines = audit.read_text().splitlines() if audit.exists() else []
        audit.unlink(missing_ok=True)
        return [line.split() for line in lines]
    env = {'LD_PRELOAD': preload, 'MOCK_IOCTL_AUDIT_TEST_ONLY': str(audit)}
    for role in (0, 1):
        a, b = pair()
        out, _ = finish(start(CTL, ['quiesce', '--fd', a.fileno()], [a],
                              {**env, 'MOCK_ROLE': str(role), 'MOCK_REQUIRE_QUIESCE_TEST_ONLY': '1'}))
        info = json.loads(out)
        assert len(out.splitlines()) == 1 and info['command'] == 'quiesce' and info['ok']
        assert info['role'] == role and info['local_state'] == 4 and info['ready'] == 8
        assert info['firmware_id'] == [0x12345678, 0x9abcdef0, 0, 1]
        assert info['tx_packets'] == 1152921504606847099
        assert events() == [['Q', str(a.fileno())], ['I', str(a.fileno())]]
        out, _ = finish(start(args.bin_dir / 'test-quiesce', [a.fileno()], [a], {**env, 'MOCK_ROLE': str(role)}))
        ops = events()
        assert [x[0] for x in ops] == ['I', 'Q', 'I', 'Q', 'I'] and len({x[1] for x in ops}) == 1
        a.close(); b.close()
    success('explicit quiesce same-fd GET_INFO JSON; mock idempotence and identity retention')
    for error in (errno.ENOTTY, errno.EIO, errno.ENODEV, errno.EINTR):
        a, b = pair()
        out, err = finish(start(CTL, ['quiesce', '--fd', a.fileno()], [a],
                                {**env, 'MOCK_QUIESCE_ERRNO_TEST_ONLY': str(error)}), 1)
        assert not out and b'QUIESCE failed' in err and events() == [['Q', str(a.fileno())]]
        a.close(); b.close()
    for extra in ({'MOCK_GET_INFO_ERRNO_TEST_ONLY': str(errno.EIO)}, {'MOCK_VERSION': '2'}):
        a, b = pair()
        out, err = finish(start(CTL, ['quiesce', '--fd', a.fileno()], [a], {**env, **extra}), 1)
        assert not out and b'local shutdown may already be complete' in err
        assert events() == [['Q', str(a.fileno())], ['I', str(a.fileno())]]
        a.close(); b.close()
    a, b = pair()
    out, _ = finish(start(CTL, ['status', '--fd', a.fileno()], [a], env))
    assert 'command' not in json.loads(out) and events() == [['I', str(a.fileno())]]
    # Both failing and successful ordinary packet commands must not quiesce on close.
    p = start(CTL, ['sweep', '--fd', a.fileno(), '--timeout-ms', '50'], [a], env)
    finish(p, 1, 3)
    assert events() == []
    a.close(); b.close()
    a, b = pair()
    p = start(CTL, ['echo', '--fd', a.fileno()], [a], env)
    b.send(b'normal exit keeps session'); assert b.recv(2000) == b'normal exit keeps session'
    finish(p); assert events() == []; a.close(); b.close()
    success('quiesce/ioctl/info errors fail without retry; normal commands never quiesce')

# Real read/write call sites: inject driver-style negotiation/full then success.
with tempfile.TemporaryFile() as fd:
    env = {'LD_PRELOAD': preload, 'MOCK_PACKET_FD': str(fd.fileno())}
    out, _ = finish(start(CTL, ['sweep', '--fd', fd.fileno()], [fd], env))
    summary = json.loads(out)
    assert summary['checked'] == 1500 and summary['enotconn'] == 2 and summary['eagain'] >= 2
    for fault in (errno.EIO, errno.ENODEV, errno.EMSGSIZE):
        finish(start(CTL, ['sweep', '--fd', fd.fileno()], [fd], {**env, 'MOCK_ERRNO': str(fault)}), 1)
    finish(start(CTL, ['sweep', '--fd', fd.fileno()], [fd], {**env, 'MOCK_PARTIAL': '1'}), 1)
success('ENOTCONN/EAGAIN bounded retry; EIO/ENODEV/EMSGSIZE/partial-write terminal')

# Diagnostic request sampled by the actual echo executable at receive, synthetic ioctl only.
a, b = pair()
echo = start(CTL, ['echo', '--timer', '--fd', b.fileno(), '--count', '5'], [b], {'LD_PRELOAD': preload})
client = start(CTL, ['timer', '--fd', a.fileno(), '--count', '5', '--interval-ms', '20'], [a])
a.close(); b.close()
out, _ = finish(client); finish(echo)
samples = [json.loads(line) for line in out.splitlines()]
assert len(samples) == 5 and all(s['raw_time_valid'] for s in samples)
assert all(s['host_send_ns'] <= s['raw_time'] <= s['host_recv_ns'] for s in samples)
assert samples[-1]['host_send_ns'] - samples[0]['host_send_ns'] >= 80000000
success('timer diagnostic samples are host-bracketed; no frequency inferred')

with tempfile.TemporaryDirectory() as tmp:
    tmp = Path(tmp)
    data = bytes(range(256)) * 20 + b'\0\xffend'
    input_file, output_file = tmp / 'input.bin', tmp / 'output.bin'
    input_file.write_bytes(data)
    a, b = pair()
    count = (len(data) + 1499) // 1500
    echo = start(CTL, ['echo', '--fd', b.fileno(), '--count', count], [b])
    client = start(CTL, ['file-echo', '--fd', a.fileno(), '--input', input_file, '--output', output_file], [a])
    a.close(); b.close()
    out, _ = finish(client); finish(echo)
    assert not out and output_file.read_bytes() == data
    a, b = pair()
    receive = start(CTL, ['recv', '--fd', b.fileno(), '--bytes', len(data), '--output', output_file], [b])
    send = start(CTL, ['send', '--fd', a.fileno(), '--input', input_file], [a])
    a.close(); b.close()
    finish(send); finish(receive)
    assert output_file.read_bytes() == data
    a, b = pair()
    receive = start(CTL, ['recv', '--fd', a.fileno(), '--bytes', '1', '--output', output_file], [a])
    a.close(); b.send(b'xx'); finish(receive, 1); b.close()
    assert output_file.read_bytes() == b''
    # Explicit named UNIX seqpacket mock: no implicit listening service.
    sock_path = str(tmp / 'mock.sock')
    listener = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    listener.bind(sock_path); listener.listen(1); listener.settimeout(5)
    client = start(CTL, ['burst', '--unix', sock_path, '--count', '3'])
    connection, _ = listener.accept()
    for _ in range(3):
        packet = connection.recv(2000); connection.send(packet)
    finish(client); connection.close(); listener.close()
success('binary file echo/send/recv; exact byte bound; named UNIX mock')

# Pump fake TUN and packet fds. Withhold packet TX drain, but opposite RX must
# continue. Test actual bridge, bounded queue high-water and ordered delivery.
tun_child, tun_peer = pair(); packet_child, packet_peer = pair()
packet_child.setsockopt(socket.SOL_SOCKET, socket.SO_SNDBUF, 2048)
p = start(TUN, ['--packet-fd', packet_child.fileno(), '--tun-fd', tun_child.fileno(),
                '--duration-ms', '5000'], [tun_child, packet_child])
tun_child.close(); packet_child.close()
payloads = [i.to_bytes(8, 'little') + bytes([i]) * 1492 for i in range(16)]
for payload in payloads:
    tun_peer.send(payload)
time.sleep(.08)
packet_peer.send(b'\x45opposite-RX-while-TX-full')
assert tun_peer.recv(2000) == b'\x45opposite-RX-while-TX-full'
for payload in payloads:
    assert packet_peer.recv(2000) == payload
p.send_signal(signal.SIGTERM)
out, _ = finish(p)
summary = json.loads(out)
assert summary['packet_tx'] == 16 and summary['packet_rx'] == 1
assert summary['tx_eagain'] > 0 and summary['to_packet_high'] == 8
assert summary['to_packet_pending'] == 0 and summary['to_tun_pending'] == 0
tun_peer.close(); packet_peer.close()
success('TUN pump bounded8 queue; opposite RX serviced under TX-full')

for mtu, size in [(1500, 1501), (1000, 1001)]:
    a, b = pair(); c, d = pair()
    p = start(TUN, ['--packet-fd', a.fileno(), '--tun-fd', c.fileno(), '--mtu', mtu], [a, c])
    a.close(); c.close(); d.send(bytes(size))
    _, err = finish(p, 1); b.close(); d.close()
    assert b'exceeds MTU' in err
success('TUN pump over-MTU packets rejected, never truncated')

# Deadline remains bounded even when neither mock endpoint moves.
a, b = pair(); c, d = pair()
before = time.monotonic()
p = start(TUN, ['--packet-fd', a.fileno(), '--tun-fd', c.fileno(), '--duration-ms', '120'], [a, c])
a.close(); c.close(); out, _ = finish(p, 0, 3)
assert time.monotonic() - before < 2 and json.loads(out)['packet_tx'] == 0
b.close(); d.close()
success('TUN finite host deadline, no automatic /dev/net/tun')
print(f'{passed} offline test groups passed; no hardware/SSH/UART/network configuration')
