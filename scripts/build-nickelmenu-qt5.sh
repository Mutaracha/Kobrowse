#!/usr/bin/env bash
# Build the isolated NickelMenu fork; never package Kobrowse or user config here.
set -euo pipefail
cd "$(dirname "$0")/.."
root=$PWD
release=v0.6.0
upstream=15a95f7e6aa32b053094b062a4157245aecb4cba
sdk=ghcr.io/nicoverbruggen/kobuild@sha256:c5c2c0e4f1ebd5268ea631c89354976ef090fc571e162c294644677c5aedad05
mkdir -p build
work=$(mktemp -d "$root/build/nm-qt5.XXXXXX")
trap 'rm -rf -- "$work"' EXIT
git -C "$work" init -q
git -C "$work" fetch -q --depth 1 https://github.com/pgaskin/NickelMenu "refs/tags/$release"
git -C "$work" checkout -q --detach FETCH_HEAD
[[ $(git -C "$work" rev-parse HEAD) == "$upstream" ]]
git -C "$work" submodule update --init
# pgaskin/NickelMenu master: bc799ebe95a413a4857aa97a88e2b16557e6427f.
# Apply layers separately: the direct-tabs patch builds on the MainNav port.
for patch in qt5-main-nav-base upstream-bc799eb-kfmon qt5-direct-tabs; do
    git -C "$work" apply "$root/integrations/nickelmenu/$patch.patch"
done
"${CONTAINER_ENGINE:-docker}" run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -e PKG_CONFIG_LIBDIR=/tc/qt5/sysroot/usr/lib/pkgconfig:/tc/qt5/sysroot/usr/share/pkgconfig \
    -v "$work:/work" -w /work --entrypoint bash "$sdk" -euc \
    'make -j2 all CFLAGS="-O2 -march=armv7-a -mtune=cortex-a8 -mfpu=neon -mfloat-abi=hard -mthumb -Wno-error=unused-result" CROSS_COMPILE=/tc/qt5/bin/ PKG_CONFIG=pkg-config MOC=/tc/qt5/sysroot/usr/bin/moc VERSION=v0.6.0-direct-tabs-kfmon && make koboroot CROSS_COMPILE=/tc/qt5/bin/ PKG_CONFIG=pkg-config VERSION=v0.6.0-direct-tabs-kfmon'
python3 - "$work/KoboRoot.tgz" "$work/src/libnm.so" <<'PY'
import pathlib, subprocess, sys, tarfile
archive, binary = sys.argv[1:]
expected = {'usr/local/Kobo/imageformats/libnm.so', 'mnt/onboard/.adds/nm/doc'}
with tarfile.open(archive, 'r:gz') as package:
    members = package.getmembers()
    assert {m.name.removeprefix('./') for m in members} == expected and len(members) == len(expected)
    assert all(m.isfile() and m.uid == m.gid == 0 for m in members)
    plugin = next(m for m in members if m.name.endswith('/libnm.so'))
    assert package.extractfile(plugin).read() == pathlib.Path(binary).read_bytes()
header = subprocess.check_output(['readelf', '-h', binary], text=True)
dynamic = subprocess.check_output(['readelf', '-d', binary], text=True)
assert 'ELF32' in header and 'ARM' in header and 'hard-float ABI' in header
assert 'libQt5Widgets.so.5' in dynamic and 'libQt6' not in dynamic
PY
out=build/nickelmenu-qt5-upload
install -Dm644 "$work/KoboRoot.tgz" "$out/.kobo/KoboRoot.tgz"
install -Dm644 doc/integrations/brow.png "$out/.adds/nm/.brow.png"
install -Dm644 doc/integrations/nickelmenu-qt5.md "$out/README.md"
