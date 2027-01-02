<h1 align="center">UnixImage</h1>
<p align="center"><strong>Portable by standard. Break a leg!</strong></p>

<p align="center">
  A fast, small disk image writer for Unix and Unix-like systems, with a GTK3 GUI and a standalone command-line interface.
</p>

[![Build and test](https://github.com/RobertFlexx/UnixImage/actions/workflows/build-release.yml/badge.svg)](https://github.com/RobertFlexx/UnixImage/actions/workflows/build-release.yml)

UnixImage writes bootable disk images to USB drives, SD cards and other supported whole disks. It is built in C, keeps memory usage bounded, and supports writing images without extracting compressed files to temporary storage.

## Quick install

Install the latest stable release:

```sh
curl -fsSL https://github.com/RobertFlexx/UnixImage/releases/latest/download/install.sh | sh
```

The installer builds with your native compiler, enables GTK3 when its development files are available, and installs both `uniximage` and `uniximage-cli`. It prompts for administrator privileges only if the installation directory requires them.

Install without administrator access:

```sh
curl -fsSL https://github.com/RobertFlexx/UnixImage/releases/latest/download/install.sh | sh -s -- --prefix "$HOME/.local"
```

Install the GTK GUI explicitly, or install just the CLI:

```sh
./install.sh --gui
./install.sh --cli-only
```

To install the optional Windows ISO utilities along with UnixImage:

```sh
curl -fsSL https://github.com/RobertFlexx/UnixImage/releases/latest/download/install.sh | sh -s -- --windows-tools
```

The installer uses the local package manager for 7-Zip, mtools and wimlib. On systems without a packaged WIM utility, it can build the checksum-pinned upstream release. On NetBSD it installs the full [7-zip package](https://cdn.netbsd.org/pub/pkgsrc/current/pkgsrc/archivers/7-zip/index.html), which provides the `7zz` ISO/UDF reader.

The latest development source is also available:

```sh
curl -fsSL https://raw.githubusercontent.com/RobertFlexx/UnixImage/main/install.sh | sh
```

The release installer fetches the source for that tag. You can also specify a tag or commit with `--ref` or the `UNIXIMAGE_REF` environment variable. Source and platform-specific binary archives are on the [Releases page](https://github.com/RobertFlexx/UnixImage/releases).

The binary archives contain an installation tree for `/usr/local`. Download the archive matching your OS and processor, verify its SHA-256 against `SHA256SUMS`, and extract it into `/usr/local` with the necessary installation privileges. The Intel macOS archive includes its Quartz GTK3 runtime at `/usr/local/lib/uniximage-gtk`. On other hosts, install the system GTK3 runtime to use the packaged GUI. Windows installer creation also requires the media utilities described above.

### Dependencies

The CLI requires a C compiler with C11 atomics, POSIX threads and 64-bit file offsets. The GUI also requires GTK3 and pkg-config/pkgconf. Install the relevant development packages before running the installer if you want the GUI.

| System | GUI build dependencies |
| --- | --- |
| Apple Silicon macOS | `xcode-select --install` if needed, then `brew install gtk+3 pkgconf` |
| Intel macOS | Xcode Command Line Tools and conda-forge's prebuilt Quartz GTK3, or MacPorts `gtk3 +quartz pkgconfig` |
| Debian / Ubuntu | `sudo apt install build-essential libgtk-3-dev pkg-config` |
| Fedora / RHEL | `sudo dnf install gcc gtk3-devel pkgconf-pkg-config` |
| Arch Linux | `sudo pacman -S base-devel gtk3 pkgconf` |
| Alpine Linux | `apk add build-base gtk+3.0-dev pkgconf` |
| FreeBSD / DragonFly BSD | `pkg install gtk3 pkgconf` |
| OpenBSD | `pkg_add gtk+3` |
| NetBSD | `pkgin install gtk3+ pkgconf` |

The installer accepts `GUI=auto` (default), `GUI=yes`, and `GUI=no`. Compiler flags and staging are also supported:

```sh
CC=clang CFLAGS="-O2" ./install.sh
INSTALL_PREFIX="$HOME/.local" GUI=no ./install.sh
INSTALL_PREFIX=/usr DESTDIR="$PWD/stage" ./install.sh
```

`CC`, `CPPFLAGS`, `CFLAGS`, `LDFLAGS`, `GUI_LDFLAGS`, `LDLIBS`, `PKG_CONFIG`, and `TMPDIR` are honored. Compiler flag variables are split into shell words. Use a compiler wrapper for compiler paths or individual flags containing spaces. The install prefix and staging directory must be absolute paths.

## Building from source

On GCC and Clang toolchains:

```sh
make
./uniximage
```

Or build either executable directly:

```sh
cc -O2 -o uniximage uniximage.c $(pkg-config --cflags --libs gtk+-3.0) -pthread
cc -O2 -DCLI_MODE -o uniximage-cli uniximage.c -pthread
```

`make cli` builds the command-line executable without GTK. The POSIX shell installer probes compiler, thread and clock linker options for Unix systems that use different flags.

### macOS

On Apple Silicon, install GTK3 with Homebrew and compile from a regular terminal.

```sh
brew install gtk+3 pkgconf
make
./uniximage
```

On Intel macOS, Homebrew no longer provides Intel GTK3 bottles. A native Quartz build is available from conda-forge. With [micromamba](https://mamba.readthedocs.io/en/latest/installation/micromamba-installation.html) installed, create the environment and run the installer inside it.

```sh
micromamba create -n uniximage -c conda-forge 'gtk3=3.24.*' pkg-config glib zlib expat freetype libintl-devel liblzma-devel 7zip
micromamba run -n uniximage sh -c 'curl -fsSL https://raw.githubusercontent.com/RobertFlexx/UnixImage/main/install.sh | sh -s -- --gui --windows-tools --prefix "$HOME/.local"'
```

MacPorts also provides GTK's Quartz variant with `sudo port install gtk3 +quartz pkgconfig`. The supplied GUI application uses GTK's native macOS display backend and follows AppKit's effective light or dark appearance while running. [Conda-forge GTK3 build recipe](https://github.com/conda-forge/gtk3-feedstock) · [Apple appearance documentation](https://developer.apple.com/documentation/appkit/nsapplication/effectiveappearance)

The macOS backend discovers external physical disks using Disk Utility metadata and writes through the faster raw `/dev/rdiskN` interface. Both `/dev/diskN` and `/dev/rdiskN` are accepted by the CLI. Internal disks are excluded from macOS discovery, and mounted system/APFS backing disks are protected.

The GUI installer also creates a Finder-launchable `UnixImage.app` under the install prefix's `share/applications` directory. For the standard prefix, launch it with:

```sh
open /usr/local/share/applications/UnixImage.app
```

## Using UnixImage

### GUI

Run `uniximage` as your regular desktop user. Browse for an image, drop a local file onto the image row, or paste its path and press Enter. Device discovery and image inspection run in the background. Select the destination, choose whether to verify, and confirm the write. Open Advanced options to change the block size, partition scheme or periodic flushes. The native primary modifier opens a file with O, refreshes drives with R, and closes the window with W.

The GUI follows the desktop GTK theme and the appearance portal on supporting Unix desktops. It displays a GTK password prompt through sudo when administrator authentication is needed. Linux also supports a polkit/pkexec fallback. On systems using doas, UnixImage can open an X11 terminal for authentication when xterm is available. The elevated standalone writer reports progress and can be cancelled from the regular GUI. [GTK settings](https://docs.gtk.org/gtk3/class.Settings.html) · [Desktop appearance portal](https://flatpak.github.io/xdg-desktop-portal/docs/doc-org.freedesktop.portal.Settings.html)

### CLI

List drives before selecting the target:

```sh
uniximage-cli --list
```

The GUI and CLI report each drive's type as **Removable**, **Likely removable**, **Fixed**, **Likely fixed**, or **Unknown**. Discovery considers physical location, media type, transport, driver topology and model information. When explicit hardware information is unavailable, weighted transport and model clues estimate the classification. Conflicting or insufficient evidence can produce an Unknown result. Linux also uses available udev properties to supplement sysfs. A USB-attached SSD can be identified as removable even when its media flag is clear, and native SD cards are distinguished from MMC/eMMC storage. BSD builds use their available CAM, GEOM, device-tree or SCSI information, and macOS uses Disk Utility's physical disk location. Hover over a drive in the GUI or use the CLI list to see the reason for its classification. [Linux device-location metadata](https://www.kernel.org/doc/Documentation/ABI/testing/sysfs-devices-removable) · [NetBSD device tree](https://man.netbsd.org/drvctl.8) · [FreeBSD CAM device listing](https://man.freebsd.org/cgi/man.cgi?query=camcontrol&sektion=8)

The classification describes the drive's likely physical removability. Always verify the destination before erasing it. System-disk, active-swap, and target-identity checks operate independently of the displayed drive type.

On Linux, replace the example device with the exact whole disk you intend to erase:

```sh
uniximage-cli -i image.iso -d /dev/sdX
uniximage-cli -i image.img.xz -d /dev/sdX -V
```

On macOS, use the external disk number from the list:

```sh
uniximage-cli -i image.iso -d /dev/diskN -V
```

The CLI requests elevation with sudo or doas when necessary, and asks for explicit confirmation before writing. Use `-y` only in automated jobs where the intended destination has already been confirmed.

Common options:

| Option | Behavior |
| --- | --- |
| `-V`, `--verify` | Read back and compare the image bytes, including Windows media partition metadata |
| `-b N`, `--blocksize N` | I/O block size in bytes, from 512 to 64 MiB |
| `--extra-flush` | Periodic device flushes during writing |
| `--raw` | Force a raw disk-image write |
| `--windows` | Force Windows UEFI installer mode on any supported host |
| `--partition auto\|mbr\|gpt` | Partition scheme for Windows installer mode |
| `-h`, `--help` | All command options |

## Image formats

| Format | Support |
| --- | --- |
| ISO, IMG, RAW | Raw sector-by-sector writes |
| XZ, GZ, BZ2, Zstandard, LZ4 | Streaming decompression and raw writes |
| Windows installer ISO | UEFI FAT32 installer creation on Linux, macOS and the supported BSDs |
| DMG, VHD/VHDX, VDI, VMDK, QCOW/QCOW2, ZIP, WIM/SWM | Recognized containers that require conversion before raw writing |

Compressed inputs require the corresponding decompressor. For example, on macOS install XZ, Zstandard and LZ4 with `brew install xz zstd lz4`. When installed by Homebrew under the regular user's ownership, these decompressors run with the invoking user's privileges through sudo.

### Windows installation media

UnixImage recognizes Windows installer ISOs automatically and provides the same preparation workflow on Linux, macOS, FreeBSD, OpenBSD, NetBSD and DragonFly BSD. Use `--windows` or the GUI's Windows installer checkbox for an unusual ISO that the file-name heuristic misses.

The operation creates a regular FAT32 image using 7-Zip's ISO/UDF support and mtools, checks the Windows setup files, WIM part headers and architecture-specific UEFI application, then writes the prepared volume and its partition metadata with the aligned raw writer. GPT is the automatic partition scheme. MBR selects an EFI system partition on an MBR disk. Actual media boot requires UEFI firmware and a Windows ISO matching the target computer's processor architecture. Legacy BIOS bootstrapping is outside this mode.

Microsoft's FAT32 installer procedure requires WIM files over 4 GiB to be split into `install.swm`, `install2.swm`, and subsequent parts. UnixImage uses wimlib for that operation and converts an oversized ESD to a regular WIM before splitting. Independent WIM resources must fit in a FAT32 file. [Microsoft installation USB guidance](https://learn.microsoft.com/en-us/windows-hardware/manufacture/desktop/install-windows-from-a-usb-flash-drive?view=windows-11) · [wimlib splitting documentation](https://wimlib.net/man1/wimsplit.html)

The unprivileged preparation process extracts the ISO and builds a temporary volume in `/var/tmp` or `/tmp`. Allow approximately twice the ISO's size in local free space, plus additional room for a large ESD conversion. The destination is opened for writing only after preparation validates successfully. The data partition is sized to fit the installation files with free space for FAT32; unused capacity on larger drives remains available for subsequent partitioning. Verification compares the complete staging volume and both partition metadata regions.

Install the media utilities using `--windows-tools` or your host's package manager. On OpenBSD, the [pinned tool build script](scripts/build-windows-tools.sh) builds wimlib without its optional NTFS and FUSE dependencies. The design follows the removable-media boot rules in the UEFI specification and the FAT32/WIM approach used by WoeUSB. [UEFI partition format](https://uefi.org/specs/UEFI/2.10/05_GUID_Partition_Table_Format.html) · [UEFI media access](https://uefi.org/specs/UEFI/2.10/13_Protocols_Media_Access.html) · [WoeUSB](https://github.com/WoeUSB/WoeUSB) · [7-Zip](https://www.7-zip.org/) · [GNU mtools](https://www.gnu.org/software/mtools/manual/mtools.html)

## Performance and safety

- The raw writer reads or decompresses the next aligned chunk while the current chunk is being written. The default block size is 8 MiB.
- The final partial sector is padded with zeros. Expanded compressed data is checked against actual device capacity.
- Device-specific I/O limits and cache-flush operations are used where available. Extra periodic flushes are optional.
- Verification retains the opened target and compares the written bytes, including final-sector padding.
- The selected image and disk are checked again after elevation and before destructive operations. Mounted system disks and active swap devices are protected where the OS provides the necessary discovery interfaces.
- Cancelling stops the transfer and flushes any partial write before releasing the target.

Writing an image erases the selected destination. Verify its identity and capacity before confirming.

## Platform support

| Host | Disk backend | Build automation |
| --- | --- | --- |
| Linux | Raw block devices, mount and swap discovery | x86_64 and AArch64 |
| macOS | External physical raw disks, APFS-aware protection | Intel and Apple Silicon |
| FreeBSD | GEOM devices and mount discovery | x86_64 |
| OpenBSD | Raw whole-disk devices and disklabels | x86_64 |
| NetBSD | Raw whole-disk devices, disk geometry and wedges | x86_64 |
| DragonFly BSD | Native disk slice geometry and mount discovery | x86_64 |

Each listed host uses the same Windows UEFI media builder and the host-specific whole-disk backend. The build and regression workflow exercises Linux, macOS and the listed BSDs. Physical drive behavior depends on the OS, driver and media; automated tests use regular temporary files instead of erasing disks.

Solaris/illumos and other Unix environments are experimental. Device listing may be available. Disk writes require an OS-specific backend that can check disk geometry, mounts and system-disk protection. Native Windows disk writing is outside the Unix backend.

## Releases and development

The [build and release workflow](.github/workflows/build-release.yml) builds the GUI and CLI, runs portability and streaming regressions, and packages each supported target. A pushed version tag matching `v*` publishes the binary archives, source archive, standalone installer and SHA-256 checksums after all builds pass.

Intel macOS checks use conda-forge's prebuilt Quartz GTK3 packages and cached native FAT/WIM tools. Linux caches package downloads and refreshes indexes when needed. Apple Silicon caches Homebrew downloads, and the BSD jobs cache prepared VMs. The NetBSD prepare script installs the matching, checksum-verified X11 sets required by GTK. OpenBSD CI retries failed package downloads through its official CDN mirrors. [NetBSD installation sets](https://cdn.netbsd.org/pub/NetBSD/NetBSD-11.1/amd64/INSTALL.html) · [OpenBSD mirrors](https://www.openbsd.org/ftp.html) · [VMActions caching](https://github.com/vmactions/netbsd-vm#10-cache-the-vm-image-after-prepare)

To publish a new version after updating the source version:

```sh
git tag v2.7.0
git push origin v2.7.0
```

Binary archives contain the GTK and CLI executables, documentation, and desktop entry. macOS archives also include the application bundle. The Intel archive includes a packed native GTK runtime configured for installation into `/usr/local`. Other GUI archives require compatible GTK3 runtime libraries on the target system. Use the source installer for a different installation prefix, architecture or OS version.

Run the regression suite locally:

```sh
make test
```

GUI tests require a display, or `xvfb-run -a make test` on X11 systems. No test writes to a physical device. The suite covers the installer, authentication launch and theme changes, asynchronous file selection, removable-drive classification using synthetic hardware metadata, raw and compressed transfers, cancellation, verification, 512-byte and 4 KiB FAT32 media, MBR/GPT checksums, UDF extraction, WIM splitting and invalid Windows media preflight. The Windows tests require the optional media tools. Their fixture includes synthetic WIM and PE headers and no Microsoft installation files.

## Troubleshooting

- **GTK3 missing on macOS:** Install `gtk+3` using Homebrew on Apple Silicon, or the native conda-forge/MacPorts GUI dependencies on Intel. The package name `gtk+` refers to GTK2, so `pkg-config --modversion gtk+-3.0` must report GTK3 before compiling the GUI.
- **Browse or image selection is slow:** UnixImage uses the native file chooser where GTK supports it and inspects selected files in a background task. You can also enter a local image path and press Enter.
- **GTK file chooser crashes:** If GTK reports an image-loader or SVG assertion, reinstall the distribution's gdk-pixbuf and librsvg loader packages, then rebuild the loader cache if your package manager does not do so.
- **No external disk displayed:** Connect the disk and refresh. On macOS, `diskutil list` should show an external physical drive. On other Unix hosts, you may need permission to query the drive.
- **Authentication fails:** Ensure sudo or doas is installed and the desktop user is allowed to use it. Linux can also use pkexec with an available polkit agent. The doas GUI fallback uses xterm for password authentication.
- **Windows preparation fails:** Rerun the installer with `--windows-tools`, check local temporary space, and use a Windows installer ISO containing the UEFI boot application and intact installation image.

## License

GPLv3

## Prologue

I aim for the POSIX philosophy for Unix!
