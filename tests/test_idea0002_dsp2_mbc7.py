"""Original 68000 firmware probes for v6 DSP-2 and MBC7 byte windows."""
import json
import os
from pathlib import Path
import tempfile
import unittest

from test_idea0002_board import ROOT, Asm68k, run_bh

LOCK = ROOT / "boards" / "idea0002-full-v6.lock.json"
EEPROM = "gameboy.mbc7_eeprom_256b"
DSP2 = "snes.addon_dsp2"
MBC7 = "gameboy.addon_mbc7"


class CartridgeGuestTests(unittest.TestCase):
    def probe(self, asm, expected, *args):
        asm.label('idle')
        asm.bcc('bra', 'idle')
        program = asm.link()
        digest = json.loads(LOCK.read_text(encoding='utf-8'))['lock_sha256']
        with tempfile.TemporaryDirectory(dir=os.environ.get('BOOTHUSH_TEST_TMP')) as name:
            image = Path(name) / 'probe.bin'
            image.write_bytes(program)
            manifest = image.parent / 'images.json'
            manifest.write_text(json.dumps({
                'schema_version': 'boothush.guest_images.v1',
                'board_lock_sha256': digest,
                'images': [{'target_id': 'genesis.boot_rom_128k', 'path': image.name}],
            }), encoding='utf-8')
            rc, out, err = run_bh('--machine', 'custom', '--board', LOCK, '--images', manifest,
                                  '--ticks', 4000, '--timeout-ms', 5000,
                                  '--inspect-bank', f'genesis.work_ram_64k:0:{len(expected)}', *args)
            self.assertEqual(rc, 0, (err + out)[:1500])
            self.assertEqual(image.read_bytes(), program)
        doc = json.loads(out)
        self.assertEqual(doc['trace']['dropped'], 0)
        self.assertEqual(doc['inspections'][0]['bytes'], expected.hex())
        return doc

    def dsp2(self, key):
        asm = Asm68k()
        asm.reset_vectors(0x10fffc, 'start')
        asm.label('start')
        dr, sr = 0x442000, 0x442001
        expected = bytearray()
        writes, statuses = 0, 0

        def send(packet):
            nonlocal writes
            for byte in bytes.fromhex(packet):
                asm.move_b_imm_abs(byte, dr)
                writes += 1

        def receive(packet, port=dr):
            nonlocal statuses
            for byte in bytes.fromhex(packet):
                if port == sr:
                    statuses += 1
                asm.move_b_abs_dn(port, 0)
                asm.move_b_dn_abs(0, 0x100000 + len(expected))
                expected.append(byte)

        # Six rejected operations. No sync, SR write, empty DR read, unsupported
        # scale, zero-length bitmap and one DR write while output is pending.
        send('09')
        asm.move_b_imm_abs(0, sr)
        receive('80', sr)
        receive('ff')
        send('0f 0d 06 00')
        send('09 34 12 03 00')
        receive('9c')
        send('06')
        receive('80', sr)
        receive('36 00 00')
        send('07 ffffffff 01000000')
        receive('00000000')
        send('08 00000000 01000000')
        receive('ffffffff')
        send(f'03 {key:02x} 05 02 1234 a78a')
        receive('1784' if key == 10 else 'a28a')
        send('a6 03 123456')  # high-nibble mirror of reverse
        receive('654321')
        # Distinct bottom row excites plane 3 and the last output byte.
        send('01 ' + '01234567' * 7 + '89abcdef')
        receive('5533' * 8 + '0f00' * 7 + '0fff')
        send('03 00 05 ff ' + '12' * 255 + '30' * 255)
        receive('32' * 255)
        send('06 ff ' + bytes(range(255)).hex())
        receive(''.join(f'{n:02x}'[::-1] for n in reversed(range(255))))
        doc = self.probe(asm, expected)
        dsp = doc['devices'][DSP2]
        self.assertEqual((dsp['commands'], dsp['rejected']), (11, 6))
        self.assertEqual((dsp['data_reads'], dsp['data_writes'], dsp['status_reads']),
                         (len(expected) - statuses, writes, statuses))
        return doc['inspections'][0]['bytes'], dsp

    def test_dsp2_commands_bounds_rejection_and_key_change(self):
        first = self.dsp2(10)
        self.assertEqual(first, self.dsp2(10))
        self.assertNotEqual(first[0], self.dsp2(7)[0])

    def mbc7(self, tilt=None, final_word=0x3579):
        asm = Asm68k()
        asm.reset_vectors(0x10fffc, 'start')
        asm.label('start')
        expected = bytearray()

        def write(offset, value):
            asm.move_b_imm_abs(value, 0x470000 + offset)

        def read(offset, value):
            asm.move_b_abs_dn(0x470000 + offset, 0)
            asm.move_b_dn_abs(0, 0x100000 + len(expected))
            expected.append(value)

        read(0x0000, 0x0a)
        read(0x4000, 0x1b)
        write(0x2000, 0xff)
        read(0x4000, 0xfc)
        write(0x3fff, 0)
        read(0x4000, 0x0a)
        read(0xa030, 0xff)
        write(0x0000, 0x0a)
        read(0xa040, 0xff)
        write(0x4000, 0x40)
        read(0xb030, 0xff)
        write(0xa010, 0xaa)  # no prior clear
        read(0xa030, 0x80)
        read(0xa020, 0)
        write(0xa000, 0x55)
        write(0xaf1f, 0xaa)
        write(0xa010, 0xaa)  # already latched
        for port, value in zip((0xa020, 0xab3f, 0xaf40, 0xa050), bytes.fromhex(tilt or 'd081d081')):
            read(port, value)
        write(0xaf0f, 0x55)
        read(0xa020, 0)
        read(0xa050, 0x80)
        write(0x4000, 0)
        read(0xa080, 0xff)
        write(0x4000, 0x40)
        read(0xa080, 1)

        def shift(bits):
            for bit in bits:
                low = 0x82 if bit == '1' else 0x80
                write(0xa080, low)
                write(0xa080, low | 0x40)

        def start(command):
            write(0xa080, 0)
            shift('01' + format(command, '010b'))  # leading 0 ignored, then start

        def program(command, data=''):
            start(command)
            shift(data)
            write(0xa080, 0)

        def read_words(address, *words):
            start(0x280 | address)  # ignored address bit 7 intentionally set
            read(0xaf8f, 0xc0 | (address & 1) << 1)  # dummy zero, CS/CLK/DI echoed
            for word in words:
                for bit in format(word, '016b'):
                    shift('0')
                    write(0xa080, 0xc0)  # clock already high, must not advance
                    read(0xa080, 0xc0 | int(bit))
            write(0xa080, 0)

        program(0x101, '0' * 16)  # protected after cold boot
        read_words(1, 0xffff)
        program(0x0c0)  # EWEN
        program(0x101, '0' * 15)  # truncated write
        program(0x17f, format(0x46ac, '016b'))
        program(0x180, format(0x193e, '016b'))
        read_words(127, 0x46ac, 0x193e, 0xffff)  # wrap
        program(0x300)
        read_words(0, 0xffff)
        program(0x040, format(0x8217, '016b'))  # WRAL
        read_words(126, 0x8217, 0x8217, 0x8217)
        program(0x080)  # ERAL
        read_words(126, 0xffff, 0xffff, 0xffff)
        start(0x100)
        shift('0' * 16)
        write(0, 0)  # disable before dropping CS
        write(0, 10)
        program(0x103, format(final_word, '016b'))
        program(0x000)  # EWDS
        program(0x303)  # protected
        read_words(2, 0xffff, final_word)
        doc = self.probe(asm, expected,
                         '--overlay', 'gameboy.mbc7_rom_1m:0:0a',
                         '--overlay', 'gameboy.mbc7_rom_1m:0x4000:1b',
                         '--overlay', 'gameboy.mbc7_rom_1m:0xfc000:fc',
                         '--inspect-bank', f'{EEPROM}:0:256',
                         *(['--overlay', 'board.mbc7_tilt_input:0:' + tilt] if tilt else []))
        raw = bytes.fromhex(doc['inspections'][1]['bytes'])
        self.assertEqual(raw, b'\xff' * 6 + final_word.to_bytes(2, 'big') + b'\xff' * 248)
        mbc = doc['devices'][MBC7]
        self.assertEqual((mbc['rom_reads'], mbc['rom_bank']), (4, 0))
        self.assertEqual((mbc['latches'], mbc['tilt_reads']), (1, 8))
        self.assertEqual((mbc['eeprom_reads'], mbc['eeprom_writes']), (13, 6))
        self.assertEqual((mbc['protected_writes'], mbc['aborted']), (2, 2))
        self.assertEqual((mbc['blocked_reads'], mbc['blocked_writes']), (4, 2))
        banks = doc['memory_banks']
        self.assertEqual(banks['board.mbc7_tilt_input']['reads'], 1)
        self.assertEqual(banks['gameboy.mbc7_rom_1m']['reads'], 4)
        self.assertEqual((banks[EEPROM]['reads'], banks[EEPROM]['writes']), (13, 6))
        self.assertEqual(banks[EEPROM]['high_water_written_offset'], 256)
        return doc['inspections'][0]['bytes'], raw, mbc

    def test_mbc7_banking_tilt_eeprom_serial_and_write_protect(self):
        first = self.mbc7()
        self.assertEqual(first, self.mbc7())
        changed_tilt = self.mbc7(tilt='37816582')
        self.assertNotEqual(first[0], changed_tilt[0])
        self.assertEqual(first[1], changed_tilt[1])
        changed_word = self.mbc7(final_word=0x2fe0)
        self.assertNotEqual(first[0], changed_word[0])
        self.assertNotEqual(first[1], changed_word[1])
