#!/bin/sh
# vmactions' minimal NetBSD image excludes base-system X11 distribution sets.
set -eu
export PATH="/usr/pkg/bin:/usr/pkg/sbin:/usr/X11R7/bin:$PATH"
if [ "$(uname -s):$(uname -r):$(uname -m)" != 'NetBSD:11.1:amd64' ]; then
    echo 'This CI setup is pinned to the official NetBSD 11.1 amd64 sets.' >&2
    exit 1
fi
if [ ! -f /usr/X11R7/lib/libX11.so.7 ] || [ ! -x /usr/X11R7/bin/Xvfb ]; then
    work=$(mktemp -d /tmp/uniximage-xsets.XXXXXXXX)
    trap 'rm -rf "$work"' 0
    trap 'exit 1' HUP INT TERM
    base=https://cdn.NetBSD.org/pub/NetBSD/NetBSD-11.1/amd64/binary/sets
    install_set() {
        file=$1 expected=$2
        if ! ftp -q 60 -o "$work/$file" "$base/$file"; then
            ftp -q 60 -o "$work/$file" "https://ftp.NetBSD.org/pub/NetBSD/NetBSD-11.1/amd64/binary/sets/$file"
        fi
        [ "$(cksum -a SHA512 -q "$work/$file")" = "$expected" ] || { echo "Invalid checksum for $file" >&2; exit 1; }
        tar -xJpf "$work/$file" -C /
        rm "$work/$file"
    }
    install_set xbase.tar.xz b977c87c7ed4b51c8faf4b2ee6758bb182bba89ff906bfead20c0936b8dfb5d679a46f22b8f0bc0c1b71ba4055049c3cf4c9512d7d21399115244f8b5e0d8542
    install_set xcomp.tar.xz 756617fc6609dfa2e1f107ed9c44eb52896f7deef2b21ffed879436b971ffcfdf47e24c1284c571290012f714a1bc15cbc4dd143830c077223d036b6bda68ff5
    install_set xetc.tar.xz ab18a2e3035b63ff13cfd14f31a7baf37bc604f122287c10a301b58f582b1dca415d75ae3717d46953f1c492be6839b2d778fae793c42f0cd47fb351538db17e
    install_set xfont.tar.xz 5600dda78652b4e0af3f79929f16b014a9e1b182808310bd98ecfbcd8ed43ebe57d6d54c33cc73da6bfd7fd27480954d6ff8f40138893e2f01b09cdb3d0db52c
    install_set xserver.tar.xz 2f6c6ab0448bc051868236977fcfd5f993c0c446fced0d1578fc9fe6ee991e9539156250d3c40f06e8a057bd25c66c41b79f4e8b5ba0d9f673ec01328431b50c
fi
if ! command -v pkgin >/dev/null 2>&1; then pkg_add -u pkgin; fi
mirrors=$(sed -n 's/^PKG_PATH=//p' /etc/pkg_install.conf)
if [ -n "$mirrors" ]; then
    printf '%s\n' "${mirrors%%;*}" > /usr/pkg/etc/pkgin/repositories.conf
fi
pkgin -y update
# pkgsrc's default p7zip build links 7z to the limited 7za executable.
# The modern 7-zip package provides 7zz with ISO and UDF support.
if ! pkgin -y install 'gtk3+' pkgconf python313 7-zip mtools wimlib; then
    [ ! -f /var/db/pkgin/pkg_install-err.log ] || cat /var/db/pkgin/pkg_install-err.log >&2
    exit 1
fi
