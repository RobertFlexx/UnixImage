#!/bin/sh
# Build through the public installer so release packages use the same flags as users.
set -eu

target=${1:?Usage: ci-build.sh platform-architecture}
case "$target" in *[!A-Za-z0-9._-]*) exit 2 ;; esac
root=$(CDPATH='' cd -P "$(dirname "$0")/.." && pwd)
cd "$root"

python=${PYTHON:-}
if [ -z "$python" ]; then
    for candidate in python3 python3.15 python3.14 python3.13 python3.12 python3.11; do
        if command -v "$candidate" >/dev/null 2>&1; then python=$candidate; break; fi
    done
fi
[ -n "$python" ] || { echo 'Python 3 is required for CI regression tests.' >&2; exit 1; }

stage="$root/build/$target"
mkdir -p "$stage" "$root/dist"
GUI=${CI_GUI:-yes} DESTDIR="$stage" INSTALL_PREFIX=/usr/local /bin/sh ./install.sh
"$stage/usr/local/bin/uniximage-cli" --version
"$stage/usr/local/bin/uniximage" --version

if command -v xvfb-run >/dev/null 2>&1; then
    xvfb-run -a "$python" -m unittest discover -s tests -v
else
    "$python" -m unittest discover -s tests -v
fi

cp README.md LICENSE "$stage/usr/local/"
tar -czf "$root/dist/uniximage-$target.tar.gz" -C "$stage/usr/local" .
