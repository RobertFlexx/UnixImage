#!/bin/sh
# Build as the invoking user; elevate only the installation step if necessary.
# Compiler and pkg-config flags are intentionally split into shell words.
# shellcheck disable=SC2086,SC2046
set -eu
set -f

DEFAULT_SOURCE_REF=main
SOURCE_REF=${UNIXIMAGE_REF:-$DEFAULT_SOURCE_REF}
REMOTE_SOURCE=no
[ -z "${UNIXIMAGE_REF:-}" ] || REMOTE_SOURCE=yes
INSTALL_PREFIX=${INSTALL_PREFIX:-/usr/local}
DESTDIR=${DESTDIR:-}
CC=${CC:-cc}
CPPFLAGS=${CPPFLAGS:-}
CFLAGS=${CFLAGS--O2}
LDFLAGS=${LDFLAGS:-}
GUI_LDFLAGS=${GUI_LDFLAGS:-}
LDLIBS=${LDLIBS:-}
GUI=${GUI:-auto}
WINDOWS_TOOLS=no
platform=$(uname -s)
architecture=$(uname -m)

step() { printf '\n[UnixImage] %s\n' "$*"; }
fail() { printf '\n[UnixImage] %s\n' "$*" >&2; exit 1; }
usage() {
    cat <<'HELP'
UnixImage installer

  ./install.sh                  Install GTK3 GUI when available and the CLI
  ./install.sh --gui            Require the GUI
  ./install.sh --cli-only       Install only the CLI
  ./install.sh --windows-tools  Install the Windows ISO utilities if needed
  ./install.sh --prefix PATH    Install in an absolute directory
  ./install.sh --ref TAG        Build from a GitHub tag, branch, or commit

Environment: GUI=auto|yes|no, INSTALL_PREFIX, DESTDIR, UNIXIMAGE_REF,
             CC, CPPFLAGS, CFLAGS, LDFLAGS, GUI_LDFLAGS, LDLIBS, PKG_CONFIG, TMPDIR.
HELP
}
while [ "$#" -gt 0 ]; do
    case "$1" in
        --help|-h) usage; exit 0 ;;
        --gui) GUI=yes ;;
        --cli-only) GUI=no ;;
        --windows-tools) WINDOWS_TOOLS=yes ;;
        --prefix)
            [ "$#" -ge 2 ] || fail '--prefix requires an absolute path'
            INSTALL_PREFIX=$2; shift ;;
        --ref)
            [ "$#" -ge 2 ] || fail '--ref requires a tag, branch, or commit'
            SOURCE_REF=$2; REMOTE_SOURCE=yes; shift ;;
        *) fail "Unknown option: $1 (use --help)" ;;
    esac
    shift
done
case "$GUI" in auto|yes|no) ;; *) echo 'GUI must be auto, yes, or no' >&2; exit 1 ;; esac
case "$INSTALL_PREFIX" in /*) ;; *) echo 'INSTALL_PREFIX must be absolute' >&2; exit 1 ;; esac
case "$DESTDIR" in ''|/*) ;; *) echo 'DESTDIR must be absolute' >&2; exit 1 ;; esac
case "$SOURCE_REF" in ''|.*|*[!A-Za-z0-9._-]*) fail 'Invalid source ref' ;; esac
SOURCE_DIR=
if [ "$REMOTE_SOURCE" = no ] && [ -f "$0" ]; then
    candidate_source=$(CDPATH='' cd -P "$(dirname "$0")" && pwd)
    [ ! -f "$candidate_source/uniximage.c" ] || SOURCE_DIR=$candidate_source
fi

step "Installing on $platform ($architecture)"
printf '  Destination: %s\n  GUI: %s\n' "$DESTDIR$INSTALL_PREFIX" "$GUI"

# mkdir is POSIX; mktemp and its options differ across Unix implementations.
build_dir=
cleanup() { [ -z "$build_dir" ] || rm -rf "$build_dir"; }
trap cleanup 0
trap 'exit 1' HUP INT TERM
n=0
while [ "$n" -lt 100 ]; do
    candidate=${TMPDIR:-/tmp}/uniximage-build-$$-$n
    if (umask 077 && mkdir "$candidate") 2>/dev/null; then
        build_dir=$(CDPATH='' cd -P "$candidate" && pwd)
        break
    fi
    n=$((n + 1))
done
[ -n "$build_dir" ] || { echo 'Cannot create build directory' >&2; exit 1; }

download() {
    url=$1 destination=$2
    if command -v curl >/dev/null 2>&1; then
        curl --fail --location --silent --show-error --retry 3 --output "$destination" "$url"
    elif command -v fetch >/dev/null 2>&1; then
        fetch -o "$destination" "$url"
    elif command -v wget >/dev/null 2>&1; then
        wget -q -O "$destination" "$url"
    elif command -v ftp >/dev/null 2>&1; then
        ftp -o "$destination" "$url"
    else
        fail 'Install curl, fetch, or wget, or run the installer from a source checkout.'
    fi
}

if [ -z "$SOURCE_DIR" ]; then
    step "Downloading source ($SOURCE_REF)"
    SOURCE_DIR=$build_dir
    download "https://raw.githubusercontent.com/RobertFlexx/UnixImage/$SOURCE_REF/uniximage.c" "$SOURCE_DIR/uniximage.c"
    [ -s "$SOURCE_DIR/uniximage.c" ] || fail 'The source download is empty.'
fi

windows_tools_present() {
    # NetBSD's standard p7zip package provides 7za under the name 7z.
    # Install the full ISO/UDF reader (7zz) from its modern 7-zip package.
    if ! command -v 7zz >/dev/null 2>&1; then
        [ "$platform" != NetBSD ] && command -v 7z >/dev/null 2>&1 || return 1
    fi
    command -v mformat >/dev/null 2>&1 && command -v mcopy >/dev/null 2>&1 &&
        command -v mdir >/dev/null 2>&1 &&
        command -v wimlib-imagex >/dev/null 2>&1
}

run_admin() {
    if [ "$(id -u)" -eq 0 ]; then "$@"
    elif command -v sudo >/dev/null 2>&1; then sudo "$@"
    elif command -v doas >/dev/null 2>&1; then doas "$@"
    else fail 'Install sudo or doas, or run the package manager as administrator.'
    fi
}

build_missing_windows_tools() {
    helper="$SOURCE_DIR/scripts/build-windows-tools.sh"
    if [ ! -f "$helper" ]; then
        helper="$build_dir/build-windows-tools.sh"
        download "https://raw.githubusercontent.com/RobertFlexx/UnixImage/$SOURCE_REF/scripts/build-windows-tools.sh" "$helper"
    fi
    if [ "$(id -u)" -eq 0 ]; then tools_prefix=/usr/local
    else tools_prefix=$HOME/.local
    fi
    WINDOWS_TOOLS_PREFIX="$tools_prefix" /bin/sh "$helper"
    PATH="$tools_prefix/bin:$PATH"
    export PATH
}

if [ "$WINDOWS_TOOLS" = yes ]; then
    step 'Checking Windows installer utilities (7-Zip, mtools, wimlib)'
    PATH="/opt/homebrew/bin:/opt/local/bin:/usr/pkg/bin:$HOME/.local/bin:$PATH"
    export PATH
    if ! windows_tools_present; then
        case "$platform" in
            Darwin)
                if [ "$architecture" = arm64 ] && command -v brew >/dev/null 2>&1; then
                    brew install sevenzip mtools wimlib
                elif command -v port >/dev/null 2>&1; then run_admin "$(command -v port)" install 7zip mtools wimlib
                elif command -v 7zz >/dev/null 2>&1 || command -v 7z >/dev/null 2>&1; then build_missing_windows_tools
                else fail 'Install 7-Zip with MacPorts or conda-forge on Intel macOS, then rerun --windows-tools.'
                fi ;;
            FreeBSD|DragonFly) run_admin pkg install -y 7-zip mtools wimlib ;;
            OpenBSD)
                run_admin pkg_add -I 7zip mtools gmake
                build_missing_windows_tools ;;
            NetBSD)
                if command -v pkgin >/dev/null 2>&1; then run_admin "$(command -v pkgin)" -y install 7-zip mtools wimlib
                else run_admin pkg_add 7-zip mtools wimlib
                fi ;;
            Linux)
                if command -v apt-get >/dev/null 2>&1; then
                    archive=p7zip-full
                    if apt-cache show 7zip >/dev/null 2>&1; then archive=7zip; fi
                    if ! run_admin apt-get install -y "$archive" mtools wimtools; then
                        run_admin apt-get update
                        run_admin apt-get install -y "$archive" mtools wimtools
                    fi
                elif command -v dnf >/dev/null 2>&1; then run_admin dnf install -y 7zip mtools wimlib-utils
                elif command -v pacman >/dev/null 2>&1; then run_admin pacman -S --needed 7zip mtools wimlib
                elif command -v apk >/dev/null 2>&1; then run_admin apk add 7zip mtools wimlib
                else fail 'Install 7-Zip, mtools and wimlib with your system package manager.'
                fi ;;
            *) fail 'Install 7-Zip, mtools and wimlib with your system package manager.' ;;
        esac
    fi
    windows_tools_present || fail 'One or more Windows installer utilities are still missing.'
    # Finder and sudo may start with a shorter PATH than an activated conda
    # environment. Keep its optional archive tool discoverable by the worker.
    if [ -n "${CONDA_PREFIX:-}" ] && [ "$(id -u)" -ne 0 ]; then
        for archive in 7zz 7z; do
            if archive_path=$(command -v "$archive" 2>/dev/null); then
                case "$archive_path" in
                    "$CONDA_PREFIX"/bin/*)
                        mkdir -p "$HOME/.local/bin"
                        if [ ! -e "$HOME/.local/bin/$archive" ] && [ ! -L "$HOME/.local/bin/$archive" ]; then
                            ln -s "$archive_path" "$HOME/.local/bin/$archive"
                        fi ;;
                esac
                break
            fi
        done
    fi
    printf '  Windows installer utilities are ready.\n'
fi

gtk_dependency_hint() {
    case "$platform" in
        Darwin)
            if [ "$architecture" = x86_64 ]; then
                printf '  Intel macOS: use MacPorts (gtk3 +quartz pkgconfig) or conda-forge (gtk3 pkg-config).\n'
                printf '  Apple Silicon: brew install gtk+3 pkgconf\n'
            else printf '  Install GTK3 with: brew install gtk+3 pkgconf\n'
            fi ;;
        FreeBSD|DragonFly) printf '  Install GTK3 with: pkg install gtk3 pkgconf\n' ;;
        OpenBSD) printf '  Install GTK3 with: pkg_add gtk+3\n' ;;
        NetBSD) printf '  Install GTK3 with: pkgin install gtk3+ pkgconf\n' ;;
        Linux)
            if command -v apt-get >/dev/null 2>&1; then printf '  Install GTK3 with: sudo apt install libgtk-3-dev pkg-config\n'
            elif command -v dnf >/dev/null 2>&1; then printf '  Install GTK3 with: sudo dnf install gtk3-devel pkgconf-pkg-config\n'
            elif command -v pacman >/dev/null 2>&1; then printf '  Install GTK3 with: sudo pacman -S gtk3 pkgconf\n'
            elif command -v apk >/dev/null 2>&1; then printf '  Install GTK3 with: apk add gtk+3.0-dev pkgconf\n'
            else printf '  Install the GTK3 development package and pkg-config for your distribution.\n'
            fi ;;
        *) printf '  Install GTK3 development files and pkg-config for your OS.\n' ;;
    esac
}

# Use feature probes rather than assuming that every cc accepts GCC options.
step 'Checking C compiler, threads, and large-file support'
cat > "$build_dir/standard.c" <<'PROBE'
#include <sys/types.h>
#include <stdatomic.h>
typedef char large_off_t[(sizeof(off_t) >= 8) ? 1 : -1];
int main(void) { atomic_int value; atomic_init(&value, 0); return atomic_load(&value); }
PROBE
standard_found=no
for standard in '' '-std=c11' '-std=c99' '-qlanglvl=extc1x' '-xc11' '-qlanglvl=extc99' '-xc99=all' '-AC99'; do
    if $CC $CPPFLAGS $CFLAGS $standard -D_FILE_OFFSET_BITS=64 "$build_dir/standard.c" \
        $LDFLAGS $LDLIBS -o "$build_dir/probe" > "$build_dir/compiler.log" 2>&1; then
        standard_found=yes
        break
    fi
done
if [ "$standard_found" = no ]; then
    cat "$build_dir/compiler.log" >&2
    echo 'A compiler with C11 atomics and 64-bit file offsets is required. Set CC/CFLAGS as needed.' >&2
    [ "$platform" != Darwin ] || echo 'Install Xcode Command Line Tools with: xcode-select --install' >&2
    exit 1
fi
cat > "$build_dir/threads.c" <<'PROBE'
#include <pthread.h>
#include <time.h>
#include <spawn.h>
static void *worker(void *p) { return p; }
int main(void) {
    pthread_t thread;
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions)) return 1;
    if (posix_spawn_file_actions_destroy(&actions)) return 1;
#ifdef CLOCK_MONOTONIC
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now)) return 1;
#endif
    if (pthread_create(&thread, 0, worker, 0)) return 1;
    return pthread_join(thread, 0);
}
PROBE
threads_found=no
for threads in '-pthread' '-pthreads' '-mt' '-D_REENTRANT -lpthread' '-D_THREAD_SAFE -lpthreads' ''; do
    for clock_lib in '' '-lrt'; do
        if $CC $CPPFLAGS $CFLAGS $standard $threads "$build_dir/threads.c" \
            $LDFLAGS $threads $clock_lib $LDLIBS -o "$build_dir/probe" \
            > "$build_dir/compiler.log" 2>&1; then
            threads_found=yes
            break
        fi
    done
    [ "$threads_found" = no ] || break
done
if [ "$threads_found" = no ]; then
    cat "$build_dir/compiler.log" >&2
    echo 'Cannot link pthreads and the system clock. Set CC/CFLAGS/LDFLAGS/LDLIBS as needed.' >&2
    exit 1
fi

step "Compiling CLI with $CC ($standard $threads $clock_lib)"
$CC $CPPFLAGS $CFLAGS $standard $threads -DCLI_MODE "$SOURCE_DIR/uniximage.c" \
    $LDFLAGS $threads $clock_lib $LDLIBS -o "$build_dir/uniximage-cli"

GUI_BUILT=0
if [ "$GUI" != no ]; then
    if [ -z "${PKG_CONFIG:-}" ]; then
        if command -v pkg-config >/dev/null 2>&1; then PKG_CONFIG=pkg-config
        else PKG_CONFIG=pkgconf
        fi
    fi
    if "$PKG_CONFIG" --exists gtk+-3.0 2>/dev/null; then
        step 'Compiling GTK3 GUI'
        gui_link_flags=
        if [ "$platform" = Darwin ]; then
            gtk_libdir=$("$PKG_CONFIG" --variable=libdir gtk+-3.0)
            case "$gtk_libdir" in /*) gui_link_flags="-Wl,-rpath,$gtk_libdir" ;; esac
        fi
        $CC $CPPFLAGS $CFLAGS $standard $threads $("$PKG_CONFIG" --cflags gtk+-3.0) \
            "$SOURCE_DIR/uniximage.c" $LDFLAGS $GUI_LDFLAGS ${gui_link_flags:+"$gui_link_flags"} $("$PKG_CONFIG" --libs gtk+-3.0) \
            $threads $clock_lib $LDLIBS -o "$build_dir/uniximage"
        GUI_BUILT=1
    elif [ "$GUI" = yes ]; then
        echo 'GTK3 development files and pkg-config/pkgconf are required for GUI=yes.' >&2
        gtk_dependency_hint >&2
        exit 1
    else
        echo 'GTK3 not found; installing the CLI only (use GUI=yes to require the GUI).'
        gtk_dependency_hint
    fi
fi

# Escape the absolute executable path for the Desktop Entry Exec grammar.
# Backslashes are escaped twice, for the entry value and for its quoted argument.
# shellcheck disable=SC2016
desktop_exec=$(printf '%s' "$INSTALL_PREFIX/bin/uniximage" | sed 's/\\/\\\\\\\\/g; s/"/\\\\"/g; s/`/\\\\`/g; s/\$/\\\\$/g; s/%/%%/g')
terminal=true
[ "$GUI_BUILT" -eq 0 ] || terminal=false
cat > "$build_dir/uniximage.desktop" <<EOF_DESKTOP
[Desktop Entry]
Version=1.0
Type=Application
Name=UnixImage Writer
GenericName=ISO Image Writer
Comment=Write ISO images to USB drives
Exec="$desktop_exec" %f
Terminal=$terminal
Categories=System;
MimeType=application/x-iso-image;
Keywords=usb;iso;burn;write;disk;image;
StartupNotify=false
EOF_DESKTOP

if [ "$platform" = Darwin ] && [ "$GUI_BUILT" -eq 1 ]; then
    step 'Creating macOS application bundle'
    bundle="$build_dir/UnixImage.app"
    mkdir -p "$bundle/Contents/MacOS"
    cp "$build_dir/uniximage" "$bundle/Contents/MacOS/UnixImage"
    cp "$build_dir/uniximage-cli" "$bundle/Contents/MacOS/uniximage-cli"
    chmod 755 "$bundle/Contents/MacOS/UnixImage" "$bundle/Contents/MacOS/uniximage-cli"
    bundle_version=$("$build_dir/uniximage-cli" --version | sed -n '1s/^UnixImage v//p')
    case "$bundle_version" in ''|*[!0-9.]*) bundle_version=2.6.0 ;; esac
    cat > "$bundle/Contents/Info.plist" <<EOF_PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleName</key><string>UnixImage</string>
    <key>CFBundleDisplayName</key><string>UnixImage</string>
    <key>CFBundleIdentifier</key><string>com.robertflexx.uniximage</string>
    <key>CFBundleExecutable</key><string>UnixImage</string>
    <key>CFBundlePackageType</key><string>APPL</string>
    <key>CFBundleInfoDictionaryVersion</key><string>6.0</string>
    <key>CFBundleShortVersionString</key><string>$bundle_version</string>
    <key>CFBundleVersion</key><string>$bundle_version</string>
    <key>LSApplicationCategoryType</key><string>public.app-category.utilities</string>
    <key>NSHighResolutionCapable</key><true/>
    <key>NSRequiresAquaSystemAppearance</key><false/>
</dict>
</plist>
EOF_PLIST
    chmod 755 "$bundle" "$bundle/Contents" "$bundle/Contents/MacOS"
    chmod 644 "$bundle/Contents/Info.plist"
    if command -v codesign >/dev/null 2>&1; then
        codesign --force --sign - "$bundle/Contents/MacOS/uniximage-cli" || :
        codesign --force --sign - "$bundle" || printf '  Local bundle signing was unavailable.\n' >&2
    fi
fi

# A small, fixed helper keeps compilation out of sudo and works without GNU install.
cat > "$build_dir/install-files.sh" <<'INSTALL'
#!/bin/sh
set -eu
umask 022
build_dir=$1
prefix=$2
has_gui=$3
mkdir -p "$prefix/bin" "$prefix/share/applications"
# Stage new binaries on the destination filesystem, then rename them into
# place. An unsuccessful copy cannot leave a truncated installed executable.
stage="$prefix/bin/.uniximage-install-$$"
(umask 077 && mkdir "$stage")
bundle_stage=
trap 'rm -rf "$stage"; [ -z "$bundle_stage" ] || rm -rf "$bundle_stage"' 0
trap 'exit 1' HUP INT TERM
cp "$build_dir/uniximage-cli" "$stage/uniximage-cli"
if [ "$has_gui" -eq 1 ]; then
    cp "$build_dir/uniximage" "$stage/uniximage"
else
    cp "$build_dir/uniximage-cli" "$stage/uniximage"
fi
chmod 755 "$stage/uniximage" "$stage/uniximage-cli"
for name in uniximage uniximage-cli; do
    [ ! -d "$prefix/bin/$name" ] || { echo "Cannot replace directory $prefix/bin/$name" >&2; exit 1; }
done
mv -f "$stage/uniximage-cli" "$prefix/bin/uniximage-cli"
mv -f "$stage/uniximage" "$prefix/bin/uniximage"
cp "$build_dir/uniximage.desktop" "$prefix/share/applications/uniximage.desktop"
chmod 644 "$prefix/share/applications/uniximage.desktop"
if [ -d "$build_dir/UnixImage.app" ]; then
    bundle_dest="$prefix/share/applications/UnixImage.app"
    bundle_stage="$prefix/share/applications/.uniximage-bundle-$$"
    (umask 077 && mkdir "$bundle_stage")
    cp -R "$build_dir/UnixImage.app" "$bundle_stage/UnixImage.app"
    if [ -e "$bundle_dest" ] || [ -L "$bundle_dest" ]; then
        mv "$bundle_dest" "$bundle_stage/previous.app"
    fi
    if ! mv "$bundle_stage/UnixImage.app" "$bundle_dest"; then
        if [ -e "$bundle_stage/previous.app" ] && ! mv "$bundle_stage/previous.app" "$bundle_dest"; then
            echo "Previous app preserved at $bundle_stage/previous.app" >&2
            bundle_stage=
        fi
        exit 1
    fi
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$prefix/share/applications" 2>/dev/null || :
fi
INSTALL

can_create_in() {
    dir=$1
    while [ ! -d "$dir" ]; do dir=$(dirname "$dir"); done
    [ -w "$dir" ] && [ -x "$dir" ]
}
prefix=$DESTDIR$INSTALL_PREFIX
step "Installing into $prefix"
if can_create_in "$prefix/bin" && can_create_in "$prefix/share/applications"; then
    /bin/sh "$build_dir/install-files.sh" "$build_dir" "$prefix" "$GUI_BUILT"
elif command -v sudo >/dev/null 2>&1; then
    echo "Administrator privileges are needed to install in $prefix."
    sudo /bin/sh "$build_dir/install-files.sh" "$build_dir" "$prefix" "$GUI_BUILT"
elif command -v doas >/dev/null 2>&1; then
    echo "Administrator privileges are needed to install in $prefix."
    doas /bin/sh "$build_dir/install-files.sh" "$build_dir" "$prefix" "$GUI_BUILT"
else
    echo 'Run as root, install sudo/doas, or choose a writable INSTALL_PREFIX/DESTDIR.' >&2
    exit 1
fi
step 'Installation complete'
printf '  CLI: %s/bin/uniximage-cli --help\n' "$prefix"
if [ "$GUI_BUILT" -eq 1 ]; then
    printf '  GUI: %s/bin/uniximage\n' "$prefix"
    if [ "$platform" = Darwin ]; then
        printf '  Finder app: %s/share/applications/UnixImage.app\n' "$prefix"
    fi
else
    printf '  List disks: %s/bin/uniximage --list\n' "$prefix"
fi
if [ -z "$DESTDIR" ]; then
    case ":${PATH:-}:" in *":$INSTALL_PREFIX/bin:"*) ;; *)
        printf '  Add %s/bin to PATH to use the commands from any directory.\n' "$INSTALL_PREFIX" ;;
    esac
    if ! windows_tools_present; then
        printf '  Windows ISO support: rerun with --windows-tools to install the optional utilities.\n'
    fi
fi
