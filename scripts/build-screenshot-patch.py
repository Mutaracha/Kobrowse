#!/usr/bin/env python3
"""Build a standalone, firmware-specific screenshot path patch and rollback."""
import argparse
import gzip
import hashlib
import io
from pathlib import Path
import struct
import tarfile

STOCK_SHA256 = '0e8e8ac3414a620d3386e60afcf4ccbf4ad3b8fdec8aeb5b553b01697966ec52'
OLD = b'/mnt/onboard/screen_%1.png'
NEW = b'/mnt/onboard/kobrowse_scr/screen_%1.png'
MEMBER = './usr/local/Kobo/libnickel.so.1.0.0'


def patch(stock):
    if hashlib.sha256(stock).hexdigest() != STOCK_SHA256:
        raise ValueError('Expected original libnickel from Kobo Libra 2 firmware 4.38.23852')
    out = bytearray(stock)
    # Append the replacement literal in the padding after the read-only LOAD.
    # Both LOAD sizes must cover it; the next LOAD starts at file offset 0x162143c.
    segment = 0x54
    end = 0x162092c
    literal = NEW + b'\0'
    if any(out[end:end + len(literal)]) or end + len(literal) > 0x162143c:
        raise ValueError('Unexpected ELF segment padding')
    out[end:end + len(literal)] = literal
    struct.pack_into('<II', out, segment + 16, end + len(literal), end + len(literal))
    # Static initialization: ldr r0, [pc, #0x28]; movs r1, #length;
    # add r0, pc (PC = 0x6bfd26). Retarget only this QString initializer.
    pc = 0x6bfd26
    assert struct.unpack_from('<I', stock, 0x6bfd44)[0] + pc == 0x13ecc60
    assert stock[0x13ecc60:0x13ecc60 + len(OLD) + 1] == OLD + b'\0'
    assert stock[0x6bfd1a:0x6bfd1c] == bytes((len(OLD), 0x21))
    struct.pack_into('<I', out, 0x6bfd44, end - pc)
    out[0x6bfd1a] = len(NEW)
    return bytes(out)


def package(path, payload):
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open('wb') as raw, gzip.GzipFile(filename='', fileobj=raw, mode='wb', mtime=0) as zipped:
        with tarfile.open(fileobj=zipped, mode='w') as archive:
            member = tarfile.TarInfo(MEMBER)
            member.mode = 0o775
            member.size = len(payload)
            archive.addfile(member, io.BytesIO(payload))
    with tarfile.open(path, 'r:gz') as archive:
        if archive.getnames() != [MEMBER] or archive.extractfile(MEMBER).read() != payload:
            raise ValueError(f'Package verification failed: {path}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('library', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    stock = args.library.read_bytes()
    patched = patch(stock)
    package(args.output / 'install' / 'KoboRoot.tgz', patched)
    package(args.output / 'rollback' / 'KoboRoot.tgz', stock)


if __name__ == '__main__':
    main()
