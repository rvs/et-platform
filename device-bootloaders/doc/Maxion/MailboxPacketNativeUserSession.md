# Live native-IP session for the user

**Historical session — ended October 11, 2026.** A separate task completed
both local fences, closed the owners and replaced Linux with 9front. See the
[October 12 soc5 check](MailboxPacketSoc5HeadlessReadiness.md). The fd6/fd9,
console and SSH instructions below belong to the retired Linux session;
they do not describe the current guest.

**Operator handoff: October 10, 2026, 22:10:38 PDT
(`2026-10-10T22:10:38-07:00`).** At the user's explicit request, Maxion Linux
was booted with a fresh packet session and **left running**, not fenced/stopped.
This supersedes the earlier 18:14 stopped-state snapshot, not its historical
[qualification evidence](MailboxPacketNativeNetdevQualification.md).
This is a dated observation, not a continuing-state guarantee or a memory lock.

**October 11 SSH addition:** the same running session now also supports
`sudo ssh-maxion` from esperanto-soc5, with key-only authentication and a pinned
host key. See [SSH access and handoff](MailboxPacketNativeSsh.md). No reboot
was performed; the original serial PID1/control owner remains intact.

## Use the link

On **esperanto-flash**, attach to the now-free Maxion UART:

```sh
picocom -b 115200 -f n -y n -d 8 -p 1 /dev/ttyUSB3
```

Press Enter for the existing root shell. On **Maxion Linux**:

```sh
ping 192.0.2.1
```

Ctrl-C stops ping. Detach picocom with **Ctrl-A, then Ctrl-X**.
**Do not use `exit` or Ctrl-D on the PID1 shell, or close its fd6.**
Only one UART reader may attach at a time. `/etc/maxion-link.txt` contains
the session reminder.

For the reverse direction, on **esperanto-soc5**:

```sh
sudo ip netns exec maxion-user ping 192.0.2.2
```

| Endpoint | Network context | Interface/address |
|---|---|---|
| Maxion Linux | Guest root namespace | `mxp0`, `192.0.2.2`, peer `192.0.2.1/32` |
| Host Linux | Host namespace `maxion-user` | `mxp0`, `192.0.2.1`, peer `192.0.2.2/32` |

The host's `etmx0` was moved down into that namespace and renamed `mxp0`.
This is an isolated point-to-point IPv4 link, **not Internet access** and not
an address assigned in the host's primary namespace. Both contexts contain
only loopback and the native NIC, with peer-only routes, no default route,
uplink, forwarding or test NAT. Host namespace IPv6 is disabled; guest
CONFIG_IPV6=n. MTU is 1500. Primary host interfaces, MTUs, MACs, addresses
and routes match the saved pre-boot snapshots.

## What was checked

- The exact previously qualified host module (`d44f202…`), guest Image
  (`27324b9…`) and initramfs (`24ca362…`) were reused without source changes.
  No firmware reflash or DKMS source-registration change was made.
- Fresh cold one-boot ARM, initialized page/capability and fresh private
  trusted bootstrap; all three identity groups differ from both prior boots.
- Guest Linux **6.12.112-etsoc1-maxion**, online Linux CPU **0 only**;
  both native endpoints use 250-us polling and retain default software features.
  OpenSBI parks the other harts; their hardware release bits do not mean SMP
  Linux is running.
- Both native control probes passed gate63 before their permanent control
  owners were established.
- Guest-to-host ping: **4/4** ordinary and **4/4** 1472-byte payload replies.
  Host-to-guest: **4/4** 1472-byte payload replies. All had zero loss.
  Healthy matching UP/UP control snapshots with zero faults were verified
  again after traffic and bootstrap-file retirement.
- The guest's built-in, down/unaddressed `dummy0` initially failed the strict
  root-namespace check. That failed preflight was retained. After verifying
  it was the unused virtual dummy device, the operator removed only `dummy0`
  and resumed with separately recorded evidence.
- The one-use secret wrapper/DTB disk copies were removed after successful
  boot and completion of all staging readers; the original private staging
  DTB was restored byte-identically, mode0600. This was disk-only cleanup:
  it did not fence, reset, restage or stop the live session. No secure-erasure
  claim covers historical/RAM copies. Never reuse an activated bootstrap DT.
- All four UARTs were free at handoff. No TUN bridge, SDK workload or
  automatic recovery/reset service was started.

This session does not repeat the throughput/CPU qualification. The same 250-us
policy previously had substantial idle cost: about **60% of one host logical
CPU** and **19% of the guest CPU**. Indefinite service and silent-peer detection
remain unqualified.

## Ownership and eventual shutdown

**Exclusive card memory remains required for the entire live session.**
Linux/OpenSBI occupy host-allocator memory and OTA scratch space. Do not run
SDK allocations/workloads, OTA, another boot launcher or card reset while this
session is live. The ordinary idle guard is not a persistent reservation.

The guest PID1 shell holds packet-control **fd6**. On the host, the reviewed
root-only control holder retains **fd9**, independently of the SSH connections
used for setup:

- Root/control directory: `/root/mxp-user-link.tkSzf6`
- tmux socket: `mxp-user-KKSuih`, session: `maxion-user`
- Controller label: `boot-a` within this new directory; not the older test boot.

Do not kill/restart the holder or delete its directory. Its `state` command is
local bookkeeping, not proof of healthy transport; status must also be checked.
For operator inspection on the host:

```sh
D=/root/mxp-user-link.tkSzf6
sudo python3 "$D/host-control.py" request "$D" boot-a status
```

When the user is finished, coordinate shutdown with the operator:

1. Stop user traffic and account for children inheriting guest fd6.
2. On the guest, explicitly run `mxpctl quiesce --fd 6` and inspect success.
3. On the host, use the **existing** holder:
   `python3 "$D/host-control.py" request "$D" boot-a quiesce`.
   Require successful completion and `local_fence_confirmed:true`.
4. Only after both local fences, close guest fd6 and explicitly request host
   `close`; confirm the holder has exited. Never treat link-down, fd-close,
   namespace deletion or a peer's fence as the other local fence.
5. Only then perform approved `et-maxion stop`/maintenance and the reviewed
   default-off/default-SKIP recovery before returning to ordinary SDK use.

A failed or pending request is **not** permission to retry/reset/continue;
inspect `state`/`result` and stop on ambiguity. A quiesced v1 session cannot be
rearmed by warm Linux relaunch or link up.

Public receipts and the original failed preflight are under
`/var/lib/shelley/work/mx-packet/user-link-20261010.KKSuih/`, located by
`current-user-link-run`. See `boot-a/link-ready.json`,
`boot-a/final-live-status.json`, ping outputs, `network-snapshots/`,
`network-comparison.json`, `boot-a/private-cleanup.json`, `handoff-time`
and the empty `handoff-uart-users.log`. Private boot inputs are not repository
artifacts or user instructions.
