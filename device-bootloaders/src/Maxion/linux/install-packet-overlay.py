#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Install the tracked built-in driver and shared core in a dedicated Linux tree."""
from pathlib import Path
import hashlib
import shutil
import sys

here = Path(__file__).resolve().parent
src, out = map(lambda p: Path(p).resolve(), sys.argv[1:3])
repo = here.parents[3]
baseline = Path('/tmp/mx/repro').resolve()
if src == baseline or baseline in src.parents or out == baseline or baseline in out.parents:
    sys.exit('Refusing to modify immutable /tmp/mx/repro baseline')
if out == src or src in out.parents:
    sys.exit('Packet build requires a separate out-of-tree output directory')
version = (src / 'Makefile').read_text()
if not all(v in version.splitlines() for v in ('VERSION = 6', 'PATCHLEVEL = 12', 'SUBLEVEL = 112')):
    sys.exit('Packet overlay is pinned to Linux 6.12.112')
dest = src / 'drivers/misc/et_mx_packet'
dest.mkdir(exist_ok=True)
files = {p.name: p for p in (here / 'packet-driver').iterdir() if p.is_file()}
# The shared core is copied verbatim, NOT reimplemented inside the kernel overlay.
shared = repo / 'et-common-libs'
for name in ('abi.h', 'api.h', 'core.h', 'uapi.h', 'discovery.h', 'netdev.h'):
    relative = f'include/transports/mxpacket/{name}'
    p = shared / relative
    if not p.is_file():
        sys.exit(f'ABI/core input missing: {p}; wait for the shared ABI component')
    files[p.name] = p
for name, p in sorted(files.items()):
    shutil.copyfile(p, dest / name)
for relative, line in (
    ('drivers/misc/Kconfig', 'source "drivers/misc/et_mx_packet/Kconfig"'),
    ('drivers/misc/Makefile', 'obj-$(CONFIG_ET_MX_PACKET) += et_mx_packet/'),
):
    p = src / relative
    text = p.read_text()
    if line not in text.splitlines():
        p.write_text(text + '\n' + line + '\n')
out.mkdir(parents=True, exist_ok=True)
(out / 'packet-overlay.sha256').write_text(''.join(
    f'{hashlib.sha256(p.read_bytes()).hexdigest()}  {p}\n' for _, p in sorted(files.items())))
