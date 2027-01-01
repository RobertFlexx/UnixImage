#!/bin/sh
# Include the supported prebuilt Quartz runtime for Intel macOS releases.
# The archive's documented installation root is /usr/local.
set -eu
stage=${1:?Usage: ci-pack-intel-runtime.sh stage-prefix}
: "${CONDA_PREFIX:?Activate the Intel GTK environment first}"
work=$(mktemp -d "${TMPDIR:-/tmp}/uniximage-runtime.XXXXXXXX")
trap 'rm -rf "$work"' 0
trap 'exit 1' HUP INT TERM
runtime="$stage/lib/uniximage-gtk"
installed_runtime=/usr/local/lib/uniximage-gtk
mkdir -p "$runtime"
conda-pack --prefix "$CONDA_PREFIX" --dest-prefix "$installed_runtime" --output "$work/runtime.tar.gz" --force
# Use the packed environment's licenses, package metadata, modules and data.
tar -xzf "$work/runtime.tar.gz" -C "$runtime"
python3 - "$runtime" "$CONDA_PREFIX" "$installed_runtime" <<'PY'
from pathlib import Path
import sys
runtime, old, new = Path(sys.argv[1]), sys.argv[2].encode(), sys.argv[3].encode()
for name in ('loaders.cache', 'immodules.cache'):
    for path in runtime.rglob(name):
        data = path.read_bytes()
        if old in data:
            path.write_bytes(data.replace(old, new))
PY
bundle="$stage/share/applications/UnixImage.app"
for executable in "$stage/bin/uniximage" "$bundle/Contents/MacOS/UnixImage"; do
    # Some conda libraries use @rpath; others have an absolute install name.
    # Point either form at the runtime in the release layout.
    otool -L "$executable" | awk 'NR>1 {print $1}' | while IFS= read -r library; do
        case "$library" in
            "$CONDA_PREFIX"/lib/*) install_name_tool -change "$library" "@rpath/${library#"$CONDA_PREFIX"/lib/}" "$executable" ;;
        esac
    done
    if otool -l "$executable" | grep -Fq "path $CONDA_PREFIX/lib (offset"; then
        install_name_tool -delete_rpath "$CONDA_PREFIX/lib" "$executable"
    fi
    codesign --force --sign - "$executable"
    "$executable" --version
    if otool -L "$executable" | grep -Fq "$CONDA_PREFIX"; then
        echo 'An Intel GUI binary still links to the CI environment.' >&2
        exit 1
    fi
done
codesign --force --sign - "$bundle"
codesign --verify --deep --strict "$bundle"
