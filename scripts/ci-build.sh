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
if [ "$target" = macos-x86_64 ] && [ -n "${CONDA_PREFIX:-}" ]; then
    # Conda-forge's Intel GTK is a native Quartz build. Both installed GUI
    # entry points can resolve the runtime carried in the release archive.
    GUI_LDFLAGS='-Wl,-headerpad_max_install_names -Wl,-rpath,@executable_path/../lib/uniximage-gtk/lib -Wl,-rpath,@executable_path/../../../../../lib/uniximage-gtk/lib'
    export GUI_LDFLAGS
fi
GUI=yes DESTDIR="$stage" INSTALL_PREFIX=/usr/local /bin/sh ./install.sh --windows-tools
"$stage/usr/local/bin/uniximage-cli" --version
"$stage/usr/local/bin/uniximage" --version

export UNIXIMAGE_REQUIRE_WINDOWS_TESTS=1
export PATH="/usr/X11R7/bin:/usr/X11R6/bin:$PATH"
if command -v xvfb-run >/dev/null 2>&1; then
    xvfb-run -a "$python" -m unittest discover -s tests -v
elif command -v Xvfb >/dev/null 2>&1 && [ -z "${DISPLAY:-}" ]; then
    xvfb_dir=$(mktemp -d "${TMPDIR:-/tmp}/uniximage-xvfb.XXXXXXXX")
    Xvfb -displayfd 3 -screen 0 1024x768x24 -nolisten tcp 3>"$xvfb_dir/display" >"$xvfb_dir/log" 2>&1 &
    xvfb_pid=$!
    stop_xvfb() { kill "$xvfb_pid" 2>/dev/null || :; wait "$xvfb_pid" 2>/dev/null || :; rm -rf "$xvfb_dir"; }
    trap stop_xvfb 0
    trap 'exit 1' HUP INT TERM
    attempt=0
    while [ ! -s "$xvfb_dir/display" ] && [ "$attempt" -lt 100 ]; do
        kill -0 "$xvfb_pid" 2>/dev/null || break
        sleep .1
        attempt=$((attempt + 1))
    done
    [ -s "$xvfb_dir/display" ] || { cat "$xvfb_dir/log" >&2; exit 1; }
    DISPLAY=":$(cat "$xvfb_dir/display")" "$python" -m unittest discover -s tests -v
    stop_xvfb
    trap - 0 HUP INT TERM
else
    "$python" -m unittest discover -s tests -v
fi

if [ "$target" = macos-x86_64 ] && [ -n "${CONDA_PREFIX:-}" ]; then
    sh scripts/ci-pack-intel-runtime.sh "$stage/usr/local"
fi
mkdir -p "$stage/usr/local/share/doc/uniximage"
cp README.md LICENSE "$stage/usr/local/share/doc/uniximage/"
tar -czf "$root/dist/uniximage-$target.tar.gz" -C "$stage/usr/local" .
