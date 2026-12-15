"""Original, single-master IDEA-0002 guest probes. Only BootHush executes the code."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'ports' / 'quake-idea0002'))
from guest_asm import Asm68k, AsmSpc700


class RetroBoardTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(dir=os.environ.get('BOOTHUSH_TEST_TMP'))
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.board = ROOT / 'boards' / 'idea0002-full-v5.lock.json'
        self.lock = json.loads(self.board.read_text(encoding='utf-8'))['lock_sha256']

    def guest(self, bank, program, ticks, *args, code=0, **entry):
        image = self.root / 'probe.bin'
        image.write_bytes(program)
        manifest = self.root / 'images.json'
        manifest.write_text(json.dumps({
            'board_lock_sha256': self.lock,
            'images': [{'target_id': bank, 'path': image.name, **entry}],
        }), encoding='utf-8')
        process = subprocess.run([
            os.environ['BOOTHUSH_EXE'], '--machine', 'custom', '--board', self.board,
            '--images', manifest, '--ticks', str(ticks), '--timeout-ms', '5000', *args,
        ], capture_output=True, text=True, timeout=10,
            creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
        self.assertEqual(process.returncode, code, (process.stderr + process.stdout)[:1200])
        self.assertEqual(image.read_bytes(), program)
        return json.loads(process.stdout)

    def test_z80_and_lr35902_flag_stack_and_memory_cycles(self):
        # The two guests run the same encodings. PUSH AF exposes the different
        # status words in descending stack order. End on DEC (HL) and PUSH AF.
        for bank, cpu, base, flags, cycles in (
            ('genesis.z80_sram_8k', None, 0, '94 45 10 93 93 44 94 16', 186),
            ('gameboy.wram_8k', 'gameboy.cpu_lr35902', 0xc000, '20 90 20 70 70 80 20 60', 240),
        ):
            with self.subTest(bank=bank):
                program = (b'\x31' + struct.pack('<H', base + 0x110) +
                           bytes.fromhex('3e7f c601 f5 c680 f5 ce0f f5 d611 f5 deff f5 af f5 21') +
                           struct.pack('<H', base + 0x140) + bytes.fromhex('367f 34 f5 35 f5'))
                result = self.guest(bank, program, 20, '--inspect-bank', bank + ':0x100:16',
                                    '--inspect-bank', bank + ':0x140:1', entry_pc=base,
                                    **({'cpu_id': cpu} if cpu else {}))
                stack = bytes.fromhex(result['inspections'][0]['bytes'])
                self.assertEqual(stack[0::2][::-1], bytes.fromhex(flags))
                self.assertEqual(stack[1::2][::-1], bytes.fromhex('80 00 10 ff ff 00 00 00'))
                self.assertEqual(result['inspections'][1]['bytes'], '7f')
                self.assertEqual(result['masters'][cpu or 'genesis.cpu_z80a']['cycles'], cycles)

    def test_6502_variant_timing_wait_and_unsupported_opcode(self):
        bank = 'snes.sa1_iram_2k'
        # Store two values, clear them with STZ, exercise both index stacks,
        # branch over an illegal opcode, then WAI. The trailing write must not retire.
        program = bytes.fromhex('a977 8510 8d1100 6410 9c1100 a267 a089 da 5a a200 a000 7a fa '
                                '8612 8413 8001 02 cb 8514')
        result = self.guest(bank, program, 22, '--inspect-bank', bank + ':0x10:5',
                            cpu_id='snes.addon_sa1', entry_pc=0x200, offset=0x200)
        self.assertEqual(result['inspections'][0]['bytes'], '0000678900')
        state = result['masters']['snes.addon_sa1']
        self.assertEqual((state['instructions'], state['cycles']), (17, 50 + 5))  # 5 idle cycles
        # Neither the 6507 nor the Ricoh 2A03 may silently execute CMOS-only STZ.
        for bank, size, start in (('atari2600.boot_rom_4k', 4096, 0x1000),
                                  ('nes.boot_rom_32k', 32768, 0x8000)):
            with self.subTest(bank=bank):
                image = bytearray(size)
                image[:2] = bytes.fromhex('6480')
                struct.pack_into('<H', image, size - 4, start)
                result = self.guest(bank, image, 1, code=1)
                self.assertEqual(result['status'], 'cpu_fault')
                self.assertEqual(result['fault']['code'], 'unsupported_6502_opcode')
                self.assertEqual(result['fault']['address'], start)

    def test_6507_pc_alias_riot_timer_and_tia_blank(self):
        # PC $F000 aliases $1000 on the external pins. JSR must push $F002.
        image = bytearray(4096)
        body = bytes.fromhex('2005f0 eaea a900 8d9402 ad8502 8580 ad8402 ad8502 8581 '
                             'a90e 8509 8502 a902 8501 8502 4c23f0')
        image[:len(body)] = body
        struct.pack_into('<H', image, 4092, 0xf000)
        ev = self.root / 'tia'
        result = self.guest('atari2600.boot_rom_4k', image, 15, '--evidence', ev,
                            '--inspect-bank', 'atari2600.riot_ram_128b:0:2',
                            '--inspect-bank', 'atari2600.riot_ram_128b:0x7c:2')
        self.assertEqual([r['bytes'] for r in result['inspections']], ['8000', '02f0'])
        pixels = (ev / 'frame_tia_layer.ppm').read_bytes().split(b'\n', 3)[3]
        self.assertTrue(any(pixels[:480]))
        self.assertFalse(any(pixels[480:960]))

    def test_spc700_arithmetic_status_and_branch_timing(self):
        bank = 'snes.aram_64k'
        # $7F + 1 overflows to $80. $80 - 1 overflows to $7F and borrows at bit 4.
        program = bytes.fromhex('e87f 60 8801 0d 7001 01 80 a801 0d 2ffe')
        result = self.guest(bank, program, 10, '--inspect-bank', bank + ':0x1ee:2',
                            entry_pc=0x200, offset=0x200)
        self.assertEqual(result['inspections'][0]['bytes'], '41c8')
        state = result['masters']['snes.cpu_spc700']
        self.assertEqual((state['pc'], state['cycles']), (0x20d, 30))

    def test_sound_dsp_pitch_volume_mute_and_echo_write_disable(self):
        def audio(name, master=127, flg=0, pitch=16, echo=False):
            asm = AsmSpc700()
            asm.label('start')
            for reg, value in ((0x0c, master), (0x1c, master), (0x5d, 4), (0, 127),
                               (1, 127), (3, pitch), (0x6c, flg)):
                asm.write_dsp(reg, value)
            if echo:
                for reg, value in ((0x6d, 0x40), (0x7d, 1), (0x2c, 64), (0x4d, 1)):
                    asm.write_dsp(reg, value)
            asm.write_dsp(0x4c, 1)
            asm.label('idle')
            asm.bra('idle')
            # Loop a zero first sample followed by seven positive samples and eight negative.
            image = asm.link_aram('start', brr_blocks=bytes.fromhex('c3 07 77 77 77 88 88 88 88'))
            result = self.guest('snes.aram_64k', image, 3000, '--evidence', self.root / name,
                                '--inspect-bank', 'snes.aram_64k:0x4000:64')
            return result['audio']['stems']['snes.dsp_sdsp'], result['inspections'][0]['bytes']

        normal, _ = audio('normal')
        self.assertEqual(audio('repeat')[0]['wav_sha256'], normal['wav_sha256'])
        self.assertGreater(normal['peak'], 1000)
        self.assertEqual(normal['clipped'], 0)
        self.assertEqual(audio('master_off', master=0)[0]['peak'], 0)
        self.assertEqual(audio('mute', flg=0x40)[0]['peak'], 0)
        self.assertEqual(audio('held', pitch=0)[0]['peak'], 0)
        self.assertNotEqual(audio('echo', echo=True)[1], '00' * 64)
        self.assertEqual(audio('no_echo', echo=True, flg=0x20)[1], '00' * 64)

    def test_8048_instruction_clocks(self):
        result = self.guest('odyssey2.ram_ext_128b', bytes.fromhex('00 2307 b808 d307 c600'), 5,
                            cpu_id='odyssey2.cpu_8048', entry_pc=0)
        state = result['masters']['odyssey2.cpu_8048']
        self.assertEqual((state['pc'], state['cycles']), (0, 135))

    def test_vdp_vram_cram_readback_and_address_wrap(self):
        asm = Asm68k(0, 0x20000)
        asm.reset_vectors(0x10fffc, 'start')
        asm.label('start')
        ctrl, data = 0xc00004, 0xc00000
        asm.move_w_imm_abs(0x8f00, ctrl)             # register 15 = no increment
        asm.move_l_imm_abs(0x40000000, ctrl)
        asm.move_l_imm_abs(0xaabbccdd, data)
        asm.move_l_imm_abs(0, ctrl)
        asm.move_l_abs_dn(data, 0)
        asm.move_l_dn_abs(0, 0x100000)
        asm.move_w_imm_abs(0x8f02, ctrl)
        asm.move_l_imm_abs(0x7fff0003, ctrl)          # write $FFFF then $0001, swapped
        asm.move_l_imm_abs(0x01234567, data)
        asm.move_w_imm_abs(0x4000, ctrl)              # interrupted two-word command
        asm.move_w_abs_dn(ctrl, 0)                   # status read clears the latch
        asm.move_l_imm_abs(0x3ffe0003, ctrl)          # read $FFFE then $0000
        asm.move_l_abs_dn(data, 0)
        asm.move_l_dn_abs(0, 0x100004)
        asm.move_l_imm_abs(0xc07e0000, ctrl)
        asm.move_l_imm_abs(0x000e0ee0, data)
        asm.move_l_imm_abs(0x007e0020, ctrl)          # CRAM read $7E then $00
        asm.move_l_abs_dn(data, 0)
        asm.move_l_dn_abs(0, 0x100008)
        asm.label('done')
        asm.bcc('bra', 'done')
        result = self.guest('genesis.boot_rom_128k', asm.link(), 60,
                            '--inspect-bank', 'genesis.work_ram_64k:0:12',
                            '--inspect-bank', 'genesis.vram_64k:0:4')
        self.assertEqual(result['inspections'][0]['bytes'], 'ccddccdd23016745000e0ee0')
        self.assertEqual(result['inspections'][1]['bytes'], '67450000')
        self.assertEqual(result['memory_banks']['genesis.vram_64k']['high_water_written_offset'], 65536)
