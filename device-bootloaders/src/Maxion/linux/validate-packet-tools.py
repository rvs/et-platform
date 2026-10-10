#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Validate and snapshot only the two static RV64 packet executables."""
import hashlib
import os
from pathlib import Path
import stat
import struct
import sys

NAMES = ("mxpctl", "mxp-tun")
MAX_BYTES = 16 * 1024 * 1024


def static_rv64(data):
    if len(data) < 64:
        raise ValueError("truncated ELF header")
    header = struct.unpack_from("<16sHHIQQQIHHHHHH", data)
    ident, kind, machine, version, entry, phoff, _, flags, ehsize, phsize, phnum, *_ = header
    if ident[:7] != b"\x7fELF\x02\x01\x01":
        raise ValueError("requires ELF64 little-endian version 1")
    if machine != 243 or version != 1 or kind not in (2, 3):
        raise ValueError("requires a RISC-V executable (not a host binary/object)")
    if flags & ~7 or (flags & 6) == 6:
        raise ValueError("unsupported RV64 ABI flags (RVE/TSO/quad float)")
    if ehsize != 64 or phsize != 56 or not 0 < phnum <= 4096:
        raise ValueError("invalid program header dimensions")
    if phoff < 64 or phoff + phsize * phnum > len(data):
        raise ValueError("program headers outside file")
    executable_entry = False
    for i in range(phnum):
        ptype, pflags, offset, address, _, filesz, memsz, _ = struct.unpack_from(
            "<IIQQQQQQ", data, phoff + i * phsize)
        if offset > len(data) or filesz > len(data) - offset:
            raise ValueError("segment outside file")
        if ptype == 3:  # PT_INTERP
            raise ValueError("dynamic interpreter is forbidden")
        if ptype == 1:  # PT_LOAD
            if memsz < filesz:
                raise ValueError("invalid load segment")
            executable_entry |= bool(pflags & 1 and filesz and
                                     address <= entry < address + filesz)
        if ptype == 2:  # Static PIE may have PT_DYNAMIC, but no DT_NEEDED.
            if filesz % 16:
                raise ValueError("invalid dynamic table")
            terminated = False
            for pos in range(offset, offset + filesz, 16):
                tag, _ = struct.unpack_from("<qQ", data, pos)
                if tag == 1:
                    raise ValueError("dynamic library dependency is forbidden")
                terminated |= tag == 0
            if not terminated:
                raise ValueError("unterminated dynamic table")
    if not executable_entry:
        raise ValueError("entry is not in an executable file-backed load segment")


def snapshot(source, destination):
    # No symlink, FIFO, device or unbounded file. Stage exactly the validated
    # bytes so a concurrent tools rebuild cannot replace them before cpio reads.
    fd = os.open(source, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW | os.O_NONBLOCK)
    with os.fdopen(fd, "rb") as stream:
        metadata = os.fstat(stream.fileno())
        if not stat.S_ISREG(metadata.st_mode) or not 0 < metadata.st_size <= MAX_BYTES:
            raise ValueError("requires a bounded regular file")
        if not metadata.st_mode & 0o111:
            raise ValueError("input is not executable")
        data = stream.read(MAX_BYTES + 1)
    if len(data) != metadata.st_size:
        raise ValueError("file changed/truncated during snapshot")
    static_rv64(data)
    destination.write_bytes(data)
    destination.chmod(0o755)
    os.utime(destination, ns=(metadata.st_atime_ns, metadata.st_mtime_ns))
    return hashlib.sha256(data).hexdigest()


def main():
    if len(sys.argv) != 3:
        sys.exit("usage: validate-packet-tools.py INPUT_DIRECTORY STAGING_DIRECTORY")
    source, destination = map(Path, sys.argv[1:])
    try:
        for name in NAMES:
            digest = snapshot(source / name, destination / name)
            print(f"{digest}  {source / name}")
    except (OSError, ValueError, struct.error) as error:
        sys.exit(f"Invalid packet tool {name}: {error}")


if __name__ == "__main__":
    main()
