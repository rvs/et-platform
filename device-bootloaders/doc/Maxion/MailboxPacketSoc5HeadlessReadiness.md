# Soc5 headless-readiness hardware checks

**October 12, 2026, 07:58:50 PDT (`2026-10-12T07:58:50-07:00`).**
The user authorized hardware testing on esperanto-soc5 after the
[UART-free design review](MailboxPacketHeadlessPlan.md). The parent performed
bounded, nonmutating device checks, without using either UART.
**This is not a UART-free Linux boot or SSH qualification.**

## Unexpected ownership change

The October 10–11 Linux/SSH session had already been deliberately replaced by
the separate 9front bring-up on **October 11, 2026**:

- Its guest QUIESCE returned `ok:true`, `ready:12`.
- Its host holder completed QUIESCE with matching identities, then explicitly
  closed. The public receipts are dated approximately **21:52 PDT**.
- The subsequent 9front handoff, **22:39 PDT**, left a single-core, volatile
  RAM-root kernel running, without networking/SSH.

These facts come from the other task's preserved receipts and handoff, not a
fresh serial inspection. The current inspection found the old holder socket
absent, its `CONTROL_CLOSED_AFTER_FENCE` log, and the old native interface
without carrier. The old `ssh-maxion` wrapper does not access 9front.
Do not replay the retired bootstrap or attempt warm rearming.

The 9front RAM session was **not stopped or overwritten**. Its shell/userland
liveness was not independently retested here. No active `/dev/et*` or card BAR
file holders were found before/after the bounded checks; that does **not**
release the running guest's memory to SDK allocators.

## Actual device results

| Check | Result |
|---|---|
| Target | `esperanto-soc5`, sole ET BDF `0000:01:00.0`, bound to `ET` |
| Host kernel | `5.15.140-release-94a7f6a-81353a4` |
| Existing packet/native parameters | `Y/Y`, 250-us poll setting; unchanged |
| New open of retired packet endpoint | Rejected with **EPIPE (32)**; no fd acquired |
| Existing `DM_CMD_MAXION_CTL/STATUS` | **3/3 successful** decoded responses |
| Management observations | Advancing raw `mtime`; all other decoded boot-status fields stable |
| Device ownership after checks | No open management, operations, packet or BAR file holders |
| Host networking | Same addresses/routes/interface configuration, excluding expiring address lifetimes |
| UART, reset, STOP/START, staging, flash, driver replacement | **None performed** |

The three management open/request/close intervals measured on the actual host
were **0.899082, 0.754409 and 1.614145 ms**. Each SP response reported 23 us.
These tiny samples establish responsiveness, not latency characterization.
Each request had a two-second response deadline and released its management fd.
The recorded interval from passed preflight to successful completion was
approximately 0.849 seconds, excluding earlier setup and SSH connection time.

The management path remained accessible **with the old packet transport
already fenced and its original Linux guest replaced**. This supports using
management as an independent observation path. It does **not** implement or
validate a freshness-bound receipt of a new guest's completed fence. Existing
boot markers and hardware hart-release bits are not Linux/SSH readiness or
online-CPU evidence. No new timer calibration or callback tracing was done.

The installed module file still hashed to
`d44f202ca9eed9064a738ce4aa814c0b006c4f2222e4af87620cd17adcef7279`;
the loaded module reported srcversion `6D21E2F0E560F8667ABBFC4`.
The installed management tool was hash-matched to the reviewed source before
issuing only STATUS. No BAR mapping or speculative SRAM probe was performed.

## Preserved failed preparations and limits

The first metadata probe used the nonexistent parameter name
`mx_packet_native`; the actual name is `mx_packet_netdev`. The subsequent
historical-holder query found no socket, and a bounded discovery bundle
containing the old SSH invocation returned 124 without SSH success.
These are retained, not counted as successful runtime checks.

An initial test script incorrectly expected a new open to permit cached status
on a retired endpoint. It stopped at the failed open before any management
request. Source review confirmed that **cached terminal GET_INFO requires an
already-retained fd; new opens are rejected**. The corrected, separate negative
open test explicitly observed EPIPE, then ran the management checks. The failed
script/result remain preserved; there was no reopen/rearm workaround.

No private keys, seeds or activated DTs were inspected/copied. No SSH, ping,
traffic, fresh Linux boot, new PID1, boot-ticket, OTA, power-failure or headless
shutdown test passed in this run: those tests were not available in this state.

## Next boundary

The headless ticket, autonomous initramfs, lifecycle refresh and independent
completion receipt remain **unimplemented**. They require offline
implementation/review before fresh hardware qualification.

OS-changing tests also require an intentional handoff from the running 9front
RAM session; replacing it loses that session's volatile contents. The hardware
testing authorization is accepted, but this newly discovered ownership conflict
must not be silently treated as an idle Linux test board. Both aifoundry1 cards
were untouched.

## Evidence

Public run:
`/var/lib/shelley/work/mx-packet/soc5-headless-hw-20261012.GxwCNb/`
(pointer `current-soc5-headless-test-run`).

`read-only-hardware-check-v2.{py,jsonl,rc,stderr}`, `summary.json`,
`SHA256SUMS`, initial discovery/failure logs, copied **public** prior
quiesce/closure receipts and `final-uart-users.log` record the result.
Earlier 9front evidence:
`/var/lib/shelley/work/9front-riscv64-lab/evidence/maxion/`;
its handoff is `docs/MAXION.md` in that repository.
