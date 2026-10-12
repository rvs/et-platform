# SSH into the running Maxion Linux session

**Historical session — ended October 11, 2026.** The separate 9front bring-up
cleanly fenced and replaced this Linux/SSH session. The
[October 12 soc5 hardware check](MailboxPacketSoc5HeadlessReadiness.md) found
the old holder closed and packet endpoint terminal. The instructions below
describe the earlier handoff, not currently available SSH access. Do not reuse
its keys/bootstrap for a new guest or try to warm-rearm the retired session.

**October 11, 2026, 11:37:27 PDT (`2026-10-11T11:37:27-07:00`).**
The user-requested SSH setup was added to the
[existing native-IP session](MailboxPacketNativeUserSession.md), **without
rebooting, restaging, reflashing or changing either packet driver**.
Linux and the SSH server were left running. This is a dated handoff, not a
continuing-state guarantee or production security certification.

This is not a copy-and-run recipe for every server. The later
[aifoundry3 readiness survey](MailboxPacketAifoundry3Readiness.md) records
its different kernel, shared-card policy and firmware/console/recovery gates.
The [aifoundry1 two-card survey](MailboxPacketAifoundry1Readiness.md) additionally
identifies card 1's required memory relocation and shared-driver/instance isolation.

## Connect

On **esperanto-soc5**:

```sh
sudo ssh-maxion

# Or run a command:
sudo ssh-maxion 'uname -a'
```

Root can omit `sudo`. The helper is `/usr/local/bin/ssh-maxion`; it enters
host namespace `maxion-user` and authenticates as `root@192.0.2.2` with a
dedicated key. It does not change primary routes, bridge/NAT the connection,
accept new host keys automatically, or enable SSH agent/port forwarding.
`exit` or Ctrl-D safely ends this **SSH child shell**, unlike exiting the
original serial PID1 shell.

For an operator already authorized to SSH to the host from another machine:

```sh
ssh -t root@esperanto-soc5 ssh-maxion
```

The guest remains `192.0.2.2`; the host peer remains `192.0.2.1`. The original
UART console remains available on esperanto-flash `/dev/ttyUSB3`, with only
one reader allowed. All UART readers were released at this handoff.

## Authentication and runtime setup

- Server: **Dropbear 2026.94**, static RV64GC/LP64D, linked against verified
  **musl 1.2.6**, listening only on **`192.0.2.2:22`**.
- Public-key authentication is enabled. Password/PAM authentication, X11,
  agent, TCP and Unix-socket forwarding are compiled out. Debug tracing,
  inetd mode, compression and SFTP-server support are disabled. Upstream
  modern crypto and normal account/shell/key-file permission checks remain.
- A new Ed25519 server key was generated on the running guest using its
  initialized RNG. A separate Ed25519 client key was generated on the host.
  Neither private key was printed, served over HTTP, committed, or included
  in a kernel/initramfs/build artifact.
- The server public key was obtained over the trusted UART before SSH use.
  The helper requires that pinned key with `StrictHostKeyChecking=yes` and
  `HostKeyAlias=maxion-user`, without using the user's/global SSH config.
  Its fingerprint is
  `SHA256:vSa/bJ124+nk6/VPkM9MauLIFvCAqDEFv7Cla2ZPDxA`.
- The previously absent guest account database now has root UID/GID0,
  `/root`, `/bin/sh`, and an unusable `!!` password marker, **not an empty
  password**. Minimal group/shell/files-only lookup configuration and
  `/etc/motd` were added. Devpts is mounted for interactive terminals.
- Guest `/root/.ssh` and `/etc/dropbear` are root-owned0700; authorized keys
  and the host private key are root-owned0600. Host client credentials and
  pinned known-hosts data are under root-owned0700
  `/root/mxp-ssh-user.f9tmV1/`; the client private key is mode0600.
- The daemon PID file/logs are `/run/maxion-ssh/dropbear.pid` and
  `/run/maxion-ssh/server.log`. The observed listener PID was153; never act
  on that historical PID without checking the live process.

The guest server, configuration and host key live in the **RAM filesystem**.
They do not survive a fresh guest boot. No boot automation was added, and
the current session must not be warm-rearmed. A future fresh boot requires a
new approved setup and independently verified host-key pin, not disabling
host-key checking.

## Verified checks

- Key-authenticated command execution as root, correct kernel/hostname and
  one online Linux CPU0.
- A real interactive SSH shell with a working `/dev/pts/*` terminal, and a
  normal shell exit without affecting PID1.
- An unauthorized key rejected; password/keyboard-interactive-only attempts
  rejected with only public-key authentication advertised.
- Remote TCP forwarding rejected.
- SSH listener and session processes hold **no packet-control fd**. Original
  PID1 fd6 and the original host control holder fd9 remain retained.
- Legacy SCP upload/download of 65,536 bytes each way matched byte-for-byte
  and SHA-256 `7daca2095d0438260fa849183dfc67faa459fdf4936e1bc91eec6b281b27e4c2`.
  The host's **OpenSSH8.2p1** uses legacy SCP by default and rejects `scp -O`;
  that failed attempt is preserved. Newer clients may need `-O`, but **SFTP
  is not installed**. The `ssh-maxion` helper itself is an SSH client wrapper,
  not an SCP wrapper.
- Both native endpoints remained UP/UP with the same October10 identities
  and zero faults. Primary host interfaces/MTUs/MACs/addresses/routes were
  unchanged; no SDK allocation or OTA occurred.
- The temporary HTTP listener used only to transfer public binaries/config
  was gone before handoff. Files and their manifest were hash-checked on the
  guest before execution; no private key was in that public directory.

Two setup observation failures are retained rather than hidden: an initial
configuration invocation with an outer fd6 redirection failed its precondition
before writing configuration; inspection confirmed the original control owner
and unchanged files. Configuration then completed without that redirection.
The **server launch child** explicitly closed inherited control descriptors.
Also, BusyBox `netstat` lacks `-p`; the already-started server was verified with
`netstat -lnt` and real SSH, not restarted because of that observation failure.

## Preserve the existing shutdown and memory rules

**No SDK allocations/workloads, OTA, card reset or competing Linux boot while
this session owns memory.** SSH is convenient access, not a memory reservation.
Keep the one-CPU/native-polling limits and existing high idle-CPU caveat.

When finished, coordinate shutdown with the operator. Close SSH sessions and
stop the SSH service; then use the **original serial PID1 shell** for guest
`mxpctl quiesce --fd 6`, followed by the retained host holder's local QUIESCE,
receipt checks, descriptor closure and approved STOP/recovery sequence in the
[session handoff](MailboxPacketNativeUserSession.md#ownership-and-eventual-shutdown).
An SSH shell intentionally does **not** inherit fd6. Do not attempt to
substitute SSH disconnect, daemon exit or interface-down for either fence.

## Artifacts and reproduction

Public evidence/build root:
`/var/lib/shelley/work/mx-packet/ssh-user-20261011.7YTN6q/`
(pointer: `current-ssh-user-run`). Keep host private keys outside any evidence
export; do not copy the whole host credential directory into a build/archive.

| Deployed executable | SHA-256 |
|---|---|
| `/usr/sbin/dropbear` | `14f6652301a01283d2c3db92992a64891f9f1591172e72752b7cc5d27104e196` |
| `/usr/bin/dropbearkey` | `b2455598d0a1ca18d7cbe4fce87ce034efe0e9ca4be43f285304053992a82602` |
| `/usr/bin/scp` | `f2d24dc54d73d2a0ffb9cd5ca1b2460189a409124b06f43fa0b636d0e5664dba` |

Only **`build/musl-production/artifacts/`** supplied deployed binaries.
Earlier debug-enabled/glibc candidates were not deployed. Official Dropbear
and musl release archives, signatures, signing keys, verification logs,
pristine sources, licensing notices, exact build commands/options, static ELF
checks and native offline tests are retained under `build/`.
Key provenance is the upstream HTTPS sites, not independent out-of-band
authentication. The builds are static ET_EXEC, not static PIE; this does not
qualify broader network exposure.

Other public receipts: `deploy/SHA256SUMS`, `guest-transfer.log`,
`guest-configure-with-owner.log` (public host key only), `guest-start.log`,
`ssh-tests.json`, `ssh-interactive-pty.*`, negative authentication/forwarding
logs, `ssh-runtime-checks.out`, `ssh-scp-roundtrip-legacy.*`,
`ssh-host-final.out`, `final-packet-status.json`, `handoff-time` and the
empty `final-uart-users.log`. Neither the packet ABI nor the qualified
firmware, host module, guest Image or initramfs bytes changed.
