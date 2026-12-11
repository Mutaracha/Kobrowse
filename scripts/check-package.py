#!/usr/bin/env python3
"""Validate the Kobo test update without extracting it."""
import re
import sys
import tarfile

CORE_MEMBER = 'mnt/onboard/.adds/kobrowse/lib/libkobrowse-core-v1.so'
VERSION_MEMBER = 'mnt/onboard/.adds/kobrowse/version'
EXPECTED = {
    VERSION_MEMBER,
    CORE_MEMBER,
    'usr/local/Kobo/imageformats/libkobrowse.so',
    'mnt/onboard/.adds/nm/kobrowse',
    'mnt/onboard/.adds/kobrowse/uninstall',
    'mnt/onboard/.adds/kobrowse/i18n/kobrowse_en.qm',
}


def check(path, plugin_path=None, core_path=None, build_number=None):
    with tarfile.open(path, 'r:gz') as archive:
        members = archive.getmembers()
        names = [m.name.removeprefix('./') for m in members]
        if len(names) != len(set(names)) or set(names) != EXPECTED:
            raise ValueError('unexpected or duplicate archive members: ' + repr(names))
        for member in members:
            if not member.isfile() or member.uid != 0 or member.gid != 0 or member.mode != 0o644:
                raise ValueError('invalid type, ownership or mode: ' + member.name)
            data = archive.extractfile(member).read()
            name = member.name.removeprefix('./')
            if name.endswith('.so'):
                # ELF32, little-endian, ARM, shared object.
                if (len(data) < 20 or data[:6] != b'\x7fELF\x01\x01'
                        or data[16:20] != b'\x03\x00\x28\x00'):
                    raise ValueError('plugin is not an ARM ELF32 shared object')
                built_path = core_path if name == CORE_MEMBER else plugin_path
                if built_path is not None:
                    with open(built_path, 'rb') as plugin:
                        if data != plugin.read():
                            raise ValueError('packaged plugin differs from freshly built plugin')
            elif name.endswith('/nm/kobrowse'):
                if b'touch /tmp/kobrowse.open' not in data:
                    raise ValueError('missing NickelMenu entry')
            elif name.endswith('/kobrowse_en.qm'):
                if len(data) <= 16 or not data.startswith(bytes.fromhex('3cb86418caef9c95cd211cbf60a1bddd')):
                    raise ValueError('invalid Qt translation catalogue')
            elif name == VERSION_MEMBER:
                if not re.fullmatch(rb'(?:local|[0-9]+)\n', data):
                    raise ValueError('invalid build number in version file')
                if build_number is not None and data != (build_number + '\n').encode('ascii'):
                    raise ValueError('packaged version does not match build number')
            elif not data:
                raise ValueError('empty uninstall marker')


if __name__ == '__main__':
    try:
        if len(sys.argv) not in (2, 3, 4, 5):
            raise ValueError('usage: check-package.py PACKAGE [BUILT_BOOTSTRAP [BUILT_CORE [BUILD_NUMBER]]]')
        check(*sys.argv[1:])
    except (OSError, tarfile.TarError, ValueError) as exc:
        print('Package check failed:', exc, file=sys.stderr)
        sys.exit(1)
    print('Package OK:', sys.argv[1])
