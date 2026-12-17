"""Check v18 paired display, C board API parity, cartridges and wait-loop profiling without any commercial ROM."""
import ctypes as c
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "sdk"))
from boothush import BootHush

CPU = 'genesis.cpu_m68000'
BASE = ROOT / 'boards' / 'idea0002-full-v18.lock.json'


class DualVideoTests(unittest.TestCase):
    def setUp(self):
        self.exe = Path(os.environ['BOOTHUSH_EXE']).resolve()
        self.sdk = BootHush(self.exe)
        tmp = tempfile.TemporaryDirectory(dir=os.environ.get('BOOTHUSH_TEST_TMP'))
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name)

    def _build_paired_machine(self):
        board = self.out / 'smoke.bhm'
        settings = dict(cpu=CPU, memory='genesis.svp_dram_128k', offset=0,
                        port=0x500000, video='pce_genesis')
        config = self.sdk.write_machine(
            board, BASE, [], donors=['genesis', 'pce'], boot_cpu=CPU,
            board_id='test.paired', player=settings,
            memory=[dict(id='genesis.boot_rom_128k', bytes=524288)], windows=[
                dict(cpu=CPU, target='genesis.boot_rom_128k', base=0,
                     size=524288, access='rx', widths=[1, 2, 4]),
                dict(cpu=CPU, target='pce.vce_huc6260', base=0x230000,
                     size=8, widths=[1])])
        return board, config

    def test_paired_video_gains_and_idle_profile(self):
        board, config = self._build_paired_machine()
        self.assertFalse(config['summary']['unsupported_instance_ids'])
        self.assertEqual(config['summary']['counts']['implemented_display_functions'], 3)
        bad = json.loads(board.read_bytes())
        bad['player']['video'] = 'incorrect'
        broken = self.out / 'invalid.bhm'
        broken.write_text(json.dumps(bad), encoding='utf-8')
        self.assertNotEqual(subprocess.run([self.exe, '--board-validate', broken], capture_output=True).returncode, 0)
        bad = json.loads(board.read_bytes())
        bad['windows'][0]['access'] = 'rwx'
        broken.write_text(json.dumps(bad), encoding='utf-8')
        self.assertNotEqual(subprocess.run([self.exe, '--board-validate', broken], capture_output=True).returncode, 0)
        # Initial stack and PC. Set VCE backdrop to red, wait for the first 60Hz
        # tick, publish exactly once and branch to self. Big-endian 68000 code.
        code = struct.pack('>II', 0x110000, 0x100).ljust(256, b'\0') + bytes.fromhex(
            '13fc 0038 00230004 13fc 0000 00230005 '
            '1039 00500003 67f8 13fc 0000 00500002 60fe')
        rom = self.out / 'cpu.bin'
        rom.write_bytes(code)
        images = self.out / 'images.json'
        self.sdk.write_images(images, board, [dict(target_id='genesis.boot_rom_128k', path=rom,
                                                   extra_audio_ids=['genesis.fm_ym2612'])])
        labels = self.out / 'labels.json'
        labels.write_text(json.dumps({CPU: dict(idle_begin=0x110, idle_end=0x118)}), encoding='utf-8')
        activity = self.out / 'activity.json'
        evidence = self.out / 'run'
        command = [self.exe, '--machine', 'custom', '--board', board, '--images', images, '--strict-full',
                   '--ticks', '1000000', '--timeout-ms', '10000', '--until-us', '40000',
                   '--activity-json', activity, '--dashboard-labels', labels, '--evidence', evidence,
                   '--capture-seconds', '170', '--video-fps', '30']
        process = subprocess.run(command, capture_output=True)
        self.assertEqual(process.returncode, 0, (process.stdout[:500], process.stderr[:500]))
        result = json.loads(process.stdout)
        video = result['video']
        self.assertEqual(video['captured_frames'], 1)
        self.assertEqual(video['dropped_frames'], 0)
        self.assertEqual(result['audio']['stem_limit_samples'], 170 * 44100)
        self.assertEqual(video['source_format'], 'PCE_VDC_GENESIS_VDP')
        self.assertEqual(video['published_frames'], 1)
        self.assertTrue(16_666_666 <= video['last_publish_ns'] < 17_000_000)
        frame = (evidence / 'frame.ppm').read_bytes()
        self.assertEqual(frame, b'P6\n320 240\n255\n' + bytes((255, 0, 0)) * (320 * 240))
        cpu = json.loads(activity.read_bytes())['cpus'][CPU]
        self.assertGreater(cpu['idle_cycles'], 0)
        self.assertGreater(cpu['non_idle_cycles'], 0)
        self.assertEqual(cpu['idle_cycles'] + cpu['non_idle_cycles'], cpu['cycles'])

        # Exercise C board API and cartridge packaging on the paired v18 board when available.
        if os.environ.get('BOOTHUSH_BOARD_LIBRARY'):
            cart = self.out / 'paired.bhc'
            self.sdk.pack_cartridge(
                cart, board, images, game_id='org.example.paired-smoke',
                title='Paired Smoke', version='0.1.0', build=1, channel='dev',
                expected_lock_sha256=config['lock_sha256'])
            with self.sdk.open_cartridge(cart) as opened:
                lib = c.CDLL(str(Path(os.environ['BOOTHUSH_BOARD_LIBRARY']).resolve()))
                lib.bh_board_open.argtypes = [c.c_char_p, c.c_char_p, c.POINTER(c.c_void_p), c.c_char_p, c.c_size_t]
                lib.bh_board_close.argtypes = [c.c_void_p]
                lib.bh_board_run_until.argtypes = [c.c_void_p, c.c_uint64, c.c_uint64, c.c_uint32]
                lib.bh_board_read_rgb24.argtypes = [c.c_void_p, c.c_void_p, c.c_size_t, c.POINTER(c.c_size_t)]
                handle = c.c_void_p()
                err = c.create_string_buffer(512)
                self.assertEqual(lib.bh_board_open(
                    str(opened.board).encode('utf-8'), str(opened.images).encode('utf-8'),
                    c.byref(handle), err, len(err)), 0, err.value)
                try:
                    self.assertEqual(lib.bh_board_run_until(handle, 40000, 1000000, 10000), 0)
                    buf = c.create_string_buffer(320 * 240 * 3)
                    count = c.c_size_t()
                    self.assertEqual(lib.bh_board_read_rgb24(handle, buf, len(buf), c.byref(count)), 0)
                    self.assertEqual(count.value, 320 * 240 * 3)
                    self.assertEqual(buf.raw, bytes((255, 0, 0)) * (320 * 240))
                finally:
                    lib.bh_board_close(handle)

        # Writes to the button addresses adjust the two board inputs. Reads
        # still sample the controller. VDP attenuation must not dim the VCE.
        instruction = bytes.fromhex(
            '13fc 0080 00500000 13fc 0000 00500001 '
            '1039 00500000 1239 00500001')
        rom.write_bytes(code[:-10] + instruction + code[-10:])
        second = self.out / 'gains.json'
        self.sdk.write_images(second, board, [dict(target_id='genesis.boot_rom_128k', path=rom,
                                                   extra_audio_ids=['genesis.fm_ym2612'])])
        destination = self.out / 'dim'
        adjusted = subprocess.run([self.exe, '--machine', 'custom', '--board', board, '--images', second,
                                   '--ticks', '1000000', '--until-us', '40000', '--evidence', destination],
                                  capture_output=True)
        self.assertEqual(adjusted.returncode, 0, adjusted.stdout[:500])
        self.assertEqual((destination / 'frame.ppm').read_bytes(),
                         b'P6\n320 240\n255\n' + bytes((128, 0, 0)) * (320 * 240))


if __name__ == '__main__':
    if len(sys.argv) > 1 and not sys.argv[1].startswith('-'):
        os.environ['BOOTHUSH_EXE'] = str(Path(sys.argv.pop(1)).resolve())
    unittest.main()
