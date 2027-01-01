"""Optional headless/display-backed GTK regression for image selection."""
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class GuiTests(unittest.TestCase):
    def test_image_probe_reselection_and_password_prompt(self):
        pkg = shutil.which('pkg-config') or shutil.which('pkgconf')
        if not pkg or subprocess.run([pkg, '--exists', 'gtk+-3.0']).returncode != 0:
            self.skipTest('GTK3 development files are unavailable')
        with tempfile.TemporaryDirectory(prefix='uniximage-gui-test-') as base:
            base = Path(base)
            harness = base / 'gui-harness'
            iso = base / 'first.iso'
            with iso.open('wb') as file:
                file.truncate(64 * 1024 * 1024)
            raw = base / 'second.img'
            raw.write_bytes(b'reselected image')
            flags = shlex.split(subprocess.check_output([pkg, '--cflags', '--libs', 'gtk+-3.0'], text=True))
            if sys.platform == 'darwin':
                libdir = subprocess.check_output([pkg, '--variable=libdir', 'gtk+-3.0'], text=True).strip()
                flags.append(f'-Wl,-rpath,{libdir}')
            built = subprocess.run(['cc', '-O2', str(ROOT / 'tests/gui_harness.c'), '-pthread',
                                    '-o', str(harness), *flags], capture_output=True, text=True, timeout=60)
            self.assertEqual(built.returncode, 0, built.stderr)
            completed = subprocess.run([str(harness), str(iso), str(raw)], capture_output=True,
                                       text=True, timeout=15)
            if completed.returncode == 77:
                self.skipTest('No graphical display (run under xvfb-run or a desktop session)')
            self.assertEqual(completed.returncode, 0, completed.stdout + completed.stderr)
            theme = subprocess.run([str(harness), 'theme'], capture_output=True, text=True, timeout=15)
            self.assertEqual(theme.returncode, 0, theme.stdout + theme.stderr)
            accepted = subprocess.run([str(harness), 'accept'], capture_output=True, text=True, timeout=15)
            self.assertEqual(accepted.returncode, 0, accepted.stderr)
            self.assertEqual(accepted.stdout, 'test-password\n')
            cancelled = subprocess.run([str(harness), 'cancel'], capture_output=True, text=True, timeout=15)
            self.assertEqual(cancelled.returncode, 1, cancelled.stderr)
            self.assertEqual(cancelled.stdout, '')


if __name__ == '__main__':
    unittest.main()
