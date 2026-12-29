#!/bin/sh
# SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
# SPDX-License-Identifier: MIT
# Repackage one known Debian 12 CI build for an opt-in mask test. No installation.
set -eu
if [ "$#" -ne 3 ]; then
    echo "usage: sh make-mask-deb.sh ORIGINAL.deb MASK2-LIBGALLIUM.so NEW_DIR" >&2
    exit 2
fi
test "$(id -u)" != 0
orig=$(realpath -e -- "$1")
patch=$(realpath -e -- "$2")
mkdir -- "$3"
cd "$3"
verify() {
    test "$(sha256sum "$1" | cut -c1-64)" = "$2"
}
verify "$orig" e398c2dfd14001e1c44cc3f36c7bfc5955262b33c4e7777fd5195c8b7af53259
verify "$patch" fe519c82a1e56b53122e9c6576b8c3ef3b5965e0d98c50f77a2da30de6d5d344
dpkg-deb -R "$orig" package
cp "$patch" mask2.so
strip --remove-section=.comment --remove-section=.note --strip-unneeded mask2.so
verify mask2.so d42dc981df9df91946d681666ebb6e38779a07504fda0ead39514ce0d1382257
lib=usr/lib/i386-linux-gnu/poulsback/libgallium-poulsback-26.3.3.so
verify "package/$lib" a06e22a33841257e580d8bd931ef657cde65c6315032bbcc8573e38387dd8717
(
    cd package
    md5sum -c DEBIAN/md5sums
    install -m 644 ../mask2.so "$lib"
    sed -i '/^Version:/a X-Poulsback-Local-Patch: mask2-169b26f' DEBIAN/control
    sed -i 's/^Installed-Size: 20530$/Installed-Size: 20534/' DEBIAN/control
    cut -c35- DEBIAN/md5sums | xargs md5sum > checks
    mv checks DEBIAN/md5sums
    md5sum -c DEBIAN/md5sums
)
dpkg-deb --root-owner-group -Zxz -z3 --build package mask2.deb
dpkg-deb -f mask2.deb Package Version Architecture X-Poulsback-Local-Patch
sha256sum mask2.deb "package/$lib"
