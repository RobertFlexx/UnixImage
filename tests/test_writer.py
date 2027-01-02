"""Image inspection, discovery parsing and streaming I/O using temporary files."""
import fcntl
import gzip
import os
import struct
import shutil
import zlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class WriterTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.build = tempfile.TemporaryDirectory(prefix='uniximage-writer-tests-')
        cls.addClassCleanup(cls.build.cleanup)
        # Root-owned CI VMs launch the staging worker as the nobody account.
        os.chmod(cls.build.name, 0o755)
        cls.harness = Path(cls.build.name) / 'writer-harness'
        result = subprocess.run(
            ['cc', '-O2', str(ROOT / 'tests/writer_harness.c'), '-pthread', '-o', str(cls.harness)],
            capture_output=True, text=True, timeout=60)
        if result.returncode:
            raise RuntimeError(result.stdout + result.stderr)

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.base = Path(self.tmp.name)

    def run_harness(self, *args, expected=0):
        env = dict(os.environ)
        env.pop('SUDO_UID', None)
        env.pop('PKEXEC_UID', None)
        env.pop('DOAS_USER', None)
        result = subprocess.run([str(self.harness), *map(str, args)], env=env,
                                capture_output=True, text=True, timeout=90)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result.stdout

    def test_multiline_capture_and_macos_metadata(self):
        self.run_harness('capture')
        self.run_harness('macos')

    def test_device_removability_with_conflicting_and_missing_evidence(self):
        self.run_harness('removability')

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux sysfs metadata')
    def test_linux_device_topology_and_optional_udev_metadata(self):
        sysfs = self.base / 'sys'
        devices = sysfs / 'devices'
        blocks = sysfs / 'block'
        udev = self.base / 'udev'
        for directory in (devices, blocks, udev):
            directory.mkdir(parents=True)

        def node(parent, name, subsystem=None, **attributes):
            path = parent / name
            path.mkdir(parents=True)
            if subsystem:
                (path / 'subsystem').symlink_to(sysfs / 'bus' / subsystem)
            for key, value in attributes.items():
                (path / key).write_text(value + '\n')
            return path

        def disk(name, parent, removable, expected, properties=()):
            block = node(parent / 'block', name, 'block')
            if removable is not None:
                (block / 'removable').write_text(removable + '\n')
            (blocks / name).symlink_to(block)
            if properties:
                number = f'8:{len(list(blocks.iterdir()))}'
                (block / 'dev').write_text(number + '\n')
                (udev / f'b{number}').write_text('\n'.join(f'E:{prop}' for prop in properties) + '\n')
            with self.subTest(disk=name):
                result = self.run_harness('linux-removability', sysfs, udev, name)
                self.assertEqual(result.split('|', 1)[0], expected, result)
            return block

        pci = node(devices, '0000:00:14.0', 'pci', removable='fixed')
        usb = node(pci, 'usb1', 'usb', removable='fixed')
        external = node(usb, '1-1', 'usb', removable='removable')
        unknown_port = node(usb, '1-2', 'usb', removable='unknown')
        internal = node(usb, '1-3', 'usb', removable='fixed')
        hub_child = node(external, '1-1.1', 'usb', removable='fixed')
        bridge = node(unknown_port, 'ata1', 'ata')
        disk('sda', external, '0', 'Removable')
        disk('sdb', bridge, '0', 'Likely removable')
        disk('sdc', internal, '0', 'Fixed')
        disk('sdd', internal, '1', 'Removable')
        disk('sde', hub_child, '0', 'Removable')
        disk('sdf', internal, '0', 'Likely removable', ('ID_DRIVE_FLASH_SD=1',))

        nvme = node(pci, 'nvme0', 'nvme')
        disk('nvme0n1', nvme, '0', 'Fixed', ('ID_BUS=usb',))
        removable_pci = node(devices, '0000:00:1c.0', 'pci', removable='removable')
        enclosed_pci = node(removable_pci, '0000:01:00.0', 'pci', removable='fixed')
        disk('nvme1n1', node(enclosed_pci, 'nvme1', 'nvme'), '0', 'Removable')
        disk('nvme2n1', node(devices, 'nvme2', 'nvme'), '0', 'Likely fixed')
        ata = node(pci, 'ata2', 'ata')
        disk('sdg', ata, '0', 'Likely fixed')
        disk('mmcblk0', node(pci, 'mmc0:0001', 'mmc', type='SD'), '0', 'Removable')
        disk('mmcblk1', node(pci, 'mmc1:0001', 'mmc', type='MMC'), '0', 'Likely fixed')

        ambiguous = node(devices, 'scsi0', 'scsi')
        lost_metadata = disk('sdh', ambiguous, None, 'Unknown')
        disk('sdi', ambiguous, '0', 'Unknown')
        disk('sdj', ambiguous, '0', 'Likely removable', ('ID_BUS=usb',))
        disk('sdk', ambiguous, '0', 'Likely removable',
             ('ID_BUS=scsi', 'ID_PATH=pci-0000:00:14.0-usbv3-0:1:1.0-scsi-0:0:0:0'))
        disk('sdl', ambiguous, '0', 'Likely removable', ('ID_DRIVE_THUMB=1',))
        disk('vda', node(devices, 'virtio0', 'virtio'), '0', 'Unknown', ('ID_BUS=usb',))
        # A new scan uses current data after a device's media changes.
        (lost_metadata / 'removable').write_text('1\n')
        result = self.run_harness('linux-removability', sysfs, udev, 'sdh')
        self.assertTrue(result.startswith('Removable|'), result)

    def test_iso_inspection_and_rejected_image_paths(self):
        iso = self.base / 'windows.ISO'
        with iso.open('wb') as file:
            file.seek((1 << 20) - 4)
            file.write(b'BOOT.WIM\x00install.esd\x00BOOTX64.EFI')
        self.assertIn('ISO 9660|3|', self.run_harness('inspect', iso))
        raw = self.base / 'linux.iso'
        raw.write_bytes(b'ordinary disk image')
        self.assertIn('ISO 9660|0|', self.run_harness('inspect', raw))
        fifo = self.base / 'fifo.iso'
        os.mkfifo(fifo)
        self.run_harness('inspect', fifo, expected=1)
        container = self.base / 'container.img'
        container.write_bytes(b'QFI\xfb' + b'\x00' * 16)
        self.run_harness('inspect', container, expected=1)

    def test_aligned_stream_and_byte_verification(self):
        data = b'UnixImage payload\x00' * 150_000 + b'tail'
        source = self.base / 'unaligned.img'
        source.write_bytes(data)
        for sector, block in [(512, 512), (4096, 1024 * 1024)]:
            destination = self.base / f'copy-{block}'
            capacity = (len(data) + sector - 1) // sector * sector
            self.run_harness('copy', source, destination, sector, block, capacity, 0)
            self.assertEqual(destination.read_bytes(), data.ljust(capacity, b'\x00'))
        self.run_harness('copy', source, self.base / 'corrupt', 4096, 1024 * 1024,
                         4 * 1024 * 1024, 1, expected=19)

    def test_compressed_stream_and_capacity_limit(self):
        data = b'compressed image chunk' * 140_000 + b'tail'
        source = self.base / 'payload.img.gz'
        source.write_bytes(gzip.compress(data))
        capacity = (len(data) + 4095) // 4096 * 4096
        output = self.base / 'output'
        self.run_harness('copy', source, output, 4096, 1024 * 1024, capacity, 0)
        self.assertEqual(output.read_bytes(), data.ljust(capacity, b'\x00'))
        too_small = self.base / 'too-small'
        self.run_harness('copy', source, too_small, 4096, 1024 * 1024, 1024 * 1024, 0, expected=14)
        self.assertLessEqual(too_small.stat().st_size, 1024 * 1024)
        truncated = self.base / 'bad.gz'
        truncated.write_bytes(source.read_bytes()[:-8])
        self.run_harness('copy', truncated, self.base / 'bad-output', 4096,
                         1024 * 1024, capacity, 0, expected=15)
        empty = self.base / 'empty.gz'
        empty.write_bytes(gzip.compress(b''))
        self.run_harness('copy', empty, self.base / 'empty-output', 4096,
                         1024 * 1024, capacity, 0, expected=14)

    def test_privileged_cancellation_keeps_progress_record(self):
        path = self.base / 'status'
        with path.open('w+b') as file:
            fcntl.lockf(file, fcntl.LOCK_EX | fcntl.LOCK_NB, 1, 4096)
            self.run_harness('cancel', path)
            self.assertTrue(path.read_text().endswith('progress\n'))

    def test_stop_stalled_pipe_reader(self):
        self.run_harness('stop-reader')

    def make_windows_files(self):
        # A small structural fixture, containing no Microsoft binaries or data.
        wim = bytearray(208)
        wim[:8] = b'MSWIM\0\0\0'
        struct.pack_into('<II', wim, 8, 208, 0x10d00)
        wim[24:40] = b'UnixImageTestWIM'
        struct.pack_into('<HHI', wim, 40, 1, 1, 1)
        pe = bytearray(256)
        pe[:2] = b'MZ'
        struct.pack_into('<I', pe, 60, 64)
        pe[64:68] = b'PE\0\0'
        struct.pack_into('<H', pe, 68, 0x8664)
        struct.pack_into('<H', pe, 84, 112)
        struct.pack_into('<H', pe, 88, 0x20b)
        struct.pack_into('<H', pe, 156, 10)
        return {'SOURCES/BOOT.WIM': bytes(wim), 'SOURCES/INSTALL.WIM': bytes(wim),
                'EFI/BOOT/BOOTX64.EFI': bytes(pe), 'SETUP.EXE': b'fixture setup',
                'SOURCES/EXTRA.TXT': b'Extra installer asset\n' * 5000}

    def make_iso(self, path, files):
        # A minimal ISO 9660 volume with both byte orders and directory tables.
        block = 2048
        dirs = {'': (20, 1), 'EFI': (21, 1), 'SOURCES': (22, 1), 'EFI/BOOT': (23, 2)}

        def both16(n):
            return struct.pack('<H', n) + struct.pack('>H', n)

        def both32(n):
            return struct.pack('<I', n) + struct.pack('>I', n)

        def record(name, lba, size, directory=False):
            length = 33 + len(name) + (len(name) % 2 == 0)
            result = bytearray(length)
            result[0] = length
            result[2:10] = both32(lba)
            result[10:18] = both32(size)
            result[18:25] = bytes([126, 1, 1, 0, 0, 0, 0])
            result[25] = 2 if directory else 0
            result[28:32] = both16(1)
            result[32] = len(name)
            result[33:33 + len(name)] = name
            return result

        extents = {}
        next_block = 24
        for name, data in files.items():
            extents[name] = (next_block, len(data))
            next_block += (len(data) + block - 1) // block
        image = bytearray(next_block * block)
        pvd = memoryview(image)[16 * block:17 * block]
        pvd[:7] = b'\x01CD001\x01'
        pvd[8:40] = b'UNIXIMAGE'.ljust(32, b' ')
        pvd[40:72] = b'WINDOWS TEST'.ljust(32, b' ')
        pvd[80:88] = both32(next_block)
        pvd[120:124] = both16(1)
        pvd[124:128] = both16(1)
        pvd[128:132] = both16(block)
        tables = []
        for endian in ('<', '>'):
            table = bytearray()
            for name, (lba, parent) in dirs.items():
                ident = name.rsplit('/', 1)[-1].encode() or b'\0'
                table += bytes([len(ident), 0]) + struct.pack(endian + 'IH', lba, parent) + ident
                if len(ident) % 2:
                    table += b'\0'
            tables.append(table)
        pvd[132:140] = both32(len(tables[0]))
        struct.pack_into('<I', pvd, 140, 18)
        struct.pack_into('>I', pvd, 148, 19)
        pvd[156:190] = record(b'\0', 20, block, True)
        pvd[881] = 1
        image[17 * block:17 * block + 7] = b'\xffCD001\x01'
        for i, table in enumerate(tables):
            image[(18 + i) * block:(18 + i) * block + len(table)] = table
        for directory, (lba, _) in dirs.items():
            parent = directory.rpartition('/')[0]
            contents = record(b'\0', lba, block, True) + record(b'\x01', dirs[parent][0], block, True)
            for name, (child, _) in dirs.items():
                if name and name.rpartition('/')[0] == directory:
                    contents += record(name.rsplit('/', 1)[-1].encode(), child, block, True)
            for name, (child, size) in extents.items():
                if name.rpartition('/')[0] == directory:
                    contents += record((name.rsplit('/', 1)[-1] + ';1').encode(), child, size)
            image[lba * block:lba * block + len(contents)] = contents
        for name, data in files.items():
            offset = extents[name][0] * block
            image[offset:offset + len(data)] = data
        path.write_bytes(image)

    def require_windows_tools(self):
        if not (shutil.which('7zz') or shutil.which('7z')) or not shutil.which('mformat') or not shutil.which('mcopy'):
            if os.environ.get('UNIXIMAGE_REQUIRE_WINDOWS_TESTS') == '1':
                self.fail('Windows media test dependencies are missing')
            self.skipTest('7-Zip and mtools are required')

    def check_partition(self, path, sector, capacity, scheme):
        with path.open('rb') as disk:
            mbr = disk.read(sector)
            self.assertEqual(mbr[510:512], b'\x55\xaa')
            start, sectors = struct.unpack_from('<II', mbr, 454)
            if scheme == 1:
                self.assertEqual(mbr[450], 0xef)
                self.assertEqual(start * sector, 1024 * 1024)
                self.assertGreater(sectors, 0)
            else:
                self.assertEqual(mbr[450], 0xee)
                self.assertEqual(start, 1)
                disk.seek(sector)
                header = bytearray(disk.read(sector))
                self.assertEqual(header[:8], b'EFI PART')
                size, checksum = struct.unpack_from('<II', header, 12)
                struct.pack_into('<I', header, 16, 0)
                self.assertEqual(zlib.crc32(header[:size]), checksum)
                last = capacity // sector - 1
                self.assertEqual(struct.unpack_from('<QQ', header, 24), (1, last))
                entry_lba, count, entry_size, entries_crc = struct.unpack_from('<QIII', header, 72)
                disk.seek(entry_lba * sector)
                entries = disk.read(count * entry_size)
                self.assertEqual(zlib.crc32(entries), entries_crc)
                self.assertEqual(entries[:16].hex(), '28732ac11ff8d211ba4b00a0c93ec93b')
                begin, end = struct.unpack_from('<QQ', entries, 32)
                self.assertEqual(begin * sector, 1024 * 1024)
                self.assertGreater(end, begin)
                disk.seek(last * sector)
                backup = bytearray(disk.read(sector))
                self.assertEqual(backup[:8], b'EFI PART')
                bsize, bcrc = struct.unpack_from('<II', backup, 12)
                struct.pack_into('<I', backup, 16, 0)
                self.assertEqual(zlib.crc32(backup[:bsize]), bcrc)
                self.assertEqual(struct.unpack_from('<QQ', backup, 24), (last, 1))
                backup_lba = struct.unpack_from('<Q', backup, 72)[0]
                disk.seek(backup_lba * sector)
                self.assertEqual(disk.read(len(entries)), entries)
            disk.seek(1024 * 1024)
            bpb = disk.read(512)
            self.assertEqual(struct.unpack_from('<H', bpb, 11)[0], sector)
            self.assertEqual(bpb[82:90], b'FAT32   ')
            self.assertEqual(bpb[510:512], b'\x55\xaa')

    def test_windows_installer_fat32_mbr_and_gpt(self):
        self.require_windows_tools()
        files = self.make_windows_files()
        iso = self.base / 'windows.iso'
        self.make_iso(iso, files)
        self.assertIn('ISO 9660|3|', self.run_harness('inspect', iso))
        for scheme, sector, capacity in ((1, 512, 128 << 20), (2, 4096, 512 << 20)):
            with self.subTest(scheme=scheme, sector=sector):
                disk = self.base / f'media-{sector}.img'
                self.run_harness('windows-media', iso, disk, sector, capacity, scheme)
                self.check_partition(disk, sector, capacity, scheme)
                for name, data in files.items():
                    result = subprocess.run(['mcopy', '-i', f'{disk}@@1048576', '::/' + name, '-'],
                                            capture_output=True, timeout=15)
                    self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
                    self.assertEqual(result.stdout, data)
                disk.unlink()

    def test_windows_invalid_iso_keeps_target_intact(self):
        self.require_windows_tools()
        files = self.make_windows_files()
        del files['EFI/BOOT/BOOTX64.EFI']
        iso = self.base / 'invalid.iso'
        self.make_iso(iso, files)
        target = self.base / 'existing.img'
        target.write_bytes(b'preserve this data')
        self.run_harness('windows-media', iso, target, 512, 128 << 20, 0, expected=42)
        self.assertEqual(target.read_bytes(), b'preserve this data')
        self.make_iso(iso, self.make_windows_files())
        self.run_harness('windows-media', iso, target, 512, 32 << 20, 0, expected=42)
        self.assertEqual(target.read_bytes(), b'preserve this data')

    def test_windows_udf_media(self):
        self.require_windows_tools()
        files = self.make_windows_files()
        iso = self.base / 'udf.iso'
        # Generated with hdiutil makehybrid -udf from the synthetic files above.
        iso.write_bytes(gzip.decompress((ROOT / 'tests/fixtures/windows-udf.iso.gz').read_bytes()))
        self.assertIn('ISO 9660|3|', self.run_harness('inspect', iso))
        disk = self.base / 'udf-media.img'
        self.run_harness('windows-media', iso, disk, 512, 128 << 20, 0)
        self.check_partition(disk, 512, 128 << 20, 0)
        result = subprocess.run(['mcopy', '-i', f'{disk}@@1048576', '::/sources/extra.txt', '-'],
                                capture_output=True, timeout=15)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertEqual(result.stdout, files['SOURCES/EXTRA.TXT'])

    def test_windows_wim_split_parts(self):
        if not shutil.which('wimlib-imagex'):
            if os.environ.get('UNIXIMAGE_REQUIRE_WINDOWS_TESTS') == '1':
                self.fail('wimlib-imagex is required for the split test')
            self.skipTest('wimlib-imagex unavailable')
        work = self.base / 'split-work'
        source = work / 'payload'
        sources = work / 'sources'
        source.mkdir(parents=True)
        sources.mkdir()
        # Distinct resources ensure the small part limit creates multiple SWMs.
        for n in range(3):
            (source / f'payload-{n}').write_bytes(os.urandom(700 * 1024))
        install = sources / 'install.wim'
        subprocess.run(['wimlib-imagex', 'capture', str(source), str(install), 'Fixture', '--compress=none'],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=30)
        if os.geteuid() == 0:
            import pwd
            account = pwd.getpwnam('nobody')
            os.chmod(self.base, 0o755)
            for path in (work, sources, install):
                os.chown(path, account.pw_uid, account.pw_gid)
        self.run_harness('windows-split', work, sources, install)
        self.assertFalse(install.exists())
        parts = sorted(sources.glob('install*.swm'))
        self.assertGreaterEqual(len(parts), 2)
        subprocess.run(['wimlib-imagex', 'verify', str(sources / 'install.swm'), '--ref=' + str(sources / '*.swm')],
                       check=True, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, timeout=30)


if __name__ == '__main__':
    unittest.main()
