"""Image inspection, discovery parsing and streaming I/O using temporary files."""
import fcntl
import gzip
import os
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
        result = subprocess.run([str(self.harness), *map(str, args)], env=env,
                                capture_output=True, text=True, timeout=15)
        self.assertEqual(result.returncode, expected, result.stdout + result.stderr)
        return result.stdout

    def test_multiline_capture_and_macos_metadata(self):
        self.run_harness('capture')
        self.run_harness('macos')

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

    @unittest.skipUnless(sys.platform.startswith('linux'), 'Linux Windows installer backend')
    def test_windows_file_copy_tree(self):
        source = self.base / 'source'
        (source / 'sources').mkdir(parents=True)
        (source / 'sources' / 'boot.wim').write_bytes(b'boot payload' * 300_000)
        skipped = source / 'sources' / 'install.wim'
        skipped.write_bytes(b'installation image to split')
        (source / 'setup.exe').write_bytes(b'setup')
        destination = self.base / 'destination'
        self.run_harness('windows-tree', source, destination, skipped)
        self.assertEqual((destination / 'sources' / 'boot.wim').read_bytes(),
                         (source / 'sources' / 'boot.wim').read_bytes())
        self.assertEqual((destination / 'setup.exe').read_bytes(), b'setup')
        self.assertFalse((destination / 'sources' / 'install.wim').exists())


if __name__ == '__main__':
    unittest.main()
