#!/bin/sh
# Build the small FAT/WIM utilities on systems whose repositories lack them.
# Source hashes match the corresponding upstream releases used by Homebrew.
set -eu
prefix=${WINDOWS_TOOLS_PREFIX:-$HOME/.local}
case "$prefix" in /*) ;; *) echo 'WINDOWS_TOOLS_PREFIX must be absolute.' >&2; exit 2 ;; esac
work=$(mktemp -d "${TMPDIR:-/tmp}/uniximage-deps.XXXXXXXX")
trap 'rm -rf "$work"' 0
trap 'exit 1' HUP INT TERM
export PATH="$prefix/bin:$PATH"
make_tool='make'
if command -v gmake >/dev/null 2>&1; then make_tool='gmake'; fi

fetch_source() {
    output=$1 url=$2 expected=$3
    if command -v curl >/dev/null 2>&1; then
        curl --proto '=https' -fSL --retry 2 --connect-timeout 15 --max-time 180 -o "$output" "$url"
    elif command -v fetch >/dev/null 2>&1; then
        fetch -o "$output" "$url"
    else
        ftp -o "$output" "$url"
    fi
    if command -v sha256sum >/dev/null 2>&1; then actual=$(sha256sum "$output" | awk '{print $1}')
    elif command -v sha256 >/dev/null 2>&1; then actual=$(sha256 -q "$output")
    else actual=$(shasum -a 256 "$output" | awk '{print $1}')
    fi
    [ "$actual" = "$expected" ] || { echo "SHA-256 mismatch for $output" >&2; exit 1; }
}

if ! command -v mformat >/dev/null 2>&1 || ! command -v mcopy >/dev/null 2>&1; then
    echo '[UnixImage] Building mtools 4.0.51'
    cd "$work"
    fetch_source mtools.tar.gz https://ftp.gnu.org/gnu/mtools/mtools-4.0.51.tar.gz 368d0b601724513f14feed232c4deba0cf24167fdab58dd5eb3f5938e42fb817
    tar -xzf mtools.tar.gz
    cd mtools-4.0.51
    ./configure --prefix="$prefix" --disable-floppyd --without-x
    "$make_tool" -j 2
    "$make_tool" install
fi

if ! command -v wimlib-imagex >/dev/null 2>&1; then
    echo '[UnixImage] Building wimlib 1.14.5'
    if ! command -v pkg-config >/dev/null 2>&1; then
        if command -v pkgconf >/dev/null 2>&1; then PKG_CONFIG=$(command -v pkgconf); export PKG_CONFIG
        else echo 'Install pkg-config or pkgconf before building wimlib.' >&2; exit 1
        fi
    fi
    cd "$work"
    fetch_source wimlib.tar.gz https://wimlib.net/downloads/wimlib-1.14.5.tar.gz 84221a3abd5b91228f15f8e6065c335a336237b5738197b75bf419eea561a194
    tar -xzf wimlib.tar.gz
    cd wimlib-1.14.5
    if [ "$(uname -s)" = OpenBSD ]; then
        # OpenBSD has utimensat(AT_SYMLINK_NOFOLLOW) but no lutimes(). The
        # preceding modern timestamp path handles symlinks on this system.
        awk '
          /if \(fd < 0 && !lutimes\(path, times\)\)/ {
              print "#ifndef __OpenBSD__"
              print
              if (getline <= 0) exit 1
              print
              print "#endif"
              found=1
              next
          }
          { print }
          END { if (!found) exit 1 }
        ' src/unix_apply.c > src/unix_apply.c.new
        mv src/unix_apply.c.new src/unix_apply.c
    fi
    # FAT32 installer generation does not need NTFS or FUSE mount support.
    ./configure --prefix="$prefix" --disable-shared --without-ntfs-3g --without-fuse
    "$make_tool" -j 2
    "$make_tool" install
fi
command -v mformat && command -v mcopy && command -v wimlib-imagex
