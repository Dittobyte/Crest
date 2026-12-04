# SPDX-License-Identifier: GPL-3.0-or-later
"""Player build target and SDK stamps, with no toolchain or dump required."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('fefw_build', Path(__file__).resolve().parents[1] / 'fefw_build.py')
fb = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fb)


class PlayerTargetTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.game = Path(tmp.name)
        self.sdk = self.game / 'sdk'
        self.sdk.mkdir()
        (self.game / 'build').mkdir()
        (self.game / 'dump_hashes.json').write_text(json.dumps({'main_build_id': 'ab' * 20}), encoding='utf-8')
        (self.game / 'Crest').touch()
        (self.game / 'Crest.exe').touch()
        (self.sdk / 'fefw_rt.lib').write_bytes(b'PE import library')
        (self.sdk / 'libfefw_rt.so').write_bytes(b'ELF library')
        patcher = patch.multiple(fb, HERE=str(self.game), SDK=str(self.sdk), RECOMP=str(self.game / 'recomp'))
        patcher.start()
        self.addCleanup(patcher.stop)

    def save_stamp(self, name):
        fb.write_json(str(self.game / 'build' / name), {'format': fb.FORMAT, 'tools': fb.tool_stamp('fma')})

    def test_both_targets_keep_their_finished_builds(self):
        with patch.object(fb, 'TARGET', fb.WINDOWS_TRIPLE):
            self.save_stamp('done.json')
            self.assertTrue(fb.check(str(self.game), 'fma')[0])
        with patch.object(fb, 'TARGET', fb.LINUX_TRIPLE):
            self.assertIn('no finished build record', fb.check(str(self.game), 'fma')[1])
            self.save_stamp('done-linux.json')
            (self.game / 'libfefw_rt.so').write_bytes((self.sdk / 'libfefw_rt.so').read_bytes())
            self.assertTrue(fb.check(str(self.game), 'fma')[0])
        with patch.object(fb, 'TARGET', fb.WINDOWS_TRIPLE):
            self.assertTrue(fb.check(str(self.game), 'fma')[0])
        for target in (fb.WINDOWS_TRIPLE, fb.LINUX_TRIPLE):
            with patch.object(fb, 'TARGET', target), patch.object(fb, 'exefs_patch_stamp', return_value='new'):
                self.assertIn('exefs patches in mods changed', fb.check(str(self.game), 'fma')[1])

    def test_linux_check_defaults_to_windows(self):
        with patch.object(fb, 'TARGET', fb.WINDOWS_TRIPLE):
            self.save_stamp('done.json')
        args = ['fefw_build.py', '--check', '--game', str(self.game), '--cpu', 'fma']
        for extra, code, exe in [([], 0, 'Crest.exe'), (['--target', 'linux'], 3, 'Crest')]:
            with self.subTest(target=extra), patch.object(sys, 'argv', args + extra), \
                    patch.multiple(fb, LINUX=True, TARGET=fb.WINDOWS_TRIPLE, PGO=dict(fb.PGO)), \
                    contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(fb.main(), code)
                self.assertTrue(json.loads(out.getvalue())['reason'].startswith(exe + ' '))

    def test_native_sdk_and_installed_runtime(self):
        with patch.object(fb, 'TARGET', fb.LINUX_TRIPLE):
            self.save_stamp('done-linux.json')
            self.assertIn('does not match', fb.check(str(self.game), 'fma')[1])
            (self.game / 'libfefw_rt.so').write_bytes((self.sdk / 'libfefw_rt.so').read_bytes())
            (self.sdk / 'fefw.rc').write_text('Windows-only resource', encoding='utf-8')
            self.assertTrue(fb.check(str(self.game), 'fma')[0])
            (self.sdk / 'fefw_stub.cpp').write_text('Changed common source', encoding='utf-8')
            self.assertIn('changes sdk', fb.check(str(self.game), 'fma')[1])

    def test_both_native_variants_use_pie_and_external_data_got(self):
        with patch.object(fb, 'TARGET', fb.LINUX_TRIPLE):
            for variant in fb.CPU_VARIANTS:
                with self.subTest(variant=variant):
                    flags = fb.cxxflags(variant)
                    self.assertEqual(flags[:3], ['-target', 'x86_64-linux-gnu.2.35', '-mcpu=' + fb.mcpu(variant)])
                    self.assertIn('-fPIE', flags)
                    self.assertIn('-fno-direct-access-external-data', flags)
                    self.assertIn('-DNX_INLINE_INDIRECT', flags)


if __name__ == '__main__':
    unittest.main()
