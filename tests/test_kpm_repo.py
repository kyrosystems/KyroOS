#!/usr/bin/env python3
"""Exercise the manifest validator, network format and build integration."""
import hashlib
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from kpm_repo import catalog, validate

SAMPLE = ROOT / 'packages/manifests/kyro-demo.kpm'
TOOL = ROOT / 'tools/kpm_repo.py'


class RepositoryTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.repo = self.base / 'manifests'
        self.repo.mkdir()
        self.file = self.repo / SAMPLE.name
        self.raw = SAMPLE.read_bytes()
        self.file.write_bytes(self.raw)

    def test_installed_sample_digest(self):
        fields = dict(line.split('=', 1) for line in validate(SAMPLE).decode().splitlines())
        self.assertEqual(fields['source'], '/etc/shellcheck.sh')
        digest = hashlib.sha256((ROOT / 'etc/shellcheck.sh').read_bytes()).hexdigest()
        self.assertEqual(fields['sha256'], digest)

    def test_default_registry_snapshot(self):
        # The local offline demo is independent of the pinned upstream catalog.
        manifests = [validate(p) for p in sorted(SAMPLE.parent.glob('*.kpm')) if p != SAMPLE]
        pin = hashlib.sha256(catalog(manifests)).hexdigest()
        self.assertIn(f'#define STABLE_SHA "{pin}"', (ROOT / 'userspace/kpm/main.c').read_text())

    def test_dependency_ids(self):
        for deps in (b'libfoo,foo-2,tools.x', b'_'*48):
            self.file.write_bytes(self.raw+b'depends='+deps+b'\n')
            self.assertEqual(validate(self.file),self.file.read_bytes())
        for deps in (b'', b'kyro-demo', b'foo,foo', b'a,,b', b',x', b'x,', b'../a',
                     b'-option', b'x'*49, b'foo bar', b'x\ndepends=y', b'a,b,..',
                     b','.join([bytes([c])*48 for c in b'abcd'])):
            with self.subTest(deps=deps):
                self.file.write_bytes(self.raw+b'depends='+deps+b'\n')
                with self.assertRaises(ValueError):
                    validate(self.file)

    def test_invalid_records(self):
        for bad in (b'', b'x'*513, self.raw + b'id=kyro-demo\n', self.raw + b'other=1\n',
                    self.raw + b'\x00', self.raw.replace(b'bin', b'bad'),
                    self.raw.replace(b'kyro-demo', b'../demo'),
                    self.raw.replace(b'/etc/shellcheck.sh', b'/tmp/../etc/passwd'),
                    self.raw.replace(b'/etc/shellcheck.sh', b'http:///foo'),
                    self.raw.replace(b'sha256=', b'sha256=0')):
            with self.subTest(data=bad[:40]):
                self.file.write_bytes(bad)
                with self.assertRaises(ValueError):
                    validate(self.file)

    def test_filename_and_symlink(self):
        wrong = self.repo / 'other.kpm'
        wrong.write_bytes(self.raw)
        with self.assertRaises(ValueError):
            validate(wrong)
        alt = self.base / self.file.name
        alt.symlink_to(self.file)
        with self.assertRaises(ValueError):
            validate(alt)

    def test_module_and_crlf(self):
        data = self.raw.replace(b'type=bin', b'type=module').replace(
            b'/etc/shellcheck.sh', b'https://example.org/driver.ko')
        self.file.write_bytes(b'\r\n'.join(data.splitlines()))
        self.assertEqual(validate(self.file), self.file.read_bytes())

    def test_catalog_bounds(self):
        for items in ([], [self.raw]*129):
            with self.assertRaises(ValueError):
                catalog(items)

    def test_catalog_and_stage(self):
        second = self.raw.replace(b'kyro-demo', b'alpha')
        (self.repo / 'alpha.kpm').write_bytes(second)
        output = self.base / 'snapshot'
        stage = self.base / 'stage'
        result = subprocess.run([sys.executable, TOOL, self.repo, '--catalog', output,
                                 '--stage', stage], check=True, capture_output=True)
        data = output.read_bytes()
        self.assertIn(hashlib.sha256(data).hexdigest().encode(), result.stdout)
        self.assertEqual(data[:5], b'KPM1\n')
        pos = 5
        for expected in [second, self.raw]:
            size = int.from_bytes(data[pos:pos+2], 'little')
            pos += 2
            self.assertEqual(data[pos:pos+size], expected)
            pos += size
        self.assertEqual(pos, len(data))
        self.assertEqual((stage / self.file.name).read_bytes(), self.raw)
        self.assertIn(b'boot():/etc/kpm/alpha.kpm', result.stdout)

    def test_validation_precedes_output(self):
        (self.repo / 'z.kpm').write_bytes(b'id=z\n')
        stage = self.base / 'stage'
        result = subprocess.run([sys.executable, TOOL, self.repo, '--stage', stage],
                                capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertFalse(stage.exists())


if __name__ == '__main__':
    unittest.main()
