"""Exercise the real command with a synthetic 256x224 calibration raster."""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

EXE = os.environ.get('BOOTHUSH_EXE')
if __name__ == '__main__' and len(sys.argv) > 1 and not sys.argv[1].startswith('-'):
    EXE = sys.argv.pop(1)

@unittest.skipUnless(EXE, 'requires BootHush')
class Presentation(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get('BOOTHUSH_TEST_TMP'))
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name)
        (self.path/'frames').mkdir()
        data = b'P6\n320 240\n255\n' + b''.join(
            bytes((x*256//320, y*224//240, 120))
            for y in range(240) for x in range(320))
        sha = hashlib.sha256(data).hexdigest()
        (self.path/'frame.ppm').write_bytes(data)
        (self.path/'frames/frame_0000.ppm').write_bytes(data)
        self.video = dict(source_format='PCE_VDC_GENESIS_VDP', width=320, height=240,
                          captured_frames=1, samples=[dict(file='frame_0000.ppm', sha256=sha)],
                          frame_ppm_sha256=sha)
        self.write_manifest()

    def write_manifest(self):
        (self.path/'run_manifest.json').write_text(json.dumps(
            dict(schema_version='boothush.custom_run.v1', video=self.video)), encoding='utf8')

    def render(self, height, *flags, error=False):
        proc = subprocess.run([EXE,'--board-present',self.path,'--height',str(height),*flags],
                              capture_output=True,timeout=10)
        if error:
            self.assertEqual(proc.returncode, 2)
            self.assertFalse(proc.stdout)
        else:
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(len(proc.stdout), height*4//3*height*4)
        return proc.stdout

    def test_all_native_centers_and_phase(self):
        for h in (720, 1080):
            w = h*4//3
            pixels = self.render(h)
            self.assertEqual(pixels, self.render(h, '--still', '--scanlines', 'off'))
            # Each cell's center must recover the exact original texel.
            for y in range(224):
                row = (2*y+1)*h//448
                actual = bytes(pixels[(row*w+(2*x+1)*w//512)*4+2] for x in range(256))
                self.assertEqual(actual, bytes(range(256)))
                self.assertEqual(pixels[row*w*4+1], y)
            depth = []
            for mode in ('soft','strong'):
                scan = self.render(h,'--scanlines',mode)
                levels = scan[::4*w]
                # Constant blue channel. One light band per original line.
                self.assertEqual(sum(a<=120<b for a,b in zip(levels,levels[1:])), 224)
                self.assertLess(abs(sum(levels)/h - 120), 4)
                self.assertEqual(set(scan[2::4*w]), {0})
                depth.append(max(levels)-min(levels))
            self.assertGreater(depth[1], depth[0])
        self.assertEqual(set(self.render(420, '--scanlines','strong')[::4]), {120})

    def test_malformed(self):
        self.render(721, error=True)
        self.render(720, '--scanlines', 'unknown', error=True)
        self.render(720, '--scanlines', 'soft', '--scanlines', 'off', error=True)
        self.video['samples'][0]['sha256'] = '0'*64
        self.write_manifest()
        self.render(720, error=True)
        (self.path/'frame.ppm').write_bytes(b'P6\n')
        self.render(720, '--still', error=True)

if __name__ == '__main__':
    unittest.main()
